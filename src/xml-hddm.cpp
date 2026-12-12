/*
 *  xml-hddm :	tool that reads in a plain-text xml data document
 *              and writes it out as a hddm (Hall D Data Model)
 *              following the template provided.
 *
 *  Version 1.2 - Richard Jones, December 2005.
 *  - Updated code to use STL strings and vectors instead of old c-style
 *    pre-allocated arrays and strXXX functions.
 *  - Moved functions into classes grouped by function for better clarity.
 *  - Introduced the XStream class library instead of the direct interface
 *    to the rpc/xdr c-library function.  This also gives access to a nice
 *    integrated set of compression/decompression streambuf classes.
 *
 *  Version 1.1 - Richard Jones, September 2003.
 *  - Updated code to work with the new DOM-2 implementation Xerces-c
 *    from apache.org.  Significant changes have taken place in the API
 *    since DOM-1.
 *  - Added support for new types "long" (int64), "string" (char arrays of
 *    arbitrary length), and "anyURI" (special case of string).
 *  - Switched from native encoding to the use of the XDR library to make
 *    hddm files machine-independent.
 *
 *  Original version - Richard Jones, October 1 2001.
 *
 *
 *  Programmer's Notes:
 *  -------------------
 * 1. The output from xml-hddm is a valid hddm data stream.
 *
 * 2. Two inputs are required: the input xml data document, and a xml
 *    template describing the structure of the data in the document.
 *    Both documents must be well-formed.  In addition, the data document
 *    must conform to the hddm specification document.  Only if both of
 *    these requirements are met is it possible to insure that the data
 *    document can be expressed in a hddm stream.
 *
 * 3. The code has been tested with the xerces-c DOM implementation from
 *    Apache, and is intended to be used with the xerces-c library.
 *
 * 4. Output is sent by default to stdout and can be changed with the
 *    -o option.
 */

#include <xercesc/util/PlatformUtils.hpp>
#include <xercesc/dom/DOMNamedNodeMap.hpp>

#include "VersionConfig.hpp"
#include "XParsers.hpp"
#include "XString.hpp"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <rpc/xdr.h>
#ifdef _WIN32
#include <unistd_win32.h>
#else
#include <unistd.h>
#endif

#include <fstream>
#include <string>
#include <sstream>
#include <xstream/xdr.h>

#include "particleType.h"
#include <map>
#include <set>
#include <cctype>
#include <cerrno>
#include <climits>

using namespace xercesc;

#define X(str) XString(str).unicode_str()
#define S(str) str.c_str()

int explicit_repeat_count = 1;

// Particle_t attributes: parse the value as written by hddm-xml, "Name(code)",
// as a plain integer code, "3", or as a particle name, "Electron" or
// "electron" (names are matched exactly first, then ignoring case).
// Returns false if the value is none of these.

static std::string lowercase(std::string s)
{
   for (auto &c : s)
      c = std::tolower((unsigned char)c);
   return s;
}

static bool parseInteger(const std::string &s, int32_t &val)
{
   if (s.empty() || s.find_first_not_of("+-0123456789") != std::string::npos)
      return false;
   errno = 0;
   char *end;
   long v = strtol(s.c_str(), &end, 10);
   if (*end != 0 || errno != 0 || v < INT32_MIN || v > INT32_MAX)
      return false;
   val = (int32_t)v;
   return true;
}

