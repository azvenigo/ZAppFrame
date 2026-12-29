#include "ZFont.h"
#include <math.h>
#include "ZStringHelpers.h"
#include "ZTimer.h"
#include <fstream>
#include <ZMemBuffer.h>
#include "ZZipAPI.h"
#include "ZGUIStyle.h"
#include <assert.h>
#include "ZRasterizer.h"

#ifndef ZFONT_GDI
#include "ZTrueType.h"
#include <algorithm>
#include <map>
#endif

ZFontParams::ZFontParams()
{
    nScalePoints = 0;
    nWeight = 0;
    nTracking = 1;
    nFixedWidth = 0;
    bItalic = false;
    bSymbolic = false;
}

ZFontParams::ZFontParams(const ZFontParams& rhs)
{
    nScalePoints = rhs.nScalePoints;
    nWeight = rhs.nWeight;
    nTracking = rhs.nTracking;
    nFixedWidth = rhs.nFixedWidth;
    bItalic = rhs.bItalic;
    bSymbolic = rhs.bSymbolic;
    sFacename = rhs.sFacename;
}



#ifdef ZFONT_GDI
extern HWND ghWnd;
#endif
extern ZTimer               gTimer;

#pragma pack (1)

// Bump this whenever the rasterization changes, not just the file format: the cache filename is only
// face/height/weight/tracking, so a .zfont from before such a change can't be told apart by name. Stale
// files fail the header check below and are re-created.
string sZFontHeader("ZFONT v3.9 by Alex Zvenigorodsky");

// Cell height (px) below which glyphs are drawn larger and boxed down, not rasterized at size with
// ClearType. Changing any of these changes rasterization, so bump sZFontHeader with them.
//
// GDI's own small sizes are poor: grayscale AA snaps stems to whole pixels, stair-steps diagonals and obeys
// gasp tables that ask for 1-bit glyphs (Verdana 12-19px, Arial and Tahoma to 20px), and averaged ClearType
// is soft. Drawn four times larger, no gasp range applies and the box filter gives true coverage at every
// edge.
const uint32_t kSupersampleBelowHeight = 20;
const int64_t  kSupersampleScale = 4;

// Box-filtered coverage of an unhinted outline reads lighter than hinted text at the same size,
// light-on-dark most of all, as blending is in sRGB and not linear light. coverage^kCoverageGamma puts the
// weight back without touching edges that are already solid; RasterizeGlyph mixes it with a smoothstep to
// firm the edges up.
const double   kCoverageGamma = 0.7;
const double   kCoverageCurveGamma = 0.85;  // applied after the power/smoothstep mix (RasterizeGlyph)
const uint32_t kMinCoverage = 24;      // out of 255, before the curve

// Cell height (px) above which GDI is asked for a double-size glyph.
const uint32_t kDoubleSizeAboveHeight = 400;

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif


ZFont::ZFont()
{
    mbInitted = false;
    mbEnableKerning = true;

    mnWidestCharacterWidth = 0;
    mnWidestNumberWidth = 0;
    mnSpaceWidth = 0;
    mnPhaseY = 0;
    mbMetricSpacing = false;
    for (int i = 0; i < kMaxChars; i++)
    {
        mfLeftBearing[i] = 0.0f;
        mfRightBearing[i] = 0.0f;
    }

#ifdef ZFONT_GDI
    mhWinTargetDC = 0;
    mhWinTargetBitmap = 0;
    memset(&mDIBInfo, 0, sizeof(BITMAPINFO));
    mpBits = nullptr;
    mWinHDC = 0;
    mhWinFont = 0;
#else
    mfScale = 0.0f;
    mfBaseline = 0.0f;
    mfEmbolden = 0.0f;
#endif
}

ZFont::~ZFont()
{
#ifdef ZFONT_GDI
    DeleteObject(mhWinFont);
    mhWinFont = 0;

    DeleteObject(mhWinTargetDC);
    mhWinTargetDC = 0;

    DeleteObject(mhWinTargetBitmap);
    mhWinTargetBitmap = 0;
#endif
}

#define COMPRESSED_FONTS

// The last thing in a cache file, over all before it, unpacked. Unpacking passes most damage, and drawing
// trusts the glyphs' run lengths to stay inside the picture.
static uint64_t CacheChecksum(const uint8_t* pData, size_t nBytes)
{
    uint64_t nSum = 14695981039346656037ull;    // FNV-1a
    for (size_t i = 0; i < nBytes; i++)
        nSum = (nSum ^ pData[i]) * 1099511628211ull;
    return nSum;
}

bool ZFont::LoadFont(const string& sFilename)
{
    uint64_t nStartTime = gTimer.GetUSSinceEpoch();

    std::ifstream fontFile(sFilename.c_str(), ios::in | ios::binary | ios::ate);    // opened at its end, to read the size

    if (!fontFile.is_open())
    {
        ZOUT("Failed to open file \"%s\"\n", sFilename.c_str());
        return false;
    }

    uint32_t nFileSize = (uint32_t) fontFile.tellg();
    fontFile.seekg(0, ios::beg);
    if (nFileSize == 0 || nFileSize > 10000000)     // no font is this big
        return false;

#ifdef COMPRESSED_FONTS

    ZMemBufferPtr compressedBuffer( new ZMemBuffer(nFileSize));
    fontFile.read((char*)compressedBuffer->data(), nFileSize);
    if (fontFile.gcount() != nFileSize)
        return 0;
    compressedBuffer->seekp(nFileSize);

    ZMemBufferPtr uncompressedBuffer(new ZMemBuffer);
    if (!ZZipAPI::Decompress(compressedBuffer, uncompressedBuffer, true))
    {
        ZDEBUG_OUT("Font cache file is damaged -- ignoring, will re-create.\n");
        return false;
    }
#else
    
    ZMemBufferPtr uncompressedBuffer(new ZMemBuffer);
    uncompressedBuffer->reserve(nFileSize);
    fontFile.read((char*)uncompressedBuffer->data(), nFileSize);
    if (fontFile.gcount() != nFileSize)
        return false;
    uncompressedBuffer->seekp(nFileSize);
#endif



    uint8_t* pData = uncompressedBuffer->data();
    const uint8_t* pEnd = uncompressedBuffer->end();

    int64_t nHeaderLength = sZFontHeader.length();
    if (pEnd - pData < nHeaderLength || memcmp(pData, sZFontHeader.data(), nHeaderLength) != 0)
    {
        // Not an error and not an assert: a cache file from an older version is expected after a header
        // bump. On a false return CreateFont rasterizes the font again and overwrites this file.
        ZDEBUG_OUT("Font cache file is from a different ZFONT version -- ignoring, will re-create.\n");
        return false;
    }

    uint64_t nChecksum = 0;
    if (pEnd - pData < nHeaderLength + (int64_t)sizeof(nChecksum))
        return false;
    pEnd -= sizeof(nChecksum);
    memcpy(&nChecksum, pEnd, sizeof(nChecksum));
    if (nChecksum != CacheChecksum(pData, pEnd - pData))
    {
        ZDEBUG_OUT("Font cache file is damaged -- ignoring, will re-create.\n");
        return false;
    }

    pData += nHeaderLength;

    const int64_t nFixedPart = sizeof(mFontHeight) + sizeof(mFontParams.nWeight) + sizeof(mFontParams.nTracking) + sizeof(mFontParams.nFixedWidth)
                             + sizeof(mFontParams.bItalic) + sizeof(mFontParams.bSymbolic) + sizeof(uint16_t);
    if (pEnd - pData < nFixedPart)
        return false;

    memcpy(&mFontHeight, pData, sizeof(mFontHeight));
    pData += sizeof(mFontHeight);

    mFontParams.nScalePoints = ZFontParams::ScalePoints(mFontHeight);


    memcpy(&mFontParams.nWeight, pData,  sizeof(mFontParams.nWeight));
    pData += sizeof(mFontParams.nWeight);

    memcpy(&mFontParams.nTracking, pData, sizeof(mFontParams.nTracking));
    pData += sizeof(mFontParams.nTracking);

    memcpy(&mFontParams.nFixedWidth, pData, sizeof(mFontParams.nFixedWidth));
    pData += sizeof(mFontParams.nFixedWidth);

    memcpy(&mFontParams.bItalic, pData, sizeof(mFontParams.bItalic));
    pData += sizeof(mFontParams.bItalic);

    memcpy(&mFontParams.bSymbolic, pData, sizeof(mFontParams.bSymbolic));
    pData += sizeof(mFontParams.bSymbolic);

    const uint16_t nFacenameLength = *((uint16_t*) pData);
    pData += sizeof(uint16_t);
    if (pEnd - pData < nFacenameLength)
        return false;

    mFontParams.sFacename.assign((char*) pData, nFacenameLength);
    pData += nFacenameLength;


    const int64_t nKerningBytes = kMaxChars * sizeof(uint16_t);
    for (int32_t i = 0; i < kMaxChars; i++)
    {
        if (pEnd - pData < 4)
            return false;

        mCharDescriptors[i].nCharWidth = *((uint16_t*) pData);
        pData += 2;

        uint16_t spanDataBytes = *((uint16_t*) pData);
        pData += sizeof(uint16_t);
        if (spanDataBytes % 2 != 0 || pEnd - pData < spanDataBytes + nKerningBytes)     // pairs, so an even number
            return false;

        mCharDescriptors[i].pixelData.resize(spanDataBytes);
        memcpy(mCharDescriptors[i].pixelData.data(), pData, spanDataBytes);
        pData += spanDataBytes;

        memcpy(mCharDescriptors[i].kerningArray, pData, kMaxChars * sizeof(uint16_t));
        pData += kMaxChars * sizeof(uint16_t);
    }

    mbInitted = true;
    return true;
}

