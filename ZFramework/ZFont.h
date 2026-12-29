#pragma once

#include "ZBuffer.h"
#include <string>
#include "ZTypes.h"
#include "ZDebug.h"
#include "ZGUIHelpers.h"
#include <vector>
#include "json/json.hpp"

#ifdef _WIN64
#include <windowsx.h>
#endif

// Glyphs are rasterized by GDI on Windows and by stb_truetype (ZTrueType) everywhere else.
// ZFONT_STB (CMake ZFRAMEWORK_FONT_STB) uses stb on Windows too, to compare the two.
#if defined(_WIN64) && !defined(ZFONT_STB)
#define ZFONT_GDI
#endif

namespace ZTrueType { class Face; }

const int32_t kMaxChars = 256;

extern int64_t gM;    // gMeasure, set globally


// Pairs of bytes: an alpha value (0-255), then the number of pixels at that value. The list ends with two
// 0s.
typedef std::vector<uint8_t> tPixelDataList;

struct CharDesc
{
    static const int16_t kUnknown = -32768;

    CharDesc() 
    { 
        nCharWidth = 0; 
        for (int i = 0; i < kMaxChars; i++)
            kerningArray[i] = kUnknown;
    }

    int16_t Kerning(uint8_t c2)
    {
        if (kerningArray[c2] == kUnknown)
            return 0;

        return kerningArray[c2];
    }

    uint16_t        nCharWidth;
    int16_t         kerningArray[kMaxChars];    // kernings against every other char
    tPixelDataList  pixelData;                  // run lengths, wrapping at nCharWidth
};


class ZFontParams
{
public:
    ZFontParams();
    ZFontParams(const ZFontParams& rhs);

    ZFontParams(const std::string name, int64_t _scalePoints, int64_t weight = 200, int64_t tracking = 0, int64_t fixed = 0, bool italic = false, bool symbolic = false)
    {
        assert(_scalePoints > 0 && _scalePoints < 10000.0);
        sFacename = name;
        nScalePoints = _scalePoints;
        nWeight = weight;
        nTracking = tracking;
        nFixedWidth = fixed;
        bItalic = italic;
        bSymbolic = symbolic;
    }

    ZFontParams(const std::string& sJSON)
    {
        nlohmann::json j = nlohmann::json::parse(sJSON);
        sFacename = j["n"];
        nScalePoints = j["fs"];
        nWeight = j["w"];
        nTracking = j["t"];
        nFixedWidth = j["f"];

        if (j.contains("i"))
            bItalic = j["i"];
        else
            bItalic = false;

        if (j.contains("s"))
            bSymbolic = j["s"];
        else
            bSymbolic = false;
    }

    operator std::string() const
    {
        nlohmann::json j;
        j["n"] = sFacename.c_str();
        j["fs"] = nScalePoints;
        j["w"] = nWeight;
        j["t"] = nTracking;
        j["f"] = nFixedWidth;

        if (bItalic)
            j["i"] = bItalic;

        if (bSymbolic)
            j["s"] = bSymbolic;

        return j.dump();
    }

    int64_t Height() const 
    { 
        assert(nScalePoints > 0 && nScalePoints < 500000.0);
        return (nScalePoints * gM)/1000;
    }

    static int64_t ScalePoints(int64_t h)
    { 
        int64_t scale = (h * 1000) / gM;
        assert(scale > 0 && scale < 100000.0);
        return scale;
    }

    bool operator < (const ZFontParams& rhs) const
    {
        int nNameCompare = sFacename.compare(rhs.sFacename);
        if (nNameCompare < 0)
            return true;
        else if (nNameCompare > 0)
            return false;

        if (nScalePoints < rhs.nScalePoints)
            return true;
        else if (nScalePoints > rhs.nScalePoints)
            return false;


        if (nWeight < rhs.nWeight)
            return true;
        else if (nWeight > rhs.nWeight)
            return false;

        return bItalic < rhs.bItalic;
    }

    bool operator == (const ZFontParams& rhs) const
    {
        return (
            nScalePoints == rhs.nScalePoints &&
            nWeight == rhs.nWeight &&
            nTracking == rhs.nTracking &&
            nFixedWidth == rhs.nFixedWidth &&
            bItalic == rhs.bItalic &&
            bSymbolic == rhs.bSymbolic &&
            sFacename == rhs.sFacename);               
    }

    int64_t nScalePoints; // height in thousandths of ZGUI::gM
    int64_t nWeight;
    int64_t nTracking;
    int64_t nFixedWidth;
    bool bItalic;
    bool bSymbolic;
    std::string sFacename;
};

typedef std::shared_ptr<ZFontParams> tZFontParamsPtr;

namespace ZGUI
{
    class ZTextLook;
    class Style;
};

#ifdef ZFONT_GDI
extern std::vector<std::string> gWindowsFontFacenames;
#endif

