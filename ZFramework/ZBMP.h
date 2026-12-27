#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

// Rewriting BMPs, as ZPNG does PNGs. A crop or a turn moves the file's own pixels about without
// decoding them, so depth, palette and headers stay as they were. New pixels (straightened, resized)
// go through Decode and Encode. Compressed (RLE) BMPs are refused; stb can't show those either.
namespace ZBMP
{
    // Decoded pixels, 8 bits a channel, top row first, rows packed.
    struct Raw
    {
        int64_t                 nWidth = 0;
        int64_t                 nHeight = 0;
        int64_t                 nChannels = 0;      // 1 gray, 3 RGB, 4 RGBA (only when some of it isn't opaque)
        bool                    bTwoTone = false;   // gray that is only 0 and 255, and is stored at 1 bit
        std::vector<uint8_t>    pixels;

        int64_t     Stride() const { return nWidth * nChannels; }
    };

    const size_t kHeaderBytes = 54;     // enough of a file for ReadSize

    // Width and height from the header alone.
    bool    ReadSize(const uint8_t* pData, size_t nSize, int64_t& nWidth, int64_t& nHeight);

    // Cuts a BMP down to [x, x + w) x [y, y + h), counted from the top left as it is shown.
    bool    Crop(const uint8_t* pData, size_t nSize, int64_t x, int64_t y, int64_t w, int64_t h, std::vector<uint8_t>& out, std::string& sError);

    // Turns the pixels by an EXIF-style orientation (1-8, as ZBuffer::eOrientation): what a viewer
    // honoring that tag would show, stored upright.
    bool    ApplyOrientation(const uint8_t* pData, size_t nSize, uint16_t orientation, std::vector<uint8_t>& out, std::string& sError);

    // A palette of grays comes back as gray, any other palette as RGB.
    bool    Decode(const uint8_t* pData, size_t nSize, Raw& raw, std::string& sError);

    // raw as a new BMP of 1, 8, 24 or 32 bits, at the print resolution of the original.
    bool    Encode(const uint8_t* pOriginal, size_t nOriginalSize, const Raw& raw, std::vector<uint8_t>& out, std::string& sError);
}
