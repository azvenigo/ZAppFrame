#include "ZWin.h"
#include "ZBuffer.h"
#include "ZDebug.h"
#include "ZGraphicSystem.h"
#include "zhelpers/StringHelpers.h"
#include "ZGUIHelpers.h"
#include "ZGUIStyle.h"
#include "ZAnimObjects.h"
#include "ZAnimator.h"
#include "ZTimer.h"
#include "ZWinBtn.h"
#include "Resources.h"
#include <iostream>
#include "ZScreenBuffer.h"
#include "ZInput.h"
#include "ZGUIStyle.h"

extern ZAnimator        gAnimator;
extern ZTimer           gTimer;

extern bool gbApplicationExiting;

const int64_t kDefaultTransformTime = 500;
const int64_t kDefaultIdleTime = 1000;

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif
using namespace std;

static std::mutex& PinMutex()
{
    static std::mutex pinMutex;
    return pinMutex;
}

ZWinPin::ZWinPin(ZWin* pWin)
{
    const std::lock_guard<std::mutex> lock(PinMutex());
    for (; pWin; pWin = pWin->mpParentWin)
    {
        mChain.push_back(pWin);
        pWin->mnPins++;
    }
}

// The window before the one it is in, so a child still finds its parent there as it goes.
ZWinPin::~ZWinPin()
{
    for (ZWin* pWin : mChain)
    {
        bool bDelete = false;
        {
            const std::lock_guard<std::mutex> lock(PinMutex());
            bDelete = --pWin->mnPins == 0 && pWin->mbDeleteWhenUnpinned;
        }
        if (bDelete)
        {
            pWin->SetParentWin(nullptr);
            delete pWin;
        }
    }
}

void ZWin::ShutdownAndDelete(ZWin* pChild)
{
    pChild->Shutdown();
    {
        const std::lock_guard<std::mutex> lock(PinMutex());
        if (pChild->mnPins > 0)
        {
            pChild->mbDeleteWhenUnpinned = true;
            return;
        }
    }
    pChild->SetParentWin(nullptr);
    delete pChild;
}

std::vector<ZWinPin> ZWin::PinChildren()
{
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    std::vector<ZWinPin> pins;
    pins.reserve(mChildList.size());
    for (ZWin* pChild : mChildList)
        pins.emplace_back(pChild);
    return pins;
}

ZWin::ZWin() : 
mMouseDownOffset(0,0),
mpParentWin(0),
mbInitted(false),
mbVisible(true),
mbAcceptsCursorMessages(false),
mbTransformable(false),
mbAcceptsFocus(false),
mbInvalid(true),
mbInvalidateParentWhenInvalid(false),
mpSurface(nullptr),
mTransformIn(kNone),
mTransformOut(kNone),
mnTransformInTime(kDefaultTransformTime),
mnTransformOutTime(kDefaultTransformTime),
mbShutdownFlag(false),
mIdleSleepMS(kDefaultIdleTime),
mTooltipStyle(gStyleTooltip),
mbStyleFromOwner(false),
mbPaints(true)
{
}

ZWin::~ZWin() 
{
    gAnimator.KillContextObjects(this);

    Shutdown();
    gInput.WindowGone(this);
}

bool ZWin::Init() 
{
    if (!mbInitted)
    {
        if (msWinName.empty())
            msWinName = gMessageSystem.GenerateUniqueTargetName();

#ifdef _DEBUG
        msDebugName = msWinName;
#endif

        gMessageSystem.RegisterTarget(this);

        mbShutdownFlag = false;

        mbInvalid = true;
        if (mAreaLocal.Width() > 0 && mAreaLocal.Height() > 0)
        {
            if (mbTransformable)
                ZTransformable::Init(mAreaAbsolute);

            if (mbPaints && mpSurface && (mpSurface->GetArea().Width() != mAreaLocal.Width() || mpSurface->GetArea().Height() != mAreaLocal.Height()))
            {
                mpSurface.reset(new ZBuffer());
                mpSurface->Init(mAreaAbsolute.Width(), mAreaAbsolute.Height());
            }
            SizePresented();
            if (mbTransformable)
                TransformIn();
        }

        mThread = std::thread(&WindowThreadProc, (void*)this);
        mbInitted = true;
    }
    return true;
}  

bool ZWin::Shutdown()
{
    if (mbInitted)
    {
        if (mbTransformable)
            TransformOut();
        SetVisible(false);

        SignalShutdown();
        mThread.join();

        const std::lock_guard<std::mutex> lock(mShutdownMutex); // prevent shutdown until this returns

        gMessageSystem.RemoveAllNotifications(this);

        if (!msWinName.empty())
            gMessageSystem.UnregisterTarget(this);

        ChildDeleteAll();

        gInput.WindowGone(this);    // now, not when it is freed: by then only part of it is left

        mbInitted = false;
    }
    return true;
}

// The flag is set under the lock the window's thread holds from its last look at it until it is waiting
// (WindowThreadProc). Without it the notify could land in between and go unheard, and Shutdown() would wait
// in join() for the thread's whole idle sleep.
void ZWin::SignalShutdown()
{
    {
        const std::lock_guard<std::mutex> lock(mMessageQueueMutex);
        mbShutdownFlag = true;
    }
    mWorkToDoCV.notify_one();
}

void ZWin::TransformIn()
{
    if (mTransformIn != kNone && mbTransformable)
    {
        ZRect rp;
        if (mpParentWin)
            rp.Set(mpParentWin->GetArea());
        else
            rp.Set(grFullArea);


        ZTransformation start(ZPoint(mAreaAbsolute.left, mAreaAbsolute.top), 1.0, 0, 255);
        ZTransformation end(ZPoint(mAreaAbsolute.left, mAreaAbsolute.top), 1.0, 0, 255);


        switch (mTransformIn)
        {
        case kFade:         start.mnAlpha = 0;                                  break;
        case kSlideLeft:    start.mPosition.x = rp.right;                       break;
        case kSlideRight:   start.mPosition.x = rp.left - mAreaLocal.Width();   break;
        case kSlideUp:      start.mPosition.y = rp.bottom;                      break;
        case kSlideDown:    start.mPosition.y = rp.top - mAreaLocal.Height();   break;
        case kSpinCW:       start.mRotation = -mnTransformInTime/100.0;         break;
        case kSpinCCW:      start.mRotation = mnTransformInTime / 100.0;        break;
        case kToOrFrom:     start = mToOrFrom;                                  break;
        }

        MoveTo(start.mPosition.x, start.mPosition.y);

        SetVisible();
        BeginRepaint();
        Paint();
        tZBufferPtr renderedBuf(new ZBuffer());
        renderedBuf->Init(mAreaInParent.Width(), mAreaInParent.Height());
        RenderToBuffer(renderedBuf, mAreaAbsolute, mAreaLocal, nullptr);

        tZBufferPtr backgroundBuf(new ZBuffer());
        backgroundBuf->Init(grFullArea.Width(), grFullArea.Height());
        GetTopWindow()->RenderToBuffer(backgroundBuf, grFullArea, grFullArea, this);

        ZAnimObject_TransformingImage* pImage = new ZAnimObject_TransformingImage(renderedBuf, backgroundBuf);

        pImage->StartTransformation(start);

        ZTransformation lastTrans(end);


        Sprintf(end.msCompletionMessage, "{move_to;x=%d;y=%d;target=%s},{set_visible;visible=1;target=%s}", end.mPosition.x, end.mPosition.y, GetTargetName().c_str(), GetTargetName().c_str());    // set visible on completion
        pImage->AddTransformation(end, mnTransformInTime);
        pImage->AddTransformation(lastTrans, 250);

        gAnimator.AddObject(pImage);
        SetVisible(false);

    }
}

