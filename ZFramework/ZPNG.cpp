#include "ZPNG.h"
#include <cstdlib>
#include <cstring>
#include <memory>
#include <utility>
#include "libjpeg-turbo/src/spng/spng.h"
#include "zlib.h"

namespace
{
    typedef std::unique_ptr<spng_ctx, decltype(&spng_ctx_free)> tSpngPtr;

    const uint8_t kSignature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };

    uint32_t ReadU32(const uint8_t* p)
    {
        return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
    }

    void WriteU32(std::vector<uint8_t>& out, uint32_t v)
    {
        out.push_back((uint8_t)(v >> 24));
        out.push_back((uint8_t)(v >> 16));
        out.push_back((uint8_t)(v >> 8));
        out.push_back((uint8_t)v);
    }

    // One chunk: 4-byte big-endian length, 4-byte type, the data, 4-byte CRC over type and data.
    struct Chunk
    {
        const uint8_t*  pStart;         // the length field
        size_t          nDataSize;

        bool            Is(const char* pType) const { return memcmp(pStart + 4, pType, 4) == 0; }
        const uint8_t*  Data() const { return pStart + 8; }
        size_t          Size() const { return 12 + nDataSize; }
    };

    // Splits a PNG into its chunks, up to and including IEND. False if it doesn't parse that far.
    bool ListChunks(const uint8_t* pData, size_t nSize, std::vector<Chunk>& chunks)
    {
        if (nSize < 8 || memcmp(pData, kSignature, 8) != 0)
            return false;

        size_t nOffset = 8;
        while (nOffset + 12 <= nSize)
        {
            Chunk chunk = { pData + nOffset, ReadU32(pData + nOffset) };
            if (chunk.nDataSize > nSize - nOffset - 12)
                return false;

            chunks.push_back(chunk);
            nOffset += chunk.Size();
            if (chunk.Is("IEND"))
                return true;
        }
        return false;
    }

    void AppendChunks(std::vector<uint8_t>& out, const std::vector<Chunk>& chunks, const char* pType)
    {
        for (const Chunk& chunk : chunks)
        {
            if (chunk.Is(pType))
                out.insert(out.end(), chunk.pStart, chunk.pStart + chunk.Size());
        }
    }

    // pHYs is pixels per unit along x, then along y, then the unit. A quarter turn trades the axes.
    void AppendTurnedPhys(std::vector<uint8_t>& out, const Chunk& chunk)
    {
        uint8_t body[4 + 9];
        memcpy(body, "pHYs", 4);
        memcpy(body + 4, chunk.Data() + 4, 4);
        memcpy(body + 8, chunk.Data(), 4);
        body[12] = chunk.Data()[8];

        WriteU32(out, 9);
        out.insert(out.end(), body, body + sizeof(body));
        WriteU32(out, (uint32_t)crc32(0, body, sizeof(body)));
    }

    // Decodes to the file's own sample layout: no conversion, palette entries left as indices,
    // 16-bit samples big-endian as stored. Rows are packed, ceil(width * bits / 8) bytes each.
    int DecodeRaw(spng_ctx* pCtx, const uint8_t* pData, size_t nSize, spng_ihdr& header, std::vector<uint8_t>& pixels)
    {
        size_t nBytes = 0;
        int ret = spng_set_png_buffer(pCtx, pData, nSize);
        if (ret == 0)
            ret = spng_get_ihdr(pCtx, &header);
        if (ret == 0)
            ret = spng_decoded_image_size(pCtx, SPNG_FMT_RAW, &nBytes);
        if (ret == 0)
        {
            pixels.assign(nBytes, 0);       // zeroed: an interlaced image below 8 bits is ORed in
            ret = spng_decode_image(pCtx, pixels.data(), pixels.size(), SPNG_FMT_RAW, 0);
        }
        return ret;
    }

    // Where destination pixel (0, y) comes from in a w x h source, and the step to (x + 1, y), for
    // each EXIF orientation. 5-8 are the quarter turns, whose destination is h x w.
    void SourceWalk(uint16_t orientation, int64_t w, int64_t h, int64_t y, int64_t& sx, int64_t& sy, int64_t& dx, int64_t& dy)
    {
        switch (orientation)
        {
        case 2:  sx = w - 1;     sy = y;         dx = -1; dy = 0;  break;   // mirrored left to right
        case 3:  sx = w - 1;     sy = h - 1 - y; dx = -1; dy = 0;  break;   // 180
        case 4:  sx = 0;         sy = h - 1 - y; dx = 1;  dy = 0;  break;   // mirrored top to bottom
        case 5:  sx = y;         sy = 0;         dx = 0;  dy = 1;  break;   // transposed
        case 6:  sx = y;         sy = h - 1;     dx = 0;  dy = -1; break;   // 90 clockwise
        case 7:  sx = w - 1 - y; sy = h - 1;     dx = 0;  dy = -1; break;   // transversed
        case 8:  sx = w - 1 - y; sy = 0;         dx = 0;  dy = 1;  break;   // 90 counterclockwise
        default: sx = 0;         sy = y;         dx = 1;  dy = 0;  break;
        }
    }

    void TurnPixels(const uint8_t* pSrc, uint8_t* pDst, int64_t w, int64_t h, int64_t nBits, uint16_t orientation)
    {
        const bool bQuarterTurn = orientation >= 5;
        const int64_t nDstW = bQuarterTurn ? h : w;
        const int64_t nDstH = bQuarterTurn ? w : h;
        const int64_t nSrcStride = (w * nBits + 7) / 8;
        const int64_t nDstStride = (nDstW * nBits + 7) / 8;

        for (int64_t y = 0; y < nDstH; y++)
        {
            int64_t sx, sy, dx, dy;
            SourceWalk(orientation, w, h, y, sx, sy, dx, dy);
            uint8_t* pRow = pDst + y * nDstStride;

            if (nBits >= 8)
            {
                const int64_t nBytes = nBits / 8;
                const int64_t nStep = dy * nSrcStride + dx * nBytes;
                int64_t nOffset = sy * nSrcStride + sx * nBytes;
                for (int64_t x = 0; x < nDstW; x++, nOffset += nStep)
                    memcpy(pRow + x * nBytes, pSrc + nOffset, (size_t)nBytes);
            }
            else
            {
                // 1, 2 or 4 bits a pixel, leftmost in the high bits. The destination starts zeroed.
                const uint8_t nMask = (uint8_t)((1 << nBits) - 1);
                for (int64_t x = 0; x < nDstW; x++, sx += dx, sy += dy)
                {
                    const int64_t nSrcBit = sx * nBits;
                    const uint8_t nValue = (pSrc[sy * nSrcStride + nSrcBit / 8] >> (8 - nBits - nSrcBit % 8)) & nMask;
                    const int64_t nDstBit = x * nBits;
                    pRow[nDstBit / 8] |= (uint8_t)(nValue << (8 - nBits - nDstBit % 8));
                }
            }
        }
    }

    // The rect [x, x + w) x [y, y + h) of a source whose rows are nSrcStride bytes, into packed rows.
    // The destination starts zeroed.
    void CropPixels(const uint8_t* pSrc, int64_t nSrcStride, uint8_t* pDst, int64_t x, int64_t y, int64_t w, int64_t h, int64_t nBits)
    {
        const int64_t nDstStride = (w * nBits + 7) / 8;
        for (int64_t row = 0; row < h; row++)
        {
            const uint8_t* pSrcRow = pSrc + (y + row) * nSrcStride;
            uint8_t* pDstRow = pDst + row * nDstStride;

            if (nBits >= 8)
            {
                memcpy(pDstRow, pSrcRow + x * (nBits / 8), (size_t)nDstStride);
                continue;
            }

            const uint8_t nMask = (uint8_t)((1 << nBits) - 1);
            for (int64_t col = 0; col < w; col++)
            {
                const int64_t nSrcBit = (x + col) * nBits;
                const uint8_t nValue = (pSrcRow[nSrcBit / 8] >> (8 - nBits - nSrcBit % 8)) & nMask;
                const int64_t nDstBit = col * nBits;
                pDstRow[nDstBit / 8] |= (uint8_t)(nValue << (8 - nBits - nDstBit % 8));
            }
        }
    }

    bool Fail(std::string& sError, const std::string& sWhy, int ret = 0)
    {
        sError = ret ? sWhy + ": " + spng_strerror(ret) : sWhy;
        return false;
    }
}