class ZFont
{
public:


public:
    ZFont();
    ~ZFont();

    bool        Init(const ZFontParams& params);
    void        Shutdown();


    virtual bool    LoadFont(const std::string& sFilename);
    virtual bool    SaveFont(const std::string& sFilename);

    ZFontParams&    GetFontParams() { return mFontParams; }
    int64_t         Height() { return mFontHeight; }

    void            SetEnableKerning(bool bEnable) { mbEnableKerning = bEnable; }
    void            SetTracking(int64_t nTracking) { mFontParams.nTracking = nTracking; }

    bool            DrawText(ZBuffer* pBuffer, const std::string& sText, const ZRect& rAreaToDrawTo, ZGUI::ZTextLook* pLook = nullptr, ZRect* pClip = nullptr);
    bool            DrawText(ZBuffer* pBuffer, const std::string& sText, const ZRect& rAreaToDrawTo, ZGUI::Style* pStyle, ZRect* pClip = nullptr);
    bool            DrawTextParagraph(ZBuffer* pBuffer, const std::string& sText, const ZRect& rAreaToDrawTo, ZGUI::Style* pStyle = nullptr, ZRect* pClip = NULL);


    inline int64_t  CharWidth(uint8_t c)
    {
        if (mCharDescriptors[c].nCharWidth == 0)
            GenerateGlyph(c);

        return mCharDescriptors[c].nCharWidth;
    }

    int32_t         GetSpaceBetweenChars(uint8_t c1, uint8_t c2);

    // How far the pen moves after drawing c when next follows it. The one definition shared by drawing
    // and measuring, so a fixed-width font measures at the same pitch it draws at.
    inline int64_t  Advance(uint8_t c, uint8_t next)
    {
        if (mFontParams.nFixedWidth > 0)
            return mFontParams.nFixedWidth;

        return CharWidth(c) + 1 + GetSpaceBetweenChars(c, next);
    }
    ZRect           Arrange(ZRect rArea, const std::string& sText, ZGUI::ePosition pos, int64_t h_padding = 0, int64_t v_padding = 0);
    int64_t         StringWidth(const std::string& sText);

    // Text is UTF-8 (the process code page, see platforms/windows/utf8.manifest). Glyphs are one
    // byte each in Windows-1252 order (ASCII, then the Western accents and punctuation), so any
    // other character draws as '?'. A byte that isn't part of valid UTF-8 is taken as a glyph as it
    // stands, which keeps a second pass over converted text harmless.
    static std::string  ToGlyphs(const std::string& sUTF8);
    static uint8_t      GlyphFor(uint32_t nCodepoint);
    static wchar_t      GlyphChar(uint8_t c);     // the character a glyph is rendered from
    ZRect           StringRect(const std::string& sText);
    ZRect           StringRect(const std::string& sText, int64_t nLineWidth);                                   // returns the rectangle required to fully render a multi-line string given a width
    double          InkCenter(const std::string& sText);    // the ink's horizontal center of weight, from StringRect(sText)'s left

    int64_t         CalculateWordsThatFitInWidth(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars);  // returns the number of characters that should be drawn on this line, breaking at words
    int64_t         CalculateLettersThatFitOnLine(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars); // returns the number of characters that fit on that line
    int64_t         CalculateNumberOfLines(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars);        // returns the number of lines required to draw text
    int64_t         CalculateWidestLine(int64_t nLineWidth, const uint8_t* pChars, size_t nNumChars);           // returns the widest line that would be visible drawing the text

protected:
    bool            DrawText_Helper(ZBuffer* pBuffer, const std::string& sText, const ZRect& rAreaToDrawTo, uint32_t nCol, ZRect* pClip);
    bool            DrawText_Gradient_Helper(ZBuffer* pBuffer, const std::string& sText, const ZRect& rAreaToDrawTo, uint32_t nCol, uint32_t nCol2, ZRect* pClip);

    void            BuildGradient(uint32_t nColor1, uint32_t nColor2, std::vector<uint32_t>& gradient);

    virtual void    DrawCharNoClip(ZBuffer* pBuffer, uint8_t c, uint32_t nCol, int64_t nX, int64_t nY);
    virtual void    DrawCharClipped(ZBuffer* pBuffer, uint8_t c, uint32_t nCol, int64_t nX, int64_t nY, ZRect* pClip);
    virtual void    DrawCharGradient(ZBuffer* pBuffer, uint8_t c, std::vector<uint32_t>& gradient, int64_t nX, int64_t nY, ZRect* pClip);

    void            FindKerning(uint8_t c1, uint8_t c2);
    int64_t         StringWidth(const uint8_t* pChar, size_t length);

    ZFontParams     mFontParams;
    int64_t         mFontHeight;
    bool            mbEnableKerning;