static bool parseParticleName(const std::string &s, int32_t &val)
{
   static std::map<std::string, int32_t> exact, nocase;
   if (exact.empty()) {
      // every code that has a name (ParticleType returns
      // "UnknownParticle" for codes without one)
      // Particle_t has no fixed underlying type and its largest code is
      // below 256: values outside 0..255 are not valid Particle_t values
      for (int32_t p = 0; p < 256; ++p) {
         std::string name(ParticleType((Particle_t)p));
         if (p != 0 && name == "UnknownParticle")
            continue;
         exact.emplace(name, p);
         nocase.emplace(lowercase(name), p);
      }
   }
   // the names of the Particle_t type in the hddm xml schema
   // (schemas/hddm-schema.xsl) that differ from ParticleType()
   static const std::map<std::string, int32_t> schema = {
      {"unknown", UnknownParticle}, {"gamma", Gamma}, {"mu+", MuonPlus},
      {"mu-", MuonMinus}, {"kL", KLong}, {"kS", KShort}};
   auto it = exact.find(s);
   if (it != exact.end()) {
      val = it->second;
      return true;
   }
   it = nocase.find(lowercase(s));
   if (it != nocase.end()) {
      val = it->second;
      return true;
   }
   auto is = schema.find(s);
   if (is != schema.end()) {
      val = is->second;
      return true;
   }
   return false;
}

static bool parseParticleType(std::string s, int32_t &val)
{
   size_t b = s.find_first_not_of(" \t\n");
   size_t e = s.find_last_not_of(" \t\n");
   s = (b == std::string::npos)? "" : s.substr(b, e - b + 1);

   // a name (some names contain parentheses, e.g. "a0(980)", so this
   // comes before the "Name(code)" form)
   if (parseParticleName(s, val))
      return true;

   // a plain integer code
   if (parseInteger(s, val))
      return true;

   // "Name(code)", as hddm-xml writes it: the code in the last parentheses
   // is what the file holds; the name is checked against it
   size_t open = s.rfind('(');
   if (open != std::string::npos && s.back() == ')' &&
       parseInteger(s.substr(open + 1, s.size() - open - 2), val))
   {
      std::string name = s.substr(0, open);
      int32_t named;
      if (!parseParticleName(name, named)) {
         // "K*(892)" or "f0(1500)": an unknown name whose parentheses
         // hold a mass, not a code written by hddm-xml
         return false;
      }
      if (named != val) {
         static std::set<std::string> warned;
         if (warned.insert(s).second)
            std::cerr << "xml-hddm: warning: particle type \"" << s
                      << "\": code " << val << " is "
                      << ParticleType((Particle_t)val)
                      << " in this version; the code is used" << std::endl;
      }
      return true;
   }
   return false;
}

// true if the whole value was read as a number of the requested type
// The end tag of a record: "</", the tag name, optional white space, ">".
// Returns the position just after the ">" of the first end tag in text that
// matches name exactly ("</ev" does not match "</evx"). If text ends inside
// an end tag that may still match (the ">" is on the next line), partial is
// set and npos returned; otherwise npos with partial false.
static XString::size_type findEndTag(const XString &text, const XString &name,
                                     bool &partial)
{
   const XString endTag = "</" + name;
   partial = false;
   for (XString::size_type at = text.find(endTag); at != XString::npos;
        at = text.find(endTag, at + 1))
   {
      XString::size_type next = at + endTag.size();
      next = text.find_first_not_of(" \t\r\n", next);
      if (next == XString::npos)
      {
         partial = true;
         return XString::npos;
      }
      else if (text[next] == '>')
      {
         return next + 1;
      }
   }
   return XString::npos;
}

static bool parsedAll(std::stringstream &valueStr)
{
   return !valueStr.fail() && (valueStr >> std::ws).eof();
}

static void badValue(const XString &tag, const XString &attr,
                     const XString &value, const XString &type)
{
   std::cerr
        << "xml-hddm: Inconsistency in input xml document" << std::endl
        << "tag " << tag << ", attribute " << attr << ": \"" << value
        << "\" is not a valid " << type << std::endl;
   exit(1);
}

class HDDMmaker
{
 public:
   std::ostream* ofs; 

   HDDMmaker() {};
   ~HDDMmaker() {};

   void constructDocument(DOMElement* el);
   void outputStream(DOMElement* thisEl, DOMElement* modelEl,
                     std::ostream& ofs);
};

