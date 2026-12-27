#include "ZWinSlider.h"
#include "ZBuffer.h"
#include "ZDebug.h"
#include "ZGraphicSystem.h"
#include "ZStringHelpers.h"
#include "ZGUIStyle.h"
#include "Resources.h"
#include "ZInput.h"
#include "ZGUIElements.h"


#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif
using namespace std;

template <class T>
tZWinSlider<T>::tZWinSlider(T* pnSliderValue)
{
    mpnSliderValue = pnSliderValue; // bound value
    mnSliderUnscaledValMin = 0;
    mnSliderUnscaledValMax = 0;
    mnSliderValScalar = 1;
    mfThumbSizeRatio = 0.1;

    mBehavior = kInvalidateOnMouseUp|kDrawSliderValueOnMouseOver;
    mbInvalidateParentWhenInvalid = true;

    if (msWinName.empty())
        msWinName = "ZWinSlider_" + gMessageSystem.GenerateUniqueTargetName();
}

template <class T>
tZWinSlider<T>::~tZWinSlider()
{
}

template <class T>
void tZWinSlider<T>::ComputeLooks()
{
    if (!mbStyleFromOwner)
        mStyle = gStyleSlider;

    ZWin::ComputeLooks();
}

template <class T>
bool tZWinSlider<T>::Init()
{
    mbAcceptsCursorMessages = true;

    return ZWin::Init();
}

template <class T>
bool tZWinSlider<T>::Shutdown()
{
    return ZWin::Shutdown();
}


template <class T>
void tZWinSlider<T>::SetSliderRange(T nMin, T nMax, T nMultiplier, double fThumbSizeRatio)
{ 
    mnSliderUnscaledValMin = nMin; 
    mnSliderUnscaledValMax = nMax; 
    mnSliderValScalar = nMultiplier;
    mfThumbSizeRatio = fThumbSizeRatio;

    ZASSERT(nMax - nMin > 0);
    limit<T>(*mpnSliderValue, nMin * mnSliderValScalar, nMax * mnSliderValScalar);
    limit<double>(mfThumbSizeRatio, 0.0, 1.0);     // a long document's thumb is small; ThumbSize keeps it big enough to hold
}

template <class T>
bool tZWinSlider<T>::OnMouseDownL(int64_t x, int64_t y)
{
    WindowToScaledValue(x, y);

    ZRect rThumbRect(ThumbRect());

    // A slot's thumb is only as wide as its knob; a press just beside it still takes hold of it.
    ZRect rGrab(rThumbRect);
    if (IsSlot())
        rGrab.Inflate(rThumbRect.Width() / 2, 0);

    if (rGrab.PtInRect(x, y))
    {
        mMouseDownOffset.Set(x, y);
        mSliderGrabAnchor.Set(x-rThumbRect.left, y-rThumbRect.top);

        SetCapture();
        return true;
    }

    if (IsVertical())
    {
        if (y < rThumbRect.top)
            SetSliderValue((*mpnSliderValue - PageSize()));
        else
            SetSliderValue((*mpnSliderValue + PageSize()));

        if (!msSliderSetMessage.empty())
            gMessageSystem.Post(msSliderSetMessage);
    }
    else
    {
        if (x < rThumbRect.left)
            SetSliderValue((*mpnSliderValue - PageSize()));
        else
            SetSliderValue((*mpnSliderValue + PageSize()));

        if (!msSliderSetMessage.empty())
            gMessageSystem.Post(msSliderSetMessage);
    }
    mpParentWin->InvalidateChildren();
    return ZWin::OnMouseDownL(x, y);
}

template <class T>
bool tZWinSlider<T>::OnMouseUpL(int64_t x, int64_t y)
{
    if (AmCapturing())
    {
        ReleaseCapture();
        mpParentWin->InvalidateChildren();
    }
    if (!msSliderSetMessage.empty())
        gMessageSystem.Post(msSliderSetMessage);

    return ZWin::OnMouseUpL(x, y);
}