bool ZFont::SaveFont(const string& sFilename)
{
    // Written beside it and put in its place whole, so that nothing, such as another copy of the app
    // starting up, reads half of it.
    const string sWriting(sFilename + "." + std::to_string(gTimer.GetUSSinceEpoch()) + ".tmp");
    std::ofstream fontFile(sWriting.c_str(), ios::out | ios::binary | ios::trunc);

    if (!fontFile.is_open())
    {
        ZOUT("Failed to open file \"", sWriting, "\"\n");
        return false;
    }

    for (int32_t c = 1; c < kMaxChars; c++)
    {
        if (mCharDescriptors[c].nCharWidth == 0)
            GenerateGlyph(c);
    }

    // Metric spacing needs each glyph's bearings, which exist only while the font is being made, so
    // every pair is settled now; a font loaded from the cache never has to work one out.
    if (mbMetricSpacing && mbEnableKerning)
    {
        for (int32_t c1 = ' '; c1 < kMaxChars; c1++)
        {
            for (int32_t c2 = ' '; c2 < kMaxChars; c2++)
            {
                if (mCharDescriptors[c1].kerningArray[c2] == CharDesc::kUnknown)
                    FindKerning((uint8_t)c1, (uint8_t)c2);
            }
        }
    }

    ZMemBufferPtr uncompBuffer( new ZMemBuffer());

    uncompBuffer->write((uint8_t*) sZFontHeader.data(), (uint32_t) sZFontHeader.length());
    uncompBuffer->write((uint8_t*)&mFontHeight, sizeof(mFontHeight));
    uncompBuffer->write((uint8_t*)&mFontParams.nWeight, sizeof(mFontParams.nWeight));
    uncompBuffer->write((uint8_t*)&mFontParams.nTracking, sizeof(mFontParams.nTracking));
    uncompBuffer->write((uint8_t*)&mFontParams.nFixedWidth, sizeof(mFontParams.nFixedWidth));
    uncompBuffer->write((uint8_t*)&mFontParams.bItalic, sizeof(mFontParams.bItalic));
    uncompBuffer->write((uint8_t*)&mFontParams.bSymbolic, sizeof(mFontParams.bSymbolic));

    int16_t nFacenameLength = (int16_t) mFontParams.sFacename.length();
    uncompBuffer->write((uint8_t*)&nFacenameLength, sizeof(int16_t));
    uncompBuffer->write((uint8_t*)mFontParams.sFacename.data(), nFacenameLength);

    for (int32_t i = 0; i < kMaxChars; i++)
    {
        CharDesc& fontChar = mCharDescriptors[i];
        uncompBuffer->write((uint8_t*)&fontChar.nCharWidth, sizeof(uint16_t));

        uint16_t spanDataBytes = (uint16_t) mCharDescriptors[i].pixelData.size();
        assert(spanDataBytes %2 == 0);
        uncompBuffer->write((uint8_t*)&spanDataBytes, sizeof(uint16_t));
        uncompBuffer->write((uint8_t*)mCharDescriptors[i].pixelData.data(), spanDataBytes);

        uncompBuffer->write((uint8_t*)mCharDescriptors[i].kerningArray, kMaxChars*sizeof(uint16_t));
    }

    const uint64_t nChecksum = CacheChecksum(uncompBuffer->data(), uncompBuffer->size());
    uncompBuffer->write((uint8_t*)&nChecksum, sizeof(nChecksum));

#ifdef COMPRESSED_FONTS
    ZMemBufferPtr compBuffer(new ZMemBuffer());
    ZZipAPI::Compress(uncompBuffer, compBuffer, true);

    fontFile.write((const char*) compBuffer->data(), compBuffer->size());
#else
    fontFile.write((const char*) uncompBuffer->data(), uncompBuffer->size());
#endif


    fontFile.close();

    std::error_code ec;
    if (!fontFile.fail())
        std::filesystem::rename(sWriting, sFilename, ec);
    if (fontFile.fail() || ec)
    {
        std::filesystem::remove(sWriting, ec);
        return false;
    }

    return true;
}

int32_t ZFont::GetSpaceBetweenChars(uint8_t c1, uint8_t c2)
{
    if (c1 < 32 || c2 < 32)
        return 0;

    if (mbEnableKerning)
    {
        if (mCharDescriptors[c1].nCharWidth == 0)
        {
            if (!GenerateGlyph(c1))
                return 0;
        }

        if (mCharDescriptors[c2].nCharWidth == 0)
        {
            if (!GenerateGlyph(c2))
                return 0;
        }

        if (mCharDescriptors[c1].kerningArray[c2] == CharDesc::kUnknown)
        {
            FindKerning(c1, c2);
        }

        return mCharDescriptors[c1].kerningArray[c2] + (int32_t) mFontParams.nTracking;
    }

    return (int32_t) mFontParams.nTracking;
}

// Windows-1252's 0x80-0x9F. Zero where 1252 leaves the slot empty.
static const wchar_t kCP1252High[32] =
{
    0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
    0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178
};

wchar_t ZFont::GlyphChar(uint8_t c)
{
    if (c >= 0x80 && c < 0xA0 && kCP1252High[c - 0x80])
        return kCP1252High[c - 0x80];
    return (wchar_t)c;      // ASCII, and 0xA0-0xFF where 1252 and Unicode agree
}

uint8_t ZFont::GlyphFor(uint32_t nCodepoint)
{
    if (nCodepoint < 0x80 || (nCodepoint >= 0xA0 && nCodepoint <= 0xFF))
        return (uint8_t)nCodepoint;
    for (uint8_t i = 0; i < 32; i++)
    {
        if (kCP1252High[i] && kCP1252High[i] == nCodepoint)
            return 0x80 + i;
    }
    return '?';
}

string ZFont::ToGlyphs(const string& sUTF8)
{
    size_t i = 0;
    while (i < sUTF8.size() && (uint8_t)sUTF8[i] < 0x80)
        i++;
    if (i == sUTF8.size())
        return sUTF8;       // plain ASCII, nearly always

    string sGlyphs(sUTF8, 0, i);
    while (i < sUTF8.size())
    {
        const uint8_t c = (uint8_t)sUTF8[i];
        size_t nLen = 1;
        uint32_t nCodepoint = c;
        if (c >= 0xC2 && c <= 0xF4)     // a lead byte
        {
            nLen = (c < 0xE0) ? 2 : (c < 0xF0) ? 3 : 4;
            nCodepoint = c & (0x7F >> nLen);
            for (size_t k = 1; k < nLen; k++)
            {
                if (i + k >= sUTF8.size() || ((uint8_t)sUTF8[i + k] & 0xC0) != 0x80)
                {
                    nLen = 1;           // broken sequence: the byte stands for itself
                    break;
                }
                nCodepoint = (nCodepoint << 6) | ((uint8_t)sUTF8[i + k] & 0x3F);
            }
        }
        sGlyphs += (char)((nLen == 1) ? c : GlyphFor(nCodepoint));
        i += nLen;
    }
    return sGlyphs;
}

int64_t ZFont::StringWidth(const string& sText)
{
    ZASSERT(mbInitted);

    if (sText.empty())
        return 0;

    const string sGlyphs(ToGlyphs(sText));
    return StringWidth((uint8_t*)sGlyphs.c_str(), sGlyphs.length());
}

int64_t ZFont::StringWidth(const uint8_t* pChar, size_t length)
{
    // At length 0 the pEnd below would underflow to pChar-1, and the trailing single-char read would go
    // outside the buffer.
    if (!pChar || length == 0)
        return 0;

    int64_t widest = 0;
    int64_t nWidth = 0;
    const uint8_t* pEnd = pChar + length-1;
    for (; pChar < pEnd; pChar++)   // all but the last char
    {
        // With a negative kern the char's right edge can reach further than the pen, so the widest point is
        // taken before the kern.
        const int64_t nAdvance = Advance(*pChar, *(pChar + 1));
        const int64_t nRightEdge = nWidth + ((mFontParams.nFixedWidth > 0) ? nAdvance : CharWidth(*pChar) + 1);
        if (nRightEdge > widest)
            widest = nRightEdge;
        nWidth += nAdvance;
    }

    if (*pChar)
    {
        nWidth += CharWidth(*pChar);  // last char
        if (nWidth > widest)
            widest = nWidth;
    }

    return widest;
}


bool ZFont::DrawText(ZBuffer* pBuffer, const std::string& sText, const ZRect& rAreaToDrawTo, ZGUI::Style* pStyle, ZRect* pClip)
{
    ZRect r(ZGUI::Arrange(StringRect(sText), rAreaToDrawTo, pStyle->pos, pStyle->pad.h, pStyle->pad.v));
    return DrawText(pBuffer, sText, r, &pStyle->look, pClip);
}

bool ZFont::DrawText( ZBuffer* pBuffer, const string& sUTF8, const ZRect& rAreaToDrawTo, ZGUI::ZTextLook* pLook, ZRect* pClip )
{
    ZASSERT(mbInitted);
    ZASSERT(pBuffer);

    if (!pBuffer || !mbInitted )
        return false;
    const string sText(ToGlyphs(sUTF8));
    if (!pLook)
        pLook = &gStyleGeneralText.look;

    switch (pLook->decoration)
    {
    case ZGUI::ZTextLook::kNormal:
        if (pLook->colTop == pLook->colBottom && ARGB_A(pLook->colTop) == 0xff)
            return DrawText_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pClip);
        return DrawText_Gradient_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pLook->colBottom, pClip);
        break;

    case ZGUI::ZTextLook::kShadowed:
        {
            // A drop shadow only reads under light text; under dark text it is a smudge.
            if (ZGUI::IsDarkCol(pLook->colTop))
            {
                if (pLook->colTop == pLook->colBottom)
                    return DrawText_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pClip);
                return DrawText_Gradient_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pLook->colBottom, pClip);
            }

            uint32_t nShadowColor = pLook->colTop & 0xAA000000;     // only as dark as the text's alpha
            int64_t height = mFontHeight;
            assert(height > 0 && height < 1024);
            int64_t nShadowOffset = height /20;
            limit<int64_t>(nShadowOffset, 1, 32);


            ZRect rShadowRect(rAreaToDrawTo);
            rShadowRect.Offset(nShadowOffset, nShadowOffset);
            if (pLook->colTop == pLook->colBottom)
            {
                DrawText_Helper(pBuffer, sText, rShadowRect, nShadowColor, pClip);
                return DrawText_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pClip);
            };

            DrawText_Helper(pBuffer, sText, rShadowRect, nShadowColor, pClip);
            return DrawText_Gradient_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pLook->colBottom, pClip);
        }
        break;

    case ZGUI::ZTextLook::kEmbossed:
        {
            uint32_t nShadowColor = pLook->colTop & 0xAA000000;     // only as dark as the text's alpha
            uint32_t nHighlightColor = (pLook->colTop & 0xAA000000) | 0x00ffffff;   // only as bright as the text's alpha
            int64_t height = mFontHeight;
            int64_t nShadowOffset = height / 20;
            limit<int64_t>(nShadowOffset, 1, 32);

            ZRect rShadowRect(rAreaToDrawTo);
            rShadowRect.Offset(-nShadowOffset, -nShadowOffset);
    
            ZRect rHighlightRect(rAreaToDrawTo);
            rHighlightRect.Offset(nShadowOffset, nShadowOffset);

            DrawText_Helper(pBuffer, sText, rShadowRect, nShadowColor, pClip);
            DrawText_Helper(pBuffer, sText, rHighlightRect, nHighlightColor, pClip);
            if (pLook->colTop == pLook->colBottom)
                return DrawText_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pClip);

            return DrawText_Gradient_Helper(pBuffer, sText, rAreaToDrawTo, pLook->colTop, pLook->colBottom, pClip);
        }
        break;
    }

    return false;
}