int64_t ZPNG::Raw::Channels() const
{
    switch (nColorType)
    {
    case SPNG_COLOR_TYPE_TRUECOLOR:         return 3;
    case SPNG_COLOR_TYPE_GRAYSCALE_ALPHA:   return 2;
    case SPNG_COLOR_TYPE_TRUECOLOR_ALPHA:   return 4;
    default:                                return 1;   // grayscale, indexed
    }
}

bool ZPNG::Decode(const uint8_t* pData, size_t nSize, Raw& raw, std::string& sError)
{
    std::vector<Chunk> chunks;
    if (!ListChunks(pData, nSize, chunks))
        return Fail(sError, "not a PNG, or truncated");

    for (const Chunk& chunk : chunks)
    {
        if (chunk.Is("acTL"))
            return Fail(sError, "animated PNG; only its first frame would change");
    }

    tSpngPtr pDecoder(spng_ctx_new(0), spng_ctx_free);
    spng_ihdr header;
    const int ret = pDecoder ? DecodeRaw(pDecoder.get(), pData, nSize, header, raw.pixels) : SPNG_EMEM;
    if (ret)
        return Fail(sError, "decoding", ret);

    raw.nWidth = header.width;
    raw.nHeight = header.height;
    raw.nBitDepth = header.bit_depth;
    raw.nColorType = header.color_type;
    return true;
}