void usage()
{
   std::cerr
        << "\nUsage:\n"
        << "    xml-hddm [-o <filename>] -t <template> [input file]\n\n"
        << "Options:\n"
        <<  "    -t <template>    read template from <template>\n"
        <<  "    -o <filename>    write to hddm file <filename>"
        << "Version: " << HDDM_VERSION_MAJOR << "." << HDDM_VERSION_MINOR
        << std::endl;
}


int main(int argC, char* argV[])
{
   std::ifstream* ifs;
   XString templFilename;
   XString outFilename;

   try
   {
      XMLPlatformUtils::Initialize();
   }
   catch (const XMLException* toCatch)
   {
      char* errmsg = xercesc::XMLString::transcode(toCatch->getMessage());
      std::cerr << "hddm-xml: Error during initialization! :\n"
                << errmsg << std::endl;
      return 1;
   }

   int argInd;
   for (argInd = 1; argInd < argC; argInd++)
   {
      if (argV[argInd][0] != '-')
      {
         break;
      }
      else if (strcmp(argV[argInd],"-t") == 0)
      {
         templFilename = argV[++argInd];
      }
      else if (strcmp(argV[argInd],"-o") == 0)
      {
         outFilename = argV[++argInd];
      }
      else
      {
         usage();
         return 1;
      }
   }

   if (templFilename.size() == 0)
   {
      usage();
      exit(1);
   }

   HDDMmaker builder;
   if (outFilename.size())
   {
      XString fname(outFilename + ".hddm");
      builder.ofs = new std::ofstream(fname.c_str());
   }
   else
   {
      builder.ofs = &std::cout;
   }

#if defined OLD_STYLE_XERCES_PARSER
   xercesc::DOMDocument* document = parseInputDocument(templFilename.c_str(),true);
#else
   xercesc::DOMDocument* document = buildDOMDocument(templFilename.c_str(),true);
#endif
   if (document == 0)
   {
      std::cerr
           << "xml-hddm : Error parsing template HDDM document, "
           << "cannot continue" << std::endl;
      return 1;
   }

   DOMElement* rootEl = document->getDocumentElement();
   XString rootS(rootEl->getTagName());
   if (rootS != "HDDM")
   {
      std::cerr
           << "xml-hddm error: root element of input document is "
           << "\"" << S(rootS) << "\", expected \"HDDM\""
           << std::endl;
      exit(1);
   }

   builder.constructDocument(rootEl);

   XString xmlFile;
   if (argInd == argC)
   {
      ifs = new std::ifstream;
   }
   else if (argInd == argC - 1)
   {
      xmlFile = XString(argV[argInd]);
      ifs = new std::ifstream(xmlFile.c_str());
   }
   else
   {
      usage();
      return 1;
   }

   if (! ifs->is_open())
   {
      std::cerr
           << "xml-hddm: Error opening input stream "
           << xmlFile << std::endl;
      exit(1);
   }

   XString xmlHeader;
   XString docHeader;
   XString line;
   if (std::getline(*ifs,line))
   {
      if (line.substr(0,5) != "<?xml")
      {
         std::cerr
              << "xml-hddm: Error reading input stream "
              << xmlFile << std::endl;
         std::cerr
              << "Input file does not appear to be an xml document!"
              << std::endl;
         exit(1);
      }
   }
   else
   {
      std::cerr
           << "xml-hddm: Error reading from input stream " 
           << xmlFile << std::endl;
      exit(1);
   }
   xmlHeader = line;
   if (std::getline(*ifs,line) && line.substr(0,5) != "<HDDM")
   {
      std::cerr
           << "xml-hddm: Input document tag is not HDDM!"
           << std::endl;
      exit(1);
   }
   docHeader = line;

   xstream::xdr::ostream ofx(*builder.ofs);
   std::stringstream tmpFileStr;
   tmpFileStr << "tmp" << getpid();
   while (getline(*ifs,line))
   {
      if (line.size() > 500000)
      {
         std::cerr
              << "xml-hddm: line too long in input document" << std::endl;
         exit(1);
      }

      XString text(line);

      while (text.size())
      {
         XString::size_type start = text.find_first_of("<");
         if (start == XString::npos)
         {
            break;
         }
         else if (text.substr(start,2) == "</")
         {
            break;
         }
         std::ofstream ofs(tmpFileStr.str().c_str());
         if (! ofs.is_open())
         {
            std::cerr
                 << "xml-hddm: Error opening temp file "
                 << tmpFileStr.str() << std::endl;
            exit(2);
         }
         ofs << xmlHeader << std::endl;
         ofs << docHeader << std::endl;
         XString::size_type end = text.find_first_of('>');
         while (end == XString::npos)
         {
            if (line.size() > 400000)
            {
               std::cerr
                    << "xml-hddm: tag too long in input document" << std::endl;
               exit(1);
            }
            else if (std::getline(*ifs,line))
            {
               text += line;
            }
            else
            {
               std::cerr
                    << "xml-hddm: unexpected end of input document" << std::endl;
               unlink(tmpFileStr.str().c_str());
               exit(1);
            }
            end = text.find_first_of('>');
         }
         if (text.substr(end-1,2) == "/>")
         {
            ofs << text.substr(0,end+1) << std::endl;
            text.erase(0,end+1);
         }
         else
         {
            // the tag name ends at white space, ">" or "/"
            XString::size_type nameEnd =
                            text.find_first_of(" \t\r\n>/", start+1);
            XString name = text.substr(start+1, nameEnd-start-1);
            bool partial;
            XString::size_type close = findEndTag(text, name, partial);
            while (close == XString::npos)
            {
               if (partial)
               {
                  // the end tag may continue on the next line
                  XString more;
                  if (std::getline(*ifs,more))
                  {
                     text += "\n" + more;
                     close = findEndTag(text, name, partial);
                     continue;
                  }
               }
               else
               {
                  ofs << text << std::endl;
                  if (std::getline(*ifs,text))
                  {
                     close = findEndTag(text, name, partial);
                     continue;
                  }
               }
               std::cerr
                    << "xml-hddm: unexpected end of input document, "
                    << "missing </" << name << ">" << std::endl;
               unlink(tmpFileStr.str().c_str());
               exit(1);
            }
            ofs << text.substr(0,close) << std::endl;
            text.erase(0,close);
         }
         ofs << "</HDDM>" << std::endl;
         ofs.close();

#if defined OLD_STYLE_XERCES_PARSER
         document = parseInputDocument(tmpFile.str().c_str(),false);
#else
         document = buildDOMDocument(tmpFileStr.str().c_str(),false);
#endif
         if (document == 0)
         {
            std::cerr
                 << "xml-hddm : Error parsing HDDM document, "
                 << "cannot continue" << std::endl;
            delete ifs;
            return 1;
         }
         unlink(tmpFileStr.str().c_str());

         DOMElement* thisEl = document->getDocumentElement();

         std::ostringstream ofsbuf;
         xstream::xdr::ostream ofxbuf(ofsbuf);
         builder.outputStream(thisEl,rootEl,ofsbuf);
         int size = (int)ofsbuf.tellp();
         ofx << ((size > 0)? size : 0);
         if (size > 0)
         {
            *builder.ofs << ofsbuf.str();
         }
      }
   }

   if (builder.ofs != &std::cout) {
      ((std::ofstream*)builder.ofs)->close();
   }
   unlink(tmpFileStr.str().c_str());
   XMLPlatformUtils::Terminate();
   return 0;
}

