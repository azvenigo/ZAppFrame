#include "ZScreenBuffer.h"
#include "ZGraphicSystem.h"
#include "ZDebug.h"
#include "ZRasterizer.h"
#include "ZTimer.h"
#include "ZStringHelpers.h"
#include "ZGUIStyle.h"
#include "ZFramePerf.h"
#include <iostream>
#include <cmath>
#include <algorithm>

#ifdef _WIN64
#include <GdiPlus.h>
#include <windows.h>
#endif

extern ZFont                gDebugFont;
extern int64_t              gnFramesPerSecond;
extern bool                 gbGraphicSystemResetNeeded;
extern ZTimer               gTimer;
extern ZRect                grFullArea;

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

#ifdef _WIN64
using namespace Gdiplus;
#endif
using namespace std;

ZScreenBuffer::ZScreenBuffer()
{
    mbRenderingEnabled = true;
    mbCurrentlyRendering = false;
    mbAnythingChanged = false;
}

ZScreenBuffer::~ZScreenBuffer()
{
    Shutdown();
}


bool ZScreenBuffer::Init(int64_t nWidth, int64_t nHeight, ZGraphicSystem* pGraphicSystem)
{
    mpGraphicSystem = pGraphicSystem;
    if (!ZBuffer::Init(nWidth, nHeight))
        return false;

    return true;
}

bool ZScreenBuffer::Shutdown()
{
    return ZBuffer::Shutdown();
}

void ZScreenBuffer::EnableRendering(bool bEnable)
{
    if (bEnable)
    {
        mbVisibilityNeedsComputing = true;
        mbRenderingEnabled = true;
    }
    else
    {
        while (mbCurrentlyRendering)
        {
            mbRenderingEnabled = false; // no more rendering once this has shut down
            std::this_thread::sleep_for(std::chrono::microseconds(1000));
        }

        mbRenderingEnabled = false;
    }
};

// Brackets the whole frame, compositing included, so EnableRendering(false) can wait for a frame in flight
// before surfaces are torn down. No GDI of its own: compositing only touches this surface's memory, and
// BeginPresent opens the device context once there is known to be something to send.
void ZScreenBuffer::BeginRender()
{
    if (!mbRenderingEnabled)
        return;

    mbCurrentlyRendering = true;
}

void ZScreenBuffer::EndRender()
{
    mbCurrentlyRendering = false;
}

void ZScreenBuffer::ResetChanged()
{
    mbAnythingChanged = false;
    mrChanged.Set(0, 0, 0, 0);
}

void ZScreenBuffer::MarkChanged(const ZRect& r)
{
    if (r.Width() <= 0 || r.Height() <= 0)
        return;

    // A bounding union, not a rect list: one SetDIBitsToDevice of the covering box beats several of the
    // pieces, and the worst case (changes in opposite corners) is only the whole screen.
    if (mbAnythingChanged)
        mrChanged.Union(r);
    else
        mrChanged = r;          // Union() against an unset rect would drag it to the origin

    mbAnythingChanged = true;
}

bool ZScreenBuffer::GetChangedRect(ZRect& rOut) const
{
    if (!mbAnythingChanged)
        return false;

    rOut = mrChanged;
    return true;
}

void ZScreenBuffer::AddRestoreRect(const ZRect& r)
{
    if (r.Width() <= 0 || r.Height() <= 0)
        return;

    const std::lock_guard<std::mutex> lock(mRestoreListMutex);
    mRestoreList.push_back(r);
}


#define USE_LOCKING_SCREEN_RECTS

#if defined(_WIN64) && !defined(ZPLATFORM_SDL)