bool ZPNG::DecodePalette(const uint8_t* pData, size_t nSize, Raw& raw, std::string& sError)
{
    tSpngPtr pDecoder(spng_ctx_new(0), spng_ctx_free);
    spng_ihdr header = {};
    int ret = pDecoder ? spng_set_png_buffer(pDecoder.get(), pData, nSize) : SPNG_EMEM;
    if (ret == 0)
        ret = spng_get_ihdr(pDecoder.get(), &header);
    if (ret == 0 && header.color_type != SPNG_COLOR_TYPE_INDEXED)
        return Fail(sError, "not an indexed PNG");

    size_t nBytes = 0;
    spng_trns trns;
    const bool bAlpha = ret == 0 && spng_get_trns(pDecoder.get(), &trns) == 0;
    const int nFormat = bAlpha ? SPNG_FMT_RGBA8 : SPNG_FMT_RGB8;
    if (ret == 0)
        ret = spng_decoded_image_size(pDecoder.get(), nFormat, &nBytes);
    if (ret == 0)
    {
        raw.pixels.assign(nBytes, 0);
        ret = spng_decode_image(pDecoder.get(), raw.pixels.data(), raw.pixels.size(), nFormat, bAlpha ? SPNG_DECODE_TRNS : 0);
    }
    if (ret)
        return Fail(sError, "decoding", ret);

    raw.nWidth = header.width;
    raw.nHeight = header.height;
    raw.nBitDepth = 8;
    raw.nColorType = bAlpha ? SPNG_COLOR_TYPE_TRUECOLOR_ALPHA : SPNG_COLOR_TYPE_TRUECOLOR;
    return true;
}

bool ZPNG::Encode(const Raw& raw, std::vector<uint8_t>& out, std::string& sError, int nCompression)
{
    if (raw.nWidth == 0 || raw.nHeight == 0 || raw.pixels.size() != (size_t)(raw.Stride() * raw.nHeight))
        return Fail(sError, "pixels don't match their size");

    spng_ihdr header = {};
    header.width = raw.nWidth;
    header.height = raw.nHeight;
    header.bit_depth = raw.nBitDepth;
    header.color_type = raw.nColorType;

    tSpngPtr pEncoder(spng_ctx_new(SPNG_CTX_ENCODER), spng_ctx_free);
    int ret = pEncoder ? spng_set_option(pEncoder.get(), SPNG_ENCODE_TO_BUFFER, 1) : SPNG_EMEM;
    if (ret == 0)
        ret = spng_set_ihdr(pEncoder.get(), &header);
    if (ret == 0)
        ret = spng_set_option(pEncoder.get(), SPNG_IMG_COMPRESSION_LEVEL, nCompression);
    if (ret == 0)
        ret = spng_encode_image(pEncoder.get(), raw.pixels.data(), raw.pixels.size(), SPNG_FMT_RAW, SPNG_ENCODE_FINALIZE);
    if (ret)
        return Fail(sError, "encoding", ret);

    size_t nSize = 0;
    std::unique_ptr<uint8_t, decltype(&free)> pEncoded((uint8_t*)spng_get_png_buffer(pEncoder.get(), &nSize, &ret), free);
    if (!pEncoded)
        return Fail(sError, "encoding", ret ? ret : SPNG_EINTERNAL);
    out.assign(pEncoded.get(), pEncoded.get() + nSize);
    return true;
}

