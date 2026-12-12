#include <xstream/config.h>
#include <fstream>

#if HAVE_LIBZ

#ifdef _WIN32
#include <unistd_win32.h>
#else
#include <unistd.h>
#endif
#include <algorithm>
#include <string.h>
#include <string>
#include <cstring>

#include <xstream/z.h>
#include <xstream/except/z.h>
#include <stdexcept>

#include <stdio.h>
#include <zlib.h>

#ifndef _WIN32
#include <arpa/inet.h>
#endif

#include <cassert>

#include "debug.h"

#define COMPRESSION_BLOCK_SIZE 32000

// The following two macros must always occur in pairs within a single
// block of code, otherwise it will not even compile. This is done on
// purpose, to reduce the risk of blunders with deadlocks. Please take
// the lock, do the operation, and then release the lock as quickly as
// possible. If your function needs to return between the MUTEX_LOCK and
// MUTEX_UNLOCK statements, use MUTEX_ESCAPE before the return statement.

#define MUTEX_LOCK \
   { \
      if (streambuf_mutex != 0) \
         pthread_mutex_lock(streambuf_mutex); \
      pthread_mutex_t *mutex_saved = streambuf_mutex; \
      streambuf_mutex = 0;

#define MUTEX_UNLOCK \
      streambuf_mutex = mutex_saved; \
      if (streambuf_mutex != 0) \
         pthread_mutex_unlock(streambuf_mutex); \
   }

#define MUTEX_ESCAPE \
      streambuf_mutex = mutex_saved; \
      if (streambuf_mutex != 0) \
         pthread_mutex_unlock(streambuf_mutex);

namespace xstream {
namespace z {

    // Largest compressed block accepted from the prefixed block size: the
    // same 256 MiB rule as for a record (xstream::max_record_size). It is
    // below 0x78000000, so a size prefix never starts with the 0x78 of a
    // z stream that has no prefix.
    static const int max_block_size = max_record_size;

    // The four bytes where a block size was expected are not one.
    [[noreturn]] static void bad_block_size(istreambuf *sb, int size) {
        std::string what = "invalid compressed block size " +
                           std::to_string(size) + " (limit " +
                           std::to_string(max_block_size) + ")";
        fprintf(stderr, "%s\n", what.c_str());
        sb->set_error(what);
        throw decompress_error(sb, what);
    }

// define the standard header for a zlib stream that can be used
// to prime the inflate engine to start at an arbitrary block in
// an input stream

    static int z_header_length = 2;
    static unsigned char z_header[2] = {0x78, 0x9c};

    struct pimpl: public z_stream {};
    
    static const int eof = std::streambuf::traits_type::eof();

    static inline int flush_macro(const flush_kind f) {
        switch (f) {
            case no_sync:
                return Z_NO_FLUSH;
            case normal_sync:
                return Z_SYNC_FLUSH;
            case full_sync:
                return Z_FULL_FLUSH;
            case finish_sync:
                return Z_FINISH;
            case block_sync:
#ifndef Z_BLOCK
# define Z_BLOCK 5
#endif
                return Z_BLOCK;
            default:
                //should probably throw
                return Z_NO_FLUSH;
        }
    }

    const char* error_str(int err) {
        switch(err) {
            case Z_MEM_ERROR:
                return "out of memory";
            case Z_VERSION_ERROR:
                return "zlib version mismatch";
            case Z_DATA_ERROR:
                return "invalid or incomplete data";
            case Z_STREAM_ERROR:
                return "stream error";
            case Z_NEED_DICT:
                return "need dictionary";
            case Z_STREAM_END:
                return "stream end";
            case Z_BUF_ERROR:
                return "buffer error";
        }

        return "unknown error";
    }
    

    common::common(std::streambuf * sb)
    : xstream::common_buffer(sb), z_strm(0), block_start(0), block_offset(0),
      streambuf_mutex(0)
    {
        LOG("z::common");    

        z_strm = new pimpl;

        //initialize zlib structure
        z_strm->zalloc = Z_NULL;
        z_strm->zfree = Z_NULL;
        z_strm->opaque = Z_NULL;
        //buffers
        z_strm->avail_out = (unsigned int)out.size;
        z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);

