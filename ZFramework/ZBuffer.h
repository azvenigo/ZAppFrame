#pragma once

#include "ZTypes.h"
#include "ZDebug.h"
#include "ZColor.h"
#include <string>
#include <vector>
#include <mutex>
#include <atomic>
#include <memory>
#include <functional>
#include "easyexif/exif.h"
#include "Z3DMath.h"

typedef std::shared_ptr<class ZBuffer> tZBufferPtr;

namespace lunasvg { class Document; }

class ZBuffer
{
public:
    enum eAlphaBlendType
    {
        kAlphaDest      = 0,
        kAlphaSource    = 1,
        kAlphaBlend     = 2
    };

    enum eRenderState : uint32_t
    {
        kFreeToModify    = 0,
        kReadyToRender   = 1,
        kBusy_SkipRender = 2
    };

    enum eBltEdgeFlags
    {
        kEdgeBltMiddle_None         = 0,
        kEdgeBltMiddle_Tile         = 1,
        kEdgeBltMiddle_Stretch      = 2,
        kEdgeBltSides_Stretch       = 4,
    };


    // Orientations defined as in EXIF spec
    enum eOrientation
    {
        kUnknown        = 0,
        kNone           = 1,
        kHFlip          = 2,
        k180            = 3,
        kVFlip          = 4,
        kLeftAndVFlip   = 5,
        kLeft           = 6,
        kRightAndVFlip  = 7,
        kRight          = 8,
    };

    ZBuffer();
    ZBuffer(ZBuffer* pSrc);
    virtual ~ZBuffer();

    virtual bool            Init(int64_t nWidth, int64_t nHeight);
    virtual bool            Shutdown();

    virtual bool            CopyPixels(ZBuffer* pSrc);      // only if the dimensions are identical
    virtual bool            CopyPixels(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, ZRect* pClip = NULL);       // like Blt, but copies pixel values as they are, alpha included
    virtual uint32_t        GetPixel(int64_t x, int64_t y);
    virtual void            SetPixel(int64_t x, int64_t y, uint32_t nCol);
    virtual bool            Rotate(eOrientation rotation);

    // The EXIF orientation that shows the same picture as existingOrientation (1-8, or 0 for untagged)
    // followed by the given turn or flip (kLeft/kRight/kHFlip/kVFlip/k180), without touching pixels.
    static eOrientation     ComposeOrientation(uint16_t existingOrientation, eOrientation action);

    // Sets the EXIF Orientation tag (0x0112) of a JPEG on disk without recompressing. An existing tag has
    // its 2 value bytes overwritten in place. A missing one is added and the file rewritten via a temp
    // file, which grows it by a few dozen bytes, so anything keyed on file size has to follow:
    // pnNewFileSize (optional) receives the new size. Returns false, with the original untouched, on
    // anything it can't parse or write.
    static bool             WriteEXIFOrientation(const std::string& sName, uint16_t orientation, int64_t* pnNewFileSize = nullptr);

    // The same for a PNG or a BMP. Neither has an orientation tag that viewers agree on, so the pixels are
    // turned instead, losslessly and in the file's own format, with everything else in it kept (see ZPNG,
    // ZBMP). Always rewrites the file via a temp file, and its size can change.
    static bool             WritePixelOrientation(const std::string& sName, uint16_t orientation, int64_t* pnNewFileSize = nullptr);


    virtual const ZRect&    GetArea() const { return mSurfaceArea; }

    virtual uint32_t*       GetPixels() { return mpPixels; }
    virtual const uint32_t* GetPixels() const { return mpPixels; }

    virtual easyexif::EXIFInfo& GetEXIF() { return mEXIF; }

    // Full-resolution size (after EXIF orientation) of the image this buffer was loaded from. Same
    // as the surface size unless LoadBuffer decoded at a reduced scale.
    ZPoint                  GetSourceSize() const { return mSourceSize; }
    bool                    IsReducedScale() const { return mSourceSize.x != mSurfaceArea.Width() || mSourceSize.y != mSurfaceArea.Height(); }

    // Cleared, JPEGs decode through stb_image and not libjpeg-turbo. For benchmarking the two.
    static bool             sbUseJPEGTurbo;
    static bool             ReadEXIFFromFile(const std::string& sName, easyexif::EXIFInfo& info);

    virtual bool            Fill(uint32_t nCol, ZRect* pRect = nullptr);            // fills a rect with nCol, forcing alpha to ARGB_A(nCol)
    virtual bool            FillAlpha(uint32_t nCol, ZRect* pRect = nullptr);   // fills a rect with nCol, blending based on ARGB_A(nCol)
    virtual bool            FillGradient(uint32_t nCol[4], ZRect* pRect = nullptr);     // fills gradient...color order is TL->TR->BR->BL

