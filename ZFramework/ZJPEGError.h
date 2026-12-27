#pragma once

#include <cstdio>       // jpeglib.h needs FILE
#include <csetjmp>
#include <cstdlib>
#include "jpeglib.h"

// libjpeg's default error handler exits the process. This one longjmps back to the caller: ZJPEGErrorMgr
// jerr; cinfo.err = jerr.Init(); if (setjmp(jerr.jump)) { ...destroy and fail... } Only trivially
// destructible locals past the setjmp: longjmp out of libjpeg skips destructors everywhere but MSVC.
struct ZJPEGErrorMgr
{
    jpeg_error_mgr  pub;
    jmp_buf         jump;

    jpeg_error_mgr* Init()
    {
        jpeg_std_error(&pub);
        pub.error_exit = ErrorExit;
        pub.output_message = OutputMessage;
        return &pub;
    }

    static void ErrorExit(j_common_ptr cinfo)
    {
        longjmp(((ZJPEGErrorMgr*)cinfo->err)->jump, 1);
    }

    // Corrupt-data warnings (a truncated file, say). libjpeg keeps going and fills what it can't
    // decode with gray, which is more useful to look at than an error card.
    static void OutputMessage(j_common_ptr) {}
};

// Where a compressor writes, in memory. For jpeg_mem_dest, which frees the buffer it gave out when it
// outgrows it and says so only once it finishes: after an error part way, the caller frees it again.
// Declare it before the setjmp.
struct ZJPEGOutput
{
    jpeg_destination_mgr    pub = {};
    unsigned char*          pData = nullptr;
    size_t                  nCapacity = 0;
    size_t                  nSize = 0;      // set when the compressor finishes

    ZJPEGOutput() = default;
    ZJPEGOutput(const ZJPEGOutput&) = delete;
    ZJPEGOutput& operator=(const ZJPEGOutput&) = delete;
    ~ZJPEGOutput() { free(pData); }

    void Attach(j_compress_ptr cinfo)
    {
        pub.init_destination = Start;
        pub.empty_output_buffer = Grow;
        pub.term_destination = Finish;
        cinfo->dest = &pub;
    }

private:
    static ZJPEGOutput& Of(j_compress_ptr cinfo) { return *(ZJPEGOutput*)cinfo->dest; }     // pub is first

    static void Start(j_compress_ptr cinfo)
    {
        Of(cinfo).nSize = 0;
        Extend(cinfo, 0);
    }

    static boolean Grow(j_compress_ptr cinfo)
    {
        Extend(cinfo, Of(cinfo).nCapacity);     // called only when all of it is used
        return TRUE;
    }

    static void Finish(j_compress_ptr cinfo)
    {
        ZJPEGOutput& output = Of(cinfo);
        output.nSize = output.nCapacity - output.pub.free_in_buffer;
    }

    static void Extend(j_compress_ptr cinfo, size_t nUsed)
    {
        ZJPEGOutput& output = Of(cinfo);
        const size_t nNew = nUsed ? nUsed * 2 : 256 * 1024;
        unsigned char* pNew = (unsigned char*)realloc(output.pData, nNew);
        if (!pNew)
            cinfo->err->error_exit((j_common_ptr)cinfo);    // doesn't return
        output.pData = pNew;
        output.nCapacity = nNew;
        output.pub.next_output_byte = pNew + nUsed;
        output.pub.free_in_buffer = nNew - nUsed;
    }
};
