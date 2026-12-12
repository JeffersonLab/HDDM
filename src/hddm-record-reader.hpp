/*
 *  hddm-record-reader.hpp : read the records of an hddm stream as byte blocks
 *
 *  Shared by hddm-xml and hddmcat. The reader follows the stream-modifier
 *  tokens (switches of compression and of crc32 integrity checks), checks the
 *  record sizes and the crc32 words, and hands out each record as the bytes
 *  that hddm wrote: the size word, then the record content.
 *
 *  Every kind of damaged input ends in a std::runtime_error whose message says
 *  what is wrong, so that the tools have one error path.
 */

#ifndef HDDM_RECORD_READER_HPP
#define HDDM_RECORD_READER_HPP

#include <xstream/z.h>
#include <xstream/bz.h>
#include <xstream/digest.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <streambuf>
#include <string>

namespace hddm_tools {

class record_reader {
 public:
   // in: the input stream positioned just after the "</HDDM>" header line.
   // With crc_fatal false a crc32 mismatch is a warning, printed once.
   record_reader(std::istream &in, bool crc_fatal)
    : m_in(in), m_crc_fatal(crc_fatal), m_crc_warned(false),
      m_orig(in.rdbuf()), m_cmp(0), m_compression(0), m_integrity(0),
      m_size(0), m_buffer_size(1000000)
   {
      m_buffer = new char[m_buffer_size];
      m_leftovers = new int[100];
      m_leftovers[0] = 0;
   }

   ~record_reader() {
      m_in.rdbuf(m_orig);
      delete m_cmp;
      delete [] m_leftovers;
      delete [] m_buffer;
   }

   // Read the next record. Returns false at the end of the stream, throws
   // std::runtime_error if the stream is damaged.
   bool next() {
      while (true) {
         m_in.read(m_buffer, 4);
         // the xstream decompressors return -1 from xsgetn at the end of
         // the stream, istream::read stores that as gcount
         if (m_in.gcount() <= 0) {
            if (m_in.bad())
               throw std::runtime_error("read error (decompression failed) "
                                        "where a record should start");
            return false;
         }
         else if (m_in.gcount() != 4) {
            throw std::runtime_error("input stream ends inside a record "
                                     "header, the last record is incomplete");
         }
         int tsize = word(m_buffer);
         if (tsize == 0) {
            return false;
         }
         else if (tsize < 0) {
            throw std::runtime_error("record size " + std::to_string(tsize) +
                                     " is not valid");
         }
         else if (tsize == 1) {
            stream_modifier();
            continue;
         }
         else if (tsize > INT_MAX - 1000) {
            throw std::runtime_error("record size " + std::to_string(tsize) +
                                     " is not valid");
         }
         if (tsize + 4 > m_buffer_size) {
            char *bigger = new char[m_buffer_size = tsize + 1000];
            std::memcpy(bigger, m_buffer, 4);
            delete [] m_buffer;
            m_buffer = bigger;
         }
         m_in.read(m_buffer + 4, tsize);
         if (m_in.gcount() != tsize) {
            if (m_in.bad())
               throw std::runtime_error("read error (decompression failed) "
                                        "inside a record");
            throw std::runtime_error("input stream ends inside a record (" +
                                     std::to_string(std::max<std::streamsize>(0, m_in.gcount())) + " of " +
                                     std::to_string(tsize) + " bytes), "
                                     "the last record is incomplete");
         }
         m_size = tsize;
         if (m_integrity == 1)
            check_crc();
         return true;
      }
   }

   // the record as written: size word, then size bytes of content
   const char *data() const { return m_buffer; }
   int size() const { return m_size; }

   // flags in force for the records read so far (0x00, 0x10, 0x20 and 0, 1)
   int compression() const { return m_compression; }
   int integrity() const { return m_integrity; }

 private:
   static int word(const char *p) {
      unsigned int u = ((unsigned char)p[0] << 24) | ((unsigned char)p[1] << 16) |
                       ((unsigned char)p[2] << 8) | (unsigned char)p[3];
      return (int)u;
   }

   void stream_modifier() {
      m_in.read(m_buffer + 4, 4);
      if (m_in.gcount() != 4 || word(m_buffer + 4) != 8) {
         throw std::runtime_error("unrecognized stream modifier "
                                  "encountered, this stream is no longer "
                                  "readable");
      }
      m_in.read(m_buffer + 8, 8);
      if (m_in.gcount() != 8) {
         throw std::runtime_error("input stream ends inside a stream modifier");
      }
      int format = word(m_buffer + 8);
      int flags = word(m_buffer + 12);
      int compression = flags & 0xf0;
      int integrity = flags & 0x0f;
      if (format != 0 || (integrity != 0 && integrity != 1)) {
         throw std::runtime_error("unrecognized stream modifier "
                                  "encountered, this stream is no longer "
                                  "readable");
      }
      if (compression != m_compression) {
         if (m_cmp != 0) {
            m_in.rdbuf(m_orig);
            delete m_cmp;
            m_cmp = 0;
            if (compression == 0 && m_leftovers[0] > 0) {
               // the decompressor read the first bytes after its last block
               // into leftovers; plain records start there
               m_orig->pubseekoff(-m_leftovers[0], std::ios_base::cur,
                                  std::ios_base::in);
               m_leftovers[0] = 0;
            }
         }
         if (compression == 0x10)
            m_cmp = new xstream::z::istreambuf(m_orig, m_leftovers,
                                               sizeof(int[100]));
         else if (compression == 0x20)
            m_cmp = new xstream::bz::istreambuf(m_orig, m_leftovers,
                                                sizeof(int[100]));
         if (m_cmp != 0)
            m_in.rdbuf(m_cmp);
         m_compression = compression;
      }
      m_integrity = integrity;
   }

   void check_crc() {
      char crcbuf[4];
      m_in.read(crcbuf, 4);
      if (m_in.gcount() != 4) {
         throw std::runtime_error("input stream ends where the crc32 word "
                                  "of a record should be");
      }
      unsigned int recorded_crc = (unsigned int)word(crcbuf);
      xstream::digest::crc32 crc;
      std::ostream out(&crc);
      out.write(m_buffer, m_size + 4);
      out.flush();
      if (crc.digest() != recorded_crc) {
         if (m_crc_fatal)
            throw std::runtime_error("crc32 check error on input stream");
         if (!m_crc_warned) {
            std::cerr << "WARNING: data integrity crc check failed on input."
                      << std::endl;
            m_crc_warned = true;
         }
      }
   }

   std::istream &m_in;
   bool m_crc_fatal;
   bool m_crc_warned;
   std::streambuf *m_orig;
   std::streambuf *m_cmp;
   int m_compression;
   int m_integrity;
   int m_size;
   int m_buffer_size;
   char *m_buffer;
   int *m_leftovers;
};

} // namespace hddm_tools

#endif