bool ZScreenBuffer::PaintToSystem()
{
    if (!mbRenderingEnabled)
        return false;

    BITMAPINFO bmpInfo;
    bmpInfo.bmiHeader.biBitCount = 32;
    bmpInfo.bmiHeader.biCompression = BI_RGB;
    bmpInfo.bmiHeader.biPlanes = 1;
    bmpInfo.bmiHeader.biSize = sizeof(bmpInfo.bmiHeader);

    mSurfaceArea;

    bmpInfo.bmiHeader.biWidth = (LONG)mSurfaceArea.Width();
    bmpInfo.bmiHeader.biHeight = (LONG)-mSurfaceArea.Height();

    DWORD nStartScanline = (DWORD)0;
    DWORD nScanLines = (DWORD)mSurfaceArea.Height();

    void* pBits = mpPixels;

    int nRet = SetDIBitsToDevice(mDC,       // HDC
        (DWORD)0,                 // Dest X
        (DWORD)0,                  // Dest Y
        (DWORD)mSurfaceArea.Width(),            // Dest Width
        (DWORD)mSurfaceArea.Height(),           // Dest Height
        (DWORD)0,               // Src X
        (DWORD)0,                // Src Y
        nStartScanline,                                  // Start Scanline
        nScanLines,           // Num Scanlines
        pBits,       // * pixels
        &bmpInfo,                          // BMPINFO
        DIB_RGB_COLORS);                    // Usage

    return true;
}

#endif

// Marks a buffer as copied, but only if it is still in the kReadyToRender state that was acted on.
// Assigning kFreeToModify unconditionally would lose a flag that arrived meanwhile (a window skipped as
// busy, or one that repainted between the read and the end of its rects), and as the flag decides whether a
// window is copied at all, that window would stop being composited until something invalidated it.
static inline void ConsumeRenderState(const tZBufferPtr& pBuffer)
{
    ZBuffer::eRenderState expected = ZBuffer::kReadyToRender;
    pBuffer->mRenderState.compare_exchange_strong(expected, ZBuffer::kFreeToModify);
}

int32_t ZScreenBuffer::RenderVisibleRects()
{
    if (!mbRenderingEnabled)
        return 0;

    tZBufferPtr pCurBuffer;

    int64_t nRenderedCount = 0;
    int64_t nRenderedPixels = 0;
    const int64_t nStartUS = gTimer.GetUSSinceEpoch();

    tRectList restoreList;
    {
        const std::lock_guard<std::mutex> lock(mRestoreListMutex);
        restoreList.swap(mRestoreList);
    }

    const std::lock_guard<std::mutex> surfaceLock(mScreenRectListMutex);
    for (auto& sr : mScreenRectList)
    {
        // The list keeps the rects of one source together, so each source is locked only once.
        if (sr.mpSourceBuffer != pCurBuffer)
        {
            if (pCurBuffer)
                ConsumeRenderState(pCurBuffer);

#ifdef USE_LOCKING_SCREEN_RECTS
            if (pCurBuffer)
                pCurBuffer->GetMutex().unlock();
#endif

            pCurBuffer = sr.mpSourceBuffer;

#ifdef USE_LOCKING_SCREEN_RECTS
            pCurBuffer->GetMutex().lock();
#endif
        }

        // kBusy_SkipRender: the window is repainting right now, so its pixels must not be read. Skipping
        // only defers the copy, as the window becomes kReadyToRender when it finishes.
        if (pCurBuffer->mRenderState == ZBuffer::kBusy_SkipRender)
            continue;

        // kReadyToRender: these pixels are new. kFreeToModify: already copied, and nobody has painted
        // since, so a copy would reproduce what is on this surface. The one reason to copy a clean window
        // is that an overlay was on top of it and the ground it covered has to come back.
        bool bRender = (pCurBuffer->mRenderState == ZBuffer::kReadyToRender);
        if (!bRender)
        {
            for (auto& rRestore : restoreList)
            {
                if (sr.mrDest.Overlaps(rRestore))
                {
                    bRender = true;
                    break;
                }
            }
        }

        if (bRender)
        {
            nRenderedCount++;
            ZRect rTexture(sr.mpSourceBuffer->GetArea());

            ZRect rSource(sr.mSourcePt.x, sr.mSourcePt.y, sr.mSourcePt.x + sr.mrDest.Width(), sr.mSourcePt.y + sr.mrDest.Height());
            Blt(sr.mpSourceBuffer.get(), rSource, sr.mrDest);
            MarkChanged(sr.mrDest);
            PaintShadows(this, sr, sr.mrDest, ZPoint(0, 0));
            nRenderedPixels += sr.mrDest.Area();
        }
    }

    if (pCurBuffer)
        ConsumeRenderState(pCurBuffer);

#ifdef USE_LOCKING_SCREEN_RECTS
    if (pCurBuffer)
        pCurBuffer->GetMutex().unlock();
#endif

    ZFramePerf::Composited(gTimer.GetUSSinceEpoch() - nStartUS, nRenderedPixels);
    return (int32_t) nRenderedCount;
}