inline bool ZFont::DrawText_Helper(ZBuffer* pBuffer, const string& sText, const ZRect& rAreaToDrawTo, uint32_t nCol, ZRect* pClip)
{
    int64_t nX = rAreaToDrawTo.left;
    int64_t nY = rAreaToDrawTo.top;
    ZRect rOutputText(nX, nY, nX + StringWidth(sText), nY + mFontHeight);

    ZRect rClip;
    if (pClip)
        rClip.Set(*pClip);
    else
        rClip.Set(pBuffer->GetArea());

    if (rOutputText.left < rClip.left || rOutputText.top < rClip.top || 
        rOutputText.right > rAreaToDrawTo.right || rOutputText.bottom > rAreaToDrawTo.bottom ||
        rOutputText.right > rClip.right || rOutputText.bottom > rClip.bottom)
    {
        ZRect rSrc(rAreaToDrawTo);
        ZRect rClipDest(rOutputText);
        if (pBuffer->Clip(rClip, rSrc, rClipDest))
        {
            const uint8_t* pChar = (uint8_t*)sText.data();
            for (; pChar < (uint8_t*)sText.data() + sText.length(); pChar++)
            {
                DrawCharClipped(pBuffer, *pChar, nCol, nX, nY, (ZRect*)&rClipDest);

                nX += Advance(*pChar, *(pChar + 1));

                if (nX >= rAreaToDrawTo.right)
                    break;
            }
        }
    }
    else
    {
        const uint8_t* pChar = (uint8_t*)sText.data();
        for (; pChar < (uint8_t*)sText.data() + sText.length(); pChar++)
        {
            DrawCharNoClip(pBuffer, *pChar, nCol, nX, nY);

            nX += Advance(*pChar, *(pChar + 1));

            if (nX >= rAreaToDrawTo.right)
                break;
        }
    }

    return true;
}

inline bool ZFont::DrawText_Gradient_Helper(ZBuffer* pBuffer, const string& sText, const ZRect& rAreaToDrawTo, uint32_t nCol, uint32_t nCol2, ZRect* pClip)
{
    int64_t nX = rAreaToDrawTo.left;
    int64_t nY = rAreaToDrawTo.top;
    ZRect rOutputText(nX, nY, nX + StringWidth(sText), nY + mFontHeight);

    ZRect rClip;
    if (pClip)
        rClip.Set(*pClip);
    else
        rClip.Set(pBuffer->GetArea());

    ZRect rSrc(rAreaToDrawTo);
    ZRect rClipDest(rOutputText);
    pBuffer->Clip(rClip, rSrc, rClipDest);

    if (rClipDest.Width() < 1 || rClipDest.Height() < 1)
        return true;

    std::vector<uint32_t> gradient;
    BuildGradient(nCol, nCol2, gradient);

    const uint8_t* pChar = (uint8_t*)sText.data();
    for (; pChar < (uint8_t*)sText.data() + sText.length(); pChar++)
    {
        DrawCharGradient(pBuffer, *pChar, gradient, nX, nY, (ZRect*) &rClipDest);

        nX += Advance(*pChar, *(pChar + 1));

        if (nX >= rAreaToDrawTo.right)
            break;
    }
    return true;
}


inline 
void ZFont::DrawCharNoClip(ZBuffer* pBuffer, uint8_t c, uint32_t nCol, int64_t nX, int64_t nY)
{
    ZASSERT(pBuffer);
    if (c <= 32)        // no visible chars below this
        return;

    if (mCharDescriptors[c].nCharWidth == 0)
    {
        if (!GenerateGlyph(c))
            return;
    }


    int64_t nDestStride = pBuffer->GetArea().Width();
    uint32_t* pDest = (pBuffer->GetPixels()) + (nY * nDestStride) + nX;

    int64_t nCharWidth = mCharDescriptors[c].nCharWidth;

    uint8_t nDrawAlpha = nCol >> 24;

    int64_t nScanlineOffset = 0;
    uint8_t* pData = mCharDescriptors[c].pixelData.data();
    uint8_t* pEnd = pData + mCharDescriptors[c].pixelData.size();

    while (pData < pEnd)
    {

        int64_t nBright = (int64_t) *pData;

        pData++;

        int64_t nNumPixels = (int64_t) *pData;
        pData++;

        if (nBright < 5)
        {
            nScanlineOffset += nNumPixels;

            // Past the end of this scanline: advance the destination to the row the offset lands in.
            while (nScanlineOffset >= nCharWidth)
            {
                pDest += nDestStride;
                nNumPixels -= nCharWidth;
                nScanlineOffset -= nCharWidth;
            }

            pDest += nNumPixels;
        }
        else
        {
            uint32_t nAlpha = (uint32_t) nBright;
            while (nNumPixels > 0)
            {
                if (nAlpha > 0xf0 && nDrawAlpha > 0xf0)
                    *pDest = nCol;
                else
                    *pDest = COL::AlphaBlend_BlendAlpha(nCol, *pDest, nAlpha);

                pDest++;

                nScanlineOffset++;
                if (nScanlineOffset >= nCharWidth)
                {
                    nScanlineOffset -= nCharWidth;
                    pDest += nDestStride - nCharWidth;
                }
                nNumPixels--;
            }
        }
    }
}

inline 
void ZFont::DrawCharClipped(ZBuffer* pBuffer, uint8_t c, uint32_t nCol, int64_t nX, int64_t nY, ZRect* pClip)
{
    ZASSERT(pBuffer);
    if (c <= 32)        // no visible chars below this
        return;

    if (mCharDescriptors[c].nCharWidth == 0)
    {
        if (!GenerateGlyph(c))
            return;
    }

    ZRect rClip;
    if (pClip)
        rClip = *pClip;
    else
        rClip = pBuffer->GetArea();

    int64_t nDestX = nX;
    int64_t nDestY = nY;

    int64_t nDestStride = pBuffer->GetArea().Width();
    uint32_t* pDest = (pBuffer->GetPixels()) + (nY * nDestStride) + nX;

    int64_t nCharWidth = mCharDescriptors[c].nCharWidth;
    uint8_t nDrawAlpha = nCol >> 24;


    int64_t nScanlineOffset = 0;
    for (tPixelDataList::iterator it = mCharDescriptors[c].pixelData.begin(); it != mCharDescriptors[c].pixelData.end(); it++)
    {
        int64_t nBright = *it;
        it++;
        int64_t nNumPixels = *it;

        if (nBright < 0x0f)
        {
            nScanlineOffset += nNumPixels;
            nDestX += nNumPixels;

            // Past the end of this scanline: advance the destination to the row the offset lands in.
            while (nScanlineOffset >= nCharWidth)
            {
                pDest += nDestStride;
                nNumPixels -= nCharWidth;
                nScanlineOffset -= nCharWidth;
                nDestX -= nCharWidth;
                nDestY++;
            }

            pDest += nNumPixels;
        }
        else
        {
            uint32_t nAlpha = (uint32_t) nBright;
            while (nNumPixels > 0)
            {
                if (rClip.PtInRect(nDestX, nDestY))
                {
                    if (nAlpha > 0xf0 && nDrawAlpha > 0xf0)
                        *pDest = nCol;
                    else
                        *pDest = COL::AlphaBlend_BlendAlpha(nCol, *pDest, nAlpha);
                }

                pDest++;

                nScanlineOffset++;
                nDestX++;
                if (nScanlineOffset >= nCharWidth)
                {
                    nScanlineOffset -= nCharWidth;
                    nDestX -= nCharWidth;
                    nDestY++;
                    pDest += nDestStride - nCharWidth;
                }
                nNumPixels--;
            }
        }
    }
}


inline 
void ZFont::DrawCharGradient(ZBuffer* pBuffer, uint8_t c, std::vector<uint32_t>& gradient, int64_t nX, int64_t nY, ZRect* pClip)
{
    ZASSERT(pBuffer);
    if (c <= 32)        // no visible chars below this
        return;

    if (mCharDescriptors[c].nCharWidth == 0)
    {
        if (!GenerateGlyph(c))
            return;
    }

    ZRect rClip;
    if (pClip)
        rClip = *pClip;
    else
        rClip = pBuffer->GetArea();

    int64_t nDestX = nX;
    int64_t nDestY = nY;

    int64_t nDestStride = pBuffer->GetArea().Width();
    uint32_t* pDest = (pBuffer->GetPixels()) + (nY * nDestStride) + nX;

    int64_t nCharWidth = mCharDescriptors[c].nCharWidth;

    int64_t nScanlineOffset = 0;
    int64_t nScanLine = 0;
    for (tPixelDataList::iterator it = mCharDescriptors[c].pixelData.begin(); it != mCharDescriptors[c].pixelData.end(); it++)
    {
        int64_t nBright = *it;
        it++;
        int64_t nNumPixels = *it;

        if (nBright < 5)
        {
            nScanlineOffset += nNumPixels;
            nDestX += nNumPixels;

            // Past the end of this scanline: advance the destination to the row the offset lands in.
            while (nScanlineOffset >= nCharWidth)
            {
                pDest += nDestStride;
                nNumPixels -= nCharWidth;
                nScanLine++;
                nScanlineOffset -= nCharWidth;
                nDestX -= nCharWidth;
                nDestY++;
            }

            pDest += nNumPixels;
        }
        else
        {
            uint32_t nAlpha = (uint32_t) nBright;
            while (nNumPixels > 0)
            {
                if (rClip.PtInRect(nDestX, nDestY))
                    *pDest = COL::AlphaBlend_BlendAlpha(gradient[nScanLine], *pDest, nAlpha);

                pDest++;

                nScanlineOffset++;
                nDestX++;
                if (nScanlineOffset >= nCharWidth)
                {
                    nScanLine++;
                    nScanlineOffset -= nCharWidth;
                    nDestX -= nCharWidth;
                    nDestY++;
                    pDest += nDestStride - nCharWidth;
                }
                nNumPixels--;
            }
        }
    }
}


ZRect ZFont::StringRect(const std::string& sText)
{
    return ZRect(0, 0, StringWidth(sText), mFontHeight);
}

