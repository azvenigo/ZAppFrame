#pragma once

#include <list>
#include "ZTypes.h"
#include "ZMessageSystem.h"
#include "ZTransformable.h"
#include "ZGUIHelpers.h"
#include "ZGUIStyle.h"
#include "ZInput.h"
#include "ZScreens.h"
#include <atomic>
#include <mutex>
#include <vector>
#ifdef _WIN64
#include "windows.h"
#endif


class ZWin;
class ZBuffer;
class ZScreenBuffer;
class ZMainWin;

typedef std::list<ZWin*> tWinList;

typedef std::map< std::string, tWinList > tGroupNameToWinList;

// The mouse cursor a window wants while the mouse is over it, or captured by it (see ZWin::CursorWanted).
// The platform layer owns the cursors themselves; this only says which one.
enum eCursor : int32_t
{
    kCursorArrow = 0,
    kCursorHand,        // dragging the thing under it about
    kCursorCrop,        // a drag will mark out a region
    kCursorZoom,        // the wheel and a click will zoom
    kCursorSizeWE,      // a drag moves a left or right edge
    kCursorSizeNS,      // a top or bottom edge
    kCursorSizeNWSE,    // a top left or bottom right corner
    kCursorSizeNESW,    // a top right or bottom left corner
    kCursorRotate,      // a drag turns the picture
    kCursorPoint,       // a click picks the thing under it
    kCursorNone,        // no pointer at all
    kCursorCount
};

extern ZMainWin* gpMainWin;

// Keeps a window, and the windows it is in, from being freed while a thread that doesn't own it is using
// it. The mouse is walked down the tree on the main window's thread and the tooltip and cursor are asked
// for on the main one, while any window's own thread may be closing a dialog under them. A window deleted
// while pinned is shut down as usual and freed when the last pin goes. Nothing waits.
class ZWinPin
{
public:
    ZWinPin() {}
    explicit ZWinPin(ZWin* pWin);       // only while pWin can't go: its parent's list, or gInput, locked
    ZWinPin(ZWinPin&& rhs) noexcept : mChain(std::move(rhs.mChain)) { rhs.mChain.clear(); }
    ZWinPin& operator=(ZWinPin&& rhs) noexcept { mChain.swap(rhs.mChain); return *this; }
    ZWinPin(const ZWinPin&) = delete;
    ZWinPin& operator=(const ZWinPin&) = delete;
    ~ZWinPin();

    ZWin* Get() const { return mChain.empty() ? nullptr : mChain.front(); }
    ZWin* operator->() const { return Get(); }
    explicit operator bool() const { return !mChain.empty(); }

private:
    std::vector<ZWin*> mChain;          // it, its parent, and so on up
};

class ZWin : public IMessageTarget, public ZTransformable
{
    friend class ZWinPin;
public:
    enum eTransformType
    {
        kNone       = 0,
        kFade       = 1,
        kSlideLeft  = 2,
        kSlideRight = 3,
        kSlideUp    = 4,
        kSlideDown  = 5,
        kSpinCW     = 6,
        kSpinCCW    = 7,
        kToOrFrom   = 8
    };

    ZWin();
    virtual ~ZWin();
    
    virtual bool        Init();
    virtual bool        Shutdown();
    virtual void        SignalShutdown();
    
public:   
    virtual ZWin*       GetTopWindow() { return (ZWin*)gpMainWin; }
    virtual ZWin*       GetParentWin() const { return mpParentWin; }
    virtual bool        SetParentWin(ZWin*);
    
    virtual bool        ChildAdd(ZWin* child, bool bAutoShow = true);
    virtual bool        ChildRemove(ZWin* child);
    virtual bool        ChildDelete(ZWin* child);
    virtual void        ChildDeleteAll();
    
    virtual bool        ChildExists(ZWin* child);
    
    virtual bool        ChildToFront(ZWin* child); 
    virtual bool        ChildToBack(ZWin* child);  
    
public:

    virtual void        SetArea(const ZRect& newArea);
    const ZRect&        GetArea() const { return mAreaInParent; }
    