        z_strm->avail_in = 0;
        z_strm->next_in = reinterpret_cast < Bytef* >(in.buf);

    }

    void common::grow_out (unsigned int factor) {

        const size_t taken = out.size - z_strm->avail_out;

        out.grow(factor);

        z_strm->next_out = reinterpret_cast < Bytef* >(out.buf + taken);
        z_strm->avail_out = (unsigned int)(out.size - taken);
    }

    unsigned long int common::input_count() const {
        return z_strm->total_in;
    }

    unsigned long int common::output_count() const {
        return z_strm->total_out;
    }

    unsigned long int common::checksum() const {
        return z_strm->adler;
    }

    common::~common() {
        LOG("z::~common");
        delete z_strm;
    }

    ostreambuf::ostreambuf (std::streambuf * sb)
    : common(sb), level(Z_DEFAULT_COMPRESSION) {
        LOG("z::ostreambuf without compression level");
        block_start = _sb->pubseekoff(0, std::ios_base::cur, std::ios_base::out);
        init();
    }

    ostreambuf::ostreambuf(std::streambuf *sb, int l)
    : common(sb), level (l) {
        LOG ("z::ostreambuf with compression level " << l);
        block_start = _sb->pubseekoff(0, std::ios_base::cur, std::ios_base::out);
        init();
    }

    void ostreambuf::raise_error(int err) {
        std::string what = error_str(err);

        LOG("z::ostreambuf::raise_error (" << err << ") = " << what);

        if (what.size() > 0) {
            throw compress_error(this, what);
        } else {
            throw compress_error(this);
        }
    }

    void ostreambuf::init() {
        LOG ("z::ostreambuf::init");

        if (Z_DEFAULT_COMPRESSION == level || (level <= 9 && level >= 1)) {
            int cret =::deflateInit(z_strm, level);
            if (Z_OK != cret) {
                LOG ("z::ostreambuf::init: error creating zstream " << cret);
                //XXX exception ins constructor
                raise_error(cret);
            }
            //initialize streambuf interface functions
            setp(in.buf, in.buf + in.size);
        } else {
            char str[256];
#ifndef _WIN32
            sprintf(str, "invalid compression level %d", level);
#else
            sprintf_s(str, "invalid compression level %d", level);
#endif
            throw std::domain_error(str);
        }
    }

    ostreambuf::~ostreambuf() {
        LOG ("z::ostreambuf::~ostreambuf");
        //sync (write remaining data)
        flush(finish_sync);

        //sync underlying streambuf
        MUTEX_LOCK
        _sb->pubsync();
        MUTEX_UNLOCK

        if (0 != z_strm) {
            //XXX should I throw an exception in case of error?
            //remember this is a destructor
            //I should definitely LOG something
            int cret = ::deflateEnd(z_strm);
            if (Z_OK != cret){
                LOG("z::~ostreambuf error dealocating zstream");
            }
        }
    }

    int ostreambuf::sync () {
      LOG ("z::ostreambuf::sync");
      int ret;
      MUTEX_LOCK
      ret = flush(finish_sync);
      _sb->pubsync();
      MUTEX_UNLOCK
      return ret;
    }


    int ostreambuf::overflow(int c) {
        LOG ("z::ostreambuf::overflow(" << c << ")\t available=" << (available ()) << "\tEOF=" << eof);
        if (eof == c) {
            LOG ("\tEOF");
            flush(no_sync);
            return eof;
        } else {
            if (0 == available ()) {
                LOG ("\t have to flush :[]");
                flush(no_sync);
            }
            *pptr () = static_cast < char >(c);
            pbump (1);
        }
        return c;
    }

    std::streamsize ostreambuf::xsputn (const char *buffer, std::streamsize n) {
        LOG ("z::ostreambuf::xsputn(" << buffer << "," << n << ")");

        return flush(no_sync, buffer, n);
    }

