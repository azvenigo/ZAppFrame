#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

// Lossless PNG rewriting. libspng handles the pixels in the file's own format: bit depth, color type,
// palette and interlacing are kept, where a trip through ZBuffer's 8-bit ARGB would lose 16-bit samples,
// palettes and grayscale. Every chunk other than the header and the pixel data (and Apple's index of that,
// iDOT) is copied across byte for byte, where it was.
namespace ZPNG
{
    // A PNG's pixels exactly as the file holds them: no conversion, palette entries left as indices,
    // 16-bit samples big-endian. Rows are packed, Stride() bytes each.
    struct Raw
    {
        uint32_t                nWidth = 0;
        uint32_t                nHeight = 0;
        uint8_t                 nBitDepth = 0;
        uint8_t                 nColorType = 0;     // as the PNG spec numbers them: 0 gray, 2 RGB, 3 indexed, 4 gray+alpha, 6 RGBA
        std::vector<uint8_t>    pixels;

        int64_t     Channels() const;
        int64_t     BitsPerPixel() const { return Channels() * nBitDepth; }
        int64_t     Stride() const { return ((int64_t)nWidth * BitsPerPixel() + 7) / 8; }
    };

    // zlib levels. The fast one is for a PNG that is only passing through, as on the clipboard. The best costs 3-10 times the time for a few percent smaller: worth it for a 1-bit
    // page, not for a page in color or a photo.
    const int kFastCompression = 1;
    const int kDefaultCompression = 6;
    const int kBestCompression = 9;

    // A new PNG of raw, which can't be indexed.
    bool    Encode(const Raw& raw, std::vector<uint8_t>& out, std::string& sError, int nCompression = kDefaultCompression);

    // Animated PNGs are refused: anything done to one would reach only its first frame.
    bool    Decode(const uint8_t* pData, size_t nSize, Raw& raw, std::string& sError);

    // An indexed PNG's pixels looked up in its palette: 8-bit RGB, or RGBA when the palette has
    // transparency. For work that makes new colors, which a palette has no room for.
    bool    DecodePalette(const uint8_t* pData, size_t nSize, Raw& raw, std::string& sError);

    // The original PNG chunk for chunk, with raw's header and pixel data standing in for its own. raw
    // may differ from the original in size, and in color type and bit depth (not to indexed): then the
    // chunks that only made sense for the old format (PLTE, tRNS, bKGD, sBIT, hIST, iCCP) are left
    // out. pHYs trades its axes when bSwapAxes. The result is decoded again and checked against raw
    // before this returns true.
    bool    Replace(const uint8_t* pData, size_t nSize, const Raw& raw, bool bSwapAxes, std::vector<uint8_t>& out, std::string& sError, int nCompression = kDefaultCompression);

    // The same pixels in the smallest format that holds them exactly: alpha dropped when all of it is
    // opaque, gray when every pixel is, 1 bit when that gray is only black and white. With bOnWhite the
    // image is first laid on white, so it comes out opaque: Windows renders PDF pages with a scatter of 254
    // alphas that would otherwise keep a whole page RGBA. The best compression for 1 bit, the default
    // otherwise. 8-bit gray and color only; anything else comes back as it was.
    bool    Compact(const uint8_t* pData, size_t nSize, std::vector<uint8_t>& out, std::string& sError, bool bOnWhite = false);

    // Turns a PNG's pixels by an EXIF-style orientation (1-8, as ZBuffer::eOrientation) into a new
    // PNG in out: what a viewer honoring that tag would show, stored upright.
    bool    ApplyOrientation(const uint8_t* pData, size_t nSize, uint16_t orientation, std::vector<uint8_t>& out, std::string& sError);

    // Cuts a PNG down to [x, x + w) x [y, y + h). Exact to the pixel: PNG has no block grid.
    bool    Crop(const uint8_t* pData, size_t nSize, int64_t x, int64_t y, int64_t w, int64_t h, std::vector<uint8_t>& out, std::string& sError);

    // Width and height from the header alone.
    bool    ReadSize(const uint8_t* pData, size_t nSize, uint32_t& nWidth, uint32_t& nHeight);
}