    virtual void        Arrange(ZGUI::ePosition pos, const ZRect &outerRect, int64_t padding = 0);
    static  void        ArrangeWindows(tWinList windows, ZRect rArea, ZGUI::Style& style, int64_t nCols = -1, int64_t nRows = -1);    // -1: not given

    virtual void        MoveTo(int64_t newX, int64_t newY);
    
    // Frame of reference helpers
    virtual ZRect       AbsToLocal(const ZRect& rAbsolute);
    virtual ZRect       LocalToAbs(const ZRect& rLocal);

    virtual ZRect       ParentToLocal(const ZRect& rParent);
    virtual ZRect       LocalToParent(const ZRect& rLocal);

    virtual void        AbsToLocal(int64_t& x, int64_t& y);
    virtual void        LocalToAbs(int64_t& x, int64_t& y);

    
    virtual bool        IsPointInWindowScreenCoordinates(int64_t screenX, int64_t screenY);
    virtual bool        IsPointInWindowWindowCoordinates(int64_t x, int64_t y);
    bool                IsPointInDraggedChild(int64_t screenX, int64_t screenY);    // one on another monitor, outside our own area
    
    // IMessageTarget
    virtual bool        ReceiveMessage(const ZMessage& message);
    virtual bool        OnlyQueuesMessages() const { return true; }
    virtual std::string GetTargetName() { return msWinName; }                       // a unique target identifier

public:
    virtual void        SetVisible(bool bVisible = true);
    
    std::string         GetFullWinName();       // qualified by all its parents: A.B.C.D or main.quitdialog.ok
    const ZPoint&       GetLastMouseMove();

    tWinList            GetChildrenInGroup(const std::string& sGroup);
    // Asked by the platform's main loop, every pass, of whichever window has the mouse. So it runs on the
    // main thread, not this window's, and must only read simple state (flags, gInput). This lets the cursor
    // follow a modifier key going down with the mouse standing still.
    virtual eCursor     CursorWanted() { return kCursorArrow; }

    tGroupNameToWinList GetChildGroups();        // group name to the child windows in it; children in no group are left out
    ZRect               GetBounds(const tWinList& list);


    ZWin*               GetChildWindowByWinName(const std::string& sWinName);
    ZWin*               GetChildWindowByWinNameRecursive(const std::string& sWinName);
    ZWinPin             GetChildWindowByPoint( int64_t x, int64_t y );
    bool                ShuttingDown() const { return mbShutdownFlag; }

public:
    virtual bool        ProcessCursorMessage(const ZMessage& message);
    virtual bool        OnChar(uint32_t c);     // a Unicode character, or a control code
    virtual bool        OnKeyDown(uint32_t key);
    virtual bool        OnKeyUp(uint32_t key);

    virtual bool        OnMouseDownL(int64_t x, int64_t y);
    virtual bool        OnMouseUpL(int64_t x, int64_t y);

    virtual bool        OnMouseDownR(int64_t x, int64_t y);
    virtual bool        OnMouseUpR(int64_t x, int64_t y);

    virtual bool        OnMouseMove(int64_t x, int64_t y);

    virtual bool        OnMouseWheel(int64_t x, int64_t y, int64_t nDelta);
    virtual bool        OnMouseHover(int64_t x, int64_t y);

    virtual bool        OnMouseIn();
    virtual bool        OnMouseOut();

    bool                SetFocus();

    virtual bool        SetCapture();
    virtual bool        ReleaseCapture();
    virtual bool        AmCapturing();
    
public:
    virtual void        Invalidate();       // marks this for repainting
    virtual void        InvalidateChildren();

    virtual void        ComputeAreas();

    // Held while a window and its descendants recompute their absolute areas, and by the main thread while
    // it walks the windows for visibility. Without it the walk could catch a dialog that had moved and
    // children that hadn't yet.
    static std::recursive_mutex& AreaMutex();

    // Recomputes everything about this window's appearance that is derived from global look state:
    // gAppPalette, gM, the global ZGUI::Style objects, fonts. The counterpart to ComputeAreas(), which owns
    // geometry.
    //
    // A window does its styling here, not in its constructor or inline in Init(), so that it can be done
    // again when the palette changes; Init() calls it before building children.
    //
    // Always runs on this window's thread: it is reached by the "compute_looks" message, so it is
    // serialized against Paint() and Process() like every other handler. Never call it across threads; use
    // PostComputeLooks. An override does its own work and then calls the base, which propagates to the
    // children and invalidates, so children always restyle after their parent.
    virtual void        ComputeLooks();
    void                PostComputeLooks();         // thread-safe trigger: queues "compute_looks" on this window