#if defined(_WIN64) && !defined(ZPLATFORM_SDL)

// Opens the device context for the overlays and the upload. Returns false when this frame has nothing to
// send, which on a still screen is every frame.
//
// The update region has to be claimed before BeginPaint, as the DC it hands back is clipped to that region
// and anything drawn outside is silently dropped. So everything this frame will touch must already be in
// mrChanged, overlays included: they are asked for their areas up front (see the main loop).
bool ZScreenBuffer::BeginPresent()
{
    if (!mbRenderingEnabled)
        return false;

    HWND hWnd = mpGraphicSystem->GetMainHWND();

    // Damage the OS knows about and we do not: another window uncovering ours, a resize. No dirty flag
    // moved, but those pixels are gone and have to be sent again.
    RECT rcOS;
    if (GetUpdateRect(hWnd, &rcOS, FALSE))
        MarkChanged(ZRect(rcOS.left, rcOS.top, rcOS.right, rcOS.bottom));

    if (!mbAnythingChanged)
        return false;

    mrChanged.Intersect(mSurfaceArea);
    if (mrChanged.Width() <= 0 || mrChanged.Height() <= 0)
    {
        mbAnythingChanged = false;
        return false;
    }

    RECT rc = { (LONG)mrChanged.left, (LONG)mrChanged.top, (LONG)mrChanged.right, (LONG)mrChanged.bottom };
    InvalidateRect(hWnd, &rc, FALSE);

    mDC = BeginPaint(hWnd, &mPS);
    return true;
}

void PlatformPresentExtras(ZScreenBuffer* pScreen, const ZRect& rClip);     // Main_Win64.cpp

void ZScreenBuffer::EndPresent()
{
    // mrChanged is not read again here: BeginPresent has fixed the region, and the DC clips to it.
    const int64_t nStartUS = gTimer.GetUSSinceEpoch();
    ZRect rMain(mrChanged);
    if (rMain.Intersect(grFullArea))        // the main window's part; the rest is on other monitors
        PaintToSystem(rMain);
    PlatformPresentExtras(this, mrChanged);
    EndPaint(mpGraphicSystem->GetMainHWND(), &mPS);
    ZFramePerf::Presented(gTimer.GetUSSinceEpoch() - nStartUS, mrChanged.Area());
}