    int ostreambuf::flush(flush_kind f, const char *appendbuf, std::streamsize appendsize) {
        LOG ("z::ostreambuf::flush(" << f << ")");
        std::streamsize in_s = taken ();
        LOG ("\tinput_size=" << in_s);

        //set up compression engine input feed
        int written;
        if (in_s > 0) {
           z_strm->next_in = reinterpret_cast < Bytef* >(pbase());
           z_strm->avail_in = (unsigned int)in_s;
           written = (int)in_s;
        } else if (appendsize > 0) {
           z_strm->next_in = (Bytef*)appendbuf;
           z_strm->avail_in = (unsigned int)appendsize;
           written = (int)appendsize;
           appendsize = 0;
        } else {
           z_strm->next_in = reinterpret_cast < Bytef* >(pbase());
           z_strm->avail_in = 0;
           written = 0;
        }
        block_offset += written;
        if (block_offset > (std::streamoff)COMPRESSION_BLOCK_SIZE) {
            f = (f == no_sync)? finish_sync : f;
        }

        if (z_strm->avail_in + z_strm->total_in == 0)
           return 0;
        if (z_strm->avail_in == 0 && f == no_sync)
           return 0; // nothing to compress: deflate would report Z_BUF_ERROR

        bool redo = false;
        bool reinit_deflator = false;

        do {
            int cret;
            redo = false;

            do {
                cret = ::deflate(z_strm, flush_macro(f));

                if (finish_sync == f && Z_OK == cret) {
                    grow_out();
                    continue;
                } else {
                    break;
                }
            } while (1);

            //error handling
            if (f == finish_sync) {
                if (Z_STREAM_END == cret) {
                    redo = false;
                    reinit_deflator = true;
                }
                else {
                    //serious error, throw exception
                    LOG ("\terror :" << cret);
                }
            } else if (Z_OK != cret) {
                LOG ("\terror deflating " << cret);
                //XXX throw exception here
                raise_error(cret);
            }

            if (f == finish_sync) { // only completed streams can be written
                std::streamsize count = out.size - z_strm->avail_out;
                if (count > 0) { // ignore empty blocks
                    LOG ("\twriting " << count << " bytes");
                    int size = htonl((unsigned long)count);
                    MUTEX_LOCK
                    const std::streamsize wrote = _sb->sputn((char*)&size, 4) +
                                                  _sb->sputn(out.buf, count);
                    if (wrote != count + 4) {
                        MUTEX_ESCAPE
                        LOG("\terror writting, only wrote " << wrote 
                            << " but asked for " << count);
                        raise_error(Z_STREAM_ERROR);
                    }
                    block_start = _sb->pubseekoff(0, std::ios_base::cur,
                                                     std::ios_base::out);
                    block_offset = 0;
                    MUTEX_UNLOCK
                }
                z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);
                z_strm->avail_out = (unsigned int)out.size;
            }

            if (0 == z_strm->avail_out) { // && 0 != z_strm->avail_in)
                LOG("\tavail_out=0 => redo");
                redo = true;
            }

            if (!redo && appendbuf && appendsize > 0) {
                z_strm->next_in = (Bytef*)appendbuf;
                z_strm->avail_in = (unsigned int)appendsize;
                written += (int)appendsize;
                appendsize = 0;
                redo = true;
            }
        }
        while (redo);
        assert (0 == z_strm->avail_in);