ZRect ZFont::StringRect(const std::string& sUTF8, int64_t nLineWidth)
{
    const string sText(ToGlyphs(sUTF8));
    int64_t lines = CalculateNumberOfLines(nLineWidth, (uint8_t*)sText.c_str(), sText.length());
    int64_t widest = CalculateWidestLine(nLineWidth, (uint8_t*)sText.c_str(), sText.length());
    return ZRect(0, 0, widest, mFontHeight*lines);
}


// The ink's center of weight, from the string's left edge, for centering a lone number on a badge by eye.
// The box won't do, as a digit's is padded to the widest digit's, and neither will the ink's extents: a 1
// or a 4 has its weight in a stem right of its middle.
double ZFont::InkCenter(const std::string& sUTF8)
{
    const string sText(ToGlyphs(sUTF8));
    double fSum = 0.0;
    double fWeight = 0.0;
    int64_t nX = 0;
    for (size_t i = 0; i < sText.length(); i++)
    {
        const uint8_t c = (uint8_t)sText[i];
        const int64_t nW = CharWidth(c);

        // pixelData is (pen, run) pairs, rows nW wide, wrapping row to row
        const tPixelDataList& data = mCharDescriptors[c].pixelData;
        int64_t nPos = 0;
        for (size_t p = 0; p + 1 < data.size() && nW > 0; p += 2)
        {
            const int64_t nPen = data[p];
            const int64_t nRun = data[p + 1];
            for (int64_t n = 0; nPen > 0 && n < nRun; n++)
            {
                fSum += nPen * (nX + (nPos + n) % nW + 0.5);
                fWeight += nPen;
            }
            nPos += nRun;
        }

        nX += Advance(c, (i + 1 < sText.length()) ? (uint8_t)sText[i + 1] : 0);
    }

    if (fWeight <= 0.0)
        return StringWidth(sUTF8) / 2.0;
    return fSum / fWeight;
}


// The rectangle in rArea where the text should be output. Does not clip; that is up to the caller.
ZRect ZFont::Arrange(ZRect rArea, const std::string& sText, ZGUI::ePosition pos, int64_t h_padding, int64_t v_padding)
{
    ZRect rText(StringRect(sText, rArea.Width()));
    rText.Inflate(h_padding, v_padding);

    return ZGUI::Arrange(rText, rArea, pos, h_padding, v_padding);
}

bool ZFont::DrawTextParagraph( ZBuffer* pBuffer, const string& sUTF8, const ZRect& rAreaToDrawTo, ZGUI::Style* pStyle, ZRect* pClip)
{
    const string sText(ToGlyphs(sUTF8));     // lines are cut by glyph, so convert before measuring

    if (!pStyle)
        pStyle = &gStyleGeneralText;
    ZRect rTextLine(rAreaToDrawTo);
    if (pStyle->pos != ZGUI::C)
        rTextLine.Deflate(pStyle->pad.h, pStyle->pad.v);

    if (rTextLine.bottom <= rTextLine.top || rTextLine.right <= rTextLine.left)
        return false;

    int64_t nLines = 1;
    if (pStyle->wrap)
        nLines = CalculateNumberOfLines(rTextLine.Width(), (uint8_t*)sText.data(), sText.length());

    ZGUI::ePosition lineStyle = ZGUI::LB;

    switch (pStyle->pos)
    {
    case ZGUI::LT:
    case ZGUI::CT:
    case ZGUI::RT:
        rTextLine.top = rAreaToDrawTo.top + pStyle->pad.v;
        break;
    case ZGUI::LC:
    case ZGUI::C:
    case ZGUI::F:
    case ZGUI::RC:
        rTextLine.top = (rAreaToDrawTo.top + rAreaToDrawTo.bottom - (mFontHeight * nLines))/2;
        break;
    case ZGUI::LB:
    case ZGUI::CB:
    case ZGUI::RB:
        rTextLine.top = rAreaToDrawTo.bottom - (mFontHeight * nLines) - pStyle->pad.v;
        break;
    }

    switch (pStyle->pos)
    {
    case ZGUI::CT:
    case ZGUI::C:
    case ZGUI::F:
    case ZGUI::CB:
        lineStyle = ZGUI::CB;
        break;
    case ZGUI::RT:
    case ZGUI::RC:
    case ZGUI::RB:
        lineStyle = ZGUI::RB;
    }

    rTextLine.bottom = rTextLine.top + mFontHeight;

    int64_t nCharsDrawn = 0;
    int64_t nLinesDrawn = 0;

    const char* pChars = sText.data();
    const char* pEnd = pChars + sText.length();

    while (pChars < pEnd && rTextLine.top < rTextLine.bottom && nLinesDrawn < nLines)
    {
        int64_t nLettersToDraw = CalculateWordsThatFitInWidth(rTextLine.Width(), (uint8_t*) pChars, pEnd-pChars);
       
        ZRect rAdjustedLine(Arrange(rTextLine, string(pChars, nLettersToDraw), lineStyle));
        if (rAdjustedLine.bottom > rAreaToDrawTo.top && rAdjustedLine.top < rAreaToDrawTo.bottom)
            DrawText(pBuffer, string(pChars, nLettersToDraw), rAdjustedLine, &pStyle->look, pClip);

        nCharsDrawn += nLettersToDraw;

        rTextLine.Offset(0, mFontHeight);
        pChars += nLettersToDraw;
        nLinesDrawn++;
    }

    return nCharsDrawn == sText.length();
}


int64_t ZFont::CalculateNumberOfLines(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars)
{
    ZASSERT(pChars);

    int64_t nLines = 0;
    uint8_t* pEnd = (uint8_t*) pChars + nNumChars;
    while (pChars < pEnd)
    {
        int64_t nLettersToDraw = CalculateWordsThatFitInWidth(nLineWidth, pChars, pEnd-pChars);
        pChars += nLettersToDraw;
        nLines++;
    }

    return nLines;
}


int64_t ZFont::CalculateLettersThatFitOnLine(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars)
{
    size_t nChars = 0;
    int64_t nWidthSoFar = 0;

    while (nChars < nNumChars)
    {
        uint8_t c = *(pChars + nChars);
        if(c >= 0)
        {
            const uint8_t next = (nChars + 1 < nNumChars) ? *(pChars + nChars + 1) : 0;
            nWidthSoFar += Advance(c, next);
        }

        if (nWidthSoFar > nLineWidth || c == '\n')
        {
            if (nChars == 0)    // at least one, even clipped
                return 1;

            return nChars;
        }

        nChars++;
    }

    return nChars;
}

int64_t ZFont::CalculateWidestLine(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars)
{
    size_t nChars = 0;
    int64_t nWidest = 0;

    while (nChars < nNumChars)
    {
        int64_t nLineChars = CalculateWordsThatFitInWidth(nLineWidth, pChars, nNumChars-nChars);
        int64_t width = StringWidth(pChars, nLineChars);
        nWidest = std::max<int64_t>(nWidest, width);

        nChars += nLineChars;
        pChars += nLineChars;
    }

    return nWidest;
}



// Counts a line break character ('\n') as the end of a line.
int64_t ZFont::CalculateWordsThatFitInWidth(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars)
{
    ZASSERT(pChars);
    ZASSERT(nLineWidth > 0)

    int64_t nNumLettersThatFit = 0;
    uint8_t* pCurChar = (uint8_t*) pChars;
    bool bNextLineFound = false;

    bool bLoop = true;
    while (bLoop)
    {
        while (*pCurChar && *pCurChar != ' ' && (pCurChar - pChars) < (int64_t) nNumChars)
        {
            if (*pCurChar == '\n')
            {
                bNextLineFound = true;
                break;
            }

            pCurChar++;
        }

        if (*pCurChar == ' ')
            pCurChar++;

        if (StringWidth(string((char*)pChars, (pCurChar - pChars))) > nLineWidth)
        {
            if (nNumLettersThatFit > 0)
                return nNumLettersThatFit;

            return CalculateLettersThatFitOnLine(nLineWidth, pChars, nNumChars);
        }

        nNumLettersThatFit = pCurChar - pChars;

        if (bNextLineFound)
        {
            return nNumLettersThatFit + 1;     // past the line break
        }

        if (nNumLettersThatFit == nNumChars || *pCurChar == NULL)
            return nNumChars;
    }

    return nNumChars;
}

void ZFont::BuildGradient(uint32_t nColor1, uint32_t nColor2, std::vector<uint32_t>& gradient)
{
    int64_t height = mFontHeight;
    ZASSERT(height > 1);
    gradient.resize(height);
    if (gradient[0] == nColor1 && gradient[height - 1] == nColor2)
        return;
    gradient[0] = nColor1;
    gradient[mFontHeight - 1] = nColor2;
    for (int64_t i = 1; i < height - 1; i++)
    {
        double fRange = 10.0 * (((double)(i - 1) - (double)(height - 3) / 2.0) / (double)height);
        double fArcTanTransition = 0.5 + (atan(fRange) / 3.0);
        if (fArcTanTransition < -0)
            fArcTanTransition = 0;
        else if (fArcTanTransition > 1.0)
            fArcTanTransition = 1.0;
        int64_t nInverseAlpha = (int64_t)(255.0 * fArcTanTransition);
        int64_t nAlpha = 255 - nInverseAlpha;
        gradient[i] = ARGB(
            (uint8_t)(((ARGB_A(nColor1) * nAlpha + ARGB_A(nColor2) * nInverseAlpha)) >> 8),
            (uint8_t)(((ARGB_R(nColor1) * nAlpha + ARGB_R(nColor2) * nInverseAlpha)) >> 8),
            (uint8_t)(((ARGB_G(nColor1) * nAlpha + ARGB_G(nColor2) * nInverseAlpha)) >> 8),
            (uint8_t)(((ARGB_B(nColor1) * nAlpha + ARGB_B(nColor2) * nInverseAlpha)) >> 8)
        );
    }
}