    static ZRect        srVisibleIn;                // what the part of the walk now underway is clipped to; empty for nothing. Under AreaMutex
    virtual bool        ComputeVisibility();        // adds this window's area to the ZScreenBuffer's list, then its children's, which are on top

    // A soft shadow the compositor lays over whatever is behind this window (see
    // ZScreenBuffer::AddShadowCaster). A col of 0 turns it off.
    void                    SetDropShadow(uint32_t col, ZPoint offset, float radius);
    void                    SetDropShadow();    // the house one: dialogs, menus and popups

    // Rounds the window itself: outside the arc is whatever is behind it, shadow and all, whichever windows
    // that is. The window still paints its whole rect, and should paint its corners in its edge's color, as
    // the pixels the arc goes through are blended from it. For one that floats over others. 0 is square.
    void                    SetCornerRadius(int64_t nRadius);

    // The parts of the window (in its own coordinates) where whatever is behind it shows, as far as the
    // alpha of the pixels it paints there lets it. For one whose outline isn't a rectangle; the rest of it
    // is still opaque. Call it before the window is added.
    void                    SetSeeThrough(const std::vector<ZRect>& areas) { mSeeThrough = areas; }

    // Lays a col over the whole of the app behind this window while it is up, for a dialog that wants the
    // eye to itself. Its alpha is how strong; 0 turns it off. rExcept, in screen space, is left as it is,
    // with a line of nRingCol around it: one part of the app pointed out while the rest steps back.
    void                    SetDimBehind(uint32_t col = 0x90000000);
    void                    SetDimBehind(uint32_t col, const ZRect& rExcept, uint32_t nRingCol, int64_t nRingWidth);

    virtual bool        OnParentAreaChange();       // called on every window below one whose area changed, for those that rearrange themselves
    virtual void        RenderToBuffer(tZBufferPtr pTexture, const ZRect& rAbsSrc, const ZRect& rDst, ZWin* pThis = nullptr); // draws a window and all its children to a destination; not part of the normal rendering loop. pThis: the window asking, left out if it is a child
    virtual bool        PaintFromParent();          // copies the parent's pixels into this one's, for transparency
    bool                PaintFromBehind();          // the same, with the siblings under this window drawn over it: for one that lies on others of its parent
    virtual void        TransformIn();
    virtual void        TransformOut();
    virtual void        TransformTo(ZTransformation& to, int64_t nDuration);

protected:
    virtual bool        Process();              // for computation, simulation and so on. Returns true if anything was done
    virtual bool        Paint();
    inline  bool        PrePaintCheck()
    {
        return mbInvalid && mbVisible && mbInitted && mbPaints && mpSurface;
    }

    // Called by whoever is about to call Paint() on an invalid window: takes the surface out of the
    // compositor's reach while it is being written. See Invalidate() for the other half.
    void                BeginRepaint();

    // Called by this window's thread once Paint() has returned, with no lock held: invalidates the
    // children that copied their ground from the surface that has just changed.
    void                InvalidateDependents();


    // Window Threading
    static bool             WindowThreadProc(void* pContext);
    std::thread             mThread;
    std::mutex              mMessageQueueMutex;
    std::mutex              mShutdownMutex;     // this window can't shut down while it is held
    std::recursive_mutex    mChildListMutex;
    std::atomic<bool>       mbShutdownFlag;
    std::condition_variable mWorkToDoCV;


    virtual bool            HandleMessage(const ZMessage& message);



protected:
    tZBufferPtr             mpSurface;

    // The compositor copies from mpPresented, never mpSurface. Paint() draws into mpSurface and publishes
    // each finished frame here, so a window that is nearly always mid-paint still has a whole frame on
    // offer.
    tZBufferPtr             mpPresented;
    void                    SizePresented();
    void                    PublishFrame();
    ZPoint                  mMouseDownOffset;
    tWinList                mChildList;         // under mChildListMutex