bool ZScreenBuffer::PaintToSystem(const ZRect& rClip)
{
    if (!mbRenderingEnabled)
        return false;

    BITMAPINFO bmpInfo;
    bmpInfo.bmiHeader.biBitCount = 32;
    bmpInfo.bmiHeader.biCompression = BI_RGB;
    bmpInfo.bmiHeader.biPlanes = 1;
    bmpInfo.bmiHeader.biSize = sizeof(bmpInfo.bmiHeader);

    bmpInfo.bmiHeader.biWidth = (LONG)mSurfaceArea.Width();
    bmpInfo.bmiHeader.biHeight = (LONG)-mSurfaceArea.Height();

    // uStartScan and cScanLines describe how much of the DIB is present at lpvBits, not which part to send.
    // The whole surface is always there, so they name all of it and lpvBits stays at its start; advancing
    // the pointer as well would offset the source twice.
    //
    // What is sent is the destination rectangle, read from the source origin, which is measured from the
    // bottom left of the DIB, even a top-down one like this (negative biHeight). Passing rClip.top would
    // read from the wrong end.
    void* pBits = mpPixels;
    const DWORD nSrcY = (DWORD)(mSurfaceArea.Height() - rClip.bottom);

    int nRet = SetDIBitsToDevice(mDC,   // HDC
    (DWORD)rClip.left,                  // Dest X
    (DWORD)rClip.top,                   // Dest Y
    (DWORD)rClip.Width(),               // Dest Width
    (DWORD)rClip.Height(),              // Dest Height
    (DWORD)rClip.left,                  // Src X
    nSrcY,                              // Src Y, from the bottom, see above
    0,                                  // Start Scanline: the buffer holds the whole surface
    (DWORD)mSurfaceArea.Height(),       // Num Scanlines, likewise
    pBits,                              // * pixels
    &bmpInfo,                           // BMPINFO
    DIB_RGB_COLORS);                    // Usage

    return true;
}


bool ZScreenBuffer::RenderBuffer(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst)
{
    if (!mbRenderingEnabled || !pSrc)
        return false;

    if (!mSurfaceArea.Overlaps(rDst))
        return true;

    BITMAPINFO bmpInfo;
    bmpInfo.bmiHeader.biBitCount = 32;
    bmpInfo.bmiHeader.biCompression = BI_RGB;
    bmpInfo.bmiHeader.biPlanes = 1;
    bmpInfo.bmiHeader.biSize = sizeof(bmpInfo.bmiHeader);


    pSrc->GetMutex().lock();

    ZRect rTexture(pSrc->GetArea());

    bmpInfo.bmiHeader.biWidth = (LONG)rTexture.Width();
    bmpInfo.bmiHeader.biHeight = (LONG)-rTexture.Height();

    DWORD nStartScanline = (DWORD)rSrc.top;
    DWORD nScanLines = (DWORD)rDst.Height();

    void* pBits = pSrc->GetPixels() + rSrc.top * rTexture.Width();

    int nRet = SetDIBitsToDevice(mDC,   // HDC
        (DWORD)rDst.left,               // Dest X
        (DWORD)rDst.top,                // Dest Y
        (DWORD)rDst.Width(),            // Dest Width
        (DWORD)rDst.Height(),           // Dest Height
        (DWORD)rSrc.left,               // Src X
        (DWORD)rSrc.top,                // Src Y
        nStartScanline,                 // Start Scanline
        nScanLines,                     // Num Scanlines
        pBits,                          // * pixels
        &bmpInfo,                       // BMPINFO
        DIB_RGB_COLORS);                // Usage

    pSrc->GetMutex().unlock();

    return true;
}

#else // the SDL platform layer presents

// Main_SDL.cpp: rClip of this surface onto the window.
extern bool PlatformPresent(ZScreenBuffer* pScreen, const ZRect& rClip);

bool ZScreenBuffer::PaintToSystem()
{
    return mbRenderingEnabled && PlatformPresent(this, mSurfaceArea);
}

// No OS update region to read: the platform layer turns OS damage into a MarkChanged of its own.
bool ZScreenBuffer::BeginPresent()
{
    if (!mbRenderingEnabled || !mbAnythingChanged)
        return false;

    mrChanged.Intersect(mSurfaceArea);
    if (mrChanged.Width() <= 0 || mrChanged.Height() <= 0)
    {
        mbAnythingChanged = false;
        return false;
    }
    return true;
}

void ZScreenBuffer::EndPresent()
{
    const int64_t nStartUS = gTimer.GetUSSinceEpoch();
    PaintToSystem(mrChanged);
    ZFramePerf::Presented(gTimer.GetUSSinceEpoch() - nStartUS, mrChanged.Area());
}