void ZFont::FindKerning(uint8_t c1, uint8_t c2)
{
    if (mbMetricSpacing)
    {
        // The face's own spacing: c1's right bearing, c2's left bearing and the pair's kern, all
        // fractional, rounded once for the pair. A space carries average bearings in its own width (Init),
        // so pairs with a space add nothing.
        double fGap = 0.0;
        if (c1 != ' ' && c2 != ' ')
            fGap = mfRightBearing[c1] + mfLeftBearing[c2] + mPairKern[c1 * kMaxChars + c2] / (double)RenderScale();

        // Advance() adds 1 + nTracking to this. With the 1 taken off, tracking 0 steps exactly the face's
        // spacing.
        mCharDescriptors[c1].kerningArray[c2] = (int16_t)(std::lround(fGap) - 1);
        return;
    }

    // Digits are not kerned.
    if ((c1 >= '0' && c1 <= '9') || 
        (c2 >= '0' && c2 <= '9') || 
        c1 == '_' || c2 == '_' || 
        c1 == '\'' || c2 == '\'' ||
        c1 == ' ' || c2 == ' '
        )
    {
        mCharDescriptors[c1].kerningArray[c2] = 0;
        return;
    }

    std::vector<int> C1rightmostPixel;
    std::vector<int> C2leftmostPixel;

    int64_t height = mFontHeight;
    C1rightmostPixel.resize(height);
    C2leftmostPixel.resize(height);


    // Rightmost pixel of c1 on each scanline
    int64_t nCharWidth = mCharDescriptors[c1].nCharWidth;
   
    int64_t nScanlineOffset = 0;
    int64_t nScanline = 0;
    for (tPixelDataList::iterator it = mCharDescriptors[c1].pixelData.begin(); it != mCharDescriptors[c1].pixelData.end(); it++)
    {
        int64_t nBright = *it;
        it++;
        int64_t nNumPixels = *it;

        if (nBright < 5 && nScanline < height)
        {
            nScanlineOffset += nNumPixels;

            // Past the end of this scanline: on to the row the offset lands in.
            while (nScanlineOffset >= nCharWidth)
            {
                nNumPixels -= nCharWidth;
                nScanlineOffset -= nCharWidth;
                nScanline++;
            }
        }
        else
        {
            while (nNumPixels > 0 && nScanline < height)
            {
                nScanlineOffset++;
                C1rightmostPixel[nScanline] = (int32_t) nScanlineOffset;
                if (nScanlineOffset >= nCharWidth)
                {
                    nScanlineOffset -= nCharWidth;
                    nScanline++;
                }
                nNumPixels--;
            }
        }
    }



    // Leftmost pixel of c2 on each scanline
    nCharWidth = mCharDescriptors[c2].nCharWidth;

    nScanlineOffset = 0;
    nScanline = 0;
    for (tPixelDataList::iterator it = mCharDescriptors[c2].pixelData.begin(); it != mCharDescriptors[c2].pixelData.end(); it++)
    {
        int64_t nBright = *it;
        it++;
        int64_t nNumPixels = *it;

        if (nBright < 5 && nScanline < height)
        {
            nScanlineOffset += nNumPixels;

            // Past the end of this scanline: on to the row the offset lands in.
            while (nScanlineOffset >= nCharWidth)
            {
                nNumPixels -= nCharWidth;
                nScanlineOffset -= nCharWidth;
                nScanline++;
            }
        }
        else
        {
            while (nNumPixels > 0 && nScanline < height)
            {
                nScanlineOffset++;
                if (C2leftmostPixel[nScanline] == 0)                // the first colored pixel of a scanline is its leftmost
                    C2leftmostPixel[nScanline] = (int32_t) nScanlineOffset;

                if (nScanlineOffset >= nCharWidth)
                {
                    nScanlineOffset -= nCharWidth;
                    nScanline++;
                }
                nNumPixels--;
            }
        }
    }






    // Each c2 scanline is measured against c1's scanline and the ones directly above and below it, so a
    // diagonal near-miss counts too. Row against row only, ".j" would close up until the period sat on the
    // j's hook, which starts one row below the stem.
    const int kNeighborRows = 1;

    // Starts at the tightest possible and only ever loosens. A pair with no rows in common ("-.") would
    // keep that start value and draw c2 on top of c1, so those get no kerning at all.
    bool bCompared = false;
    int nAvailableKern = -mCharDescriptors[c1].nCharWidth;
    for (int i = 0; i < height; i++)
    {
        if (C2leftmostPixel[i] == 0)
            continue;

        for (int j = std::max(0, i - kNeighborRows); j <= std::min((int)height - 1, i + kNeighborRows); j++)
        {
            if (C1rightmostPixel[j] > 0)      // only scanlines where both chars have data
            {
                bCompared = true;
                int nC1RightGap = mCharDescriptors[c1].nCharWidth - C1rightmostPixel[j];
                int nC2LeftGap = C2leftmostPixel[i];

                if (-(nC1RightGap + nC2LeftGap) > nAvailableKern)
                    nAvailableKern = -(nC1RightGap + nC2LeftGap);
            }
        }
    }

    mCharDescriptors[c1].kerningArray[c2] = bCompared ? nAvailableKern : 0;
}


//////////////////////////////////////////////////////////////////////////////////////////
// Glyph generation, shared by both backends
//////////////////////////////////////////////////////////////////////////////////////////

bool ZFont::Init(const ZFontParams& params)
{
    if (mbInitted)
    {
        ZDEBUG_OUT("Font already initted. Cannot be re-initted\n");
        return false;
    }

    if (params.sFacename.empty())
        return false;

    if (params.Height() < 4)
        return false;


    mFontParams = params;
    mFontHeight = params.Height();
    mExtractBuffer.Init(mFontHeight * 3, mFontHeight);

    int64_t nStart = gTimer.GetUSSinceEpoch();
    if (!InitFace())
        return false;

    FindPhaseY();
    FindWidestCharacterWidth();

    int64_t nEnd = gTimer.GetUSSinceEpoch();
    ZDEBUG_OUT("Pregeneration took ", nEnd - nStart, "us\n");

    mbInitted = true;

    return true;
}

// Coverage of an unhinted outline reads lighter than hinted text at the same size: half a power curve puts
// the weight back, and half a smoothstep pushes partial edge pixels toward solid or empty so edges read
// firm.
static const uint8_t* CoverageCurve()
{
    static uint8_t curveTable[256];
    static std::once_flag curveOnce;
    std::call_once(curveOnce, []
        {
            for (int i = 0; i < 256; i++)
            {
                const double f = i / 255.0;
                const double fSmooth = f * f * (3.0 - 2.0 * f);
                const double fMixed = 0.5 * pow(f, kCoverageGamma) + 0.5 * fSmooth;
                curveTable[i] = (uint8_t)std::lround(255.0 * pow(fMixed, kCoverageCurveGamma));
            }
        });
    return curveTable;
}

// A trace of coverage doesn't read as ink, but anything non-white widens the ink box that spacing is
// measured from, and at small sizes the letters are then visibly far apart.
static inline uint32_t SmallTextCoverage(uint32_t nCoverage)
{
    return (nCoverage < kMinCoverage) ? 0 : CoverageCurve()[nCoverage];
}

bool ZFont::FindCharExtents(ZRect& rOutExtents)
{
    ZRect rExtents(mExtractBuffer.GetArea());

    bool bFoundBottom = false;
    bool bFoundRight = false;
    bool bFoundLeft = false;

    for (int64_t y = mExtractBuffer.GetArea().bottom - 1; y >= 0; y--)
    {
        for (int64_t x = 0; x < mExtractBuffer.GetArea().right; x++)
        {
            if (mExtractBuffer.GetPixel(x, y) != 0xFFFFFFFF)
            {
                rExtents.bottom = y;
                // ends both loops
                y = -1;
                x = rExtents.right;
                bFoundBottom = true;
            }
        }
    }

    for (int64_t x = mExtractBuffer.GetArea().right - 1; x >= 0; x--)
    {
        for (int64_t y = 0; y < mExtractBuffer.GetArea().bottom; y++)
        {
            if (mExtractBuffer.GetPixel(x, y) != 0xFFFFFFFF)
            {
                rExtents.right = x;
                // ends both loops
                y = rExtents.bottom;
                x = -1;
                bFoundRight = true;
            }
        }
    }

    for (int64_t x = 0; x < mExtractBuffer.GetArea().right; x++)
    {
        for (int64_t y = 0; y < mExtractBuffer.GetArea().bottom; y++)
        {
            if (mExtractBuffer.GetPixel(x, y) != 0xFFFFFFFF)
            {
                rExtents.left = x;
                // ends both loops
                y = rExtents.bottom;
                x = rExtents.right;
                bFoundLeft = true;
            }
        }
    }

    rExtents.bottom++;

    rOutExtents = rExtents;
    return bFoundLeft && bFoundRight && bFoundBottom;
}

int64_t ZFont::ExtractBufferSharpness(int64_t* pInkWidth)
{
    // Sum of squared coverage. A stem split 50/50 across two columns scores half what the same
    // stem on one column does, so the highest score is the phase that lands most ink on whole pixels.
    int64_t nSum = 0;
    int64_t nLeft = INT64_MAX;
    int64_t nRight = -1;
    const int64_t nW = mExtractBuffer.GetArea().Width();
    const int64_t nH = mExtractBuffer.GetArea().Height();
    const uint32_t* pPixel = mExtractBuffer.mpPixels;
    for (int64_t y = 0; y < nH; y++)
    {
        for (int64_t x = 0; x < nW; x++)
        {
            const int64_t nCoverage = 255 - (*pPixel++ & 0xff);
            if (nCoverage > 0)
            {
                nSum += nCoverage * nCoverage;
                nLeft = std::min(nLeft, x);
                nRight = std::max(nRight, x);
            }
        }
    }

    if (pInkWidth)
        *pInkWidth = (nRight >= 0) ? nRight - nLeft + 1 : 0;
    return nSum;
}

void ZFont::FindPhaseY()
{
    // One vertical phase for the whole font, so every glyph keeps the same baseline: the one that
    // lands the baseline, x-height and cap height of a few plain letters most squarely on pixels.
    mnPhaseY = 0;
    if (RenderScale() != kSupersampleScale)
        return;

    int64_t nBest = -1;
    for (int64_t nPhase = 0; nPhase < kSupersampleScale; nPhase++)
    {
        int64_t nSum = 0;
        for (uint8_t c : { 'x', 'n', 'o', 'e', 'H', 'l', 'T' })
        {
            RasterizeGlyph(c, 0, nPhase);
            nSum += ExtractBufferSharpness();
        }
        if (nSum > nBest)
        {
            nBest = nSum;
            mnPhaseY = nPhase;
        }
    }
}