bool ZPNG::Replace(const uint8_t* pData, size_t nSize, const Raw& raw, bool bSwapAxes, std::vector<uint8_t>& out, std::string& sError, int nCompression)
{
    std::vector<Chunk> chunks;
    if (!ListChunks(pData, nSize, chunks))
        return Fail(sError, "not a PNG, or truncated");

    // Only the headers are read here: the size, sample format and palette the new pixels go out with.
    tSpngPtr pDecoder(spng_ctx_new(0), spng_ctx_free);
    spng_ihdr header;
    int ret = pDecoder ? spng_set_png_buffer(pDecoder.get(), pData, nSize) : SPNG_EMEM;
    if (ret == 0)
        ret = spng_get_ihdr(pDecoder.get(), &header);
    if (ret)
        return Fail(sError, "reading the header", ret);

    // A new format can't be indexed: there would be no palette for it.
    const bool bNewFormat = raw.nBitDepth != header.bit_depth || raw.nColorType != header.color_type;
    if (bNewFormat && raw.nColorType == SPNG_COLOR_TYPE_INDEXED)
        return Fail(sError, "new pixels can't be indexed in a format of their own");
    if (raw.nWidth == 0 || raw.nHeight == 0 || raw.pixels.size() != (size_t)(raw.Stride() * raw.nHeight))
        return Fail(sError, "new pixels don't match their size");

    spng_ihdr newHeader = header;
    newHeader.width = raw.nWidth;
    newHeader.height = raw.nHeight;
    newHeader.bit_depth = raw.nBitDepth;
    newHeader.color_type = raw.nColorType;

    // The encoder only has to make the pixel data. An indexed image can't be encoded without its
    // palette; the original's own PLTE chunk is still the one that ends up in the file.
    tSpngPtr pEncoder(spng_ctx_new(SPNG_CTX_ENCODER), spng_ctx_free);
    if (!pEncoder)
        return Fail(sError, "encoding", SPNG_EMEM);

    ret = spng_set_option(pEncoder.get(), SPNG_ENCODE_TO_BUFFER, 1);
    if (ret == 0)
        ret = spng_set_ihdr(pEncoder.get(), &newHeader);
    if (ret == 0 && newHeader.color_type == SPNG_COLOR_TYPE_INDEXED)
    {
        spng_plte palette;
        ret = spng_get_plte(pDecoder.get(), &palette);
        if (ret == 0)
            ret = spng_set_plte(pEncoder.get(), &palette);
    }

    // The level asked for, never the original's: spng reads that from the zlib header, where "fastest"
    // (also what optimizers' RLE and Huffman-only modes write) becomes level 0, which stores the pixels
    // uncompressed.
    if (ret == 0)
        ret = spng_set_option(pEncoder.get(), SPNG_IMG_COMPRESSION_LEVEL, nCompression);
    if (ret == 0)
        ret = spng_encode_image(pEncoder.get(), raw.pixels.data(), raw.pixels.size(), SPNG_FMT_RAW, SPNG_ENCODE_FINALIZE);
    if (ret)
        return Fail(sError, "encoding", ret);

    size_t nEncodedSize = 0;
    std::unique_ptr<uint8_t, decltype(&free)> pEncoded((uint8_t*)spng_get_png_buffer(pEncoder.get(), &nEncodedSize, &ret), free);
    std::vector<Chunk> encodedChunks;
    if (!pEncoded || !ListChunks(pEncoded.get(), nEncodedSize, encodedChunks))
        return Fail(sError, "encoding", ret ? ret : SPNG_EINTERNAL);

    // The original, chunk for chunk, with the new header and pixel data standing in for its own.
    out.clear();
    out.reserve(nSize + nEncodedSize);
    out.insert(out.end(), kSignature, kSignature + 8);

    bool bPixelsWritten = false;
    for (const Chunk& chunk : chunks)
    {
        if (chunk.Is("IHDR"))
        {
            AppendChunks(out, encodedChunks, "IHDR");
        }
        else if (chunk.Is("IDAT"))
        {
            if (!bPixelsWritten)
                AppendChunks(out, encodedChunks, "IDAT");
            bPixelsWritten = true;
        }
        else if (chunk.Is("pHYs") && bSwapAxes && chunk.nDataSize == 9)
        {
            AppendTurnedPhys(out, chunk);
        }
        else if (bNewFormat && (chunk.Is("PLTE") || chunk.Is("tRNS") || chunk.Is("bKGD") || chunk.Is("sBIT") || chunk.Is("hIST") || chunk.Is("iCCP")))
        {
            // Written for the old format: a palette and what refers to it, colors and bit counts in
            // the old samples, and an ICC profile whose color space (RGB, for one) a gray image may
            // not carry. Left out.
        }
        else if (chunk.Is("iDOT"))
        {
            // Apple's: where in the old pixel data its halves begin.
        }
        else
        {
            out.insert(out.end(), chunk.pStart, chunk.pStart + chunk.Size());
        }
    }

    const uint8_t* pAfterEnd = chunks.back().pStart + chunks.back().Size();
    out.insert(out.end(), pAfterEnd, pData + nSize);        // anything an app left after IEND

    // Read back what is about to replace the original before trusting it.
    tSpngPtr pCheck(spng_ctx_new(0), spng_ctx_free);
    spng_ihdr checkHeader;
    std::vector<uint8_t> checkPixels;
    ret = pCheck ? DecodeRaw(pCheck.get(), out.data(), out.size(), checkHeader, checkPixels) : SPNG_EMEM;
    if (ret)
        return Fail(sError, "checking the result", ret);
    if (checkHeader.width != newHeader.width || checkHeader.height != newHeader.height || checkPixels != raw.pixels)
        return Fail(sError, "the result doesn't decode to the new pixels");

    return true;
}