bool ZScreenBuffer::PaintToSystem(const ZRect& rClip)
{
    return mbRenderingEnabled && PlatformPresent(this, rClip);
}

// No device to draw straight to, so onto this surface, inside the region EndPresent sends.
bool ZScreenBuffer::RenderBuffer(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst)
{
    if (!mbRenderingEnabled || !pSrc)
        return false;

    const std::lock_guard<std::recursive_mutex> lock(pSrc->GetMutex());
    Blt(pSrc, rSrc, rDst);
    return true;
}

#endif // GDI or SDL

// What the screen shows under rAbs, rebuilt from the windows' own surfaces and not read off this one, so
// tooltips and animator objects, which are drawn straight onto this surface, are left out. pDst gets rAbs
// at its origin.
//
// For a window about to open over others with no ground of its own (a dropdown of bare keys), since the
// compositor treats every window as an opaque rect. Call it before that window is visible: once it is in
// the visibility list, the pieces it covers are gone from the list.
void ZScreenBuffer::CopyVisibleRects(ZBuffer* pDst, const ZRect& rAbs)
{
    const std::lock_guard<std::mutex> listLock(mScreenRectListMutex);
    for (auto& sr : mScreenRectList)
    {
        ZRect rDest(sr.mrDest);
        if (!rDest.Intersect(rAbs))
            continue;

        // Freshly resized and not yet repainted; its pixels don't match its place in the list.
        if (sr.mpSourceBuffer->mRenderState == ZBuffer::kBusy_SkipRender)
            continue;

        ZRect rSource(rDest);
        rSource.Offset(sr.mSourcePt.x - sr.mrDest.left, sr.mSourcePt.y - sr.mrDest.top);
        rDest.Offset(-rAbs.left, -rAbs.top);

        const std::lock_guard<std::recursive_mutex> bufferLock(sr.mpSourceBuffer->GetMutex());
        pDst->Blt(sr.mpSourceBuffer.get(), rSource, rDest);
        PaintShadows(pDst, sr, rDest.OffsetRect(ZPoint(rAbs.left, rAbs.top)), ZPoint(-rAbs.left, -rAbs.top));
    }
}

#ifdef DEBUG_VISIBILITY
#define DebugVisibilityOutput ZDEBUG_OUT
#else
#define DebugVisibilityOutput
#endif