void ZWin::TransformOut()
{
    if (mTransformOut != kNone && mbVisible && mbTransformable)
    {
        tZBufferPtr backgroundBuf(new ZBuffer());
        backgroundBuf->Init(grFullArea.Width(), grFullArea.Height());
        GetTopWindow()->RenderToBuffer(backgroundBuf, grFullArea, grFullArea, this);

        tZBufferPtr renderedBuf(new ZBuffer());
        renderedBuf->Init(mAreaInParent.Width(), mAreaInParent.Height());
        RenderToBuffer(renderedBuf, mAreaAbsolute, mAreaLocal, nullptr);

        ZAnimObject_TransformingImage* pImage = new ZAnimObject_TransformingImage(renderedBuf, backgroundBuf);
        ZTransformation start(ZPoint(mAreaAbsolute.left, mAreaAbsolute.top));
        ZTransformation end(start);


        pImage->StartTransformation(start);

        ZRect rp;
        if (mpParentWin)
            rp.Set(mpParentWin->GetArea());
        else
            rp.Set(grFullArea);

        switch (mTransformOut)
        {
        case kFade:         end.mnAlpha = 0;                                              break;
        case kSlideLeft:    end.mPosition.x = rp.left - mAreaLocal.Width();    break;
        case kSlideRight:   end.mPosition.x = rp.right;                        break;
        case kSlideUp:      end.mPosition.y = rp.top - mAreaLocal.Height();    break;
        case kSlideDown:    end.mPosition.y = rp.bottom;                       break;
        case kSpinCW:       end.mRotation = mnTransformInTime / 100.0;         break;
        case kSpinCCW:      end.mRotation = -mnTransformInTime / 100.0;        break;
        case kToOrFrom: end = mToOrFrom;                                       break;
        }

        pImage->AddTransformation(end, mnTransformOutTime);

        gAnimator.AddObject(pImage);
        SetVisible(false);
    }
}

void ZWin::TransformTo(ZTransformation& to, int64_t nDuration)
{
    if (mbTransformable)
    {
        tZBufferPtr backgroundBuf(new ZBuffer());
        backgroundBuf->Init(grFullArea.Width(), grFullArea.Height());
        GetTopWindow()->RenderToBuffer(backgroundBuf, grFullArea, grFullArea, this);

        tZBufferPtr renderedBuf(new ZBuffer());
        renderedBuf->Init(mAreaInParent.Width(), mAreaInParent.Height());
        RenderToBuffer(renderedBuf, mAreaAbsolute, mAreaLocal, nullptr);

        ZAnimObject_TransformingImage* pImage = new ZAnimObject_TransformingImage(renderedBuf, backgroundBuf);
        pImage->mbFullScreenDraw = true;
        ZTransformation start(ZPoint(mAreaAbsolute.left, mAreaAbsolute.top));
        pImage->StartTransformation(start);
        pImage->AddTransformation(to, nDuration);
        gAnimator.AddObject(pImage);

        MoveTo(to.mPosition.x, to.mPosition.y);
    }
}


void ZWin::Arrange(ZGUI::ePosition pos, const ZRect& outerRect, int64_t padding)
{
    SetArea(ZGUI::Arrange(mAreaInParent, outerRect, pos, padding, padding));
}

void ZWin::ArrangeWindows(tWinList windows, ZRect rArea, ZGUI::Style& style, int64_t nCols, int64_t nRows)
{
    assert(rArea.Width() > 0 && rArea.Height() > 0);
    if (windows.empty())
        return;

    if (nCols < 1)  // columns not given
    {
        nRows = 1;
        nCols = windows.size();
    }
    else if (nRows < 1) // rows not given
    {
        nCols = 1;
        nRows = windows.size();
    }

    int64_t nTotalHPadding = (nCols + 1) * style.pad.h;
    int64_t nTotalVPadding = (nRows + 1) * style.pad.v;

    int64_t w = (rArea.Width() - nTotalHPadding) / nCols;
    int64_t h = (rArea.Height() - nTotalVPadding) / nRows;

    assert(w > 0 && h > 0);

    tWinList::reverse_iterator childIt = windows.rbegin();
    for (int64_t row = 0; row < nRows; row++)
    {
        for (int64_t col = 0; col < nCols; col++)
        {
            ZRect r(w, h);
            r.Offset(rArea.left + style.pad.h * (col + 1) + col * w,     // past the columns to the left, and their padding
                rArea.top + style.pad.v * (row + 1) + row * h);    // likewise for the rows above

            (*childIt)->SetArea(r);

            childIt++;
            if (childIt == windows.rend())
                break;
        }
    }
}

bool ZWin::SetParentWin(ZWin* pNewParent)
{
    ZASSERT(pNewParent != this);

    mpParentWin = pNewParent;
    return true;
}

bool ZWin::ChildAdd(ZWin* child, bool bAutoShow)
{
    ZASSERT(child);

    child->SetParentWin(this);

    {
        const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
        ZASSERT_MESSAGE(find(mChildList.begin(), mChildList.end(), child) == mChildList.end(), "Child already added!");
        if (mChildList.empty())
            gMessageSystem.AddNotification("kill_child", this);
        mChildList.push_front(child);
    }

    child->ComputeAreas();
    child->ComputeLooks();      // styled before Init(), so an Init() override can build its children against a resolved style

    if (!child->Init())
    {
        ZASSERT(false);
        return false;
    }

    // If transforming in, let the animation end set visibility
    if (child->mTransformIn != kNone)
        bAutoShow = false;

    child->SetVisible(bAutoShow);

    return true;
}

bool ZWin::ChildRemove(ZWin* child)
{
    ZASSERT(child);
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (tWinList::iterator it = mChildList.begin(); it != mChildList.end(); it++)
    {
        if ((*it) == child)
        {
            mChildList.erase(it);
            child->SetParentWin(NULL);
            if (mChildList.empty())
                gMessageSystem.RemoveNotification("kill_child", this);
            return true;
        }
    }
    return false;
}