bool ZPNG::Compact(const uint8_t* pData, size_t nSize, std::vector<uint8_t>& out, std::string& sError, bool bOnWhite)
{
    Raw raw;
    if (!Decode(pData, nSize, raw, sError))
        return false;

    if (raw.nBitDepth != 8 || raw.nColorType == SPNG_COLOR_TYPE_INDEXED)
    {
        out.assign(pData, pData + nSize);
        return true;
    }

    const int64_t nChannels = raw.Channels();
    const bool bHasColor = raw.nColorType == SPNG_COLOR_TYPE_TRUECOLOR || raw.nColorType == SPNG_COLOR_TYPE_TRUECOLOR_ALPHA;
    const bool bHasAlpha = raw.nColorType == SPNG_COLOR_TYPE_GRAYSCALE_ALPHA || raw.nColorType == SPNG_COLOR_TYPE_TRUECOLOR_ALPHA;
    const int64_t nPixels = (int64_t)raw.nWidth * raw.nHeight;

    if (bOnWhite && bHasAlpha)
    {
        uint8_t* q = raw.pixels.data();
        for (int64_t i = 0; i < nPixels; i++, q += nChannels)
        {
            const int64_t nAlpha = q[nChannels - 1];
            for (int64_t c = 0; c < nChannels - 1; c++)
                q[c] = (uint8_t)((q[c] * nAlpha + 255 * (255 - nAlpha) + 127) / 255);
            q[nChannels - 1] = 0xff;
        }
    }

    bool bGray = true;
    bool bOpaque = true;
    bool bTwoTone = true;
    const uint8_t* p = raw.pixels.data();
    for (int64_t i = 0; i < nPixels; i++, p += nChannels)
    {
        if (bHasColor && (p[0] != p[1] || p[1] != p[2]))
            bGray = false;
        if (bHasAlpha && p[nChannels - 1] != 0xff)
            bOpaque = false;
        if (p[0] != 0 && p[0] != 0xff)
            bTwoTone = false;
    }
    bTwoTone = bTwoTone && bGray && bOpaque;

    Raw small;
    small.nWidth = raw.nWidth;
    small.nHeight = raw.nHeight;
    small.nBitDepth = bTwoTone ? 1 : 8;
    if (bGray)
        small.nColorType = bOpaque ? SPNG_COLOR_TYPE_GRAYSCALE : SPNG_COLOR_TYPE_GRAYSCALE_ALPHA;
    else
        small.nColorType = bOpaque ? SPNG_COLOR_TYPE_TRUECOLOR : SPNG_COLOR_TYPE_TRUECOLOR_ALPHA;

    const int64_t nSmallChannels = small.Channels();
    small.pixels.assign((size_t)(small.Stride() * small.nHeight), 0);
    p = raw.pixels.data();
    if (bTwoTone)
    {
        // Leftmost pixel in the high bit, 1 for white.
        for (int64_t y = 0; y < (int64_t)raw.nHeight; y++)
        {
            uint8_t* pRow = small.pixels.data() + y * small.Stride();
            for (int64_t x = 0; x < (int64_t)raw.nWidth; x++, p += nChannels)
            {
                if (p[0])
                    pRow[x / 8] |= (uint8_t)(0x80 >> (x % 8));
            }
        }
    }
    else
    {
        uint8_t* d = small.pixels.data();
        for (int64_t i = 0; i < nPixels; i++, p += nChannels)
        {
            const int64_t nColor = bGray ? 1 : 3;
            for (int64_t c = 0; c < nColor; c++)
                *d++ = p[c];
            if (nSmallChannels > nColor)
                *d++ = p[nChannels - 1];
        }
    }

    return Replace(pData, nSize, small, false, out, sError, bTwoTone ? kBestCompression : kDefaultCompression);
}