    virtual bool            Colorize(uint32_t nH, uint32_t nS, ZRect* pRect = nullptr);        // sets hue and saturation, keeping value
    virtual void            Blur(float radius, float falloff = 1.0f, ZRect* pRect = nullptr);


    virtual bool            BltNoClip(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, eAlphaBlendType type = kAlphaDest);
    virtual bool            BltAlphaNoClip(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, uint32_t nAlpha, eAlphaBlendType type = kAlphaDest);

    virtual bool            Blt(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, ZRect* pClip = NULL, eAlphaBlendType type = kAlphaDest);
    virtual bool            BltAlpha(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, uint32_t nAlpha, ZRect* pClip = NULL, eAlphaBlendType type = kAlphaDest);

    virtual bool            BltTiled(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, int64_t nStartX, int64_t nStartY, ZRect* pClip = NULL, eAlphaBlendType type = kAlphaDest);
    virtual bool            BltEdge(ZBuffer* pSrc, const ZRect& rEdgeRect, const ZRect& rDst, uint32_t flags = kEdgeBltMiddle_Tile, ZRect* pClip = NULL, eAlphaBlendType type = kAlphaDest);

    virtual bool            BltScaled(ZBuffer* pSrc);

    // A cheap downscale for previews and thumbnails, into `this`, already Init'd to the target size. A
    // sparse 3x3 sample per destination pixel, so its cost doesn't depend on the source's size. No
    // upscaling, no alpha, and lower quality than BltScaled.
    virtual bool            BltScaledFast(ZBuffer* pSrc);

    // Exact area-average (box filter) downscale into `this`, already Init'd to the target size: every
    // destination pixel is the coverage-weighted mean of the source pixels under it, so nothing aliases at
    // any ratio. Returns false if either dimension would grow.
    virtual bool            BltScaledArea(ZBuffer* pSrc, bool bMultithreaded = true);

    // This image area-averaged down to nWidth x nHeight. The last result is remembered, so asking again at
    // the same size is free, and a background loader can compute it ahead of the window that shows it.
    // Returns nullptr if that isn't a downscale, or if it isn't computed yet and !bComputeIfMissing.
    tZBufferPtr             GetScaledDown(int64_t nWidth, int64_t nHeight, bool bMultithreaded = true, bool bComputeIfMissing = true);
    int64_t                 ScaledDownBytes();      // memory held by the remembered result, 0 if none


    // Which corners FillRounded rounds; the others are left square. Two adjoining keys in a segmented
    // row are rounded only on their outer ends.
    enum eCorners : uint32_t
    {
        kCornerTL = 1,
        kCornerTR = 2,
        kCornerBL = 4,
        kCornerBR = 8,
        kCornersLeft = kCornerTL | kCornerBL,
        kCornersRight = kCornerTR | kCornerBR,
        kCornersAll = kCornersLeft | kCornersRight
    };

    virtual void            FillRounded(ZRect r, uint32_t col, int64_t nRadius, uint32_t nCorners = kCornersAll);
    virtual void            FillRounded(ZRect r, int64_t nRadius, const std::function<uint32_t(int64_t, int64_t)>& colorAt, uint32_t nCorners = kCornersAll);

    // A 1px rounded ring around a filled interior. nInteriorCol is painted as given.
    virtual void            DrawRoundedOutline(ZRect r, uint32_t fg, uint32_t nInteriorCol, int64_t nRadius);

    // Antialiased fill of any shape inside rBounds: inside(x, y) is asked at 16 sub-pixel points per
    // pixel, in this buffer's coordinates, and the hit fraction scales nCol's alpha. For small glyphs.
    virtual void            FillShape(const ZRect& rBounds, uint32_t nCol, const std::function<bool(double, double)>& inside);


    virtual void            DrawAlphaLine(const ZColorVertex& v1, const ZColorVertex& v2, double thickness = 2.0, ZRect* pClip = NULL);
    virtual void            DrawRectAlpha(uint32_t nCol, ZRect rDst, eAlphaBlendType type = kAlphaDest);

    virtual void            DrawCircle(ZPoint center, int64_t radius, uint32_t col);
    virtual void            DrawSphere(ZPoint center, int64_t radius, const Z3D::Vec3f& lightPos, const Z3D::Vec3f& viewPos, const Z3D::Vec3f& ambient, const Z3D::Vec3f& diffuse, const Z3D::Vec3f& specular, float shininess);


