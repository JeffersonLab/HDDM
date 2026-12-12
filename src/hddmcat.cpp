/*
 *  hddmcat : tool that reads in a sequence of HDDM files
 *            and catenates them into a single HDDM stream
 *
 *  Version 1.3 - re-encodes: every input is read through xstream (stream
 *  modifier tokens, decompression, crc32 checks) and all records are written
 *  through one output stream, so inputs that are compressed or carry crc32
 *  words can be joined, and a damaged input stops the tool with an error.
 *
 *  Version 1.2 - Richard Jones, December 2005.
 *  - Updated code to use STL strings and vectors instead of old c-style
 *    pre-allocated arrays and strXXX functions.
 *  - Moved functions into classes grouped by function for better clarity.
 *
 *  Original version - Richard Jones, February 24 2004.
 *
 */


#include "VersionConfig.hpp"
#include "hddm-record-reader.hpp"

#include <xstream/z.h>
#include <xstream/bz.h>
#include <xstream/digest.h>

#include <iostream>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <rpc/xdr.h>
#ifdef _WIN32
#include <unistd_win32.h>
#else
#include <unistd.h>
#endif

using namespace std;

void usage()
{
   cerr << "\nUsage:\n"
        << "    hddmcat [-c none|z|bz2] [-i none|crc32] [file1.hddm] [file2.hddm] ...\n\n"
        << "Joins the hddm files (standard input if none is named) into one stream\n"
        << "on standard output. Inputs may be compressed or carry crc32 words. The\n"
        << "output has the compression and integrity mode of the first input, unless\n"
        << "-c or -i choose another. A damaged input stops the tool with a non-zero\n"
        << "exit status.\n\n"
        << "Version: " << HDDM_VERSION_MAJOR << "." << HDDM_VERSION_MINOR
        << endl;
}

// The output stream: the records are written the way the generated hddm
// ostream writes them, with a stream modifier token for compression and one
// for integrity checks, then every record followed by its crc32 word when
// the integrity checks are on.
class record_writer {
 public:
   record_writer(ostream &out, int compression, int integrity)
    : m_out(out), m_orig(out.rdbuf()), m_cmp(0), m_compression(compression),
      m_integrity(integrity)
   {
      if (m_compression != 0) {
         token(m_compression | 0x100);
         if (m_compression == 0x10)
            m_cmp = new xstream::z::ostreambuf(m_orig);
         else
            m_cmp = new xstream::bz::ostreambuf(m_orig);
         m_out.rdbuf(m_cmp);
      }
      if (m_integrity != 0)
         token(m_compression | m_integrity | (m_compression? 0x100 : 0));
   }

   ~record_writer() {
      m_out.flush();
      if (m_cmp != 0) {
         m_cmp->pubsync();
         m_out.rdbuf(m_orig);
         delete m_cmp;
      }
      m_out.flush();
   }

   void write(const char *record, int size) {
      m_out.write(record, size);
      if (m_integrity != 0) {
         xstream::digest::crc32 crc;
         ostream cout_crc(&crc);
         cout_crc.write(record, size);
         cout_crc.flush();
         char word[4];
         put(word, crc.digest());
         m_out.write(word, 4);
      }
      check();
   }

 private:
   static void put(char *p, unsigned int v) {
      p[0] = (char)(v >> 24);
      p[1] = (char)(v >> 16);
      p[2] = (char)(v >> 8);
      p[3] = (char)v;
   }

   void token(int flags) {
      char t[16];
      put(t, 1);
      put(t + 4, 8);
      put(t + 8, 0);
      put(t + 12, flags);
      m_out.write(t, 16);
      m_out.flush();
      check();
   }

   void check() {
      if (!m_out.good())
         throw runtime_error("write error on output");
   }

   ostream &m_out;
   streambuf *m_orig;
   streambuf *m_cmp;
   int m_compression;
   int m_integrity;
};

// the header: the lines up to and including "</HDDM>"
static vector<string> read_header(istream &in)
{
   vector<string> lines;
   string line;
   while (getline(in, line)) {
      if (lines.empty()) {
         if (line.substr(0,5) == "<?xml")
            throw runtime_error("input file appears to be an xml document");
         else if (line.substr(0,5) != "<HDDM")
            throw runtime_error("input stream contains invalid hddm header");
      }
      lines.push_back(line);
      if (line == "</HDDM>")
         return lines;
   }
   throw runtime_error("error reading the header, no </HDDM> line found");
}

static int parse_compression(const string &name)
{
   if (name == "none") return 0x00;
   if (name == "z") return 0x10;
   if (name == "bz2") return 0x20;
   return -1;
}

int main(int argC, char* argV[])
{
   int compression = -1;
   int integrity = -1;
   int argInd;
   for (argInd = 1; argInd < argC; argInd++)
   {
      string arg = argV[argInd];
      if (arg == "-c" && argInd + 1 < argC &&
          (compression = parse_compression(argV[++argInd])) >= 0)
      {
         continue;
      }
      else if (arg == "-i" && argInd + 1 < argC)
      {
         string mode = argV[++argInd];
         if (mode == "none")
            integrity = 0;
         else if (mode == "crc32")
            integrity = 1;
         else {
            usage();
            return 1;
         }
      }
      else if (arg.size() > 0 && arg[0] == '-')
      {
         usage();
         return 1;
      }
      else
      {
         break;
      }
   }

   vector<string> names;
   for (; argInd < argC; argInd++)
      names.push_back(argV[argInd]);
   if (names.empty())
      names.push_back("");              // standard input

   string current;
   try {
      vector<string> header;
      unique_ptr<record_writer> writer;
      for (size_t n = 0; n < names.size(); ++n) {
         current = names[n];
         ifstream file;
         istream *in = &cin;
         if (! current.empty()) {
            file.open(current.c_str(), ios::in | ios::binary);
            if (! file.good())
               throw runtime_error("error opening input stream");
            in = &file;
         }
         vector<string> this_header = read_header(*in);
         if (n == 0) {
            header = this_header;
            for (const string &line : header)
               cout << line << endl;
         }
         else if (this_header != header) {
            throw runtime_error("the header differs from the header of the "
                                "first input");
         }
         hddm_tools::record_reader reader(*in, true);
         bool more = reader.next();
         if (n == 0) {
            // the output mode: the first input's, unless chosen
            if (compression < 0)
               compression = reader.compression();
            if (integrity < 0)
               integrity = reader.integrity();
            writer.reset(new record_writer(cout, compression, integrity));
         }
         while (more) {
            writer->write(reader.data(), reader.size() + 4);
            more = reader.next();
         }
      }
   }
   catch (const exception &e) {
      cerr << "hddmcat: " << (current.empty()? "standard input" : current)
           << ": " << e.what() << endl;
      return 1;
   }
   cout.flush();
   if (! cout.good()) {
      cerr << "hddmcat: write error on output" << endl;
      return 1;
   }
   return 0;
}