bool ZPNG::ApplyOrientation(const uint8_t* pData, size_t nSize, uint16_t orientation, std::vector<uint8_t>& out, std::string& sError)
{
    if (orientation < 1 || orientation > 8)
        return Fail(sError, "orientation out of range");

    Raw raw;
    if (!Decode(pData, nSize, raw, sError))
        return false;

    const bool bQuarterTurn = orientation >= 5;
    Raw turned;
    turned.nWidth = bQuarterTurn ? raw.nHeight : raw.nWidth;
    turned.nHeight = bQuarterTurn ? raw.nWidth : raw.nHeight;
    turned.nBitDepth = raw.nBitDepth;
    turned.nColorType = raw.nColorType;
    turned.pixels.assign((size_t)(turned.Stride() * turned.nHeight), 0);
    TurnPixels(raw.pixels.data(), turned.pixels.data(), raw.nWidth, raw.nHeight, raw.BitsPerPixel(), orientation);

    return Replace(pData, nSize, turned, bQuarterTurn, out, sError);
}

bool ZPNG::Crop(const uint8_t* pData, size_t nSize, int64_t x, int64_t y, int64_t w, int64_t h, std::vector<uint8_t>& out, std::string& sError)
{
    Raw raw;
    if (!Decode(pData, nSize, raw, sError))
        return false;

    if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > (int64_t)raw.nWidth || y + h > (int64_t)raw.nHeight)
        return Fail(sError, "crop outside the image");

    Raw cropped;
    cropped.nWidth = (uint32_t)w;
    cropped.nHeight = (uint32_t)h;
    cropped.nBitDepth = raw.nBitDepth;
    cropped.nColorType = raw.nColorType;
    cropped.pixels.assign((size_t)(cropped.Stride() * h), 0);
    CropPixels(raw.pixels.data(), raw.Stride(), cropped.pixels.data(), x, y, w, h, raw.BitsPerPixel());

    return Replace(pData, nSize, cropped, false, out, sError);
}

bool ZPNG::ReadSize(const uint8_t* pData, size_t nSize, uint32_t& nWidth, uint32_t& nHeight)
{
    // The signature, then IHDR, always the first chunk, whose data opens with width and height.
    if (nSize < 8 + 8 + 8 || memcmp(pData, kSignature, 8) != 0 || memcmp(pData + 12, "IHDR", 4) != 0)
        return false;

    nWidth = ReadU32(pData + 16);
    nHeight = ReadU32(pData + 20);
    return nWidth > 0 && nHeight > 0;
}
