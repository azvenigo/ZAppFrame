#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "easyexif/exif.h"

// HEIC pictures (what an iPhone takes) through Windows' own decoder, so it adds nothing to the exe. Windows
// needs the HEVC Video Extensions from the Microsoft Store for them, which most PCs come with. Not supported
// elsewhere (kSupported): there is no system decoder this can count on.
namespace ZHEIF
{
#ifdef _WIN32
    constexpr bool kSupported = true;
#else
    constexpr bool kSupported = false;
#endif

    bool IsHEIF(const std::string& sFilename);     // by its extension

    // The picture as 32-bit ARGB, turned the way it is to be shown, and its color profile (empty: sRGB).
    struct Image
    {
        std::vector<uint32_t>   pixels;
        int64_t                 nWidth = 0;
        int64_t                 nHeight = 0;
        std::vector<uint8_t>    icc;
    };
    bool Decode(const uint8_t* pData, size_t nSize, Image& image);

    // Orientation is always 1: the turn is the file's own (irot), and decoding has made it.
    bool ReadEXIF(const std::string& sFilename, easyexif::EXIFInfo& info);
}