        if (reinit_deflator) {
            int cret;
            cret = ::deflateEnd(z_strm);
            if (Z_OK != cret) {
                LOG("\tERROR: deflateEnd returned " << cret);
                raise_error(cret);
            }
            z_strm->zalloc = Z_NULL;
            z_strm->zfree = Z_NULL;
            z_strm->opaque = Z_NULL;
            z_strm->avail_out = (unsigned int)out.size;
            z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);
            z_strm->avail_in = 0;
            z_strm->next_in = reinterpret_cast < Bytef* >(in.buf);
            cret =::deflateInit(z_strm, level);
            if (Z_OK != cret) {
                LOG("\tERROR: deflateInit returned " << cret);
                raise_error(cret);
            }
        }

        //reset buffer
        setp(in.buf, in.buf + in.size);
        return written;
    }

    /////////////////////
    // istream follows //
    /////////////////////

    istreambuf::istreambuf (std::streambuf *sb, int *left, unsigned int left_size)
    : common(sb), end(false), block_size(0), block_next(0), 
      new_block_start(0), new_block_offset(0),
      leftovers(0), cut_pending(false), failed(false)
    {
        LOG ("z::istreambuf");

        memset(z_strm, 0, sizeof(*z_strm));
        int cret = ::inflateInit(z_strm);

        if (Z_OK != cret) {
            LOG ("\terror creating zstream " << cret);
            //XXX throw exception here
            raise_error(cret);
        }
        //initialize streambuf interface functions
        //first call will call uflow and this will set the buffer accordingly
        //no buffering
        setg(out.buf, out.buf, out.buf);
        block_start = _sb->pubseekoff(0, std::ios_base::cur, std::ios_base::in);

        if (left_size >= sizeof(leftovers_buf)) {
            leftovers = (leftovers_buf*)left;
        }
        else {
            LOG("\terror - insufficient space for leftovers buffer");
            raise_error(cret);
        }
    }

    // A text block where a block size was expected: the header of a second
    // file follows the last compressed block of the first one.
    [[noreturn]] static void concatenated_files(istreambuf *sb) {
        std::string what = "unexpected data after end of compressed stream "
                           "(concatenated files?)";
        fprintf(stderr, "%s\n", what.c_str());
        sb->set_error(what);
        throw decompress_error(sb, what);
    }

    // The input ends inside a compressed block, inside the four bytes of a
    // block size, or before the decompressor saw the end of its stream
    // (block_next is zero after an end of stream). The decompressor would
    // deliver what it could and the reader would see an ordinary end of file.
    [[noreturn]] static void truncated_input(istreambuf *sb) {
        std::string what = "compressed stream is cut short (file truncated?)";
        fprintf(stderr, "%s\n", what.c_str());
        sb->set_error(what);
        throw decompress_error(sb, what);
    }

    void istreambuf::raise_error(int err) {
        std::string what = error_str(err);

        LOG("z::istreambuf::raise_error (" << err << ") = " << what);

        if (what.size() > 0) {
            set_error(what);
            throw decompress_error(this, what);
        } else {
            set_error("decompression error");
            throw decompress_error(this);
        }
    }

    int istreambuf::underflow() {
        LOG("z:istreambuf::underflow");

        if (end) {
            LOG("\tend of stream (EOF)");
            //signal the stream has reached it's end
            return eof;
        }

        if (new_block_start > 0 || new_block_offset > 0) {
            if (block_start != new_block_start ||
                block_offset > new_block_offset ||
                block_size == 0)
            {
                z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);
                z_strm->avail_out = 0;
                read_inflate();
            }
            while (block_offset < new_block_offset) {
                z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);
                z_strm->avail_out = (unsigned int)(new_block_offset - block_offset);
                if (z_strm->avail_out > out.size) {
                    z_strm->avail_out = (unsigned int)out.size;
                }
                block_offset += z_strm->avail_out;
                inflate();
            }
            new_block_start = 0;
            new_block_offset = 0;
        }

        z_strm->avail_out = (unsigned int)out.size;
        z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);

        if (0 < z_strm->avail_in) {
            LOG("\tdata in queue, inflating");
            inflate();
        }
        while (!end && z_strm->avail_out > 0) {
            read_inflate();
        }
        if (end && reinterpret_cast <char*> (z_strm->next_out) == out.buf) {
            LOG("\tend of stream (EOF)");
            //signal the stream has reached it's end
            return eof;
        }
            
        //set streambuf pointers
        setg(out.buf, out.buf, reinterpret_cast <char*> (z_strm->next_out) );

        return traits_type::to_int_type(out.buf[0]);
    }
    
    // An error in the compressed stream is held back until the data decoded
    // before it have been delivered: the call that meets it returns what it
    // has (a short count) and the next call throws. The reader so delivers
    // every complete record that precedes the damage or the cut, then fails.
    std::streamsize istreambuf::xsgetn(char *buffer, std::streamsize n) {
        if (new_block_start > 0 || new_block_offset > 0) {
            failed = false; // repositioned: a new start
            cut_pending = false;
            error_text.clear();
        }
        if (failed) {
            throw decompress_error(this, error_text);
        }
        xsgetn_progress prog = {0, false};
        try {
            return xsgetn_decode(buffer, n, prog);
        }
        catch (decompress_error &e) {
            failed = true;
            end = true;
            std::streamsize got = prog.user_out ? n - (std::streamsize)z_strm->avail_out
                                                : prog.got;
            if (got <= 0) {
                throw;
            }
            block_offset += got - prog.got;
            return got;
        }
    }

    //read to buffer in place (apart from data already buffered)
    std::streamsize istreambuf::xsgetn_decode(char *buffer, std::streamsize n,
                                              xsgetn_progress &prog) {
        LOG("z::istreambuf::xsgetn (" << n << ")");

        if (new_block_start > 0 || new_block_offset > 0) {
            if (block_start != new_block_start ||
                block_offset > new_block_offset ||
                block_size == 0)
            {
                z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);
                z_strm->avail_out = 0;
                read_inflate();
                setg(out.buf, out.buf, out.buf);
            }
            else
            {
                std::streamsize available = egptr() - gptr();
                int waste = int(new_block_offset - block_offset);
                waste = (available < waste)? (int)available : waste;
                if (waste > 0) {
                    gbump(waste);
                    block_offset += waste;
                }
            }
            while (block_offset < new_block_offset) {
                z_strm->next_out = reinterpret_cast < Bytef* >(out.buf);
                z_strm->avail_out = (unsigned int)(new_block_offset - block_offset);
                if (z_strm->avail_out > out.size) {
                    z_strm->avail_out = (unsigned int)out.size;
                }
                block_offset += z_strm->avail_out;
                inflate();
            }
            new_block_start = 0;
            new_block_offset = 0;
        }

        //try to satisfy request from buffered input
        std::streamsize available = egptr() - gptr();
        int read = (int)((available >= n)? n : available);
        if (read) {
            std::copy(gptr(), gptr() + read, buffer);
            gbump(read);
            block_offset += read;
        }
        prog.got = read;

        //inflate the rest directly into the user's buffer
        if (read < n) {
            if (end) {
                LOG("\tend of stream (EOF)");
                //signal the stream has reached it's end
                return eof;
            }

            z_strm->next_out = reinterpret_cast < Bytef* >(buffer) + read;
            z_strm->avail_out = (unsigned int)(n - read);
            prog.user_out = true;

            if (0 < z_strm->avail_in) {
                inflate();
            }
            while (!end && z_strm->avail_out > 0) {
                read_inflate();
            }
            if (end && z_strm->avail_out > 0) {
                LOG("\tend of stream (EOF)");
                //signal the stream has reached it's end
                return eof;
            }
            block_offset += n - read;
        }
        return n;
    }

    void istreambuf::read_inflate( const flush_kind f) {
        LOG("z::istreambuf::read_inflate " << f);
        if (cut_pending) { // the decoder has used all that arrived before the cut
            truncated_input(this);
        }
        bool reinit_inflator = false;
        bool cut = false;
        size_t read;
        if (block_size < 0) { // stream has no blocksize markers
            MUTEX_LOCK
            if (new_block_start > 0) {
               _sb->pubseekoff(new_block_start, std::ios_base::beg,
                                                std::ios_base::in);
               new_block_start = 0;
               leftovers->len = 0;
               block_next = 0;
               end = false;
            }
            read = _sb->sgetn(in.buf, in.size);
            MUTEX_UNLOCK
        }
        else { // look for prefixed blocksize: leading byte = 0
            MUTEX_LOCK
            if (new_block_start > 0) {
               _sb->pubseekoff(new_block_start, std::ios_base::beg,
                                                std::ios_base::in);
               block_start = new_block_start;
               new_block_start = 0;
               leftovers->len = 0;
               block_next = 0;
               end = false;
            }
            else {
               block_start = _sb->pubseekoff(0, std::ios_base::cur,
                                                std::ios_base::in);
               block_start -= leftovers->len;
            }
            reinit_inflator = (block_next != block_start);
            read = leftovers->len;
            if (read < 4) {
                read += _sb->sgetn(leftovers->buf + read, 4 - read);
                if (read != 4) {
                    end = true;
                    MUTEX_ESCAPE
                    if (read > 0 || block_next != 0) {
                        truncated_input(this);
                    }
                    return;
                }
            }
            if (leftovers->buf[0] == '<') { // xml header of the next file
                MUTEX_ESCAPE
                concatenated_files(this);
            }
            // a z stream starts with 0x78 (deflate, 32K window); any other
            // leading byte is the first byte of a big-endian block size,
            // which is nonzero for blocks of 16 MiB or more
            if ((unsigned char)leftovers->buf[0] != 0x78) { // z blocks have prefixed blocksize
                int *size = (int*)leftovers->buf;
                int new_size = ntohl(*size);
                if (new_size <= 0 || new_size > max_block_size) {
                    // not a block size: damaged input, or the end of a
                    // stream followed by something else
                    MUTEX_ESCAPE
                    bad_block_size(this, new_size);
                }
                block_size = new_size;
                if ((size_t)block_size + 4 > in.size) {
                    // a block longer than the input buffer (writers grow their
                    // output buffer for large records): grow to hold it plus
                    // the 4 look-ahead bytes appended below
                    in.resize((size_t)block_size + 4);
                }
                read -= 4;
                size_t expected = block_size;
                if (reinit_inflator && read > 0) {
                    std::memcpy(in.buf, leftovers->buf + 4, read);
                    read += _sb->sgetn(in.buf + read, block_size - read);
                }
                else {
                    expected = block_size - read;
                    read = _sb->sgetn(in.buf, expected);
                }
                if (read != expected) {
                    // the block is cut: decode what there is, then fail
                    if (read == 0) {
                        MUTEX_ESCAPE
                        truncated_input(this);
                    }
                    cut = true;
                }
                leftovers->len = (int)_sb->sgetn(leftovers->buf, 8);
                if (leftovers->len > 4) {
                    std::memcpy(in.buf + read, leftovers->buf + 4,
                                               leftovers->len - 4);
                    read += leftovers->len - 4;
                }
            }
            else { // z blocks are jammed together, no blocksize available
                read += _sb->sgetn(in.buf + read, in.size - read);
                leftovers->len = 0;
                block_size = -1;
            }
            block_next = _sb->pubseekoff(0, std::ios_base::cur,
                                            std::ios_base::in);
            block_next -= leftovers->len;
            MUTEX_UNLOCK
        }
        LOG("\tread " << read << " bytes");
        block_offset = 0;

        if (0 == read) {
            end = true;
            if (block_next != 0) {
                truncated_input(this);
            }
            return;
        }

        const char* head = (const char*)z_header;
        if (reinit_inflator) {
            int cret = ::inflateEnd(z_strm);
            if (Z_OK != cret) {
                LOG ("\terror terminating zstream " << cret);
                //XXX throw exception here
                raise_error(cret);
            }
            z_strm->zalloc = Z_NULL;
            z_strm->zfree = Z_NULL;
            z_strm->opaque = Z_NULL;
            cret = ::inflateInit(z_strm);
            if (Z_OK != cret) {
                LOG ("\terror initializing zstream " << cret);
                //XXX throw exception here
                raise_error(cret);
            }
            if (strncmp(head, in.buf, z_header_length) != 0) {
                z_strm->avail_in = z_header_length;
                z_strm->next_in = reinterpret_cast < Bytef* >(z_header);
                inflate(f); // inject the z stream header
            }
        }
        z_strm->next_in = reinterpret_cast < Bytef* >(in.buf);
        z_strm->avail_in = (unsigned int)read;
        inflate(f);
        if (cut) { // report it when the decoded data have been delivered
            cut_pending = true;
        }
    }

    void istreambuf::inflate(const flush_kind f) {
        LOG("z::istreambuf::inflate " << f);

        int cret = ::inflate(z_strm, flush_macro(f));

        if (Z_STREAM_END == cret) {
            z_strm->avail_in = 0;
            block_next = 0;
        }
        else if (Z_OK != cret) {
            printf("z input stream crapping out, cret is %d\n", cret);
            LOG("\terror inflating: " << cret);
            //XXX throw exception
            raise_error(cret);
            //can try to salvage some more data with inflateSync (on some cases)
        }
    }

    istreambuf::~istreambuf() {
        LOG("z::~istreambuf");
        if (0 != z_strm) {
            //XXX should I throw an exception in case of error?
            //remember this is a destructor
            ::inflateEnd(z_strm);
        }
    }

}//namespace z
}//namespace xstream

#endif    //zlib
