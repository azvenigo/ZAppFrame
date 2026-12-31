#pragma once

#include "ZBuffer.h"
#include "ZGraphicSystem.h"
#include <array>
#include <vector>


class ZScreenRect
{
public:
    ZScreenRect();
    ZScreenRect(tZBufferPtr pSourceBuffer, ZRect rDest, ZPoint sourcePt, int32_t nZ = 0) 
    { 
        mpSourceBuffer = pSourceBuffer; 
        mrDest = rDest;
        mSourcePt = sourcePt;
        mnZ = nZ;
    }

    ZScreenRect(const ZScreenRect& rhs)
    {
        mpSourceBuffer = rhs.mpSourceBuffer;
        mrDest = rhs.mrDest;
        mSourcePt = rhs.mSourcePt;
        mnZ = rhs.mnZ;
    }

public:
    tZBufferPtr mpSourceBuffer;
    ZRect       mrDest;
    ZPoint      mSourcePt;
    int32_t     mnZ = 0;        // the order its window was added to the visibility walk; higher is in front
};


typedef std::list<ZScreenRect> tScreenRectList;

// A soft shadow a window casts over whatever is behind it. A window owns only its own rect, so it can't
// draw this itself: the compositor lays it over each window behind the caster as that window is copied in,
// which keeps it under the caster's children and anything else in front.
struct ZShadowCaster
{
    tZBufferPtr mpShadow;       // an alpha mask, see ZScreenBuffer::RenderRectShadow; none for a flat dim
    ZRect       mrDest;         // where the mask lands on screen
    uint32_t    mnAlpha;        // overall strength; for a dim, its ARGB
    int32_t     mnZ;            // the caster's place in the walk; only windows below it are darkened
    ZRect       mrClip;         // where it may fall; empty for anywhere
    int64_t     mnCorners = 0;  // not a shadow but the caster's own rounded corners, of this radius: mpShadow is its frame
    std::vector<ZRect> seeThrough;  // nor this: the parts of the caster (on screen) its own alpha lays over what is behind; mpShadow is its frame
};
typedef std::list<ZShadowCaster> tShadowCasterList;



class ZScreenBuffer : public ZBuffer
{
public:
    ZScreenBuffer();
    virtual ~ZScreenBuffer();
    bool    Init(int64_t nWidth, int64_t nHeight, ZGraphicSystem* pGraphicSystem);
    bool    Shutdown();

    void    EnableRendering(bool bEnable = true);   // for pausing rendering temporarily while creating/destroying surfaces

    void    BeginRender();

    void    EndRender();


    // Visibility.
    //
    // The recompute builds in two phases because it can fail half way: ZWin::ComputeVisibility try_locks
    // each window's child list and bails out when a window is busy on its own thread. The walk runs back to
    // front, so a bail-out drops the windows nearest the front, and the splits already computed for those
    // behind don't allow for them. Compositing such a list would draw windows over ones in front of them.
    //
    // So Add builds into a staging list, and nothing is published, nor any redraw granted, until Commit
    // says the whole walk succeeded. Abandon drops a half-built list and keeps the last good one for this
    // frame; mbVisibilityNeedsComputing stays set, so the next frame retries.
    void    ResetVisibilityList();                  // start a fresh build; does not disturb the live list
    bool    AddScreenRectAndComputeVisibility(const ZScreenRect& screenRect);
    void    AddRoundedAndComputeVisibility(const ZScreenRect& screenRect, const ZRect& rWindow, int64_t nRadius);  // rWindow is all of it, screenRect the part shown
    void    AddSeeThroughAndComputeVisibility(const ZScreenRect& screenRect, const std::vector<ZRect>& areas);  // areas on screen
    void    CommitVisibilityList();                 // publish the build, and mark every buffer in it for redraw
    void    AbandonVisibilityList();                // the walk failed; keep the list we were already using
    void    SetVisibilityComputingFlag(bool bSet) { mbVisibilityNeedsComputing = bSet; }
    bool    DoesVisibilityNeedComputing() { return mbVisibilityNeedsComputing; }
    size_t  GetVisibilityCount() { return mScreenRectList.size(); }

    int32_t RenderVisibleRects();   // returns number of rects that needed rendering
    void    CopyVisibleRects(ZBuffer* pDst, const ZRect& rAbs);    // the windows under rAbs, into pDst at its origin