template <class T>
T tZWinSlider<T>::WindowToScaledValue(int64_t x, int64_t y)
{
    double fNormalizedValue;
    int64_t nThumbSize = ThumbSize();
    if (IsVertical())
        fNormalizedValue = (double)(y - mAreaLocal.top - nThumbSize/2) / ((double)mAreaLocal.Height() - nThumbSize);
    else
        fNormalizedValue = (double)(x - mAreaLocal.left - nThumbSize/2) / ((double)mAreaLocal.Width() - nThumbSize);

    limit<double>(fNormalizedValue, 0.0, 1.0);

    T nUnscaledValRange = mnSliderUnscaledValMax - mnSliderUnscaledValMin;
    T nScaledValue = mnSliderValScalar * (mnSliderUnscaledValMin + (T)((double)(nUnscaledValRange) * fNormalizedValue));

    return nScaledValue;
}

template <class T>
ZPoint tZWinSlider<T>::ScaledValueToWindowPosition(T val)
{
    ZPoint pt;
    if (mnSliderUnscaledValMax > mnSliderUnscaledValMin)
    {
        T nUnscaledVal = val / mnSliderValScalar;  // from scaled to internal

        T nUnscaledValRange = mnSliderUnscaledValMax - mnSliderUnscaledValMin;
        double fNormalizedValue = (double)(nUnscaledVal-mnSliderUnscaledValMin) / nUnscaledValRange;
        limit<double>(fNormalizedValue, 0.0, 1.0);
        int64_t nThumbSize = ThumbSize();
        if (IsVertical())
            pt.y = (int64_t)(mAreaLocal.top + fNormalizedValue * (double)(mAreaLocal.Height() - nThumbSize));
        else
            pt.x = (int64_t)(mAreaLocal.left + fNormalizedValue * (double)(mAreaLocal.Width() - nThumbSize));
    }

    return pt;
}


template <class T>
bool tZWinSlider<T>::OnMouseMove(int64_t x, int64_t y)
{
    if (AmCapturing())
    {
        int64_t nThumbSize = ThumbSize();
        T nValue = WindowToScaledValue(x-mSliderGrabAnchor.x+nThumbSize/2, y-mSliderGrabAnchor.y+nThumbSize/2);
        const T nOld = *mpnSliderValue;
        SetSliderValue(nValue);
        if ((mBehavior & kPostOnMove) && *mpnSliderValue != nOld && !msSliderSetMessage.empty())
            gMessageSystem.Post(msSliderSetMessage);
        if (mBehavior & kInvalidateOnMove)
            mpParentWin->InvalidateChildren();
    }

    return ZWin::OnMouseMove(x, y);
}

template <class T>
bool tZWinSlider<T>::OnMouseWheel(int64_t /*x*/, int64_t /*y*/, int64_t nDelta)
{
    // for vertical slider, wheel forward is up; for horizontal, wheel forward is right
    if (IsVertical())
        nDelta = -nDelta;

    if (nDelta > 0)
        SetSliderValue(*mpnSliderValue  - PageSize());
    else
        SetSliderValue(*mpnSliderValue + PageSize());

    if ((mBehavior & kPostOnMove) && !msSliderSetMessage.empty())
        gMessageSystem.Post(msSliderSetMessage);
    if (mBehavior & kInvalidateOnMove)
        mpParentWin->InvalidateChildren();
    return true;
}


template <class T>
bool tZWinSlider<T>::OnMouseIn()
{ 
    if ((mBehavior & kDrawSliderValueOnMouseOver) || IsScrollbar())
        Invalidate();
    return ZWin::OnMouseIn(); 
}

template <class T>
bool tZWinSlider<T>::OnMouseOut()
{ 
    if ((mBehavior & kDrawSliderValueOnMouseOver) || IsScrollbar())
        Invalidate();
    return ZWin::OnMouseOut();
}