// Taken off the list first and deleted without the lock: deleting one waits for its thread, which may
// be looking something up in this list.
void ZWin::ChildDeleteAll()
{
    tWinList children;
    {
        const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
        if (mChildList.empty())
            return;
        children.swap(mChildList);
        gMessageSystem.RemoveNotification("kill_child", this);
    }

    for (auto pChild : children)        // signal them all first
        pChild->SignalShutdown();
    for (auto pChild : children)
        ShutdownAndDelete(pChild);
}
// Off the list first, under the lock, so of two callers deleting the same child only one gets it. Its
// mpParentWin is cleared only once its thread has stopped: the thread reads it while it paints
// (PaintFromParent, a button checking its parent is visible).
bool ZWin::ChildDelete(ZWin* pChild)
{
    if (!pChild)
        return false;

    {
        const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
        tWinList::iterator it = find(mChildList.begin(), mChildList.end(), pChild);
        if (it == mChildList.end())
            return false;

        mChildList.erase(it);
        if (mChildList.empty())
            gMessageSystem.RemoveNotification("kill_child", this);
    }

    ShutdownAndDelete(pChild);
    return true;
}

bool ZWin::ChildToFront(ZWin* child) 
{
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    auto it = std::find(mChildList.begin(), mChildList.end(), child);

    if(it != mChildList.end())
    {
        mChildList.remove(child);
        mChildList.push_front(child);
        child->Invalidate();
        Invalidate();
        gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
        return true;
    }

    return false;
}

bool ZWin::ChildToBack(ZWin* child)
{
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
   
    auto it = std::find(mChildList.begin(), mChildList.end(), child);
    if (it != mChildList.end())
    {
        mChildList.remove(child);
        mChildList.push_back(child);
        child->Invalidate();
        Invalidate();
        gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
        return true;
    }
    return false;
}

bool ZWin::ChildExists(ZWin* testChild)
{
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    return std::find(mChildList.begin(), mChildList.end(), testChild) != mChildList.end();
}

ZWin* ZWin::GetChildWindowByWinName(const string& sWinName)
{
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (tWinList::iterator it = mChildList.begin(); it != mChildList.end(); it++)
    {
        if ((*it)->msWinName == sWinName)
            return *it;
    }

    return NULL;
}

ZWin* ZWin::GetChildWindowByWinNameRecursive(const string& sWinName)
{
    ZWin* pChild = GetChildWindowByWinName(sWinName);
    if (pChild)
        return pChild;

    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (auto p : mChildList)
    {
        pChild = p->GetChildWindowByWinNameRecursive(sWinName);
        if (pChild)
            return pChild;
    }

    return NULL;
}


// Pinned while its parent's list is still locked, so it is there for as long as the caller wants it.
ZWinPin ZWin::GetChildWindowByPoint( int64_t x, int64_t y )
{
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);

    for (ZWin* pChild : mChildList)
    {
        if (pChild->mbVisible)
        {
            ZWinPin found(pChild->GetChildWindowByPoint(x, y));
            if (found)
                return found;
        }
    }

    if (IsPointInWindowScreenCoordinates(x, y))
        return ZWinPin(this);

    return ZWinPin();
}



bool ZWin::IsPointInDraggedChild(int64_t screenX, int64_t screenY)
{
    if (ZScreens::ScreenAt(screenX, screenY) == 0)
        return false;

    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (ZWin* pChild : mChildList)
    {
        if (pChild->mbVisible && pChild->mbAcceptsCursorMessages && pChild->IsPointInWindowScreenCoordinates(screenX, screenY))
            return true;
    }
    return false;
}

tWinList ZWin::GetChildrenInGroup(const std::string& sGroup)
{
    tWinList l;
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (auto pChild : mChildList)
    {
        if (pChild->msWinGroup == sGroup)
            l.push_back(pChild);
    }

    return l;
}

tGroupNameToWinList ZWin::GetChildGroups()
{
    tGroupNameToWinList groups;

    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (auto pChild : mChildList)
    {
        if (!pChild->msWinGroup.empty())
            groups[pChild->msWinGroup].push_back(pChild);
    }

    return groups;
}

ZRect ZWin::GetBounds(const tWinList& list)
{
    if (list.empty())
        return {};

    tWinList::const_iterator it = list.begin();
    ZRect rBounds((*it)->mAreaInParent);
    while (it != list.end())
    {
        rBounds.Union((*it++)->mAreaInParent);
    }

    return rBounds;
}




bool ZWin::SetFocus()
{
    mWorkToDoCV.notify_one();
    return mbAcceptsFocus && gInput.SetFocusWin(this);
}

bool ZWin::OnChar(uint32_t /*c*/)
{
    mWorkToDoCV.notify_one();
    return false;
}

bool  ZWin::OnKeyDown(uint32_t key) 
{
    mWorkToDoCV.notify_one();
    return false;
}

bool  ZWin::OnKeyUp(uint32_t key) 
{
    mWorkToDoCV.notify_one();
    return false;
}

bool  ZWin::ProcessCursorMessage(const ZMessage& message) 
{
    ZASSERT(message.GetType() == "cursor_msg");

    int64_t nX = 0;
    if (message.HasParam("x"))
        nX = SH::ToInt(message.GetParam("x"));
    int64_t nY = 0;
    if (message.HasParam("y"))
        nY = SH::ToInt(message.GetParam("y"));

    string sSubType = message.GetParam("subtype");

    // If this window doesn't have capture, then see if any child needs the cursor message
    if (!AmCapturing())
    {
        ZWinPin under;      // the click may close it, here or on its own thread
        {
            const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
            for (auto& child : mChildList)
            {
                if (child->mbVisible && child->mbAcceptsCursorMessages && child->IsPointInWindowScreenCoordinates(nX, nY))
                {
                    under = ZWinPin(child);
                    break;
                }
            }
        }
        if (under)
            return under->ProcessCursorMessage(message);
    }

    if (mbVisible)
    {
        AbsToLocal(nX, nY);

        if (sSubType == "move")
        {
            return OnMouseMove(nX, nY);
        }
        else if (sSubType == "l_down")
        {
            SetFocus();
            return OnMouseDownL(nX, nY);
        }
        else if (sSubType == "r_down")
        {
            SetFocus();
            return OnMouseDownR(nX, nY);
        }
        else if (sSubType == "l_up")
        {
            return OnMouseUpL(nX, nY);
        }
        else if (sSubType == "r_up")
        {
            return OnMouseUpR(nX, nY);
        }
        else if (sSubType == "wheel")
        {
            int64_t nDelta = SH::ToInt(message.GetParam("delta"));
            return OnMouseWheel(nX, nY, nDelta);
        }
        else if (sSubType == "hover")
        {
            return OnMouseHover(nX, nY);
        }
    }

    return false;
}


bool ZWin::Process() 
{
    return false; 
}

bool  ZWin::Paint()
{
    if (!PrePaintCheck())
        return false;

    // Another thread may be laying this window out: SetArea changes these under the surface's lock.
    // mAreaAbsolute isn't checked, a parent being moved changes it without that lock (ComputeAreas).
    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface->GetMutex());
    assert(mAreaLocal.Width() == mAreaInParent.Width());
    assert(mAreaLocal.Height() == mAreaInParent.Height());

    mbInvalid = false;
    mpSurface.get()->mRenderState = ZBuffer::kReadyToRender;
    return true;
}

