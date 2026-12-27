#include "ZBMP.h"
#include "stb_image.h"
#include <climits>
#include <cstring>

using namespace std;

namespace
{
    const size_t kFileHeader = 14;
    const int64_t kMaxSide = 1 << 24;       // as stb has it

    uint16_t Get16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
    uint32_t Get32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
    void Put16(uint8_t* p, uint32_t n) { p[0] = (uint8_t)n; p[1] = (uint8_t)(n >> 8); }
    void Put32(uint8_t* p, uint32_t n) { Put16(p, n); Put16(p + 2, n >> 16); }

    // Rows are padded to four bytes.
    int64_t Pitch(int64_t nWidth, int64_t nBits) { return (nWidth * nBits + 31) / 32 * 4; }

    struct Header
    {
        int64_t     nOffset = 0;        // of the pixels
        int64_t     nInfoSize = 0;      // 12 for OS/2's, with 16-bit sides; 40 and up for Windows'
        int64_t     nWidth = 0;
        int64_t     nHeight = 0;
        bool        bTopDown = false;
        int64_t     nBits = 0;
        uint32_t    nCompression = 0;

        bool Read(const uint8_t* pData, size_t nSize)
        {
            if (nSize < kFileHeader + 12 || pData[0] != 'B' || pData[1] != 'M')
                return false;

            const uint8_t* pInfo = pData + kFileHeader;
            nOffset = Get32(pData + 10);
            nInfoSize = Get32(pInfo);
            if (nInfoSize == 12)
            {
                nWidth = Get16(pInfo + 4);
                nHeight = Get16(pInfo + 6);
                nBits = Get16(pInfo + 10);
            }
            else
            {
                if (nInfoSize < 40 || nSize < kFileHeader + 40)
                    return false;
                nWidth = (int32_t)Get32(pInfo + 4);
                nHeight = (int32_t)Get32(pInfo + 8);
                nBits = Get16(pInfo + 14);
                nCompression = Get32(pInfo + 16);
                bTopDown = nHeight < 0;
                if (bTopDown)
                    nHeight = -nHeight;
            }
            return nWidth >= 1 && nHeight >= 1 && nWidth <= kMaxSide && nHeight <= kMaxSide;
        }
    };

    // The same file with its pixels rearranged: map gives, for the pixel at (X, Y) of the new picture, the
    // one in the old. Everything before the pixels is copied across, and what is after them if bKeepTail.
    // Without it only a color profile is: some programs leave a copy of the whole picture there, which a
    // crop must not carry along.
    template<typename tMap>
    bool Rearrange(const uint8_t* pData, size_t nSize, int64_t nOutW, int64_t nOutH, bool bSwapAxes, bool bKeepTail, const tMap& map, vector<uint8_t>& out, string& sError)
    {
        Header header;
        if (!header.Read(pData, nSize))
        {
            sError = "not a BMP";
            return false;
        }

        // BI_RGB, BI_BITFIELDS and BI_ALPHABITFIELDS are plain pixels.
        const int64_t nBits = header.nBits;
        const bool bPlain = header.nCompression == 0 || header.nCompression == 3 || header.nCompression == 6;
        if (!bPlain || (nBits != 1 && nBits != 4 && nBits != 8 && nBits != 16 && nBits != 24 && nBits != 32))
        {
            sError = "a compressed BMP can't be rewritten";
            return false;
        }

        const int64_t nPitch = Pitch(header.nWidth, nBits);
        const int64_t nPixelsEnd = header.nOffset + nPitch * header.nHeight;
        if (header.nOffset < (int64_t)kFileHeader + header.nInfoSize || nPixelsEnd > (int64_t)nSize)
        {
            sError = "the file is cut short";
            return false;
        }

        // OS/2's sides are 16 bits, which either one of the old sides fits.
        const int64_t nOutPitch = Pitch(nOutW, nBits);
        const int64_t nOutBytes = nOutPitch * nOutH;

        // A V5 header's color profile is usually after the pixels.
        int64_t nProfile = 0;
        int64_t nProfileSize = 0;
        if (header.nInfoSize >= 124 && nSize >= kFileHeader + 124)
        {
            const int64_t nAt = Get32(pData + kFileHeader + 112);
            if (nAt && (int64_t)kFileHeader + nAt >= nPixelsEnd)
            {
                nProfile = (int64_t)kFileHeader + nAt;
                nProfileSize = Get32(pData + kFileHeader + 116);
                if (nProfile + nProfileSize > (int64_t)nSize)
                    nProfileSize = 0;
            }
        }

        int64_t nTailStart = nPixelsEnd;
        int64_t nTail = (int64_t)nSize - nPixelsEnd;
        if (!bKeepTail)
        {
            nTailStart = nProfileSize ? nProfile : nPixelsEnd;
            nTail = nProfileSize;
        }
        if (header.nOffset + nOutBytes + nTail > (int64_t)UINT_MAX)
        {
            sError = "too big for a BMP";
            return false;
        }

        out.assign((size_t)(header.nOffset + nOutBytes + nTail), 0);
        memcpy(out.data(), pData, (size_t)header.nOffset);
        memcpy(out.data() + header.nOffset + nOutBytes, pData + nTailStart, (size_t)nTail);

        const uint8_t* pSrc = pData + header.nOffset;
        uint8_t* pDst = out.data() + header.nOffset;
        const int64_t nBytes = nBits / 8;
        const int64_t nMask = (1 << (nBits < 8 ? nBits : 0)) - 1;
        for (int64_t Y = 0; Y < nOutH; Y++)
        {
            uint8_t* pOut = pDst + (header.bTopDown ? Y : nOutH - 1 - Y) * nOutPitch;
            for (int64_t X = 0; X < nOutW; X++)
            {
                int64_t x = X;
                int64_t y = Y;
                map(x, y);
                const uint8_t* pIn = pSrc + (header.bTopDown ? y : header.nHeight - 1 - y) * nPitch;
                if (nBytes)
                {
                    for (int64_t b = 0; b < nBytes; b++)
                        pOut[X * nBytes + b] = pIn[x * nBytes + b];
                    continue;
                }

                // Leftmost pixel in the high bits.
                const int64_t nIn = x * nBits;
                const int64_t nOut = X * nBits;
                const int64_t n = (pIn[nIn / 8] >> (8 - nBits - nIn % 8)) & nMask;
                pOut[nOut / 8] |= (uint8_t)(n << (8 - nBits - nOut % 8));
            }
        }

        uint8_t* pInfo = out.data() + kFileHeader;
        Put32(out.data() + 2, (uint32_t)out.size());
        if (header.nInfoSize == 12)
        {
            Put16(pInfo + 4, (uint32_t)nOutW);
            Put16(pInfo + 6, (uint32_t)nOutH);
            return true;
        }

        Put32(pInfo + 4, (uint32_t)nOutW);
        Put32(pInfo + 8, (uint32_t)(header.bTopDown ? -nOutH : nOutH));
        Put32(pInfo + 20, (uint32_t)nOutBytes);
        if (bSwapAxes)
        {
            uint8_t resolution[4];
            memcpy(resolution, pInfo + 24, 4);
            memcpy(pInfo + 24, pInfo + 28, 4);
            memcpy(pInfo + 28, resolution, 4);
        }

        // The profile has moved, as the pixels have changed size.
        if (nProfile && (nProfileSize || bKeepTail))
            Put32(pInfo + 112, (uint32_t)(header.nOffset + nOutBytes + nProfile - nTailStart - (int64_t)kFileHeader));
        else if (nProfile)
        {
            Put32(pInfo + 112, 0);
            Put32(pInfo + 116, 0);
        }
        return true;
    }
}

