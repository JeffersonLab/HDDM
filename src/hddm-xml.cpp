/*
 *  hddm-xml : tool that reads in a HDDM document (Hall D Data Model)
 *             and translates it into plain-text xml.
 *
 *  Version 1.4 - Richard Jones, February 10, 2021.
 *  - Modified to be able to read a hddm template (xml data model) as
 *    a valid hddm file with 0 records. This simplifies the documentation
 *    by eliminating the false distinction between the hddm template and
 *    the text header that appears at the top of every hddm file. It also
 *    gets rid of the unnecessary step of needing to remove binary data 
 *    following the header in a hddm file before it can be used as a
 *    template in other utitilies.
 *
 *  Version 1.3 - Richard Jones, July 2014.
 *  - Added support for input hddm streams with additional features
 *    provided through the c++ API, including on-the-fly compression with
 *    zlib and bzlib2, and per-record crc32 integrity checks.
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
 *  Original version - Richard Jones, June 4 2001.
 *
 *
 *  Programmer's Notes:
 *  -------------------
 * 1. The output from hddm-xml is a well-formed xml document.
 *
 * 2. The hddm stream contains a xml header that functions as a prototype
 *    of the xml output.
 *
 * 3. This tool can read any hddm stream.  No recompilation is required.
 *
 * 4. The code has been tested with the xerces-c DOM implementation from
 *    Apache, and is intended to be used with the xerces-c library.
 *
 * 5. Output is sent by default to stdout and can be changed with the
 *    -o option.
 */

// #define VERBOSE_HDDM_LOGGING 1
#define BAD_CRC_IS_ONLY_WARNING 1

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
#include <xstream/z.h>
#include <xstream/bz.h>
#include <xstream/xdr.h>
#include <xstream/digest.h>

#include <iostream>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <limits>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

#include "particleType.h"
#include "hddm-record-reader.hpp"


#define X(str) XString(str).unicode_str()
#define S(str) str.c_str()

using namespace xercesc;

int explicit_repeat_count = 1;

class XMLmaker
{
 public:
   std::ofstream xout; 

   XMLmaker() {};
   ~XMLmaker() {};

   // writeXML collects the output of one record, commit writes it out;
   // the one error path of the tool, fail, drops the record it was in,
   // closes the document and stops, so that the output is well-formed
   void writeXML(const XString& s);
   void commit();
   [[noreturn]] void fail(const std::string& message);
   void constructXML(xstream::xdr::istream *ifx, DOMElement* el,
                     int size, int depth);

 private:
   std::string pending;
};

class istreambuffer : public std::streambuf {
 public:
   istreambuffer(char* buffer, std::streamsize bufferLength) {
      setg(buffer, buffer, buffer + bufferLength);
   }

   std::streampos tellg() {
      return gptr() - eback();
   }

   void seekg(std::streampos pos) {
      reset();
      for (; pos > INT_MAX; pos -= INT_MAX)
         gbump(INT_MAX);
      gbump(int(pos));
   }

   size_t size() {
      return egptr() - gptr();
   }

   void reset() {
      char *gbegin = eback();
      char *gend = egptr();
      setg(gbegin, gbegin, gend);
   }

   char *getbuf() {
      return eback();
   }
};

class ostreambuffer : public std::streambuf {
 public:
   ostreambuffer(char* buffer, std::streamsize bufferLength) {
      setp(buffer, buffer + bufferLength);
   }

   std::streampos tellp() {
      return pptr() - pbase();
   }

   void seekp(std::streampos pos) {
      reset();
      for (; pos > INT_MAX; pos -= INT_MAX)
         pbump(INT_MAX);
      pbump(int(pos));
   }

   size_t size() {
      return pptr() - pbase();
   }

   void reset() {
      char *pbegin = pbase();
      char *pend = epptr();
      setp(pbegin, pend);
   }

   char *getbuf() {
      return pbase();
   }
};