bool ZScreenBuffer::AddScreenRectAndComputeVisibility(const ZScreenRect& screenRect)
{
    assert(screenRect.mpSourceBuffer);

    if (!mbRenderingEnabled)
        return false;

    // The new rect goes on top of all previous ones (painter's algorithm).

    const std::lock_guard<std::mutex> surfaceLock(mScreenRectListMutex);

    tScreenRectList oldList(std::move(mBuildingList));          // move over what the walk has added so far
    tScreenRectList newList;

    // Each rect already in the list is
    //      kept, if the new one doesn't overlap it
    //      dropped, if the new one covers it completely
    //      otherwise split into those of the 8 areas around the overlap that aren't empty:
    //
    //                               rDest
    //      lw      mw      rw     /
    //   ---^-------^-------^---- /
    //          |       |        |
    //     TL   |   T   |   TR   > th
    //          |       |        |
    //   -------+-------+--------|
    //          |       |        |
    //      L   |Overlap|   R    > mh
    //          |       |        |
    //   -------+-------+--------|
    //          |       |        |
    //     BL   |   B   |   BR   > bh
    //          |       |        |

    for (auto oldRect : oldList)
    {
        if (!oldRect.mrDest.Overlaps(screenRect.mrDest))
        {
            newList.push_back(std::move(oldRect));
            DebugVisibilityOutput("No overlap... adding old rect. old(%d,%d,%d,%d)  new(%d,%d,%d,%d)\n", oldRect.mrDest.left, oldRect.mrDest.top, oldRect.mrDest.right, oldRect.mrDest.bottom, screenRect.mrDest.left, screenRect.mrDest.top, screenRect.mrDest.right, screenRect.mrDest.bottom);
        }
        else if (screenRect.mrDest.left <= oldRect.mrDest.left &&
            screenRect.mrDest.top <= oldRect.mrDest.top &&
            screenRect.mrDest.right >= oldRect.mrDest.right &&
            screenRect.mrDest.bottom >= oldRect.mrDest.bottom)
        {
            // completely covered: dropped
            DebugVisibilityOutput("Complete overlap... ignoring old rect. old(%d,%d,%d,%d)  new(%d,%d,%d,%d)\n", oldRect.mrDest.left, oldRect.mrDest.top, oldRect.mrDest.right, oldRect.mrDest.bottom, screenRect.mrDest.left, screenRect.mrDest.top, screenRect.mrDest.right, screenRect.mrDest.bottom);
        }
        else
        {
            ZRect rOverlap(oldRect.mrDest);
            rOverlap.Intersect(screenRect.mrDest);

            ZRect rDest(oldRect.mrDest);

            int64_t lw = rOverlap.left - rDest.left;
            int64_t mw = rOverlap.Width();
            int64_t rw = rDest.right - rOverlap.right;

            int64_t th = rOverlap.top - rDest.top;
            int64_t mh = rOverlap.Height();
            int64_t bh = rDest.bottom - rOverlap.bottom;


            if (lw != 0)        // the three on the left
            {
                if (th != 0)
                {
                    // TL
                    ZRect rTL(rDest.left, rDest.top, rDest.left + lw, rDest.top + th);
                    ZPoint sourcePt(oldRect.mSourcePt);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rTL, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rTL:(%d,%d,%d,%d) sourcePt:(%d,%d)", rTL.left, rTL.top, rTL.right, rTL.bottom, sourcePt.x, sourcePt.y);

                }

                if (mh != 0)
                {
                    // L
                    ZRect rL(rDest.left, rOverlap.top, rDest.left + lw, rOverlap.bottom);
                    ZPoint sourcePt(oldRect.mSourcePt.x, oldRect.mSourcePt.y+th);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rL, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rL:(%d,%d,%d,%d) sourcePt:(%d,%d)\n", rL.left, rL.top, rL.right, rL.bottom, sourcePt.x, sourcePt.y);
                }

                if (bh != 0)
                {
                    // BL
                    ZRect rBL(rDest.left, rOverlap.bottom, rOverlap.left, rDest.bottom);
                    ZPoint sourcePt(oldRect.mSourcePt.x, oldRect.mSourcePt.y+th+mh);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rBL, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rBL:(%d,%d,%d,%d) sourcePt:(%d,%d)\n", rBL.left, rBL.top, rBL.right, rBL.bottom, sourcePt.x, sourcePt.y);
                }
            }

            if (mw != 0)            // above and below
            {
                if (th != 0)
                {
                    // T
                    ZRect rT(rOverlap.left, rDest.top, rOverlap.right, rDest.top + th);
                    ZPoint sourcePt(oldRect.mSourcePt.x+lw, oldRect.mSourcePt.y);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rT, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rT:(%d,%d,%d,%d) sourcePt:(%d,%d)\n", rT.left, rT.top, rT.right, rT.bottom, sourcePt.x, sourcePt.y);
                }

                if (bh != 0)
                {
                    // B
                    ZRect rB(rOverlap.left, rOverlap.bottom, rOverlap.right, rDest.bottom);
                    ZPoint sourcePt(oldRect.mSourcePt.x+lw, oldRect.mSourcePt.y+th+mh);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rB, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rB:(%d,%d,%d,%d) sourcePt:(%d,%d)\n", rB.left, rB.top, rB.right, rB.bottom, sourcePt.x, sourcePt.y);
                }
            }

            if (rw != 0)        // the three on the right
            {
                if (th != 0)
                {
                    // TR
                    ZRect rTR(rOverlap.right, rDest.top, rDest.right, rOverlap.top);
                    ZPoint sourcePt(oldRect.mSourcePt.x+lw+mw, oldRect.mSourcePt.y);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rTR, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rTR:(%d,%d,%d,%d) sourcePt:(%d,%d)\n", rTR.left, rTR.top, rTR.right, rTR.bottom, sourcePt.x, sourcePt.y);
                }

                if (mh != 0)
                {
                    // R
                    ZRect rR(rOverlap.right, rOverlap.top, rDest.right, rOverlap.bottom);
                    ZPoint sourcePt(oldRect.mSourcePt.x+lw+mw, oldRect.mSourcePt.y+th);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rR, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rR:(%d,%d,%d,%d) sourcePt:(%d,%d)\n", rR.left, rR.top, rR.right, rR.bottom, sourcePt.x, sourcePt.y);
                }

                if (bh != 0)
                {
                    // BR
                    ZRect rBR(rOverlap.right, rOverlap.bottom, rDest.right, rDest.bottom);
                    ZPoint sourcePt(oldRect.mSourcePt.x+lw+mw, oldRect.mSourcePt.y+th+mh);
                    newList.emplace_back(ZScreenRect(oldRect.mpSourceBuffer, rBR, sourcePt, oldRect.mnZ));
                    DebugVisibilityOutput("rBR:(%d,%d,%d,%d) sourcePt:(%d,%d)\n", rBR.left, rBR.top, rBR.right, rBR.bottom, sourcePt.x, sourcePt.y);
                }
            }
        }
    }

    ZScreenRect top(screenRect);
    top.mnZ = ++mnBuildingZ;
    newList.push_back(std::move(top));

    // No render flags are set here: they promise that this list is the one being composited from, which
    // isn't so until CommitVisibilityList.
    mBuildingList = newList;
    return true;
}