template <class T>
bool tZWinSlider<T>::Paint()
{
    if (!PrePaintCheck())
        return false;

    tZBufferPtr pThumb = mCustomSliderThumb;
    ZRect rThumbEdge = mrCustomThumbEdge;
    if (!pThumb)
    {
        if (IsVertical())
            pThumb = gSliderThumbVertical;
        else
            pThumb = gSliderThumbHorizontal;
        rThumbEdge = grSliderThumbEdge;
    }

    tZBufferPtr pBackground = mCustomSliderBackground;
    ZRect rBackgroundEdge = mrCustomBackgroundEdge;
    if (!pBackground)
    {
        pBackground = gSliderBackground;
        rBackgroundEdge = grSliderBgEdge;
    }


    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());
   
    ZRect rThumb(ThumbRect());
    rThumb.Offset(mAreaLocal.left, mAreaLocal.top);

    // Custom art is the owner's choice of look and is drawn as given; only the stock track and thumb have a
    // razor counterpart: a well with a key riding in it.
    const bool bRazor = ZGUI::DrawnFinish() && !mCustomSliderBackground && !mCustomSliderThumb;
    const bool bSlot = IsSlot();

    // A slot is not a solid block: it takes its ground from the parent, the way a key does, and is
    // repainted after the parent is (ZWin::InvalidateDependents). Invalidating the parent whenever it
    // changes, as the block slider does, keeps it out of that, so it would copy a ground that was still
    // being painted. A scrollbar's track is a rounded well too, and its corners need the parent's ground.
    const bool bScroll = IsScrollbar();
    mbInvalidateParentWhenInvalid = !bSlot && !bScroll;

    if (bSlot)
    {
        if (!PaintFromParent())
            return true;        // the parent is mid-paint; it invalidates us when it is done

        const int64_t h = mAreaLocal.Height();
        const int64_t cy = mAreaLocal.top + h / 2;
        const int64_t cx = (rThumb.left + rThumb.right) / 2;

        int64_t nSlot = h / 5;
        limit<int64_t>(nSlot, 4, 10);
        const ZRect rSlot(mAreaLocal.left + 1, cy - nSlot / 2, mAreaLocal.right - 1, cy - nSlot / 2 + nSlot);
        ZGUI::PaintSurface(mpSurface.get(), rSlot, ZGUI::kSurfaceWell, nSlot / 2);

        // The fill: the accent rising from a third at the start of the slot to full at the knob, with
        // a faint glow spilling above and below it. A range either side of zero fills from the middle, and
        // the other way when it is under it.
        const bool bBothWays = mnSliderUnscaledValMin < 0 && mnSliderUnscaledValMax > 0;
        const int64_t nZero = bBothWays ? ScaledValueToWindowPosition(0).x + ThumbSize() / 2 : rSlot.left;
        const bool bUnder = bBothWays && cx < nZero;
        ZRect rFill(rSlot);
        rFill.Deflate(1, 1);
        rFill.left = std::max(rFill.left, bUnder ? cx : nZero);
        rFill.right = std::min(rFill.right, bUnder ? nZero : cx);
        if (rFill.Width() > 0)
        {
            const uint32_t nAccent = ZGUI::Vivid(gAppPalette.Get(ZGUI::kRoleAccent)) & 0x00ffffff;
            const int64_t nFillW = std::max<int64_t>(1, rFill.Width());

            ZRect rGlow(rFill);
            rGlow.Inflate(0, std::max<int64_t>(2, nSlot / 2));
            mpSurface->FillRounded(rGlow, rGlow.Height() / 2, [=](int64_t x, int64_t)
            {
                return ((uint32_t)(0x30 * (bUnder ? nFillW - x : x) / nFillW) << 24) | nAccent;
            });

            mpSurface->FillRounded(rFill, rFill.Height() / 2, [=](int64_t x, int64_t)
            {
                return ((uint32_t)(0x55 + 0xaa * (bUnder ? nFillW - x : x) / nFillW) << 24) | nAccent;
            });
        }

        const int64_t nDiameter = KnobDiameter();
        const int64_t nR = nDiameter / 2;
        const ZRect rKnob(cx - nR, cy - nR, cx - nR + nDiameter, cy - nR + nDiameter);

        ZRect rShadow(rKnob);
        rShadow.Offset(0, std::max<int64_t>(1, nDiameter / 12));
        mpSurface->FillRounded(rShadow, 0x60000000, nR);
        ZGUI::PaintSurface(mpSurface.get(), rKnob, ZGUI::kSurfaceThumb, nR);
        ZGUI::PaintIndicatorLight(mpSurface.get(), cx, cy, std::max<int64_t>(2, nDiameter / 9));
    }
    else if (bScroll)
    {
        if (!PaintFromParent())
            return true;        // as the slot: the parent invalidates us when it is done
        ZGUI::Scrollbar::PaintBar(mpSurface.get(), mAreaLocal, rThumb, false, gInput.mouseOverWin == this || AmCapturing());
    }
    else if (bRazor)
    {
        ZGUI::PaintSurface(mpSurface.get(), mAreaLocal, ZGUI::kSurfaceWell);

        ZRect rKey(rThumb);
        rKey.Deflate(1, 1);     // clear of the well's own hairline
        ZGUI::PaintSurface(mpSurface.get(), rKey, ZGUI::kSurfaceThumb, ZGUI::CornerRadius());
    }
    else
    {
        mpSurface.get()->BltEdge(pBackground.get(), rBackgroundEdge, mAreaLocal);
        mpSurface.get()->BltEdge(pThumb.get(), rThumbEdge, rThumb);
    }


    bool bDrawLabel = mBehavior & kDrawSliderValueAlways;
    bDrawLabel |= (mBehavior & kDrawSliderValueOnMouseOver && (gInput.mouseOverWin == this || gInput.captureWin == this));

    if (bDrawLabel)
    {
        string sLabel = std::to_string(*mpnSliderValue);
        
        mStyle.Font()->DrawTextParagraph(mpSurface.get(), sLabel, rThumb, &mStyle);
    }



    return ZWin::Paint();
}