bool ZFont::ExtractChar(uint8_t c, double fOriginX)
{
    if (c <= 0)
        return false;


    ZRect rExtents;
    if (!FindCharExtents(rExtents))
    {
        return false;
    }

    if (rExtents.right - rExtents.left > mnWidestCharacterWidth)
    {
        mnWidestCharacterWidth = (int32_t) (rExtents.right - rExtents.left);

        // A character wider than the fixed width widens it.
        if (mFontParams.nFixedWidth > 0 && mFontParams.nFixedWidth < mnWidestCharacterWidth)
            mFontParams.nFixedWidth = mnWidestCharacterWidth;
    }

    if (mFontParams.nFixedWidth > 0 && rExtents.Width() > 0)
    {
        int64_t nCharWidth = rExtents.right - rExtents.left;
        int64_t nPadding = (mnWidestCharacterWidth - nCharWidth) / 2;

        rExtents.left -= nPadding;
        rExtents.right = rExtents.left + mnWidestCharacterWidth;
        ZASSERT(rExtents.left >= 0 && rExtents.right <= mExtractBuffer.GetArea().right);
    }
    else if (c >= '0' && c <= '9')  // numbers use a fixed width, their own widest digit's
    {
        if ((rExtents.right - rExtents.left) > mnWidestNumberWidth)
        {
            mnWidestNumberWidth = (int32_t)(rExtents.right - rExtents.left);
        }

        int64_t nNumWidth = rExtents.right - rExtents.left;
        int64_t nPadding = (mnWidestNumberWidth - nNumWidth) / 2;

        rExtents.left -= nPadding;
        rExtents.right = rExtents.left + mnWidestNumberWidth;
        ZASSERT(rExtents.left >= 0 && rExtents.right <= mExtractBuffer.GetArea().right);
    }


    mCharDescriptors[c].nCharWidth = (uint16_t) (rExtents.right - rExtents.left + 1);

    // Where the stored box sits against the glyph's own origin and advance, for metric spacing
    // (FindKerning). Taken from the box as stored, after snapping and the digit/fixed-width padding, so the
    // gap makes up exactly what the box left out.
    const double fAdvance = GlyphAdvance(c);
    if (fAdvance >= 0.0)
    {
        mfLeftBearing[c] = (float)(rExtents.left - fOriginX);
        mfRightBearing[c] = (float)(fOriginX + fAdvance - (rExtents.right + 1));
    }

    uint8_t nPen = 0;
    uint8_t nOffset = 0;

    for (int64_t y = 0; y < rExtents.bottom; y++)
    {
        for (int64_t x = rExtents.left; x <= rExtents.right; x++)
        {
            uint32_t nCol = mExtractBuffer.GetPixel(x, y);

            // The average of the three channels. Under ClearType each is one subpixel stripe's coverage, so
            // the average is the pixel's; blue alone samples the glyph a third of a pixel to the right.
            // Under grayscale AA the three are equal.
            uint8_t nBright = (uint8_t)(255 - ((((nCol & 0x00ff0000) >> 16) + ((nCol & 0x0000ff00) >> 8) + (nCol & 0x000000ff)) / 3));


            if (nPen != nBright)
            {
                mCharDescriptors[c].pixelData.push_back(nPen);
                mCharDescriptors[c].pixelData.push_back(nOffset);
                nOffset = 0;
                nPen = nBright;
            }

            nOffset++;

            // The offset can overrun (a 30 point Futura 'm' does). At the maximum, write out the current
            // pen and keep counting.
            if (nOffset == 255)
            {
                mCharDescriptors[c].pixelData.push_back(nPen);
                mCharDescriptors[c].pixelData.push_back(nOffset);
                nOffset = 0;
            }
        }
    }

    if (nPen != 0)
    {
        mCharDescriptors[c].pixelData.push_back(nPen);
        mCharDescriptors[c].pixelData.push_back(nOffset);
    }

    return true;
}


void ZFont::FindWidestCharacterWidth()
{
    std::list<uint8_t> charsToTest = { 'W', 'M', '@', '_', '0', '2', '6', '7'};

    for (auto c : charsToTest)
    {
        GenerateGlyph(c);

        // A new widest char changes the width of every glyph already made, so this one is made again.
        mCharDescriptors[c].nCharWidth = 0;
        mCharDescriptors[c].pixelData.clear();
    }
}

int64_t ZFont::GlyphOriginX(int64_t nPhaseX) const
{
    // A glyph's height in from the left of the scratch area, so a left overhang (italics, 'j') has
    // room; nPhaseX is in scaled pixels.
    return mFontHeight * RenderScale() + nPhaseX;
}

int64_t ZFont::RenderScale() const
{
    if (mFontHeight < kSupersampleBelowHeight)
        return kSupersampleScale;
#ifdef ZFONT_GDI
    if (mFontHeight > kDoubleSizeAboveHeight)
        return 2;
#endif
    return 1;
}

bool ZFont::GenerateGlyph(uint8_t c)
{
    if (c < 32)
        return true;

    const std::lock_guard<std::mutex> lock(mGenerateGlyph);

    if (mCharDescriptors[c].nCharWidth > 0)
        return true;


    if (c == ' ')
    {
        mCharDescriptors[c].nCharWidth = (uint16_t)mnSpaceWidth;
        return true;
    }

    if (RenderScale() == kSupersampleScale)
    {
        // Each glyph tries every horizontal phase and keeps the one whose stems land most squarely on pixel
        // columns. Narrowest ink comes first: spacing is measured from the ink box, and a phase that leaves
        // a faint column at one edge sets that letter a pixel apart from its neighbor. Sharpest only breaks
        // ties.
        const size_t nPixels = (size_t)(mExtractBuffer.GetArea().Width() * mExtractBuffer.GetArea().Height());
        std::vector<uint32_t> bestPixels(nPixels);
        int64_t nBest = -1;
        int64_t nBestWidth = INT64_MAX;
        int64_t nBestPhase = 0;
        for (int64_t nPhase = 0; nPhase < kSupersampleScale; nPhase++)
        {
            RasterizeGlyph(c, nPhase, mnPhaseY);
            int64_t nInkWidth = 0;
            const int64_t nSharpness = ExtractBufferSharpness(&nInkWidth);
            if (nInkWidth < nBestWidth || (nInkWidth == nBestWidth && nSharpness > nBest))
            {
                nBest = nSharpness;
                nBestWidth = nInkWidth;
                nBestPhase = nPhase;
                memcpy(bestPixels.data(), mExtractBuffer.mpPixels, nPixels * sizeof(uint32_t));
            }
        }
        memcpy(mExtractBuffer.mpPixels, bestPixels.data(), nPixels * sizeof(uint32_t));
        ExtractChar(c, GlyphOriginX(nBestPhase) / (double)kSupersampleScale);
    }
    else
    {
        RasterizeGlyph(c, 0, 0);
        ExtractChar(c, GlyphOriginX(0) / (double)RenderScale());
    }

    return true;
}


#ifdef ZFONT_GDI

//////////////////////////////////////////////////////////////////////////////////////////
// GDI backend
//////////////////////////////////////////////////////////////////////////////////////////

std::vector<string> gWindowsFontFacenames;

bool ZFont::InitFace()
{
    const int64_t nScale = RenderScale();

    rGDIScratchArea.Set(0, 0, mExtractBuffer.GetArea().right * nScale, mExtractBuffer.GetArea().bottom * nScale);

    mDIBInfo.bmiHeader.biBitCount = 32;
    mDIBInfo.bmiHeader.biClrImportant = 0;
    mDIBInfo.bmiHeader.biClrUsed = 0;
    mDIBInfo.bmiHeader.biCompression = 0;
    mDIBInfo.bmiHeader.biWidth = (LONG)rGDIScratchArea.right;
    mDIBInfo.bmiHeader.biHeight = (LONG) -rGDIScratchArea.bottom;
    mDIBInfo.bmiHeader.biPlanes = 1;
    mDIBInfo.bmiHeader.biSize = 40;
    mDIBInfo.bmiHeader.biSizeImage = (DWORD)rGDIScratchArea.right * (DWORD)rGDIScratchArea.bottom * 4;
    mDIBInfo.bmiHeader.biXPelsPerMeter = 2835;
    mDIBInfo.bmiHeader.biYPelsPerMeter = 2835;
    mDIBInfo.bmiColors[0].rgbBlue = 0;
    mDIBInfo.bmiColors[0].rgbGreen = 0;
    mDIBInfo.bmiColors[0].rgbRed = 0;
    mDIBInfo.bmiColors[0].rgbReserved = 0;

    DWORD pitch = DEFAULT_PITCH;
    if (mFontParams.nFixedWidth > 0 || mFontParams.bSymbolic)
    {
        pitch = FIXED_PITCH;
        mbEnableKerning = false;
    }

    DWORD nCharSet = ANSI_CHARSET;
    if (mFontParams.sFacename.find("Wingdings") != string::npos)
        nCharSet = SYMBOL_CHARSET;

    mWinHDC = GetDC(ghWnd);
    assert(mpBits == nullptr);
    mhWinTargetBitmap = CreateDIBSection(mWinHDC, &mDIBInfo, DIB_RGB_COLORS, (void**)&mpBits, NULL, 0);

    if (mpBits == nullptr)
    {
        HRESULT hr = GetLastError();
        cout << "hr: " << hr << "\n";
    }


    const int createFontHeight = (int)(mFontHeight * nScale);

    mhWinTargetDC = CreateCompatibleDC(mWinHDC);
    mhWinFont = CreateFontA(
        (int)createFontHeight,
        0,                      /*nWidth*/
        0,                      /*nEscapement*/
        0,                      /*nOrientation*/
        (int) mFontParams.nWeight,
        mFontParams.bItalic,
        0,
        0,
        nCharSet,           /*nCharSet*/
        // Not OUT_DEVICE_PRECIS, which asks the font mapper to prefer a device font when several share a
        // name, so a normal proportional face can come back as a raster font. It matters most when the face
        // doesn't exist and the mapper is free to substitute.
        OUT_TT_PRECIS,          /*nOutPrecision*/
        OUT_DEFAULT_PRECIS,     /*nClipPrecision*/
        // Supersampled small text is ANTIALIASED_QUALITY: at four times the size no gasp range asks for
        // 1-bit glyphs, and the box filter in RasterizeGlyph does the smoothing. At size it is
        // CLEARTYPE_QUALITY, as grayscale smooths less than it should there; ExtractChar averages its
        // channels.
        mFontHeight < kSupersampleBelowHeight ? ANTIALIASED_QUALITY : CLEARTYPE_QUALITY,  /*nQuality*/
        pitch,          /*nPitchAndFamily*/
        mFontParams.sFacename.c_str());


    SelectObject(mhWinTargetDC, mhWinTargetBitmap);


    SelectFont(mhWinTargetDC, mhWinFont);
    GetTextMetricsA(mhWinTargetDC, &mWinTextMetrics);

    // Words are laid out ink box to ink box, so a space has to stand in for the face's space and the side
    // bearings either side of it that the ink boxes leave out. Lowercase is what most words start and end
    // with.
    mnSpaceWidth = mFontHeight / 4;
    ABC spaceABC;
    ABC lowerABC[26];
    if (GetCharABCWidthsA(mhWinTargetDC, ' ', ' ', &spaceABC) && GetCharABCWidthsA(mhWinTargetDC, 'a', 'z', lowerABC))
    {
        int64_t nBearings = 0;
        for (const ABC& abc : lowerABC)
            nBearings += abc.abcA + abc.abcC;

        const double fSpace = (spaceABC.abcA + (double)spaceABC.abcB + spaceABC.abcC) + nBearings / 26.0;
        mnSpaceWidth = std::max<int64_t>(1, std::llround(fSpace / nScale));
    }

    RetrieveKerningPairs();

    // A monospace face is never kerned: FindKerning would pull its letters together like a proportional
    // one's. The pairs are zeroed, not just switched off, as mbEnableKerning isn't in the .zfont cache.
    // TMPF_FIXED_PITCH is set for VARIABLE pitch: the name is backwards.
    if (!(mWinTextMetrics.tmPitchAndFamily & TMPF_FIXED_PITCH))
    {
        mbEnableKerning = false;
        mbMetricSpacing = false;
        for (int first = 0; first < kMaxChars; first++)
            for (int second = 0; second < kMaxChars; second++)
                mCharDescriptors[first].kerningArray[second] = 0;
    }

    // A fixed-width request steps at least the face's own pitch. Any nFixedWidth > 0 asks for fixed
    // width; otherwise the pitch only comes from the widest ink found (ExtractChar), which leaves no
    // room between the widest glyphs. For a monospace face tmAveCharWidth is its advance.
    if (mFontParams.nFixedWidth > 0)
    {
        const int64_t nPitch = mWinTextMetrics.tmAveCharWidth / nScale;

        if (nPitch > mFontParams.nFixedWidth)
            mFontParams.nFixedWidth = nPitch;
    }

    return true;
}