    CharDesc        mCharDescriptors[kMaxChars];
    bool            mbInitted;

private:

    // Glyph generation. A backend (GDI or stb) supplies InitFace, RasterizeGlyph and GlyphAdvance;
    // the rest (phase snapping, ink boxes, spacing) is shared.
    int64_t             RenderScale() const;   // glyphs are drawn this many times larger, then boxed back down
    int64_t             GlyphOriginX(int64_t nPhaseX) const;   // pen origin, in scaled px
    bool                GenerateGlyph(uint8_t c);
    std::mutex          mGenerateGlyph;         // when held, a glyph is being generated

    bool                InitFace();             // backend: the face, ' ' width, kerning pairs, pitch
    void                RasterizeGlyph(uint8_t c, int64_t nPhaseX, int64_t nPhaseY);  // backend: draw into mExtractBuffer
    double              GlyphAdvance(uint8_t c);    // backend: output px; negative if unknown
    int64_t             ExtractBufferSharpness(int64_t* pInkWidth = nullptr);
    void                FindPhaseY();
    bool                ExtractChar(uint8_t c, double fOriginX);    // fOriginX: the pen origin in mExtractBuffer, in output px
    void                FindWidestCharacterWidth();
    bool                FindCharExtents(ZRect& rOutExtents);

    ZBuffer             mExtractBuffer;         // one glyph at output size: white, ink as 255-coverage gray
    int32_t             mnWidestNumberWidth;
    int32_t             mnWidestCharacterWidth;
    int64_t             mnSpaceWidth;           // ' ' glyph width, from the face's own metrics (Init)
    int64_t             mnPhaseY;               // supersampled fonts: vertical offset, in scaled px, shared by every glyph

    // Spacing from the face's own metrics, for faces with kerning pairs (InitFace).
    // A glyph is stored as its ink box, so each one keeps how far that box sits in from its pen
    // origin and short of its advance; FindKerning turns those and the face's pair into the pair's gap.
    // None of it is cached: SaveFont settles every pair first.
    bool                mbMetricSpacing;
    std::vector<int16_t> mPairKern;             // kMaxChars x kMaxChars, in scaled px
    float               mfLeftBearing[kMaxChars];
    float               mfRightBearing[kMaxChars];

#ifdef ZFONT_GDI
    bool                RetrieveKerningPairs();

    ZRect               rGDIScratchArea;
    HDC                 mhWinTargetDC;
    HBITMAP             mhWinTargetBitmap;
    BITMAPINFO          mDIBInfo;
    uint8_t*            mpBits;
    HDC                 mWinHDC;
    HFONT               mhWinFont;
    TEXTMETRICA         mWinTextMetrics;
#else
    std::shared_ptr<ZTrueType::Face> mpFace;    // shared by every size of the face
    float               mfScale;                // font units to output px
    float               mfBaseline;             // output px down from the top of the cell
    float               mfEmbolden;             // output px to smear a face lighter than asked for, as GDI does; 0 for none
    std::vector<uint8_t> mCoverage;             // RasterizeGlyph scratch
#endif
};


typedef std::shared_ptr<ZFont>              tZFontPtr;
typedef std::map<ZFontParams, tZFontPtr>    tZFontMap;
typedef std::map<int64_t, tZFontMap>        tFontHeightToZFontMap;

class ZFontSystem
{
public:
    ZFontSystem();
    ~ZFontSystem();

    bool        Init();
    void        Shutdown();


    tZFontPtr   LoadFont(const std::string& sFilename);
    tZFontPtr   CreateFont(ZFontParams params);

    size_t          GetFontCount();
    std::vector<std::string> Facenames();       // what is installed, sorted

    bool            SetDefaultFont(const ZFontParams& params);
    ZFontParams&    GetDefaultFontParam() { return mpDefault->GetFontParams(); }
    tZFontPtr       GetDefaultFont() { return mpDefault; }

    tZFontPtr       GetFont(const std::string& sFontName, int32_t nFontSize);
    tZFontPtr       GetFont(const ZFontParams& params);

    // Cache
    bool            SetCacheFolder(const std::string& sFolderPath); // returns false if folder doesn't exist
    void            SetCaching(bool bEnable) { mbCachingEnabled = bEnable; }    // fonts saved to and read from that folder
    bool            IsCached(const ZFontParams& params);
    std::string     FontCacheFilename(const ZFontParams& params);   // name to store for a given set of parameters (including folder)

private:
    // The default font in place of one that couldn't be made, kept so that it is tried only once.
    tZFontPtr       StandIn(const ZFontParams& params);

    tZFontPtr                   mpDefault;
    tFontHeightToZFontMap       mHeightToFontMap;
    std::recursive_mutex        mFontMapMutex;

    bool            mbCachingEnabled;
    std::string     msCacheFolder;
};



extern ZFontSystem* gpFontSystem;