    // The children in list order, for going through them without holding the lock.
    std::vector<ZWinPin>    PinChildren();

    static void             ShutdownAndDelete(ZWin* pChild);     // already off its parent's list
    int32_t                 mnPins = 0;                     // both under ZWinPin's mutex
    bool                    mbDeleteWhenUnpinned = false;
    ZWin*                   mpParentWin;
    std::atomic<bool>       mbInvalid;
    std::atomic<uint32_t>   mnInvalidations = 0;    // by other threads; see Invalidate()
    bool                    mbInvalidateParentWhenInvalid;

    // Set the first time this window takes its ground from its parent (PaintFromParent). From then on a
    // repaint of the parent has to be followed by a repaint of this (see InvalidateDependents).
    bool                    mbPaintsFromParent = false;
    bool                    mbPaintsFromBehind = false;     // the same of the siblings under it

    uint32_t                mDropShadowCol = 0;
    ZPoint                  mDropShadowOffset;
    float                   mDropShadowRadius = 0.0f;
    tZBufferPtr             mpDropShadow;       // the mask, for the size it was last rendered at
    std::atomic<int64_t>    mnCornerRadius = 0;
    std::vector<ZRect>      mSeeThrough;
    uint32_t                mDimBehindCol = 0;
    ZRect                   mrDimExcept;
    uint32_t                mDimRingCol = 0;
    int64_t                 mnDimRingWidth = 0;

    tMessageList            mMessages;

public:
    std::string             msWinName;
    std::string             msWinGroup; // optional

    // Its own lock: a window's thread changes its tip while the main thread reads it to show.
    void SetTooltip(const std::string& sTip)
    {
        const std::lock_guard<std::mutex> lock(mTooltipMutex);
        msTooltip = sTip;
    }

    std::string GetTooltip() const
    {
        const std::lock_guard<std::mutex> lock(mTooltipMutex);
        return msTooltip;
    }

    ZGUI::Style             mTooltipStyle;

private:
    mutable std::mutex      mTooltipMutex;
    std::string             msTooltip;

public:

    // OWNERSHIP: the window that creates another routinely assigns its style and then tweaks fields on it
    // (pos, padding, a caption color), so a window's ComputeLooks() must not unconditionally reset mStyle:
    //
    //   - A window's ComputeLooks() re-applies its own default only while mbStyleFromOwner is false.
    //   - Once an owner has called SetStyle(), re-applying the owner's intent on a theme change is that
    //     owner's job, in its own ComputeLooks(), which runs first.
    //
    // Assign through SetStyle(), not to mStyle directly: after a direct assignment the default wins back on
    // the next restyle.
    ZGUI::Style             mStyle;
    bool                    mbStyleFromOwner;   // an owner called SetStyle(); this window's default no longer applies

    void SetStyle(const ZGUI::Style& style)
    {
        mStyle = style;
        mbStyleFromOwner = true;
    }

    // For an owner that tweaks fields of a child's style without replacing all of it
    // (pForm->OwnStyle().bgCol = ...). It claims ownership as SetStyle does, or the tweak would be lost the
    // next time that child recomputes its own default.
    //
    // A child not yet added has no style to tweak, and once claimed would never be given one, so it gets
    // its default here first.
    ZGUI::Style& OwnStyle()
    {
        if (!mbStyleFromOwner && mStyle.Uninitialized())
            ComputeLooks();
        mbStyleFromOwner = true;
        return mStyle;
    }

    ZRect                   mAreaLocal;
    ZRect                   mAreaInParent;
    ZRect                   mAreaAbsolute;

    
    // Behavior
    bool                    mbInitted;
    bool                    mbVisible;
    bool                    mbAcceptsCursorMessages;

    bool                    mbTransformable;
    eTransformType          mTransformIn;
    eTransformType          mTransformOut;
    ZTransformation         mToOrFrom;
    int64_t                 mnTransformInTime;
    int64_t                 mnTransformOutTime;
    int64_t                 mIdleSleepMS;
    bool                    mbAcceptsFocus;
    bool                    mbPaints;   // whether this window has its own surface and painting, or only children
};