// float and double are written with the shortest text that reads back
// exactly (0.1 stays 0.1), as std::to_chars writes it. Where the C++
// library has no floating-point std::to_chars (libstdc++ before GCC 11,
// as in manylinux2014) the same text is built from printf("%.*e"):
// the fewest significant digits that read back to the same value, written
// fixed or scientific, whichever is shorter (fixed on a tie); a fixed integer
// is written with all of its digits, as std::to_chars does.
template <class T>
static std::string shortest(T value)
{
#if defined(__cpp_lib_to_chars) && __cpp_lib_to_chars >= 201611L && !defined(HDDM_NO_FLOAT_TO_CHARS)
   char buf[64];
   std::to_chars_result res = std::to_chars(buf, buf + sizeof(buf), value);
   return std::string(buf, res.ptr);
#else
   std::string sign(std::signbit(value)? "-" : "");
   if (std::isnan(value))
      return sign + "nan";
   if (std::isinf(value))
      return sign + "inf";
   if (value == 0)
      return sign + "0";
   char buf[64];
   int prec = (std::fabs(value) < std::numeric_limits<T>::min())?
              1 : std::numeric_limits<T>::digits10;
   for (; prec < std::numeric_limits<T>::max_digits10; ++prec) {
      std::snprintf(buf, sizeof(buf), "%.*e", prec - 1, (double)value);
      if (std::is_same<T, float>::value? std::strtof(buf, 0) == value
                                        : std::strtod(buf, 0) == value)
         break;
   }
   std::snprintf(buf, sizeof(buf), "%.*e", prec - 1, (double)std::fabs(value));
   std::string text(buf);
   size_t e = text.find('e');
   int exp10 = std::atoi(text.c_str() + e + 1);
   std::string digits = text.substr(0, 1) + (e > 2? text.substr(2, e - 2) : "");
   digits.erase(digits.find_last_not_of('0') + 1);
   int n = (int)digits.size();
   std::string sci = digits.substr(0, 1);
   if (n > 1)
      sci += "." + digits.substr(1);
   char ebuf[16];
   std::snprintf(ebuf, sizeof(ebuf), "e%c%02d", (exp10 < 0)? '-' : '+', std::abs(exp10));
   sci += ebuf;
   std::string fix;
   if (exp10 >= n - 1) {
      std::snprintf(buf, sizeof(buf), "%.0f", (double)std::fabs(value));
      fix = (std::strlen(buf) < sizeof(buf) - 1)? buf : sci + "x";
   }
   else if (exp10 >= 0)
      fix = digits.substr(0, exp10 + 1) + "." + digits.substr(exp10 + 1);
   else
      fix = "0." + std::string(-exp10 - 1, '0') + digits;
   return sign + ((fix.size() <= sci.size())? fix : sci);
#endif
}

// string and anyURI attributes: the escape set of the generated library
// (& < > " and the whitespace characters, which an attribute value would
// otherwise normalize to blanks). Characters that XML 1.0 cannot hold
// (control characters other than tab, newline and carriage return, invalid
// UTF-8, the non-characters U+FFFE and U+FFFF) make it return false and
// set why.
static bool escapeXML(const std::string& value, std::string& out,
                      std::string& why)
{
   out.clear();
   const unsigned char *p = (const unsigned char*)value.data();
   size_t n = value.size();
   for (size_t i = 0; i < n; ) {
      unsigned char ch = p[i];
      if (ch >= 0x80) {
         int len = (ch >= 0xc2 && ch <= 0xdf)? 2 :
                   (ch >= 0xe0 && ch <= 0xef)? 3 :
                   (ch >= 0xf0 && ch <= 0xf4)? 4 : 0;
         unsigned int cp = (len == 2)? ch & 0x1f : (len == 3)? ch & 0x0f : ch & 0x07;
         bool ok = (len != 0 && i + len <= n);
         for (int k = 1; ok && k < len; ++k) {
            ok = (p[i+k] & 0xc0) == 0x80;
            cp = (cp << 6) | (p[i+k] & 0x3f);
         }
         ok = ok && !(len == 3 && cp < 0x800) && !(len == 4 && cp < 0x10000) &&
              !(cp >= 0xd800 && cp <= 0xdfff) && cp <= 0x10ffff;
         if (! ok) {
            why = "invalid UTF-8 at byte " + std::to_string(i);
            return false;
         }
         if (cp == 0xfffe || cp == 0xffff) {
            why = "character U+" + std::string(cp == 0xfffe? "FFFE" : "FFFF") +
                  " at byte " + std::to_string(i) + " is not allowed";
            return false;
         }
         out.append((const char*)p + i, len);
         i += len;
         continue;
      }
      switch (ch) {
         case '&':  out += "&amp;";  break;
         case '<':  out += "&lt;";   break;
         case '>':  out += "&gt;";   break;
         case '"':  out += "&quot;"; break;
         case '\n': out += "&#10;";  break;
         case '\r': out += "&#13;";  break;
         case '\t': out += "&#9;";   break;
         default:
            if (ch < 0x20) {
               why = "control character 0x" + std::string(1, "0123456789abcdef"[ch >> 4]) +
                     "0123456789abcdef"[ch & 15] + " at byte " + std::to_string(i);
               return false;
            }
            out += (char)ch;
      }
      ++i;
   }
   return true;
}