// Keeps mpPresented the same size as mpSurface. A resized one shows nothing until the next publish.
void ZWin::SizePresented()
{
    if (!mbPaints || !mpSurface)
        return;
    if (!mpPresented)
        mpPresented.reset(new ZBuffer());

    const std::lock_guard<std::recursive_mutex> lk(mpPresented->GetMutex());
    const ZRect rBack(mpSurface->GetArea());
    const ZRect rFront(mpPresented->GetArea());
    if (rBack.Width() != rFront.Width() || rBack.Height() != rFront.Height())
    {
        mpPresented->Init(rBack.Width(), rBack.Height());
        mpPresented->mRenderState = ZBuffer::kBusy_SkipRender;
    }
}

// Copies the finished frame to the presented buffer. Copied, not swapped: windows that draw over their
// previous frame (trails, fades) still find it in mpSurface.
void ZWin::PublishFrame()
{
    if (!mbPaints || !mpSurface)
        return;
    SizePresented();

    const std::lock_guard<std::recursive_mutex> backLock(mpSurface->GetMutex());
    const std::lock_guard<std::recursive_mutex> frontLock(mpPresented->GetMutex());
    const ZRect r(mpSurface->GetArea());
    if (r.Width() != mpPresented->GetArea().Width() || r.Height() != mpPresented->GetArea().Height())
        return;
    memcpy(mpPresented->GetPixels(), mpSurface->GetPixels(), (size_t)(r.Width() * r.Height() * sizeof(uint32_t)));
    mpPresented->mRenderState = ZBuffer::kReadyToRender;
}

void ZWin::RenderToBuffer(tZBufferPtr pDest, const ZRect& rAbsSrc, const ZRect& rDst, ZWin* pThis)
{
    if (!mbInitted || !mbVisible || pThis == this)
        return;

    InvalidateChildren();

    ZRect rAbsIntersection(rAbsSrc);
    if (!rAbsIntersection.Intersect(mAreaAbsolute))
        return;


    ZRect rClippedSrc( AbsToLocal(rAbsIntersection));
    ZRect rClippedDst(rDst);

    rClippedDst.left += (rAbsIntersection.left - rAbsSrc.left);
    rClippedDst.top += (rAbsIntersection.top - rAbsSrc.top);
    rClippedDst.right = rClippedDst.left + rAbsIntersection.Width();
    rClippedDst.bottom = rClippedDst.top + rAbsIntersection.Height();

    if (!ZBuffer::Clip(mAreaLocal, pDest->GetArea(), rClippedSrc, rClippedDst))
        return;

    BeginRepaint();
    Paint();
    if (mbPaints && mpSurface)
    {
        mpSurface.get()->GetMutex().lock();
        pDest->Blt(mpSurface.get(), rClippedSrc, rClippedDst);
        mpSurface.get()->GetMutex().unlock();
    }

    const std::vector<ZWinPin> children(PinChildren());
    for (auto it = children.rbegin(); it != children.rend(); it++)
        (*it)->RenderToBuffer(pDest, rAbsIntersection, rClippedDst, pThis);
}

bool ZWin::PaintFromParent()
{
    if (!PrePaintCheck() || !mpParentWin || !mpParentWin->mpSurface)
        return false;

    mbPaintsFromParent = true;

    tZBufferPtr parentBuffer = mpParentWin->mpSurface;
    const lock_guard<recursive_mutex> surfaceLock(parentBuffer.get()->GetMutex());

    if (mpParentWin->mbVisible && !mpParentWin->mbInvalid)
    {
        mpSurface.get()->Blt(parentBuffer.get(), mAreaInParent, mAreaLocal, nullptr, ZBuffer::kAlphaSource);
        return true;
    }

    return false;
}

// The siblings are read from the frames they presented, so none of their paints is waited for.
bool ZWin::PaintFromBehind()
{
    mbPaintsFromBehind = true;
    if (!PaintFromParent())
        return false;

    std::vector<std::pair<tZBufferPtr, ZRect>> behind;
    {
        const std::lock_guard<std::recursive_mutex> lock(mpParentWin->mChildListMutex);
        const auto it = std::find(mpParentWin->mChildList.begin(), mpParentWin->mChildList.end(), this);
        for (auto under = mpParentWin->mChildList.rbegin(); it != mpParentWin->mChildList.end() && *under != this; under++)
        {
            ZRect rShared(mAreaInParent);
            if ((*under)->mbVisible && (*under)->mbPaints && (*under)->mpPresented && rShared.Intersect((*under)->mAreaInParent))
                behind.push_back({ (*under)->mpPresented, (*under)->mAreaInParent });
        }
    }

    for (const auto& [pFrame, rFrame] : behind)
    {
        const std::lock_guard<std::recursive_mutex> frameLock(pFrame->GetMutex());
        ZRect rShared(mAreaInParent);
        if (pFrame->mRenderState == ZBuffer::kBusy_SkipRender || !rShared.Intersect(rFrame))
            continue;
        ZRect rSrc(rShared);
        rSrc.Offset(-rFrame.left, -rFrame.top);
        ZRect rDst(rShared);
        rDst.Offset(-mAreaInParent.left, -mAreaInParent.top);
        mpSurface->Blt(pFrame.get(), rSrc, rDst, nullptr, ZBuffer::kAlphaSource);
    }
    return true;
}


ZRect ZWin::srVisibleIn;

bool ZWin::ComputeVisibility()
{
    if (!mbVisible)
        return true;

    if (!mChildListMutex.try_lock())
        return false;
   
    if (mbPaints && mpSurface)
    {
        SizePresented();
        const int64_t nCorners = std::min<int64_t>(mnCornerRadius, std::min(mAreaAbsolute.Width(), mAreaAbsolute.Height()) / 2);
        std::vector<ZRect> seeThrough;
        for (const ZRect& r : mSeeThrough)
            seeThrough.push_back(r.OffsetRect(ZPoint(mAreaAbsolute.left, mAreaAbsolute.top)));
        ZRect rShown(mAreaAbsolute);
        if (srVisibleIn.Width() <= 0 || rShown.Intersect(srVisibleIn))
        {
            ZScreenRect sr(mpPresented, rShown, ZPoint(rShown.left - mAreaAbsolute.left, rShown.top - mAreaAbsolute.top));
            if (!seeThrough.empty())
                gpGraphicSystem->GetScreenBuffer()->AddSeeThroughAndComputeVisibility(sr, seeThrough);
            else if (nCorners > 0)
                gpGraphicSystem->GetScreenBuffer()->AddRoundedAndComputeVisibility(sr, mAreaAbsolute, nCorners);
            else
                gpGraphicSystem->GetScreenBuffer()->AddScreenRectAndComputeVisibility(sr);
        }

        if (mDimBehindCol)
            gpGraphicSystem->GetScreenBuffer()->AddDim(mDimBehindCol, mrDimExcept, mDimRingCol, mnDimRingWidth);

        if (mDropShadowCol)
        {
            const int64_t nPad = (int64_t)std::ceil(mDropShadowRadius);
            if (!mpDropShadow || mpDropShadow->GetArea().Width() != mAreaAbsolute.Width() + nPad * 2 || mpDropShadow->GetArea().Height() != mAreaAbsolute.Height() + nPad * 2)
                mpDropShadow = ZScreenBuffer::RenderRectShadow(mAreaAbsolute.Width(), mAreaAbsolute.Height(), mDropShadowRadius, mDropShadowCol);

            ZRect rShadow(mAreaAbsolute);
            rShadow.Inflate(nPad, nPad);
            rShadow.Offset(mDropShadowOffset.x, mDropShadowOffset.y);
            gpGraphicSystem->GetScreenBuffer()->AddShadowCaster(mpDropShadow, rShadow, ARGB_A(mDropShadowCol), srVisibleIn);
        }

        if (!seeThrough.empty())
            gpGraphicSystem->GetScreenBuffer()->AddSeeThrough(mpPresented, mAreaAbsolute, seeThrough, srVisibleIn);
        else if (nCorners > 0)
            gpGraphicSystem->GetScreenBuffer()->AddCorners(mpPresented, mAreaAbsolute, nCorners, srVisibleIn);
    }

    for (tWinList::reverse_iterator it = mChildList.rbegin(); it != mChildList.rend(); it++)
    {
        ZWin* pWin = *it;

        if (pWin->mbVisible && (pWin->mpSurface || !pWin->mbPaints))    // one that doesn't paint still holds children that do
        {
            if (!pWin->ComputeVisibility())
            {
                mChildListMutex.unlock();
                return false;
            }
        }
    }

    mChildListMutex.unlock();
    return true;
}