void ZFont::RasterizeGlyph(uint8_t c, int64_t nPhaseX, int64_t nPhaseY)
{
    const int64_t nScale = RenderScale();

    // Left-aligned, so the pen origin is exactly r.left, which ExtractChar measures the bearings from. A
    // vertical phase moves up, into the internal leading, so descenders can't be cut off at the bottom of
    // the scratch area.
    RECT r;
    r.left = (LONG)GlyphOriginX(nPhaseX);
    r.top = (LONG)-nPhaseY;
    r.right = (LONG)rGDIScratchArea.right;
    r.bottom = (LONG)(rGDIScratchArea.bottom - nPhaseY);

    SetBkMode(mhWinTargetDC, TRANSPARENT);
    BitBlt(mhWinTargetDC, 0, 0, (int)rGDIScratchArea.Width(), (int)rGDIScratchArea.Height(), NULL, 0, 0, WHITENESS);

    SelectFont(mhWinTargetDC, mhWinFont);
    // DT_NOPREFIX: without it GDI treats '&' as a mnemonic marker and draws nothing for it.
    // DT_NOCLIP: otherwise whatever hangs left of the pen origin (script and italic tails, 'j') is cut off.
    const wchar_t wc = GlyphChar(c);
    ::DrawTextW(mhWinTargetDC, &wc, 1, &r, DT_TOP | DT_LEFT | DT_NOPREFIX | DT_NOCLIP);

    if (nScale > 1)
    {
        // Box filter: each output pixel is the mean of its nScale x nScale block, over R, G and B
        // for the same reason as in ExtractChar. Supersampled small text then goes through the
        // coverage curve.
        const bool bCurve = mFontHeight < kSupersampleBelowHeight;

        const uint32_t* pSrc = (uint32_t*)mpBits;
        const int64_t nSrcStride = rGDIScratchArea.Width();
        const int64_t nDivisor = 3 * nScale * nScale;
        uint32_t* pDest = mExtractBuffer.mpPixels;
        for (int64_t y = 0; y < mExtractBuffer.GetArea().Height(); y++)
        {
            for (int64_t x = 0; x < mExtractBuffer.GetArea().Width(); x++)
            {
                int64_t nTotal = 0;
                for (int64_t j = 0; j < nScale; j++)
                {
                    const uint32_t* pRow = pSrc + (y * nScale + j) * nSrcStride + x * nScale;
                    for (int64_t i = 0; i < nScale; i++)
                        nTotal += ((pRow[i] >> 16) & 0xff) + ((pRow[i] >> 8) & 0xff) + (pRow[i] & 0xff);
                }

                uint32_t nCoverage = 255 - (uint32_t)(nTotal / nDivisor);
                if (bCurve)
                    nCoverage = SmallTextCoverage(nCoverage);

                const uint32_t nGray = 255 - nCoverage;
                *pDest++ = (0xff000000 | (nGray << 16) | (nGray << 8) | nGray);
            }
        }
    }
    else
    {
        memcpy(mExtractBuffer.mpPixels, mpBits, mExtractBuffer.GetArea().Width() * mExtractBuffer.GetArea().Height() * 4);
    }
}

double ZFont::GlyphAdvance(uint8_t c)
{
    ABC abc;
    if (!GetCharABCWidthsW(mhWinTargetDC, GlyphChar(c), GlyphChar(c), &abc))
        return -1.0;
    return (abc.abcA + (double)abc.abcB + abc.abcC) / RenderScale();
}

bool ZFont::RetrieveKerningPairs()
{
    if (mFontParams.nFixedWidth > 0)
        return false;

    SelectFont(mhWinTargetDC, mhWinFont);
    SetMapMode(mhWinTargetDC, MM_TEXT);
    // W, so the pairs come back as Unicode and are mapped to glyphs the same way text is.
    DWORD nPairs = GetKerningPairsW(mhWinTargetDC, 0, 0);   // how many pairs required?
    if (nPairs == 0)
        return false;

    std::vector<KERNINGPAIR> pairs(nPairs);
    nPairs = GetKerningPairsW(mhWinTargetDC, nPairs, pairs.data());

    // Kept raw, in the units of the font GDI was given (RenderScale() times the stored size), and only
    // turned into a gap per pair once both glyphs' bearings are known (FindKerning): a kern pair is
    // measured between advances, not ink boxes.
    mbMetricSpacing = true;
    mPairKern.assign(kMaxChars * kMaxChars, 0);
    for (int64_t i = 0; i < nPairs; i++)
    {
        const uint8_t cFirst = GlyphFor(pairs[i].wFirst);
        const uint8_t cSecond = GlyphFor(pairs[i].wSecond);
        if (cFirst > 0 && cSecond > 0 && GlyphChar(cFirst) == pairs[i].wFirst && GlyphChar(cSecond) == pairs[i].wSecond)
            mPairKern[cFirst * kMaxChars + cSecond] = (int16_t)pairs[i].iKernAmount;
    }

    return true;
}


int CALLBACK EnumFontFamProc(const LOGFONT* lpelfe, const TEXTMETRIC* lpntme, DWORD FontType, LPARAM lParam)
{
    gWindowsFontFacenames.push_back(string(lpelfe->lfFaceName) + "\0");
    return 1;
}

#else

// stb_truetype backend (ZTrueType): reads the installed font files itself.

namespace
{
    // A face is loaded once and shared by every size of it, along with its kerning pairs for the
    // 1252 glyph set in font units, which are the same at every size.
    struct LoadedFace
    {
        std::shared_ptr<ZTrueType::Face>    pFace;
        std::vector<int16_t>                pairKern;   // kMaxChars x kMaxChars, font units
    };

    ZTrueType::FaceIndex& InstalledFaces()
    {
        static ZTrueType::FaceIndex index;
        static std::once_flag scanOnce;
        std::call_once(scanOnce, []
            {
                const uint64_t nStart = gTimer.GetUSSinceEpoch();
                const size_t nFaces = index.Scan();
                ZDEBUG_OUT("Indexed %d font faces in %dms\n", (int)nFaces, (int)((gTimer.GetUSSinceEpoch() - nStart) / 1000));
            });
        return index;
    }

    const LoadedFace* LoadFace(const ZTrueType::FaceInfo& info)
    {
        static std::mutex faceMutex;
        static std::map<std::pair<std::string, int>, LoadedFace> faces;

        const std::lock_guard<std::mutex> lock(faceMutex);
        const auto key = std::make_pair(info.path.string(), info.nIndex);
        if (auto it = faces.find(key); it != faces.end())
            return &it->second;

        LoadedFace loaded;
        loaded.pFace = std::make_shared<ZTrueType::Face>();
        if (!loaded.pFace->Load(info.path, info.nIndex))
            return nullptr;

        std::vector<uint32_t> codepoints(kMaxChars);
        for (int c = 0; c < kMaxChars; c++)
            codepoints[c] = (c < 32) ? 0 : (uint32_t)ZFont::GlyphChar((uint8_t)c);
        loaded.pairKern = loaded.pFace->KerningMatrix(codepoints);

        return &(faces[key] = std::move(loaded));
    }
}