void usage()
{
   std::cerr
        << "\nUsage:\n"
        << "    hddm-xml [-n <count>] [-o <filename>] [HDDM file]\n\n"
        << "Options:\n"
        <<  "    -o <filename>  write to <filename>.xml"
        <<  "    -n <count>     limit output to <count> records"
        << "Version: " << HDDM_VERSION_MAJOR << "." << HDDM_VERSION_MINOR
        << std::endl;
}


int main(int argC, char* argV[])
{
   XString xFilename;

   try
   {
      XMLPlatformUtils::Initialize();
   }
   catch (const XMLException* toCatch)
   {
      XString msg(toCatch->getMessage());
      std::cerr
           << "hddm-xml: Error during initialization! :\n"
           << S(msg) << std::endl;
      return 1;
   }

   int reqcount=-1;
   int argInd;
   for (argInd = 1; argInd < argC; argInd++)
   {
      if (argV[argInd][0] != '-')
      {
         break;
      }
      else if (strcmp(argV[argInd],"-o") == 0)
      {
         xFilename = argV[++argInd];
      }
      else if (strcmp(argV[argInd],"-n") == 0)
      {
         if (argInd + 1 >= argC || !sscanf(argV[++argInd],"%d",&reqcount))
         {
            usage();
            return 1;
         }
      }
      else
      {
         usage();
         return 1;
      }
   }

   XString hddmFile;
   std::istream* ifs;
   if (argInd == argC)
   {
      ifs = &std::cin;
   }
   else if (argInd == argC - 1)
   {
      hddmFile = XString(argV[argInd]);
      ifs = new std::ifstream(hddmFile.c_str());
   }
   else
   {
      usage();
      return 1;
   }
   if (!ifs->good())
   {
      std::cerr
           << "hddm-xml: Error opening input stream " << hddmFile << std::endl;
      exit(1);
   }
   std::ostringstream tmpFileStr;
   tmpFileStr << "tmp" << getpid();
   std::ofstream ofs(tmpFileStr.str().c_str());
   if (! ofs.is_open())
   {
      std::cerr
           << "hddm-xml: Error opening temp file " << tmpFileStr.str() << std::endl;
      exit(2);
   }

   XString xmlPreamble("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
   XString xmlHeader;
   XString line;
   while (getline(*ifs,line))
   {
      if (line.find("<?xml") != line.npos)
      {
         xmlPreamble = line + "\n";
      }
      else if (line.find("<!DOCTYPE HDDM>") != line.npos)
      {
         xmlPreamble += line + "\n";
      }
      else if (line.size() == 0)
      {
         xmlPreamble += "\n";
      }
      else if (line.find("<HDDM ") != line.npos)
      {
         xmlHeader = line + "\n";
         ofs << xmlPreamble << xmlHeader;
         break;
      }
      else
      {
         std::cerr
              << "hddm-xml: Input stream does not contain valid hddm header"
              << std::endl;
         exit(1);
      }
   }
   if (xmlHeader.size() == 0)
   {
      std::cerr
           << "hddm-xml: Error reading from input stream " << hddmFile 
           << std::endl;
      exit(1);
   }
   while (getline(*ifs,line))
   {
      ofs << line;
      if (line == "</HDDM>")
      {
         break;
      }
   }
   ofs.close();

#if defined OLD_STYLE_XERCES_PARSER
   xercesc::DOMDocument* document = parseInputDocument(tmpFileStr.str().c_str(),false);
#else
   xercesc::DOMDocument* document = buildDOMDocument(tmpFileStr.str().c_str(),false);
#endif
   if (document == 0)
   {
      std::cerr
           << "hddm-xml : Error parsing HDDM document, "
           << "cannot continue" << std::endl;
      return 1;
   }
   unlink(tmpFileStr.str().c_str());

   DOMElement* rootEl = document->getDocumentElement();
   XString rootS(rootEl->getTagName());
   if (rootS != "HDDM")
   {
      std::cerr
           << "hddm-xml error: root element of input document is "
           << "\"" << S(rootS) << "\", expected \"HDDM\""
           << std::endl;
      return 1;
   }

   XMLmaker builder;
   if (xFilename.size())
   {
      XString fname(xFilename + ".xml");
      builder.xout.open(fname.c_str());
   }
  
   builder.writeXML(xmlPreamble);
   builder.writeXML(xmlHeader);
   builder.commit();

   hddm_tools::record_reader reader(*ifs, !BAD_CRC_IS_ONLY_WARNING);
   while (reqcount)
   {
      DOMNodeList* contList = rootEl->getChildNodes();
      int contLength = (int)contList->getLength();
      try {
         if (! reader.next())
            break;
      }
      catch (const std::exception &e) {
         builder.fail(e.what());
      }
      --reqcount;
      int tsize = reader.size();
      istreambuffer isbuf(const_cast<char*>(reader.data()), tsize + 4);
      xstream::xdr::istream xdrs(&isbuf);
      xstream::xdr::istream *ifx = &xdrs;
      *ifx >> tsize;
#ifdef VERBOSE_HDDM_LOGGING
      XString tnameS(rootEl->getTagName());
      std::cerr << "hddm-xml : tag " << S(tnameS)
                << " found with size " << tsize
                << std::endl;
#endif

      for (int c = 0; c < contLength; c++)
      {
         DOMNode* cont = contList->item(c);
         short type = cont->getNodeType();
         if (type == DOMNode::ELEMENT_NODE)
         {
            DOMElement* contEl = (DOMElement*) cont;
            int size;
            *ifx >> size;
            if (size > tsize) {
               XString cnameS(contEl->getTagName());
               std::ostringstream msg;
               msg << "size " << size << " of top-level tag "
                   << S(cnameS) << " exceeds the record size " << tsize
                   << ", cannot continue.";
               builder.fail(msg.str());
            }
#ifdef VERBOSE_HDDM_LOGGING
            XString cnameS(contEl->getTagName());
            std::cerr << "hddm-xml : top-level tag " << S(cnameS)
                      << " found with size " << size
                      << std::endl;
#endif
            // minOccurs is advisory in hddm: a record without an element
            // that has minOccurs >= 1 is valid data, nothing to report
            if (size > 0)
            {
               builder.constructXML(ifx,contEl,size,1);
            }
         }
      }
      builder.commit();
   }

   builder.writeXML("</HDDM>\n");
   builder.commit();

   if (ifs != &std::cin)
   {
      ((std::ifstream*)ifs)->close();
   }
   XMLPlatformUtils::Terminate();
   return 0;
}

/* write a string to xml output stream, either stdout or a file */

void XMLmaker::writeXML(const XString& s)
{
   pending += s;
}

void XMLmaker::commit()
{
   if (xout.is_open())
   {
      xout << pending;
   }
   else
   {
      std::cout << pending;
   }
   pending.clear();
}

void XMLmaker::fail(const std::string& message)
{
   std::cerr << "hddm-xml error: " << message << std::endl;
   pending.clear();
   writeXML("</HDDM>\n");
   commit();
   if (xout.is_open())
   {
      xout.close();
   }
   std::cout.flush();
   exit(5);
}

/* Generate the output xml document according the DOM;
 * at entry the buffer pointer bp points the the word after the word count
 */

void XMLmaker::constructXML(xstream::xdr::istream *ifx,
                            DOMElement* el, int size, int depth)
{
   XString tagS(el->getTagName());
   XString repS(el->getAttribute(X("maxOccurs")));
   int rep = (repS == "unbounded")? INT_MAX :
             (repS == "")? 1 :
             atoi(S(repS));
   if (explicit_repeat_count && rep > 1)
   {
      *ifx >> rep;
      size -= 4;
      if (rep < 0 || rep > size) {
         std::ostringstream msg;
         msg << "repeat count " << rep << " of tag "
             << S(tagS) << " does not fit in its size " << size
             << ", cannot continue.";
         fail(msg.str());
      }
   }

   int r;
   for (r = 0; r < rep && size > 0; r++)
   {
      for (int d = 0; d < depth; d++)
      {
         writeXML("  ");
      }
      writeXML("<");
      writeXML(S(tagS));
      DOMNamedNodeMap* attrList = el->getAttributes();
      int listLength = (int)attrList->getLength();
      for (int a = 0; a < listLength; a++)
      {
         XString nameS(attrList->item(a)->getNodeName());
         XString typeS(attrList->item(a)->getNodeValue());
         std::ostringstream attrStr;
         if (typeS == "int")
         {
            int32_t value;
            *ifx >> value;
            size -= 4;
            attrStr << " " << nameS << "=\"" << value << "\"";
         }
         else if (typeS == "long")
         {
            int64_t value;
            *ifx >> value;
            size -= 8;
            attrStr << " " << nameS << "=\"" << value << "\"";
         }
         else if (typeS == "float")
         {
            float value;
            *ifx >> value;
            size -= 4;
            attrStr << " " << nameS << "=\"" << shortest(value) << "\"";
         }
         else if (typeS == "double")
         {
            double value;
            *ifx >> value;
            size -= 8;
            attrStr << " " << nameS << "=\"" << shortest(value) << "\"";
         }
         else if (typeS == "boolean")
         {
            bool_t value;
            *ifx >> value;
            size -= 4;
            attrStr << " " << nameS << "=\"" << (value? "true" : "false") << "\"";
         }
         else if (typeS == "Particle_t")
         {
            int32_t value;
            *ifx >> value;
            size -= 4;
            // Particle_t values outside 0..255 are not valid enum values
            const char *pname = (value >= 0 && value < 256)?
                                ParticleType((Particle_t)value) : "UnknownParticle";
            attrStr << " " << nameS << "=\"" << pname << "(" << value << ")" << "\"";
         }
         else if (typeS == "string" || typeS == "anyURI")
         {
            std::string value;
            *ifx >> value;
            int strsize = (int)value.size();
            size -= strsize + 4 + ((strsize % 4)? 4-(strsize % 4) : 0);
            if (size < 0) {
               std::ostringstream msg;
               msg << "string attribute " << S(nameS)
                   << " of tag " << S(tagS) << " overruns its size,"
                   << " cannot continue.";
               fail(msg.str());
            }
            std::string escaped, why;
            if (! escapeXML(value, escaped, why)) {
               std::ostringstream msg;
               msg << "string attribute " << S(nameS) << " of tag " << S(tagS)
                   << " cannot be written in XML 1.0: " << why;
               fail(msg.str());
            }
            attrStr << " " << nameS << "=\"" << escaped << "\"";
         }
         else if (nameS == "minOccurs" || nameS == "maxOccurs")
         {
            ;
         }
         else
         {
            attrStr << " " << nameS << "=\"" << typeS << "\"";
         }
         writeXML(attrStr.str());
      }

      DOMNodeList* contList = el->getChildNodes();
      int contLength = (int)contList->getLength();
      if (contLength > 1)
      {
         writeXML(">\n");
      }
      else
      {
         writeXML(" />\n");
      }

      for (int c = 0; c < contLength; c++)
      {
         DOMNode* cont = contList->item(c);
         short type = cont->getNodeType();
         if (type == DOMNode::ELEMENT_NODE)
         {
            DOMElement* contEl = (DOMElement*) cont;
            int csize;
            *ifx >> csize;
            size -= 4;
            if (csize > size) {
               XString cnameS(contEl->getTagName());
               std::ostringstream msg;
               msg << "size " << csize << " of tag "
                   << S(cnameS) << " exceeds the remaining size " << size
                   << " of its parent " << S(tagS)
                   << ", cannot continue.";
               fail(msg.str());
            }
#ifdef VERBOSE_HDDM_LOGGING
            XString cnameS(contEl->getTagName());
            std::cerr << "hddm-xml : tag " << S(cnameS)
                      << " found with size " << csize
                      << std::endl;
#endif
            if (csize > 0) {
               constructXML(ifx,contEl,csize,depth +1);
               size -= csize;
            }
         }
      }

      if (contLength > 1)
      {
         for (int d = 0; d < depth; d++)
         {
            writeXML("  ");
         }
         XString endTag("</"+tagS+">\n");
         writeXML(endTag);
      }
   }
   if (size != 0) {
      std::ostringstream msg;
      msg << "size mismatch in tag " << S(tagS)
          << ", remainder is " << size
          << ", cannot continue.";
      fail(msg.str());
   }
   else if (explicit_repeat_count && r != rep) {
      std::ostringstream msg;
      msg << "repeat count mismatch in tag " << S(tagS)
          << ", expected " << rep << " but saw " << r
          << ", cannot continue.";
      fail(msg.str());
   }
}