void ZWin::SetDropShadow(uint32_t col, ZPoint offset, float radius)
{
    mDropShadowCol = col;
    mDropShadowOffset = offset;
    mDropShadowRadius = radius;
    mpDropShadow.reset();

    if (gpGraphicSystem && gpGraphicSystem->GetScreenBuffer())
        gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
}

void ZWin::SetDropShadow()
{
    SetDropShadow(0x80000000, ZPoint(5, 5), 28.0f);     // big and soft, so it lifts off whatever is behind it
}

void ZWin::SetCornerRadius(int64_t nRadius)
{
    if (mnCornerRadius.exchange(nRadius) != nRadius && gpGraphicSystem && gpGraphicSystem->GetScreenBuffer())
        gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
}

void ZWin::SetDimBehind(uint32_t col)
{
    SetDimBehind(col, ZRect(), 0, 0);
}

void ZWin::SetDimBehind(uint32_t col, const ZRect& rExcept, uint32_t nRingCol, int64_t nRingWidth)
{
    mDimBehindCol = col;
    mrDimExcept = rExcept;
    mDimRingCol = nRingCol;
    mnDimRingWidth = nRingWidth;

    if (gpGraphicSystem && gpGraphicSystem->GetScreenBuffer())
        gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
}

bool ZWin::OnParentAreaChange()
{
    Invalidate();
    const std::vector<ZWinPin> children(PinChildren());
    for (auto& child : children)
        child->OnParentAreaChange();

    return true;
}


void ZWin::ComputeLooks()
{
    // Nothing of our own to restyle: hand the pass down and repaint.
    //
    // Children are messaged, not called, so each restyles on its own thread, and only after this window has
    // finished. A child's style commonly reads values its parent has just recomputed.
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (auto pChild : mChildList)
        pChild->PostComputeLooks();

    Invalidate();
}

void ZWin::PostComputeLooks()
{
    ReceiveMessage(ZMessage("compute_looks"));
}



std::recursive_mutex& ZWin::AreaMutex()
{
    static std::recursive_mutex areaMutex;
    return areaMutex;
}

void ZWin::ComputeAreas()
{
    const std::lock_guard<std::recursive_mutex> areaLock(AreaMutex());
    if (mAreaLocal.Area() > 0)
    {
        ZRect rAbsolute(mAreaLocal);        // worked out aside: others read mAreaAbsolute meanwhile
        ZWin* pWin = this;
        do
        {
            rAbsolute.Offset(pWin->mAreaInParent.left, pWin->mAreaInParent.top);
            pWin = pWin->mpParentWin;
        } while (pWin);
        mAreaAbsolute = rAbsolute;

        const std::vector<ZWinPin> children(PinChildren());
        for (auto& child : children)
            child->ComputeAreas();

        if (gpGraphicSystem && gpGraphicSystem->GetScreenBuffer())
            gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
    }
}

bool ZWin::SetCapture()
{
    return gInput.SetCaptureWin(this);
}

bool ZWin::ReleaseCapture()
{
    ZWin* pExpected = this;
    return gInput.captureWin.compare_exchange_strong(pExpected, nullptr);
}

bool ZWin::AmCapturing()
{
    return (gInput.captureWin == this);
}

bool  ZWin::OnMouseDownL(int64_t, int64_t)
{
    mWorkToDoCV.notify_one();
    return false;
}

bool  ZWin::OnMouseUpL(int64_t, int64_t)
{
    mWorkToDoCV.notify_one();
    return false;
}

bool  ZWin::OnMouseDownR(int64_t, int64_t)
{
    mWorkToDoCV.notify_one();
    return false;
}

bool  ZWin::OnMouseUpR(int64_t, int64_t) 
{
    mWorkToDoCV.notify_one();
    return false;
}

bool  ZWin::OnMouseMove(int64_t x, int64_t y)
{
    mWorkToDoCV.notify_one();
    return false;
}

bool ZWin::OnMouseWheel(int64_t, int64_t, int64_t)
{
    mWorkToDoCV.notify_one();
    return false;
}

bool ZWin::OnMouseHover(int64_t x, int64_t y)
{
    mWorkToDoCV.notify_one();
    return true;
}


bool ZWin::OnMouseOut()
{
    mWorkToDoCV.notify_one();
    return true;
}

bool ZWin::OnMouseIn()
{
    mWorkToDoCV.notify_one();
    return true;
}

string ZWin::GetFullWinName()
{
    string sFullName(msWinName);

    ZWin* pParent = mpParentWin;
    while (pParent)
    {
        string sCur = sFullName;
        sFullName = pParent->msWinName;
        sFullName += string(".");
        sFullName += sCur;

        pParent = pParent->GetParentWin();
    }

    return sFullName;
}

bool ZWin::ReceiveMessage(const ZMessage& message)
{
    const std::lock_guard<std::mutex> lock(mMessageQueueMutex);

    mMessages.push_back(message);

    mWorkToDoCV.notify_one();

    return true;
}

bool ZWin::HandleMessage(const ZMessage& message)
{
    string sType = message.GetType();
    const ZInput::ModifiersOf modifiers(message);
    if (sType == "cursor_msg")
    {
        ProcessCursorMessage(message);
        return true;
    }
    else if (sType == "keydown")
    {
        OnKeyDown((uint32_t)SH::ToInt(message.GetParam("code")));
        return true;
    }
    else if (sType == "keyup")
    {
        OnKeyUp((uint32_t)SH::ToInt(message.GetParam("code")));
        return true;
    }
    else if (sType == "chardown")
    {
        OnChar((uint32_t)SH::ToInt(message.GetParam("code")));
        return true;
    }
    else if (sType == "kill_child")
    {
        ZDEBUG_OUT("Killing child:", message.GetParam("name"));
        ChildDelete(GetChildWindowByWinName(message.GetParam("name")));
        return true;
    }
    else if (sType == "set_focus")
    {
        SetFocus();
        return true;
    }
    else if (sType == "set_visible")
    {
        SetVisible( SH::ToBool(message.GetParam("visible")) );
        return true;
    }
    else if (sType == "move_to")
    {
        MoveTo(SH::ToInt(message.GetParam("x")), SH::ToInt(message.GetParam("y")));
        return true;
    }
    else if (sType == "invalidate")
    {
        if (message.HasParam("children"))
            InvalidateChildren();
        else
            Invalidate();
        return true;
    }
    else if (sType == "compute_looks")
    {
        ComputeLooks();
        return true;
    }

#ifdef _DEBUG
    // If the message is targeted, this had better be the target window
    if (message.GetTarget() == GetTargetName())
    {
        ZASSERT_MESSAGE(false, string(string("Targeted message:\"") + string(message.ToString()) + string("\" was not handled!")).c_str());
    }
#endif

    return false;
}