void ZScreenBuffer::ResetVisibilityList()
{
    const std::lock_guard<std::mutex> surfaceLock(mScreenRectListMutex);
    mBuildingList.clear();
    mBuildingShadows.clear();
    mnBuildingZ = 0;
}

void ZScreenBuffer::CommitVisibilityList()
{
    const std::lock_guard<std::mutex> surfaceLock(mScreenRectListMutex);

    mScreenRectList.swap(mBuildingList);
    mBuildingList.clear();
    mShadowList.swap(mBuildingShadows);
    mBuildingShadows.clear();

    // Every window in a new list has to be copied once, whatever its own dirty flag says: the splits have
    // changed, so the regions it owns on this surface are not those its last copy filled. This is also how
    // the resize and restore paths ask for a full redraw.
    for (auto& sr : mScreenRectList)
    {
        if (sr.mpSourceBuffer->mRenderState != ZBuffer::eRenderState::kBusy_SkipRender) // a busy window will set it itself when it finishes
            sr.mpSourceBuffer->mRenderState = ZBuffer::kReadyToRender;
    }
}

void ZScreenBuffer::AbandonVisibilityList()
{
    const std::lock_guard<std::mutex> surfaceLock(mScreenRectListMutex);
    mBuildingList.clear();
    mBuildingShadows.clear();
}

void ZScreenBuffer::AddShadowCaster(tZBufferPtr pShadow, const ZRect& rDest, uint32_t nAlpha, const ZRect& rClip)
{
    if (!pShadow || nAlpha == 0)
        return;

    const std::lock_guard<std::mutex> surfaceLock(mScreenRectListMutex);
    mBuildingShadows.push_back(ZShadowCaster{ pShadow, rDest, nAlpha, mnBuildingZ, rClip });
}