bool ZFont::InitFace()
{
    ZTrueType::FaceInfo info;
    if (!InstalledFaces().Find(mFontParams.sFacename, (int)mFontParams.nWeight, mFontParams.bItalic, info))
    {
        ZERROR("No font installed to stand in for \"%s\"", mFontParams.sFacename.c_str());
        return false;
    }

    const LoadedFace* pLoaded = LoadFace(info);
    if (!pLoaded)
    {
        ZERROR("Failed to load font \"%s\"", info.path.string().c_str());
        return false;
    }

    mpFace = pLoaded->pFace;
    const ZTrueType::Face& face = *mpFace;
    mfScale = face.ScaleForCellHeight((float)mFontHeight);
    mfBaseline = face.CellAscent((float)mFontHeight);

    // Asked for bold and given a lighter face: smeared sideways, about what GDI does.
    mfEmbolden = 0.0f;
    if (mFontParams.nWeight >= 600 && info.nWeight < 600)
        mfEmbolden = std::max(1.0f, mFontHeight / 24.0f);

    if (mFontParams.nFixedWidth > 0 || mFontParams.bSymbolic)
        mbEnableKerning = false;

    // The same average space as the GDI InitFace.
    double fBearings = 0.0;
    for (uint32_t c = 'a'; c <= 'z'; c++)
    {
        int x0, y0, x1, y1;
        if (face.InkBox(c, x0, y0, x1, y1))
            fBearings += x0 + (face.Advance(c) - x1);
    }
    const double fSpace = (face.Advance(' ') + fBearings / 26.0) * mfScale + mfEmbolden;
    mnSpaceWidth = std::max<int64_t>(1, std::llround(fSpace));

    // Spaced by the face's own bearings and pairs, kern table or GPOS, never the auto-kerner: with exact
    // outline metrics there is no reason to guess from the ink. The pairs are in scaled px like GDI's
    // (FindKerning divides by RenderScale).
    if (mFontParams.nFixedWidth == 0)
    {
        mbMetricSpacing = true;
        mPairKern.resize(kMaxChars * kMaxChars);
        const float fToScaled = mfScale * RenderScale();
        for (size_t i = 0; i < mPairKern.size(); i++)
            mPairKern[i] = (int16_t)std::lround(pLoaded->pairKern[i] * fToScaled);
    }

    // A monospace face is never kerned (see the GDI InitFace for why the pairs are zeroed).
    if (face.IsMonospace())
    {
        mbEnableKerning = false;
        mbMetricSpacing = false;
        for (int first = 0; first < kMaxChars; first++)
            for (int second = 0; second < kMaxChars; second++)
                mCharDescriptors[first].kerningArray[second] = 0;
    }

    // A fixed-width request steps at least the face's own pitch.
    if (mFontParams.nFixedWidth > 0)
    {
        const int nUnits = face.IsMonospace() || face.AverageCharWidth() <= 0 ? face.Advance('x') : face.AverageCharWidth();
        const int64_t nPitch = (int64_t)(nUnits * mfScale);
        if (nPitch > mFontParams.nFixedWidth)
            mFontParams.nFixedWidth = nPitch;
    }

    return true;
}

void ZFont::RasterizeGlyph(uint8_t c, int64_t nPhaseX, int64_t nPhaseY)
{
    // stb positions an outline to a fraction of a pixel, so rather than draw large and box down as
    // GDI has to, a phase is drawn at output size, shifted by phase / RenderScale.
    const int64_t nW = mExtractBuffer.GetArea().Width();
    const int64_t nH = mExtractBuffer.GetArea().Height();
    const float fScale = (float)RenderScale();
    const float fOriginX = GlyphOriginX(nPhaseX) / fScale;
    const float fBaseline = mfBaseline - nPhaseY / fScale;     // up, as in GDI's RasterizeGlyph
    const uint32_t nCodepoint = (uint32_t)GlyphChar(c);

    mCoverage.assign((size_t)(nW * nH), 0);
    mpFace->Render(nCodepoint, mfScale, fOriginX, fBaseline, mCoverage.data(), (int)nW, (int)nH, (int)nW);
    if (mfEmbolden > 0.0f)
    {
        const int nSteps = (int)ceilf(mfEmbolden * 2.0f);    // half a pixel apart, so the smear has no gaps
        for (int i = 1; i <= nSteps; i++)
            mpFace->Render(nCodepoint, mfScale, fOriginX + mfEmbolden * i / nSteps, fBaseline, mCoverage.data(), (int)nW, (int)nH, (int)nW);
    }

    const bool bCurve = mFontHeight < kSupersampleBelowHeight;
    const uint8_t* pSrc = mCoverage.data();
    uint32_t* pDest = mExtractBuffer.mpPixels;
    for (size_t i = 0; i < mCoverage.size(); i++)
    {
        const uint32_t nCoverage = bCurve ? SmallTextCoverage(pSrc[i]) : pSrc[i];
        const uint32_t nGray = 255 - nCoverage;
        pDest[i] = (0xff000000 | (nGray << 16) | (nGray << 8) | nGray);
    }
}

double ZFont::GlyphAdvance(uint8_t c)
{
    return mpFace->Advance((uint32_t)GlyphChar(c)) * mfScale + mfEmbolden;
}

#endif // ZFONT_GDI


ZFontSystem::ZFontSystem()
{
    mbCachingEnabled = true;
}

ZFontSystem::~ZFontSystem()
{
    Shutdown();
}

bool ZFontSystem::Init()
{
#ifdef ZFONT_GDI
    gWindowsFontFacenames.clear();
    EnumFontFamilies(GetDC(ghWnd), 0, EnumFontFamProc, 0);

    ::sort(gWindowsFontFacenames.begin(), gWindowsFontFacenames.end());
#endif

    return true;
}

void ZFontSystem::Shutdown()
{
#ifdef ZFONT_GDI
    gWindowsFontFacenames.clear();
#endif
    mHeightToFontMap.clear();
}

bool ZFontSystem::SetDefaultFont(const ZFontParams& params)
{
    mpDefault = CreateFont(params);
    return true;
}

std::vector<string> ZFontSystem::Facenames()
{
    std::vector<string> names;
#ifdef ZFONT_GDI
    const std::lock_guard<std::recursive_mutex> lock(mFontMapMutex);
    if (gWindowsFontFacenames.empty())
        Init();
    for (const string& sName : gWindowsFontFacenames)
    {
        if (sName[0] != '@')     // the same face again, turned for vertical text
            names.push_back(sName.c_str());
    }
    names.erase(std::unique(names.begin(), names.end()), names.end());
#else
    names = InstalledFaces().Families();
#endif
    return names;
}

size_t ZFontSystem::GetFontCount()
{
    size_t count = 0;
    for (auto& sizeMap : mHeightToFontMap)
        count += sizeMap.second.size();
    return count;
}

bool ZFontSystem::SetCacheFolder(const std::string& sFolderPath)
{
    std::error_code ec;
    if (!std::filesystem::exists(sFolderPath, ec))
    {
        return false;
    }

    msCacheFolder = sFolderPath;
    return true;
}

bool ZFontSystem::IsCached(const ZFontParams& params)
{
    if (msCacheFolder.empty())
        return false;

    std::error_code ec;
    return std::filesystem::exists(FontCacheFilename(params), ec);
}

string ZFontSystem::FontCacheFilename(const ZFontParams& params)
{
    std::filesystem::path cachePath(msCacheFolder);

    string sFilename;
    Sprintf(sFilename, "%s_%d_%d_%d", params.sFacename.c_str(), params.Height(), params.nWeight, params.nTracking);
    if (params.bItalic)
        sFilename += "_i";
    if (params.nFixedWidth > 0)
        sFilename += "_f";
#ifndef ZFONT_GDI
    sFilename += "_stb";     // rendered differently from the GDI fonts, so not interchangeable
#endif
    sFilename += ".zfont";

    cachePath.append(sFilename);

    return cachePath.string();
}


tZFontPtr ZFontSystem::LoadFont(const string& sFilename)
{
    tZFontPtr pNewFont(new ZFont());
    if (!pNewFont->LoadFont(sFilename))
    {
        return nullptr;
    }
    ZFontParams fp(pNewFont->GetFontParams());
    assert(fp.nScalePoints > 0);
    int64_t height = fp.Height();
    if (height <= 0)
        return nullptr;

    const std::lock_guard<std::recursive_mutex> lock(mFontMapMutex);
    tZFontMap& fontMap = mHeightToFontMap[height];

    fontMap[fp] = pNewFont;
    assert(fp.nScalePoints > 0);
    return pNewFont;
}

tZFontPtr ZFontSystem::CreateFont(ZFontParams params)
{
    ZASSERT(!params.sFacename.empty());

    if (mbCachingEnabled)
    {
        if (IsCached(params))
        {
            assert(params.nScalePoints > 0);
            tZFontPtr pLoaded = LoadFont(FontCacheFilename(params));
            assert(params.nScalePoints > 0);
            if (pLoaded)
            {
                assert(params.nScalePoints > 0);
                if (pLoaded->Height() == params.Height())
                {
                    // The file only knows the pixel height, and ScalePoints(height) rounds: keyed by that,
                    // the next GetFont misses and reloads from disk, for every label drawn.
                    pLoaded->GetFontParams().nScalePoints = params.nScalePoints;
                    int64_t height = pLoaded->Height();
                    const std::lock_guard<std::recursive_mutex> lock(mFontMapMutex);
                    mHeightToFontMap[height][pLoaded->GetFontParams()] = pLoaded;
                    assert(pLoaded);
                    return pLoaded;
                }
            }

            ZDEBUG_OUT("WARNING: cached font failed to load...re-creating.");
        }
    }
    else
    {
    }

    ZFont* pNewFont = new ZFont();
    if (!pNewFont->Init(params))
    {
        delete pNewFont;
        return nullptr;
    }

    ZFontParams fp(pNewFont->GetFontParams());

    const std::lock_guard<std::recursive_mutex> lock(mFontMapMutex);
    mHeightToFontMap[fp.Height()][fp].reset(pNewFont);


    if (mbCachingEnabled)
    {
        if (!msCacheFolder.empty())
        {
            if (!params.bSymbolic) // no caching symbolic fonts
            {
                pNewFont->SaveFont(FontCacheFilename(params));
            }
        }
    }
    else
    {
    }

    return mHeightToFontMap[fp.Height()][fp];
}


tZFontPtr ZFontSystem::GetFont(const std::string& sFontName, int32_t nHeight)
{
    const std::lock_guard<std::recursive_mutex> lock(mFontMapMutex);

    for (auto& findIt : mHeightToFontMap[nHeight])
    {
        const ZFontParams& fp = findIt.first;
        tZFontPtr pFont = findIt.second;
        if (fp.sFacename == sFontName)
            return pFont;
    }

    const ZFontParams params(sFontName, ZFontParams::ScalePoints(nHeight));
    tZFontPtr pFont = CreateFont(params);
    return pFont ? pFont : StandIn(params);
}

tZFontPtr ZFontSystem::GetFont(const ZFontParams& params)
{
    if (params.sFacename.empty() || params.nScalePoints == 0)
    {
        ZDEBUG_OUT("WARNING: font params with no face or size (face:\"", params.sFacename, "\" scale:", params.nScalePoints, "), using the default font\n");
        return mpDefault;
    }

    int64_t height = params.Height();
    assert(params.nScalePoints > 0 && params.nScalePoints < 500000);

    const std::lock_guard<std::recursive_mutex> lock(mFontMapMutex);
    auto findIt = mHeightToFontMap[height].find(params);

    if (findIt == mHeightToFontMap[height].end())
    {
        tZFontPtr pFont = CreateFont(params);
        return pFont ? pFont : StandIn(params);
    }

    return (*findIt).second;
}

tZFontPtr ZFontSystem::StandIn(const ZFontParams& params)
{
    if (mpDefault)
        mHeightToFontMap[params.Height()][params] = mpDefault;
    return mpDefault;
}