    // Drop shadows. Added during the visibility walk, right after the casting window's own rect, and
    // published or abandoned with the rest of the list.
    void    AddShadowCaster(tZBufferPtr pShadow, const ZRect& rDest, uint32_t nAlpha, const ZRect& rClip = ZRect());
    void    AddDim(uint32_t nCol, const ZRect& rExcept = {}, uint32_t nRingCol = 0, int64_t nRingWidth = 0);  // the same, but one flat col over everything behind the window, except rExcept, with a ring around that
    void    AddCorners(tZBufferPtr pFrame, const ZRect& rWindow, int64_t nRadius, const ZRect& rClip = ZRect());   // last, so the window's own shadow is under them
    void    AddSeeThrough(tZBufferPtr pFrame, const ZRect& rWindow, const std::vector<ZRect>& areas, const ZRect& rClip = ZRect());    // the same
    static tZBufferPtr RenderRectShadow(int64_t nWidth, int64_t nHeight, float fRadius, uint32_t nCol);   // a nWidth x nHeight box, its edges blurred over fRadius; the result is padded by fRadius on every side

    bool    RenderBuffer(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst);
    bool    PaintToSystem(const ZRect& rClip);

    bool    PaintToSystem();    // final transfer from internal surface


    // Dirty-rect compositing.
    //
    // Each window's surface carries its own dirty flag: ZWin::Paint() leaves it kReadyToRender, and
    // RenderVisibleRects drops it back to kFreeToModify once the pixels have been copied here. This surface
    // persists between frames, so a window whose flag is down doesn't need copying; on a still screen that
    // is all of them.
    //
    // The exception is anything drawn straight onto this surface after compositing: tooltips
    // (ZInput::Paint) and animator objects. Those pixels belong to no window, so when one moves or
    // disappears the ground it covered has to be rebuilt from the windows underneath, though none of them
    // changed. A restore rect asks for that, and its owner has to name both where the overlay is now and
    // where it was last frame.
    void    AddRestoreRect(const ZRect& r);         // recomposite here even if the windows are clean
    void    MarkChanged(const ZRect& r);            // an overlay drew here; include it in the upload
    void    ResetChanged();                         // call once at the top of a frame
    bool    GetChangedRect(ZRect& rOut) const;      // false: nothing was written this frame

    // Opens the device context. Returns false when the frame has nothing to send. Everything the frame will
    // draw must be in the changed region before this is called (see the .cpp). Overlays go between this and
    // EndPresent, since some animator objects push straight to the DC (see RenderBuffer).
    bool    BeginPresent();
    void    EndPresent();

protected:
    ZGraphicSystem*     mpGraphicSystem;

    tScreenRectList     mScreenRectList;    // the list being composited from
    tScreenRectList     mBuildingList;      // the recompute in progress; only published whole
    std::mutex          mScreenRectListMutex;   // guards both
    tShadowCasterList   mShadowList;        // same lifecycle as the two lists above
    tShadowCasterList   mBuildingShadows;
    int32_t             mnBuildingZ = 0;    // the walk's running count, see ZScreenRect::mnZ
    void    AddRect(const ZScreenRect& screenRect, int32_t nZ);                 // these under mScreenRectListMutex
    void    Composite(const ZScreenRect& sr, const ZRect& rPart);
    static std::array<ZRect, 4> CornerRects(const ZRect& rWindow, int64_t nRadius);
    void    PaintCorners(ZBuffer* pDst, const ZShadowCaster& caster, const ZRect& rArea, const ZPoint& dstOffset);
    void    PaintSeeThrough(ZBuffer* pDst, const ZShadowCaster& caster, const ZRect& rArea, const ZPoint& dstOffset);
    void    PaintShadows(ZBuffer* pDst, const ZScreenRect& sr, const ZRect& rAbs, const ZPoint& dstOffset);   // under mScreenRectListMutex
    bool                mbVisibilityNeedsComputing;
    bool                mbRenderingEnabled;
    bool                mbCurrentlyRendering;

    tRectList           mRestoreList;
    std::mutex          mRestoreListMutex;
    ZRect               mrChanged;          // bounding union of everything written this frame
    bool                mbAnythingChanged;  // mrChanged is only meaningful when this is set

#ifdef _WIN64
    PAINTSTRUCT         mPS;
    HDC                 mDC;
#endif
};