template <class T>
bool tZWinSlider<T>::IsScrollbar()
{
    return IsVertical() && ZGUI::DrawnFinish() && !mCustomSliderBackground && !mCustomSliderThumb;
}

template <class T>
bool tZWinSlider<T>::IsSlot()
{
    return mbSlot && !IsVertical() && ZGUI::DrawnFinish() && !mCustomSliderBackground && !mCustomSliderThumb;
}

// Two thirds of the height: a subtle knob riding the slot, not a block across it.
template <class T>
int64_t tZWinSlider<T>::KnobDiameter()
{
    const int64_t h = mAreaLocal.Height();
    return std::max<int64_t>(8, std::min<int64_t>(h - 4, h * 2 / 3));
}

template <class T>
int64_t tZWinSlider<T>::ThumbSize()
{
    if (IsScrollbar())
        return ZGUI::Scrollbar::ThumbLength(mAreaLocal.Height(), mAreaLocal.Width(), mfThumbSizeRatio);

    // Exactly the knob, so at either end of the range it sits at the very end of its slot.
    if (IsSlot())
        return KnobDiameter();

    int64_t nThumbSize = 0;

    tZBufferPtr pThumb = mCustomSliderThumb;
    ZRect rThumbEdge = mrCustomThumbEdge;
    if (!pThumb)
    {
        if (IsVertical())
            pThumb = gSliderThumbVertical;
        else
            pThumb = gSliderThumbHorizontal;
        rThumbEdge = grSliderThumbEdge;
    }

    ZRect rThumb(pThumb->GetArea());


    if (IsVertical())
    {
        nThumbSize = (int64_t)(mAreaLocal.Height() * std::max(mfThumbSizeRatio, 0.1));
        limit <int64_t>(nThumbSize, rThumbEdge.top + pThumb->GetArea().Height() - (rThumb.Height()-rThumbEdge.bottom), mAreaLocal.Height());
    }
    else
    {
        nThumbSize = (int64_t)(mAreaLocal.Width() * std::max(mfThumbSizeRatio, 0.1));
        limit <int64_t>(nThumbSize, rThumbEdge.left + pThumb->GetArea().Width() - (rThumb.Width()-rThumbEdge.right), mAreaLocal.Width());
    }


    return nThumbSize;
}