bool ZBMP::ReadSize(const uint8_t* pData, size_t nSize, int64_t& nWidth, int64_t& nHeight)
{
    Header header;
    if (!header.Read(pData, nSize))
        return false;

    nWidth = header.nWidth;
    nHeight = header.nHeight;
    return true;
}

bool ZBMP::Crop(const uint8_t* pData, size_t nSize, int64_t x, int64_t y, int64_t w, int64_t h, vector<uint8_t>& out, string& sError)
{
    int64_t W = 0;
    int64_t H = 0;
    if (!ReadSize(pData, nSize, W, H))
    {
        sError = "not a BMP";
        return false;
    }

    if (x < 0 || y < 0 || w < 1 || h < 1 || x + w > W || y + h > H)
    {
        sError = "the crop is outside the picture";
        return false;
    }

    return Rearrange(pData, nSize, w, h, false, false, [=](int64_t& X, int64_t& Y) { X += x; Y += y; }, out, sError);
}

bool ZBMP::ApplyOrientation(const uint8_t* pData, size_t nSize, uint16_t orientation, vector<uint8_t>& out, string& sError)
{
    int64_t W = 0;
    int64_t H = 0;
    if (!ReadSize(pData, nSize, W, H))
    {
        sError = "not a BMP";
        return false;
    }

    const bool bSwap = orientation >= 5 && orientation <= 8;
    return Rearrange(pData, nSize, bSwap ? H : W, bSwap ? W : H, bSwap, true, [=](int64_t& x, int64_t& y)
    {
        const int64_t X = x;
        const int64_t Y = y;
        switch (orientation)
        {
        case 2:  x = W - 1 - X; break;
        case 3:  x = W - 1 - X; y = H - 1 - Y; break;
        case 4:  y = H - 1 - Y; break;
        case 5:  x = Y;         y = X;         break;
        case 6:  x = Y;         y = H - 1 - X; break;
        case 7:  x = W - 1 - Y; y = H - 1 - X; break;
        case 8:  x = W - 1 - Y; y = X;         break;
        }
    }, out, sError);
}