void ZWin::SetVisible(bool bVisible)
{
    if (bVisible != mbVisible)
    {
        if (bVisible)
        {
            assert(mAreaLocal.Area());  
        }
        mbVisible = bVisible;
        InvalidateChildren();
        gInput.bWindowsChanged = true;
        if (gpGraphicSystem && gpGraphicSystem->GetScreenBuffer())
            gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
    }
}

// A surface is in one of three states: kFreeToModify (on screen, nothing new), kReadyToRender (a finished
// frame the compositor has not copied yet) and kBusy_SkipRender (not to be copied).
//
// A finished frame stays presentable until the repaint that replaces it starts (BeginRepaint). Going busy
// here would throw it away, and a window invalidated faster than the compositor comes round (a scrollbar
// being dragged gets one per mouse move) would be busy nearly every time the compositor looks. A surface
// with nothing finished on it, already shown or never painted, does go busy here, so a window being shown
// for the first time is never copied before it has drawn itself.
//
// Don't take the surface's lock here: a painting window holds it for as long as it waits for its parent's
// surface, and a caller holding a lock that parent wants would deadlock. mnInvalidations is how the
// window's thread knows of an invalidate from another thread during its paint (WindowThreadProc).
void ZWin::Invalidate()
{
    if (mbPaints)
    {
        if (mpSurface)
        {
            ZBuffer::eRenderState expected = ZBuffer::kFreeToModify;
            mpSurface->mRenderState.compare_exchange_strong(expected, ZBuffer::kBusy_SkipRender);
        }
        if (std::this_thread::get_id() != mThread.get_id())
            mnInvalidations++;
        mbInvalid = true;
    }
    if (mbInvalidateParentWhenInvalid && mpParentWin)
        mpParentWin->mbInvalid = true;
    mWorkToDoCV.notify_one();
}

// Under the surface's mutex, which the compositor holds while it copies a surface: once this returns
// the compositor is not part way through this one, and will skip it until Paint() marks it ready.
void ZWin::BeginRepaint()
{
    if (!mbInvalid || !mbPaints || !mpSurface)
        return;

    mpSurface->mMutex.lock();
    mpSurface->mRenderState = ZBuffer::kBusy_SkipRender;
    mpSurface->mMutex.unlock();
}

// A button on a dialog draws the dialog behind itself by copying it, so whenever a window has painted, the
// children that take their ground from it are invalidated. On a theme change the order is a race: parent
// and child restyle on their own threads, and a child that repaints first copies a ground its parent is
// about to replace.
//
// Called from the thread loop, after Paint() has let go of the surface: a child mid-paint holds its own
// surface and waits for ours, so reaching for its surface while holding ours would take the same two locks
// in the other order.
//
// A child that also invalidates its parent when it is invalid is left out: the two would chase each other
// forever.
void ZWin::InvalidateDependents()
{
    {
        const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
        for (auto& pChild : mChildList)
        {
            if (pChild->mbPaintsFromParent && !pChild->mbInvalidateParentWhenInvalid)
                pChild->Invalidate();
        }
    }

    // And the siblings over this one that show it (PaintFromBehind). The list is front to back.
    if (!mpParentWin)
        return;
    const std::lock_guard<std::recursive_mutex> lock(mpParentWin->mChildListMutex);
    for (auto& pSibling : mpParentWin->mChildList)
    {
        if (pSibling == this)
            break;
        ZRect rShared(mAreaInParent);
        if (pSibling->mbPaintsFromBehind && pSibling->mbVisible && rShared.Intersect(pSibling->mAreaInParent))
            pSibling->Invalidate();
    }
}

void ZWin::InvalidateChildren()
{
    Invalidate();
    const std::lock_guard<std::recursive_mutex> lock(mChildListMutex);
    for (auto& pChild : mChildList)
        pChild->InvalidateChildren();
}


void ZWin::SetArea( const ZRect& area ) 
{
    assert(area.Width() > 0 && area.Height() > 0);
    if (area != mAreaInParent)
    {
        // The surface and the areas change together, under the lock a paint holds, or a paint could draw
        // with one of them old and one new. Not held for ComputeAreas: that takes the child list locks, and
        // their holders take surfaces.
        std::unique_lock<std::recursive_mutex> surfaceLock;
        if (mbPaints)
        {
            if (!mpSurface)
            {
                mpSurface.reset(new ZBuffer());
            }
            surfaceLock = std::unique_lock<std::recursive_mutex>(mpSurface->GetMutex());

            if (area.Width() != mAreaLocal.Width() || area.Height() != mAreaLocal.Height())
            {
                if (area.Area() > 0)
                {
                    mpSurface->Init(area.Width(), area.Height());
#ifdef _DEBUG
                    mpSurface->sDebugOwner = GetTargetName();
#endif
                    SizePresented();
                }
            }
        }

        mAreaInParent.Set(area);
        mAreaLocal.Set(0, 0, area.Width(), area.Height());
        if (surfaceLock.owns_lock())
            surfaceLock.unlock();
        if (mbTransformable)
            ZTransformable::Init(mAreaLocal);
        ComputeAreas();
    }

    Invalidate();
}

void  ZWin::MoveTo(int64_t newX, int64_t newY) 
{
    SetArea(ZRect(newX, newY, newX+mAreaInParent.Width(), newY+mAreaInParent.Height()));
}

// What a window does with a message, a step or a paint may throw: a file that went away, a drive pulled
// out, memory run out. That costs the one message or frame, not the app and the work in progress.
template <typename F>
static bool Guarded(ZWin* pWin, const char* pDoing, F work)
{
    string sWhat;
    try
    {
        return work();
    }
    catch (const std::exception& e)
    {
        sWhat = e.what();
    }
    catch (...)
    {
        sWhat = "unknown";
    }

    static std::atomic<uint64_t> nLastMS = 0;   // one that throws every frame shouldn't fill the log
    const uint64_t nNow = gTimer.GetMSSinceEpoch();
    if (nNow - nLastMS.exchange(nNow) > 1000)
        cerr << "Error in window " << pWin->GetTargetName() << " (" << pDoing << "): " << sWhat << "\n";
    return false;
}