/* Generate the xml document template in normal form */

void HDDMmaker::constructDocument(DOMElement* el)
{
   static int indent = 0;
   for (int n = 0; n < indent; n++)
   {
      *ofs << "  ";
   }
   
   XString tagS(el->getTagName());
   *ofs << "<" << tagS;
   DOMNamedNodeMap* attrList = el->getAttributes();
   size_t attrListLength = attrList->getLength();
   for (size_t a = 0; a < attrListLength; a++)
   {
      DOMNode* node = attrList->item(a);
      XString nameS(node->getNodeName());
      XString valueS(node->getNodeValue());
      *ofs << " " << nameS << "=\"" << valueS << "\"";
   }

   DOMNodeList* contList = el->getChildNodes();
   size_t contListLength = contList->getLength();
   if (contListLength > 0)
   {
      *ofs << ">" << std::endl;
      indent++;
      for (size_t c = 0; c < contListLength; c++)
      {
         DOMNode* node = contList->item(c);
         if (node->getNodeType() == DOMNode::ELEMENT_NODE)
         {
            DOMElement* contEl = (DOMElement*) node;
            constructDocument(contEl);
         }
      }
      indent--;
      for (int n = 0; n < indent; n++)
      {
         *ofs << "  ";
      }
      *ofs << "</" << tagS << ">" << std::endl;
   }
   else
   {
      *ofs << " />" << std::endl;
   }
}