template <class T>
ZRect tZWinSlider<T>::ThumbRect()
{
    ZPoint sliderPt = ScaledValueToWindowPosition(*mpnSliderValue);
    int64_t nThumbSize = ThumbSize();

    if (IsVertical())
    {
        int64_t nSliderTop = sliderPt.y;
        int64_t nSliderBottom = nSliderTop + nThumbSize;
        return ZRect(0, nSliderTop, mAreaLocal.Width(), nSliderBottom);
    }

    int64_t nSliderLeft = sliderPt.x;
    int64_t nSliderRight = nSliderLeft + nThumbSize;
    return ZRect(nSliderLeft, 0, nSliderRight, mAreaLocal.Height());
}

template <class T>
int64_t tZWinSlider<T>::PageSize()
{
    // A scrollbar's page is the view: the range is what is out of it, and the thumb is the view's share of the whole.
    if (IsScrollbar() && mfThumbSizeRatio < 1.0)
        return (int64_t)((double)(mnSliderUnscaledValMax - mnSliderUnscaledValMin) * mnSliderValScalar * mfThumbSizeRatio / (1.0 - mfThumbSizeRatio));

    tZBufferPtr pThumb = mCustomSliderThumb;
    ZRect rThumbEdge = mrCustomThumbEdge;
    if (!pThumb)
    {
        if (IsVertical())
            pThumb = gSliderThumbVertical;
        else
            pThumb = gSliderThumbHorizontal;
        rThumbEdge = grSliderThumbEdge;
    }


    double fThumbGUIRatio;
    int64_t nThumbSize;
    if (IsVertical())
    {
        nThumbSize = (int64_t)(mAreaLocal.Height() * std::max(mfThumbSizeRatio, 0.1));
        limit <int64_t>(nThumbSize, rThumbEdge.top + pThumb->GetArea().Height() - rThumbEdge.bottom, mAreaLocal.Height());
        fThumbGUIRatio = (double)nThumbSize / (double)mAreaLocal.Height();
    }
    else
    {
        nThumbSize = (int64_t)(mAreaLocal.Width() * std::max(mfThumbSizeRatio, 0.1));
        limit <int64_t>(nThumbSize, rThumbEdge.left + pThumb->GetArea().Width() - rThumbEdge.right, mAreaLocal.Width());
        fThumbGUIRatio = (double)nThumbSize / (double)mAreaLocal.Width();
    }


    int64_t nScaledSliderPageDelta = (int64_t) (((double)(mnSliderUnscaledValMax - mnSliderUnscaledValMin) * mnSliderValScalar) * fThumbGUIRatio);
    nScaledSliderPageDelta = (int64_t)(((nScaledSliderPageDelta + mnSliderValScalar - 1) / mnSliderValScalar) * (int64_t)mnSliderValScalar);
    return nScaledSliderPageDelta;
}



template <class T>
void tZWinSlider<T>::SetSliderValue(T nVal)
{
    limit<T>(nVal, mnSliderUnscaledValMin * mnSliderValScalar, mnSliderUnscaledValMax * mnSliderValScalar);

    if (*mpnSliderValue != nVal)
    {
        *mpnSliderValue = nVal;
        Invalidate();
    }
}

// After every member: an explicit instantiation only takes the definitions it has already seen.
template class tZWinSlider<int64_t>;
template class tZWinSlider<float>;