    // Load/Save
    //
    // nFitWidth/nFitHeight: the box the image will be shown in. When given, a JPEG is decoded at the
    // smallest DCT scale (1/2, 1/4, 1/8) that still has at least as many pixels as the fitted image shows,
    // which is far cheaper than a full decode. GetSourceSize() still reports the full size. 0,0 (and every
    // non-JPEG) loads full size.
    virtual bool            LoadBuffer(const std::string& sName, int64_t nFitWidth = 0, int64_t nFitHeight = 0);
    bool                    LoadFromData(const uint8_t* pData, size_t nSize);      // the same, of a file's bytes in memory
    bool                    LoadFromSVGData(const std::string& sData);    // SVG source text; renders at the buffer's current size, or the drawing's own if it has none
    bool                    LoadFromPDF(const std::string& sName, int64_t nFitWidth = 0, int64_t nFitHeight = 0, uint32_t nPage = 0, uint32_t* pPageCount = nullptr);    // one page, from 0; LoadBuffer gives the first

    // The small preview most cameras and phones put in a JPEG's EXIF block (typically 160x120), the right
    // way up and without the black bars some cameras pad it to 4:3 with. Reads only the first ~160KB of the
    // file, which matters on a network share. False when the file has none.
    bool                    LoadEXIFThumbnail(const std::string& sName);
    virtual bool            SaveBuffer(const std::string& sName, int32_t nJpegQuality = 80);   // type from the extension: .png .jpg/.jpeg .bmp .tga
#ifdef _WIN64
#endif

    virtual std::recursive_mutex& GetMutex() { return mMutex; }

    bool                    Clip(ZRect& dstRect);       // clips dst into mSurfaceArea
    static bool             Clip(const ZRect& fullDstRect, ZRect& srcRect, ZRect& dstRect);
    static bool             Clip(const ZBuffer* pSrc, const ZBuffer* pDst, ZRect& rSrc, ZRect& rDst);
    static bool             Clip(const ZRect& rSrcSurface, const ZRect& rDstSurface, ZRect& rSrc, ZRect& rDst);

#ifdef _DEBUG
    std::string             sDebugOwner;
#endif

protected:
    // FillRounded over rows [nRowFrom, nRowTo) of r only; the shape is still r's.
    void                    FillRoundedRows(ZRect r, int64_t nRadius, const std::function<uint32_t(int64_t, int64_t)>& colorAt, uint32_t nCorners, int64_t nRowFrom, int64_t nRowTo);

    bool                    FloatScanLineIntersection(double fScanLine, const ZColorVertex& v1, const ZColorVertex& v2, double& fIntersection, double& fR, double& fG, double& fB, double& fA);
    void                    FillInSpan(uint32_t* pDest, int64_t nNumPixels, double fR, double fG, double fB, double fA);

    bool                    LoadFromSVG(const std::string& sName, int64_t nFitWidth, int64_t nFitHeight);
    bool                    RenderSVG(const char* pData, size_t nSize, int64_t nFitWidth, int64_t nFitHeight);
    bool                    AllocatePixels(int64_t nWidth, int64_t nHeight);
    bool                    LoadFromJPEG(const uint8_t* pData, size_t nSize, int64_t nFitWidth, int64_t nFitHeight, std::vector<uint8_t>& icc);
    bool                    LoadFromSTB(const uint8_t* pData, size_t nSize);
    void                    ConvertFromProfile(const std::vector<uint8_t>& icc);
    bool                    AllocateUncleared(int64_t nWidth, int64_t nHeight);
    uint32_t                ComputePixelBlur(ZBuffer* pBuffer, int64_t nX, int64_t nY, int64_t nRadius);
    ZRect                   FindContentBounds(const ZRect& searchArea);

public:
    uint32_t*                   mpPixels;        // ARGB
    ZRect                       mSurfaceArea;
    ZPoint                      mSourceSize;
    easyexif::EXIFInfo          mEXIF;
    std::string                 msColorProfile;     // name of the embedded ICC profile LoadBuffer converted from (or found to be sRGB); empty if untagged

    // GetScaledDown's memo. mnContentVersion is bumped by anything that changes the pixels in place without
    // changing their dimensions (Rotate's flips, a 180), which makes the memo stale.
    std::mutex                  mScaledMutex;
    tZBufferPtr                 mpScaledDown;
    uint64_t                    mnScaledVersion;
    std::atomic<uint64_t>       mnContentVersion;
    std::recursive_mutex        mMutex;
    bool                        mbHasAlphaPixels;
    std::atomic<eRenderState>   mRenderState;
};