/* Generate the output binary stream according the HDDM template */

void HDDMmaker::outputStream(DOMElement* thisEl, DOMElement* modelEl,
                             std::ostream& ofs)
{
   XString modelS(modelEl->getTagName());
   XString thisS(thisEl->getTagName());

   DOMNamedNodeMap* modelAttrList = modelEl->getAttributes();
   size_t modelAttrListLength = modelAttrList->getLength();
   DOMNamedNodeMap* thisAttrList = thisEl->getAttributes();
   size_t thisAttrListLength = thisAttrList->getLength();
   XString minS(modelEl->getAttribute(X("minOccurs")));
   XString maxS(modelEl->getAttribute(X("maxOccurs")));
   size_t expectAttrCount = modelAttrList->getLength()
                         - (minS == ""? 0 : 1)
                         - (maxS == ""? 0 : 1);
   if (thisAttrListLength != expectAttrCount)
   {
      std::cerr
           << "xml-hddm: Inconsistency in input xml document" << std::endl
           << "tag " << S(thisS) << " in input document with "
           << thisAttrListLength << " attributes " << std::endl
           << "matched to tag " << S(modelS) << " in hddm template "
           << "with " << expectAttrCount << " attributes." << std::endl;
      exit(1);
   }

   xstream::xdr::ostream ofx(ofs);
   for (int a = 0; a < modelAttrListLength; a++)
   {
      XString attrS(modelAttrList->item(a)->getNodeName());
      XString typeS(modelAttrList->item(a)->getNodeValue());
      XString valueS(thisEl->getAttribute(X(attrS)));
      if (attrS == "maxOccurs" || attrS == "minOccurs")
      {
         continue;
      }
      else if (valueS == "" && typeS != "string" && typeS != "anyURI")
      {
         std::cerr
              << "xml-hddm: Inconsistency in input xml document" << std::endl
              << "tag " << S(thisS) << " in input document is missing "
              << "attribute " << S(attrS) << std::endl;
         exit(1);
      }
      std::stringstream valueStr(valueS);
      if (typeS == "int")
      {
         int32_t val;
         valueStr >> val;
         if (!parsedAll(valueStr))
            badValue(thisS, attrS, valueS, typeS);
         ofx << val;
      }
      if (typeS == "long")
      {
         int64_t val;
         valueStr >> val;
         if (!parsedAll(valueStr))
            badValue(thisS, attrS, valueS, typeS);
         ofx << val;
      }
      else if (typeS == "float")
      {
         float val = 0;
         if (valueS == "nan") {
            val = NAN;
         }
         else if (valueS == "-nan") {
            val = -NAN;
         }
         else if (valueS == "inf") {
            val = INFINITY;
         }
         else if (valueS == "-inf") {
            val = -INFINITY;
         }
         else {
            valueStr >> val;
            if (!parsedAll(valueStr))
               badValue(thisS, attrS, valueS, typeS);
         }
         ofx << val;
      }
      else if (typeS == "double")
      {
         double val;
         if (valueS == "nan") {
            val = NAN;
         }
         else if (valueS == "-nan") {
            val = -NAN;
         }
         else if (valueS == "inf") {
            val = INFINITY;
         }
         else if (valueS == "-inf") {
            val = -INFINITY;
         }
         else {
            valueStr >> val;
            if (!parsedAll(valueStr))
               badValue(thisS, attrS, valueS, typeS);
         }
         ofx << val;
      }
      else if (typeS == "boolean")
      {
         // xs:boolean: true, false, 1 or 0
         int val;
         if (valueS == "true" || valueS == "1")
            val = 1;
         else if (valueS == "false" || valueS == "0")
            val = 0;
         else
            badValue(thisS, attrS, valueS, typeS);
         ofx << val;
      }
      else if (typeS == "Particle_t")
      {
         int32_t val;
         if (! parseParticleType(valueS, val))
         {
            std::cerr
                 << "xml-hddm: Inconsistency in input xml document" << std::endl
                 << "tag " << S(thisS) << ", attribute " << S(attrS)
                 << ": \"" << S(valueS) << "\" is not a particle type"
                 << " (expected a name, an integer code, or Name(code))"
                 << std::endl;
            exit(1);
         }
         ofx << val;
      }
      else if (typeS == "string" || typeS == "anyURI")
      {
         ofx << valueS;
      }
      else
      {
         // other types are treated as comments
      }
   }

   DOMNodeList* thisList = thisEl->getChildNodes();
   size_t thisListLength = thisList->getLength();
   DOMNodeList* modelList = modelEl->getChildNodes();
   size_t modelListLength = modelList->getLength();
   for (size_t m = 0; m < modelListLength; m++)
   {
      DOMNode* mode = modelList->item(m);
      short type = mode->getNodeType();
      if (type == DOMNode::ELEMENT_NODE)
      {
         DOMElement* model = (DOMElement*) mode;
         XString modelS(model->getTagName());
         /*
         XString reqS(model->getAttribute(X("minOccurs")));
	 int req = (reqS == "unbounded")? INT_MAX : 
                   (reqS == "")? 1 :
                   atoi(S(reqS));
         */
         XString repS(model->getAttribute(X("maxOccurs")));
	 int rep = (repS == "unbounded")? INT_MAX :
                   (repS == "")? 1 :
                   atoi(S(repS));
         int repCount=0;
         std::stringstream ofsbuf;
         xstream::xdr::ostream ofxbuf(ofsbuf);
         for (int i = 0; i < thisListLength; i++)
         {
            DOMNode* instance = thisList->item(i);
            short type = instance->getNodeType();
            if (type == DOMNode::ELEMENT_NODE)
            {
               DOMElement* instanceEl = (DOMElement*) instance;
               XString nameS(instanceEl->getTagName());
               if (nameS == modelS)
               {
                  outputStream(instanceEl,model,ofsbuf);
                  if (repCount++ && (rep == 1))
                  {
                     std::cerr
                          << "xml-hddm: Inconsistency in input xml document"
                          << std::endl
                          << "tag " << S(thisS) << " in input document contains"
                          << " multiple instances of tag " << S(nameS)
                          << std::endl
                          << "but it does not have a maxOccurs=\"*\" attribute "
                          << "in the template." << std::endl;
                     exit(1);
                  }
                  else if (repCount > rep) {
                     std::cerr
                          << "xml-hddm: Inconsistency in input xml document"
                          << std::endl
                          << "tag " << S(nameS) << " in the template has "
                          << "maxOccurs=" << rep << std::endl
                          << "but the input document contains more than "
                          << rep << " instances." << std::endl;
                     exit(1);
                  }
               }
            }
         }

         int size = (int)ofsbuf.tellp();
         if (explicit_repeat_count && rep > 1)
         {
            ofx << (int32_t)((size > 0)? size+sizeof(int) : sizeof(int))
                << (int32_t)repCount;
         }
         else
         {
            ofx << (int32_t)((size > 0)? size : 0);
         }
         if (size > 0)
         {
            ofs << ofsbuf.str();
         }
      }
   }
}