bool ZWin::WindowThreadProc(void* pContext)
{
    ZWin* pThis = (ZWin*)pContext;

#ifdef _WIN64
    HRESULT r;
    string sName;
    Sprintf(sName, "th_%s", pThis->GetTargetName().c_str());
    r = SetThreadDescription(GetCurrentThread(), SH::s2w(sName).c_str());

    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
#endif



    while (!pThis->mbShutdownFlag && !gbApplicationExiting)
    {
        tMessageList messagesToProcess;
        {
            const std::lock_guard<std::mutex> lock(pThis->mMessageQueueMutex);
            messagesToProcess.swap(pThis->mMessages);
        }
        for (ZMessage& msg : messagesToProcess)
        {
            const bool bHandled = Guarded(pThis, "message", [&] { return pThis->HandleMessage(msg); });
            if (!bHandled)
                cout << "Failed to process message: " << msg.ToString() << "\n";
        }

        if (pThis->mbShutdownFlag)
            break;

        bool bActive = Guarded(pThis, "process", [&] { return pThis->Process(); });

        // Only a paint that finished: a window still waiting on its own parent returns true from Paint()
        // with mbInvalid still set, and has nothing new to hand its children yet.
        //
        // Judged by mbInvalid going clear, not by what Paint() returned. A Paint() that calls its base
        // class part way through and again at the end (as ZWinPaletteDialog's does) gets false from the
        // second call, as the first cleared the flag, and returns that though it painted everything.
        const uint32_t nInvalidations = pThis->mnInvalidations;
        const bool bWasInvalid = pThis->mbInvalid;
        bool bPaintFinished = false;
        const bool bPainted = Guarded(pThis, "paint", [&]
        {
            pThis->BeginRepaint();
            const bool b = pThis->Paint();
            bPaintFinished = true;
            return b;
        });
        if (!bPaintFinished)
            pThis->mbInvalid = false;       // not over and over: until something changes, the last good frame stays up
        const bool bInvalidated = pThis->mnInvalidations != nInvalidations;     // while it painted
        if (bPaintFinished && (bWasInvalid || bInvalidated) && !pThis->mbInvalid)
        {
            // Published here and not in ZWin::Paint(), for the same reason: a base-class Paint() called
            // part way through would publish a half-drawn frame.
            pThis->PublishFrame();
            pThis->InvalidateDependents();
        }
        if (bInvalidated)
            pThis->mbInvalid = true;    // that frame may have what was there before
        bActive |= bPainted || bInvalidated;

        if (bActive)    // something was done, so only a short sleep
        {
            std::unique_lock<std::mutex> lk(pThis->mMessageQueueMutex);

            uint64_t nStartTime = gTimer.GetMSSinceEpoch();

            pThis->mWorkToDoCV.wait_for(lk, std::chrono::microseconds(1));

            uint64_t nEndTime = gTimer.GetMSSinceEpoch();
            uint64_t nDelta = nEndTime - nStartTime;
        }
        else
        {
            std::unique_lock<std::mutex> lk(pThis->mMessageQueueMutex);

            uint64_t nStartTime = gTimer.GetMSSinceEpoch();

            // Checked under the lock that SignalShutdown and ReceiveMessage take, so neither a shutdown nor
            // a message can arrive between here and the wait and go unheard until the idle sleep runs out.
            if (!pThis->mbShutdownFlag && pThis->mMessages.empty())
                pThis->mWorkToDoCV.wait_for(lk, std::chrono::milliseconds(pThis->mIdleSleepMS));

            uint64_t nEndTime = gTimer.GetMSSinceEpoch();
            uint64_t nDelta = nEndTime-nStartTime;
        }
    }

    const std::lock_guard<std::mutex> lock(pThis->mShutdownMutex);

    return true;
}



ZWinDialog::ZWinDialog() : mBehavior(eBehavior::None), mnScreen(0), mOnScreen(0, 0), mScreenSize(0, 0), mbDragging(false), mbCrossed(false)
{
    SetDropShadow();
    mbAcceptsCursorMessages = true;
    mbAcceptsFocus = true;
}

void ZWinDialog::ComputeLooks()
{
    if (!mbStyleFromOwner)
        mStyle = gDefaultDialogStyle;

    ZWin::ComputeLooks();
}

bool ZWinDialog::Init()
{
    assert(gM > 0);
    ZRect rButtonArea(mAreaLocal);
    rButtonArea.top = rButtonArea.bottom - (gM * 3 + mStyle.pad.v *2);
    rButtonArea.left += gM * 2;
    rButtonArea.right -= gM * 2;
    rButtonArea.bottom -= mStyle.pad.v;

    tWinList arrangeList;

    if (mBehavior & eBehavior::CancelButton)
    {
        ZWinBtn* pBtn(new ZWinBtn());
        pBtn->mCaption.sText = "Cancel";
        pBtn->SetCaptionStyle(gStyleButton);
        pBtn->OwnCaptionStyle().bgCol = 0;    // the button art paints the surface; an opaque caption bg would draw a box behind the text
        pBtn->msButtonMessage = ZMessage("dlg_cancel", this);
        ChildAdd(pBtn);
        arrangeList.push_back(pBtn);
    }

    if (mBehavior & eBehavior::OKButton)
    {
        ZWinBtn* pBtn(new ZWinBtn());
        pBtn->msButtonMessage = ZMessage("dlg_ok", this);
        pBtn->mCaption.sText = "OK";
        pBtn->SetCaptionStyle(gStyleButton);
        pBtn->OwnCaptionStyle().bgCol = 0;    // as above
        arrangeList.push_back(pBtn);

        ChildAdd(pBtn);
    }


    ZGUI::Style arrangeStyle(mStyle);
    if (arrangeList.size() == 1)
        arrangeStyle.pad.h = (int32_t)(rButtonArea.right/3);

    if (!arrangeList.empty())
        ArrangeWindows(arrangeList, rButtonArea, arrangeStyle, -1, 1);

    ZWin::Init();

    msPreviousFocusWin = gInput.FocusWinName();

    SetFocus();


    return true;
}

bool ZWinDialog::Shutdown()
{
    if (!msPreviousFocusWin.empty())
    {
        ZWin* pWin = GetTopWindow()->GetChildWindowByWinNameRecursive(msPreviousFocusWin);
        if (pWin)
            pWin->SetFocus();
    }

    const bool bDone = ZWin::Shutdown();        // its thread too, which could still have been moving it
    if (mbDragging)
        ZScreens::EndDrag();
    mbDragging = false;
    ZScreens::Hold(this, 0);
    return bDone;
}


bool ZWinDialog::Paint()
{
    if (!PrePaintCheck())
        return false;

    uint32_t cols[4];

    uint32_t nBaseCol = mStyle.bgCol;
    uint32_t nBaseHSV = COL::ARGB_To_AHSV(nBaseCol);

    uint32_t a = AHSV_A(nBaseHSV);
    uint32_t h = AHSV_H(nBaseHSV);
    uint32_t s = AHSV_S(nBaseHSV);
    uint32_t v = AHSV_V(nBaseHSV);

    uint32_t nDimHSV = AHSV(a, h, s, (uint32_t)(v/2));
    uint32_t nDim = COL::AHSV_To_ARGB(nDimHSV);


    cols[0] = nDim;
    cols[2] = nDim;
    cols[1] = nBaseCol;
    cols[3] = nBaseCol;


    const std::lock_guard<std::recursive_mutex> transformSurfaceLock(mpSurface.get()->GetMutex());
    if (ZGUI::DrawnFinish())
        ZGUI::PaintSurface(mpSurface.get(), mAreaLocal, ZGUI::kSurfaceBar);
    else
        mpSurface.get()->FillGradient(cols);

    return ZWin::Paint();
}