typedef std::shared_ptr<ZWin> tZWinPtr;




class ZWinDialog : public ZWin
{
public:
    enum eBehavior : uint8_t
    {
        None = 0,
        Draggable           = 1,
        OKButton            = 1 << 1,
        CancelButton        = 1 << 2,
    };

    ZWinDialog();

    virtual void    ComputeLooks();
    virtual bool    Init();
    virtual bool    Shutdown();
    virtual bool    OnMouseDownL(int64_t x, int64_t y);
    virtual bool    OnMouseUpL(int64_t x, int64_t y);
    virtual bool    OnMouseMove(int64_t x, int64_t y);
    virtual bool    HandleMessage(const ZMessage& message);

    virtual bool    OnKeyDown(uint32_t key);

protected:
    virtual bool    Paint();
    virtual void    OnOK();
    virtual void    OnCancel();

    virtual bool    ComputeVisibility();
    virtual bool    IsPointInWindowScreenCoordinates(int64_t screenX, int64_t screenY);

    // A draggable dialog goes to another monitor when the pointer does (ZScreens), and is only shown and
    // only clicked on the one it is on.
    void            DragTo(int64_t x, int64_t y);       // the pointer, in the screen buffer's space
    void            EndDragging();
    void            GoToScreen(int64_t nScreen);
    void            PlaceOnScreen();            // again, where it was on the monitor it is on: its region has moved
    void            ComeBack();                 // to the middle of the main window
    ZRect           ScreenArea() const;         // its monitor's region
    virtual void    FitScreen() {}              // on another monitor: a dialog sized to the window can lay itself out for ScreenArea()
    void            MoveInto(const ZRect& rRegion);     // all of it, or as much as fits with the top left corner

    std::atomic<int64_t> mnScreen;              // 0 for the main window's
    ZPoint          mOnScreen;                  // from its region's top left
    ZPoint          mScreenSize;                // the region's
    bool            mbDragging;
    bool            mbCrossed;                  // this drag has changed monitors

public:
    uint8_t     mBehavior;
    std::string msOnOKMessage;
    std::string msPreviousFocusWin;
};




inline
void ZWin::LocalToAbs(int64_t& nXPosition, int64_t& nYPosition)
{
    ZWin* pWin = this;
    while(pWin)
    {
        nXPosition += pWin->GetArea().left;
        nYPosition += pWin->GetArea().top;
        pWin = pWin->GetParentWin();
    }
}

inline
void ZWin::AbsToLocal(int64_t& x, int64_t& y)
{
    int64_t nXFactor = 0;
    int64_t nYFactor = 0;
    
    LocalToAbs(nXFactor, nYFactor);
    x -= nXFactor;
    y -= nYFactor;
}

inline
ZRect ZWin::LocalToAbs(const ZRect& rLocal)
{
    ZRect rAbsolute(rLocal);
    rAbsolute.Offset(mAreaAbsolute.left, mAreaAbsolute.top);
    return rAbsolute;
}


inline
ZRect ZWin::AbsToLocal(const ZRect& rAbsolute)
{
    ZRect rLocal(rAbsolute);
    rLocal.Offset(-mAreaAbsolute.left, -mAreaAbsolute.top);
    return rLocal;
}

inline
ZRect ZWin::ParentToLocal(const ZRect& rParent)
{
    ZRect rLocal(rParent);
    rLocal.Offset(-mAreaInParent.left, -mAreaInParent.top);
    return rLocal;
}

inline
ZRect ZWin::LocalToParent(const ZRect& rLocal)
{
    ZRect rParent(rLocal);
    rParent.Offset(mAreaInParent.left, mAreaInParent.top);
    return rParent;
}


inline
bool ZWin::IsPointInWindowWindowCoordinates(int64_t x, int64_t y) 
{
    return mAreaInParent.PtInRect( x, y );
}

inline
bool ZWin::IsPointInWindowScreenCoordinates(int64_t screenX, int64_t screenY) 
{
    return mAreaAbsolute.PtInRect(screenX, screenY) || (ZScreens::Holding() && IsPointInDraggedChild(screenX, screenY));
}