bool ZBMP::Decode(const uint8_t* pData, size_t nSize, Raw& raw, string& sError)
{
    Header header;
    if (!header.Read(pData, nSize) || nSize > INT_MAX)
    {
        sError = "not a BMP it can read";
        return false;
    }

    int w = 0;
    int h = 0;
    int nChannels = 0;
    stbi_uc* pPixels = stbi_load_from_memory(pData, (int)nSize, &w, &h, &nChannels, 0);
    if (!pPixels || (nChannels != 3 && nChannels != 4))
    {
        stbi_image_free(pPixels);
        sError = "couldn't decode it";
        return false;
    }

    // What the pixels need, which can be less than they came as: an unused alpha, or a palette of grays.
    const int64_t nPixels = (int64_t)w * h;
    bool bTranslucent = false;
    for (int64_t i = 0; nChannels == 4 && i < nPixels && !bTranslucent; i++)
        bTranslucent = pPixels[i * 4 + 3] != 0xff;

    bool bGray = header.nBits <= 8;
    bool bTwoTone = header.nBits == 1;
    for (int64_t i = 0; i < nPixels && bGray; i++)
    {
        const stbi_uc* p = pPixels + i * nChannels;
        bGray = p[0] == p[1] && p[0] == p[2];
        bTwoTone = bTwoTone && (p[0] == 0 || p[0] == 255);
    }

    raw.nWidth = w;
    raw.nHeight = h;
    raw.nChannels = bTranslucent ? 4 : bGray ? 1 : 3;
    raw.bTwoTone = raw.nChannels == 1 && bTwoTone;
    raw.pixels.resize((size_t)(raw.Stride() * h));
    uint8_t* d = raw.pixels.data();
    for (int64_t i = 0; i < nPixels; i++)
    {
        for (int64_t c = 0; c < raw.nChannels; c++)
            *d++ = pPixels[i * nChannels + c];
    }

    stbi_image_free(pPixels);
    return true;
}

bool ZBMP::Encode(const uint8_t* pOriginal, size_t nOriginalSize, const Raw& raw, vector<uint8_t>& out, string& sError)
{
    Header original;
    if (!original.Read(pOriginal, nOriginalSize))
    {
        sError = "not a BMP";
        return false;
    }

    // 32 bits needs the V4 header, whose masks are what say there is an alpha.
    const int64_t nBits = raw.nChannels == 1 ? (raw.bTwoTone ? 1 : 8) : raw.nChannels * 8;
    const int64_t nInfoSize = nBits == 32 ? 108 : 40;
    const int64_t nColors = nBits <= 8 ? (int64_t)1 << nBits : 0;
    const int64_t nOffset = (int64_t)kFileHeader + nInfoSize + nColors * 4;
    const int64_t nPitch = Pitch(raw.nWidth, nBits);
    const int64_t nFile = nOffset + nPitch * raw.nHeight;
    if (nFile > (int64_t)UINT_MAX)
    {
        sError = "too big for a BMP";
        return false;
    }

    out.assign((size_t)nFile, 0);
    uint8_t* p = out.data();
    p[0] = 'B';
    p[1] = 'M';
    Put32(p + 2, (uint32_t)nFile);
    Put32(p + 10, (uint32_t)nOffset);

    uint8_t* pInfo = p + kFileHeader;
    Put32(pInfo, (uint32_t)nInfoSize);
    Put32(pInfo + 4, (uint32_t)raw.nWidth);
    Put32(pInfo + 8, (uint32_t)raw.nHeight);
    Put16(pInfo + 12, 1);
    Put16(pInfo + 14, (uint32_t)nBits);
    Put32(pInfo + 20, (uint32_t)(nPitch * raw.nHeight));
    if (original.nInfoSize >= 40)
        memcpy(pInfo + 24, pOriginal + kFileHeader + 24, 8);    // pixels a meter, both ways
    Put32(pInfo + 32, (uint32_t)nColors);

    if (nBits == 32)
    {
        Put32(pInfo + 16, 3);           // BI_BITFIELDS
        Put32(pInfo + 40, 0x00ff0000);
        Put32(pInfo + 44, 0x0000ff00);
        Put32(pInfo + 48, 0x000000ff);
        Put32(pInfo + 52, 0xff000000);
        Put32(pInfo + 56, 0x73524742);  // 'sRGB'
    }

    for (int64_t i = 0; i < nColors; i++)
    {
        const uint8_t v = (uint8_t)(i * 255 / (nColors - 1));
        uint8_t* pColor = pInfo + nInfoSize + i * 4;
        pColor[0] = v;
        pColor[1] = v;
        pColor[2] = v;
    }

    for (int64_t y = 0; y < raw.nHeight; y++)
    {
        const uint8_t* s = raw.pixels.data() + y * raw.Stride();
        uint8_t* d = p + nOffset + (raw.nHeight - 1 - y) * nPitch;
        if (nBits == 1)
        {
            for (int64_t x = 0; x < raw.nWidth; x++)
            {
                if (s[x] >= 128)
                    d[x / 8] |= (uint8_t)(0x80 >> (x % 8));
            }
            continue;
        }
        if (nBits == 8)
        {
            memcpy(d, s, (size_t)raw.nWidth);
            continue;
        }

        for (int64_t x = 0; x < raw.nWidth; x++, s += raw.nChannels, d += raw.nChannels)
        {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
            if (raw.nChannels == 4)
                d[3] = s[3];
        }
    }
    return true;
}