void ZScreenBuffer::AddDim(uint32_t nCol, const ZRect& rExcept, uint32_t nRingCol, int64_t nRingWidth)
{
    const std::lock_guard<std::mutex> surfaceLock(mScreenRectListMutex);

    // Everything in rOuter but rHole, as the bands round it.
    auto AddAround = [&](const ZRect& rOuter, const ZRect& rHole, uint32_t nBandCol)
    {
        const ZRect bands[] =
        {
            ZRect(rOuter.left, rOuter.top, rOuter.right, rHole.top),
            ZRect(rOuter.left, rHole.bottom, rOuter.right, rOuter.bottom),
            ZRect(rOuter.left, rHole.top, rHole.left, rHole.bottom),
            ZRect(rHole.right, rHole.top, rOuter.right, rHole.bottom),
        };
        for (const ZRect& r : bands)
        {
            if (r.right > r.left && r.bottom > r.top)
                mBuildingShadows.push_back(ZShadowCaster{ nullptr, r, nBandCol, mnBuildingZ });
        }
    };

    ZRect rHole(rExcept);
    if (rHole.Width() <= 0 || rHole.Height() <= 0 || !rHole.Intersect(mSurfaceArea))
    {
        mBuildingShadows.push_back(ZShadowCaster{ nullptr, mSurfaceArea, nCol, mnBuildingZ });
        return;
    }

    ZRect rRing(rHole);
    rRing.Inflate(nRingWidth, nRingWidth);
    rRing.Intersect(mSurfaceArea);
    AddAround(rRing, rHole, nRingCol);
    AddAround(mSurfaceArea, rRing, nCol);
}

void ZScreenBuffer::PaintShadows(ZBuffer* pDst, const ZScreenRect& sr, const ZRect& rAbs, const ZPoint& dstOffset)
{
    for (auto& caster : mShadowList)
    {
        if (sr.mnZ >= caster.mnZ)       // the caster itself, its children, and anything in front of it
            continue;

        ZRect rArea(rAbs);
        if (!rArea.Intersect(caster.mrDest) || (caster.mrClip.Width() > 0 && !rArea.Intersect(caster.mrClip)))
            continue;

        ZRect rDst(rArea.OffsetRect(dstOffset));
        if (!caster.mpShadow)
        {
            pDst->FillAlpha(caster.mnAlpha, &rDst);
            continue;
        }

        ZRect rSrc(rArea.OffsetRect(ZPoint(-caster.mrDest.left, -caster.mrDest.top)));
        pDst->BltAlpha(caster.mpShadow.get(), rSrc, rDst, caster.mnAlpha, nullptr, ZBuffer::kAlphaBlend);
    }
}

tZBufferPtr ZScreenBuffer::RenderRectShadow(int64_t nWidth, int64_t nHeight, float fRadius, uint32_t nCol)
{
    // A blurred box is separable: its alpha is its blurred profile across times its blurred profile down,
    // and a box convolved with a gaussian is a difference of two erfs. Two short vectors, not a full blur
    // over a dialog-sized buffer.
    const int64_t nPad = (int64_t)std::ceil(fRadius);
    const float fK = 1.0f / (std::max(fRadius / 3.0f, 0.5f) * std::sqrt(2.0f));     // sigma as ZBuffer::Blur
    auto profile = [&](int64_t nLen)
    {
        std::vector<float> p(nLen + nPad * 2);
        for (int64_t i = 0; i < (int64_t)p.size(); i++)
        {
            const float c = (float)(i - nPad) + 0.5f;      // pixel center, from the box's near edge
            p[i] = 0.5f * (std::erf(c * fK) - std::erf((c - (float)nLen) * fK));
        }
        return p;
    };
    const std::vector<float> px(profile(nWidth));
    const std::vector<float> py(profile(nHeight));

    tZBufferPtr pShadow(new ZBuffer());
    pShadow->Init(px.size(), py.size());
    pShadow->mbHasAlphaPixels = true;

    const uint32_t nRGB = nCol & 0x00ffffff;
    uint32_t* pDst = pShadow->mpPixels;
    for (float fy : py)
        for (float fx : px)
            *pDst++ = (uint32_t(fx * fy * 255.0f + 0.5f) << 24) | nRGB;

    return pShadow;
}