bool ZWinDialog::OnMouseDownL(int64_t x, int64_t y)
{
    if ((mBehavior & eBehavior::Draggable) && SetCapture())
    {
        mMouseDownOffset.Set(x, y);
        mbDragging = ZScreens::BeginDrag();
        mbCrossed = false;
    }
    return ZWin::OnMouseDownL(x, y);
}

bool ZWinDialog::OnMouseUpL(int64_t x, int64_t y)
{
    ReleaseCapture();
    if (mbDragging)
        EndDragging();
    return ZWin::OnMouseUpL(x, y);
}

bool ZWinDialog::OnMouseMove(int64_t x, int64_t y)
{
    if (AmCapturing())
    {
        LocalToAbs(x, y);

        if (mbDragging)
            DragTo(x, y);
        else
            MoveTo(x - mMouseDownOffset.x, y - mMouseDownOffset.y);
    }
    return ZWin::OnMouseMove(x, y);
}

void ZWinDialog::DragTo(int64_t x, int64_t y)
{
    const int64_t nScreen = ZScreens::ScreenAt(x, y);
    if (nScreen != mnScreen)
    {
        GoToScreen(nScreen);
        mbCrossed = true;
    }
    MoveTo(x - mMouseDownOffset.x, y - mMouseDownOffset.y);
    mOnScreen = mAreaAbsolute.TL() - ZScreens::AreaAt(x, y).TL();
}

void ZWinDialog::EndDragging()
{
    mbDragging = false;
    if (mbCrossed)      // off its new monitor's edge, there is no other window of ours to reach it on
    {
        FitScreen();
        MoveInto(ScreenArea());
    }
    if (mnScreen > 0)
        PlaceOnScreen();
    ZScreens::EndDrag();        // last: the monitor is held by now
}

ZRect ZWinDialog::ScreenArea() const
{
    return mnScreen > 0 ? ZScreens::Area(mnScreen) : grFullArea;
}

void ZWinDialog::GoToScreen(int64_t nScreen)
{
    if (nScreen > 0)
    {
        for (const char* pType : { "screens_changed", "screens_moved", "screen_closed" })
            gMessageSystem.AddNotification(pType, this);
        const ZRect r(ZScreens::Area(nScreen));
        mScreenSize.Set(r.Width(), r.Height());
    }
    mnScreen = nScreen;
    ZScreens::Hold(this, nScreen);
}

void ZWinDialog::MoveInto(const ZRect& rRegion)
{
    if (rRegion.Width() <= 0 || rRegion.Height() <= 0)
        return;

    const ZRect rNow(mAreaAbsolute);
    ZPoint at;
    at.x = std::max(rRegion.left, std::min(rNow.left, rRegion.right - rNow.Width()));
    at.y = std::max(rRegion.top, std::min(rNow.top, rRegion.bottom - rNow.Height()));
    MoveTo(mAreaInParent.left + at.x - rNow.left, mAreaInParent.top + at.y - rNow.top);
    mOnScreen = at - rRegion.TL();
}

void ZWinDialog::ComeBack()
{
    GoToScreen(0);
    FitScreen();
    const ZRect rNow(mAreaAbsolute);
    MoveTo(mAreaInParent.left + (grFullArea.Width() - rNow.Width()) / 2 - rNow.left, mAreaInParent.top + (grFullArea.Height() - rNow.Height()) / 2 - rNow.top);
    MoveInto(grFullArea);
}

void ZWinDialog::PlaceOnScreen()
{
    if (mnScreen == 0 || mbDragging)     // under the pointer, it follows that
        return;

    const ZRect rRegion(ZScreens::Area(mnScreen));
    if (rRegion.Width() <= 0 || rRegion.Height() <= 0)
    {
        ComeBack();     // unplugged, or the main window is there now
        return;
    }

    const ZRect rNow(mAreaAbsolute);
    MoveTo(mAreaInParent.left + rRegion.left + mOnScreen.x - rNow.left, mAreaInParent.top + rRegion.top + mOnScreen.y - rNow.top);
    const ZPoint size(rRegion.Width(), rRegion.Height());
    if (size != mScreenSize)
    {
        mScreenSize = size;
        FitScreen();
        MoveInto(rRegion);
    }
}

bool ZWinDialog::ComputeVisibility()
{
    if ((mBehavior & eBehavior::Draggable) == 0 || ZScreens::Canvas() == grFullArea)
        return ZWin::ComputeVisibility();

    // Not the part past its monitor's edge: that would be on the next one, or on the main window.
    const ZRect rBefore(srVisibleIn);
    srVisibleIn = ScreenArea();
    const bool bDone = ZWin::ComputeVisibility();
    srVisibleIn = rBefore;
    return bDone;
}

bool ZWinDialog::IsPointInWindowScreenCoordinates(int64_t screenX, int64_t screenY)
{
    if ((mBehavior & eBehavior::Draggable) && ZScreens::ScreenAt(screenX, screenY) != mnScreen)
        return false;
    return ZWin::IsPointInWindowScreenCoordinates(screenX, screenY);
}

bool ZWinDialog::HandleMessage(const ZMessage& message)
{
    string sType = message.GetType();
    if (sType == "dlg_ok")
    {
        OnOK();
        return true;
    }
    else if (sType == "dlg_cancel")
    {
        OnCancel();
        return true;
    }
    else if (sType == "screens_changed" || sType == "screens_moved")
    {
        PlaceOnScreen();
        return true;
    }
    else if (sType == "screen_closed")      // by hand: back to the main window
    {
        if (mnScreen > 0 && mnScreen == SH::ToInt(message.GetParam("screen")))
            ComeBack();
        return true;
    }

    const bool bHandled = ZWin::HandleMessage(message);
    if (sType == "compute_looks")
        PlaceOnScreen();        // laying itself out again may have put it back in the main window
    return bHandled;
}

bool ZWinDialog::OnKeyDown(uint32_t key)
{
    switch (key)
    {
    case VK_ESCAPE:
        OnCancel();
        return true;
    case VK_RETURN:
        OnOK();
        return true;
    }

    return ZWin::OnKeyDown(key);
}

void ZWinDialog::OnOK()
{
    if (!msOnOKMessage.empty())
        gMessageSystem.Post(msOnOKMessage);

    if (mpParentWin)
        mpParentWin->SetFocus();

    gMessageSystem.Post(ZMessage("kill_child", "name", msWinName));

}

void ZWinDialog::OnCancel()
{
    if (mpParentWin)
        mpParentWin->SetFocus();
    gMessageSystem.Post(ZMessage("kill_child", "name", msWinName));
}