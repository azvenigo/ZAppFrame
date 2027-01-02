#include "ZWinGauge.h"
#include "ZBuffer.h"
#include "ZDockSkin.h"
#include "ZGUIStyle.h"
#include "ZInput.h"
#include "ZTimer.h"
#include "ZVirtualKeys.h"
#include <algorithm>
#include <cmath>
#include <format>

using namespace std;
namespace D = ZGUI::Dock;

namespace
{
    const double kPi = 3.14159265358979323846;
    const double kFine = 0.1;

    double Cover(double fOut) { return clamp(0.5 - fOut, 0.0, 1.0); }   // of a pixel whose center is that far outside an edge

    void Blend(ZBuffer* pDst, int64_t x, int64_t y, uint32_t nCol, double fCover)
    {
        const double fAlpha = fCover * ARGB_A(nCol);
        if (fAlpha >= 1.0)
            pDst->SetPixel(x, y, COL::AlphaBlend_Col2Alpha(nCol | 0xff000000, pDst->GetPixel(x, y), (uint32_t)(fAlpha + 0.5)) | 0xff000000);
    }

    // Distance outside a box with round corners, centered on the origin.
    double Box(double x, double y, double hw, double hh, double fRadius)
    {
        const double dx = fabs(x) - hw + fRadius, dy = fabs(y) - hh + fRadius;
        return min(max(dx, dy), 0.0) + hypot(max(dx, 0.0), max(dy, 0.0)) - fRadius;
    }

    // Two edges that meet in a corner of that radius.
    double Corner(double a, double b, double fRadius)
    {
        return min(max(a, b) + fRadius, 0.0) + hypot(max(a + fRadius, 0.0), max(b + fRadius, 0.0)) - fRadius;
    }

    uint32_t WithAlpha(uint32_t nCol, uint32_t nAlpha) { return (nCol & 0x00ffffff) | (nAlpha << 24); }
}

ZWinGauge::ZWinGauge(int64_t* pnValue) : mpnValue(pnValue)
{
    msWinName = "ZWinGauge_" + gMessageSystem.GenerateUniqueTargetName();
    mbAcceptsFocus = true;
    mbInvalidateParentWhenInvalid = false;      // it takes its ground from the parent, and is painted after it
}

ZWinGauge::ZWinGauge(double* pfValue) : ZWinGauge((int64_t*)nullptr)
{
    mpfValue = pfValue;
}

bool ZWinGauge::Init()
{
    mbAcceptsCursorMessages = true;
    mIdleSleepMS = 250;
    return ZWin::Init();
}

void ZWinGauge::ComputeLooks()
{
    ZWin::ComputeLooks();
    Invalidate();
}

void ZWinGauge::SetRange(double fMin, double fMax, double fDefault)
{
    mfMin = fMin;
    mfMax = max(fMax, fMin + 1e-9);
    mfDefault = clamp(fDefault, mfMin, mfMax);
    SetValue(GetValue());
}

void ZWinGauge::SetStep(double fStep, double fPage)
{
    mfStep = fStep > 0.0 ? fStep : 1.0;
    mfPage = fPage > 0.0 ? fPage : mfStep * 10.0;
}

void ZWinGauge::SetText(const string& sLabel, const string& sUnit, int32_t nDecimals, eTextPlace place)
{
    msLabel = sLabel;
    msUnit = sUnit;
    mnDecimals = nDecimals;
    mTextPlace = place;
    Invalidate();
}

void ZWinGauge::SetFormat(function<string(double)> format)
{
    mFormat = move(format);
    Invalidate();
}

void ZWinGauge::SetMessage(const string& sMessage, bool bWhileDragging)
{
    msMessage = sMessage;
    mbPostWhileDragging = bWhileDragging;
}

double ZWinGauge::GetValue() const
{
    return mpnValue ? (double)*mpnValue : mpfValue ? *mpfValue : 0.0;
}

double ZWinGauge::Kept(double fValue, bool bFine) const
{
    const double fStep = mpnValue ? max(1.0, bFine ? mfStep * kFine : mfStep) : bFine ? mfStep * kFine : mfStep;
    if (mbWraps)
    {
        fValue = mfMin + fmod(fValue - mfMin, mfMax - mfMin);
        if (fValue < mfMin)
            fValue += mfMax - mfMin;
    }
    fValue = mfMin + round((fValue - mfMin) / fStep) * fStep;
    if (mbWraps && fValue >= mfMax)
        fValue = mfMin;
    return clamp(fValue, mfMin, mfMax);
}

void ZWinGauge::SetValue(double fValue)
{
    if (mpnValue)
        *mpnValue = llround(clamp(fValue, mfMin, mfMax));
    else if (mpfValue)
        *mpfValue = clamp(fValue, mfMin, mfMax);
    Invalidate();
}

void ZWinGauge::SetEnabled(bool bEnabled)
{
    if (mbEnabled.exchange(bEnabled) != bEnabled)
        Invalidate();
}

bool ZWinGauge::Change(double fValue, bool bFine)
{
    const double fWas = GetValue();
    SetValue(Kept(fValue, bFine));
    return GetValue() != fWas;
}

void ZWinGauge::Post()
{
    if (!msMessage.empty())
        gMessageSystem.Post(msMessage);
}

void ZWinGauge::Step(double fBy)
{
    const bool bFine = gInput.IsKeyDown(VK_SHIFT);
    if (Change(GetValue() + (bFine && !(mpnValue && mfStep <= 1.0) ? fBy * kFine : fBy), bFine))
        Post();
}

double ZWinGauge::Norm(double fValue) const
{
    return clamp((fValue - mfMin) / (mfMax - mfMin), 0.0, 1.0);
}

bool ZWinGauge::Focused() const
{
    return gInput.keyboardFocusWin.load() == this;
}

bool ZWinGauge::OnMouseDownL(int64_t x, int64_t y)
{
    if (!mbEnabled)
        return true;

    const int64_t kDoubleClickMS = 400;
    const int64_t nNow = (int64_t)gTimer.GetMSSinceEpoch();
    if (nNow - mnLastPressMS < kDoubleClickMS && abs(x - mnDragX) <= 4 && abs(y - mnDragY) <= 4)
    {
        mnLastPressMS = 0;
        if (Change(mfDefault, true))
            Post();
        return true;
    }
    mnLastPressMS = nNow;
    mnDragX = x;
    mnDragY = y;
    if (!SetCapture())
        return true;

    mbDragging = true;
    mfDrag = DragFrom(x, y);
    if (Change(mfDrag, false) && mbPostWhileDragging)
        Post();
    Invalidate();
    return true;
}

bool ZWinGauge::OnMouseMove(int64_t x, int64_t y)
{
    if (!mbDragging || !AmCapturing())
        return ZWin::OnMouseMove(x, y);

    const bool bFine = gInput.IsKeyDown(VK_SHIFT);
    mfDrag += DragBy(x, y, mnDragX, mnDragY) * (bFine ? kFine : 1.0);
    if (!mbWraps)
        mfDrag = clamp(mfDrag, mfMin - (mfMax - mfMin), mfMax + (mfMax - mfMin));     // it comes back where it left
    if (abs(x - mnDragX) + abs(y - mnDragY) > 0 && mnLastPressMS && abs(mfDrag - GetValue()) > mfStep)
        mnLastPressMS = 0;      // a drag, not the first of two clicks
    mnDragX = x;
    mnDragY = y;
    const bool bSnap = !bFine && fabs(mfDrag - mfDefault) < Detent();
    if (Change(bSnap ? mfDefault : mfDrag, bFine) && mbPostWhileDragging)
        Post();
    return true;
}

bool ZWinGauge::OnMouseUpL(int64_t x, int64_t y)
{
    if (!mbDragging)
        return ZWin::OnMouseUpL(x, y);
    mbDragging = false;
    if (AmCapturing())
        ReleaseCapture();
    Post();
    Invalidate();
    return true;
}

bool ZWinGauge::OnMouseWheel(int64_t /*x*/, int64_t /*y*/, int64_t nDelta)
{
    if (mbEnabled && nDelta != 0)
        Step(nDelta < 0 ? mfStep : -mfStep);    // turned away from the user: more
    return true;
}

bool ZWinGauge::OnMouseIn()
{
    mbHover = true;
    Invalidate();
    return ZWin::OnMouseIn();
}

bool ZWinGauge::OnMouseOut()
{
    mbHover = false;
    Invalidate();
    return ZWin::OnMouseOut();
}

// What it has no use for goes up to the windows it is in, or the app's keys would be dead until it is left.
bool ZWinGauge::OnKeyDown(uint32_t key)
{
    if (mbEnabled)
    {
        switch (key)
        {
        case VK_RIGHT:
        case VK_UP:     Step(mfStep);   return true;
        case VK_LEFT:
        case VK_DOWN:   Step(-mfStep);  return true;
        case VK_PRIOR:  Step(mfPage);   return true;
        case VK_NEXT:   Step(-mfPage);  return true;
        case VK_HOME:
        case VK_END:
            if (Change(key == VK_HOME ? mfMin : mfMax, true))
                Post();
            return true;
        default:
            break;
        }
    }
    for (ZWin* pWin = mpParentWin; pWin; pWin = pWin->GetParentWin())
    {
        if (pWin->OnKeyDown(key))
            return true;
    }
    return ZWin::OnKeyDown(key);
}

bool ZWinGauge::OnKeyUp(uint32_t key)
{
    for (ZWin* pWin = mpParentWin; pWin; pWin = pWin->GetParentWin())
    {
        if (pWin->OnKeyUp(key))
            return true;
    }
    return ZWin::OnKeyUp(key);
}

bool ZWinGauge::OnChar(uint32_t c)
{
    for (ZWin* pWin = mpParentWin; pWin; pWin = pWin->GetParentWin())
    {
        if (pWin->OnChar(c))
            return true;
    }
    return ZWin::OnChar(c);
}

bool ZWinGauge::Process()
{
    if (mbFocusShown != Focused() || mfShown != GetValue())
        Invalidate();
    return ZWin::Process();
}

int64_t ZWinGauge::TextRowHeight()
{
    return D::TextPx(ZGUI::kTextCaption) * 14 / 10;
}

string ZWinGauge::ValueText() const
{
    double fValue = GetValue();
    if (mFormat)
        return mFormat(fValue);
    if (fabs(fValue) < 0.5 * pow(10.0, -mnDecimals))
        fValue = 0.0;
    return (BothWays() && fValue > 0.0 && !mbWraps ? "+" : "") + format("{:.{}f}", fValue, mnDecimals) + msUnit;
}

ZRect ZWinGauge::ShapeArea() const
{
    ZRect r(mAreaLocal);
    if (mTextPlace == kTextAbove)
        r.top += min(TextRowHeight(), r.Height() / 2);
    return r;
}

ZWinGauge::Look ZWinGauge::GetLook() const
{
    const D::Colors c(D::Palette());
    const bool bStudio = D::gActive ? D::Studio() : ZGUI::gFinish == ZGUI::kFinishStudio;    // undocked, the finish alone decides
    const bool bDark = ZGUI::IsDarkCol(c.panel);
    const uint32_t nAccent = bStudio ? ZGUI::Vivid(c.accent) : c.accent;
    Look look;
    look.bRound = bStudio;
    look.nFill = nAccent;
    look.nFillLow = bStudio ? ZGUI::MixCol(nAccent, c.panel, 45) : nAccent;
    look.nUnder = ZGUI::MixCol(c.dim, nAccent, 25);
    look.nUnderLow = bStudio ? ZGUI::MixCol(look.nUnder, c.panel, 45) : look.nUnder;
    look.nRest = ZGUI::MixCol(c.well, c.border, bDark ? 25 : 40);
    look.nLine = ZGUI::MixCol(c.border, c.text, Hot() ? 45 : bDark ? 18 : 30);
    look.nCatch = bStudio ? (bDark ? 0x30ffffff : 0xa0ffffff) : 0;
    look.nMark = c.title;
    look.nMarkEdge = c.panel;
    look.nTick = ZGUI::MixCol(c.border, c.text, 30);
    look.nText = c.text;
    look.nDim = c.dim;
    if (!mbEnabled)
    {
        look.nFill = look.nUnder = ZGUI::MixCol(c.panel, c.faint, 45);
        look.nFillLow = look.nUnderLow = ZGUI::MixCol(c.panel, c.faint, bStudio ? 25 : 45);
        look.nRest = ZGUI::MixCol(look.nRest, c.panel, 50);
        look.nLine = look.nTick = bDark ? ZGUI::MixCol(c.panel, c.border, 70) : ZGUI::MixCol(c.border, c.text, 8);
        look.nCatch = 0;
        look.nMark = look.nText = look.nDim = c.faint;
    }
    for (uint32_t* pCol : { &look.nFill, &look.nFillLow, &look.nUnder, &look.nUnderLow, &look.nRest, &look.nLine, &look.nMark, &look.nMarkEdge, &look.nTick, &look.nText, &look.nDim })
        *pCol |= 0xff000000;
    return look;
}

bool ZWinGauge::Paint()
{
    if (!PrePaintCheck())
        return false;
    const lock_guard<recursive_mutex> surfaceLock(mpSurface->GetMutex());
    if (!PaintFromParent())
        return true;        // the parent is mid-paint; it invalidates this when it is done

    mbFocusShown = Focused();
    mfShown = GetValue();
    const Look look(GetLook());
    if (mTextPlace == kTextAbove)
    {
        const ZRect rText(mAreaLocal.left, mAreaLocal.top, mAreaLocal.right, ShapeArea().top);
        const string sValue(ValueText());
        const int64_t nValueW = D::TextW(sValue, ZGUI::kTextCaption, 600);
        if (msLabel.empty())
            D::DrawLabel(mpSurface.get(), sValue, rText, ZGUI::kTextCaption, look.nText, ZGUI::C, 600);
        else
        {
            D::DrawLabel(mpSurface.get(), msLabel, ZRect(rText.left, rText.top, rText.right - nValueW - D::TextPx(ZGUI::kTextCaption) / 2, rText.bottom), ZGUI::kTextCaption, look.nDim, ZGUI::LC);
            D::DrawLabel(mpSurface.get(), sValue, ZRect(rText.right - nValueW - 1, rText.top, rText.right, rText.bottom), ZGUI::kTextCaption, look.nText, ZGUI::RC, 600);
        }
    }
    PaintShape(mpSurface.get(), ShapeArea());
    return ZWin::Paint();
}


//////////////////////////////////////////////////////////////////////////////////////////////////
// ZWinWedge

int64_t ZWinWedge::Inset(const ZRect& r)
{
    return (int64_t)ceil(HeadHalf((double)min(r.Width(), r.Height()))) + 1;
}

// The thumb grows with the shape, up to what suits the type.
double ZWinWedge::HeadHalf(double fAcross)
{
    return clamp(fAcross * 0.12, 3.0, max(3.0, D::TextPx(ZGUI::kTextBody) * 0.32));
}

// Standing or lying it is the same shape: u runs along it from the low end, v up from its flat side.
void ZWinWedge::PaintShape(ZBuffer* pDst, const ZRect& r)
{
    const bool bStanding = Standing(r);
    const double fInset = (double)Inset(r);
    const double fMargin = 3.0;
    const double fLong = (bStanding ? r.Height() : r.Width()) - fInset * 2;
    const double fHigh = (bStanding ? r.Width() : r.Height()) - fMargin * 2;
    if (fLong < 8.0 || fHigh < 4.0)
        return;

    const Look look(GetLook());
    const bool bBoth = BothWays();
    const double fTip = max(1.5, fHigh * 0.07);
    const double fRadius = look.bRound ? min(4.0, fHigh * 0.16) : 0.0;
    const double fZero = bBoth ? Norm(0.0) * fLong : 0.0;
    const double fAt = Norm(GetValue()) * fLong;
    const double fDefault = Norm(mfDefault) * fLong;
    const double fBar = max(1.3, HeadHalf((double)(bStanding ? r.Width() : r.Height())) * 0.4) + (Hot() ? 0.5 : 0.0);    // half the thumb's width
    const double fAtRun = fAt < fZero ? fZero : fLong - fZero;
    const double fTop = fTip + (fHigh - fTip) * fabs(fAt - fZero) / max(1.0, fAtRun);     // the slope's height there
    const double fPillLow = -2.0, fPillTop = max(fTop + 2.0, fPillLow + 8.0);

    for (int64_t y = r.top; y < r.bottom; y++)
    {
        for (int64_t x = r.left; x < r.right; x++)
        {
            const double u = (bStanding ? r.bottom - y - 0.5 : x - r.left + 0.5) - fInset;
            const double v = (bStanding ? x - r.left + 0.5 : r.bottom - y - 0.5) - fMargin;

            // The slope: from the zero to either end, each as steep as gets it to the top.
            const bool bUnder = bBoth && u < fZero;
            const double fRun = bUnder ? fZero : fLong - fZero;
            const double fAway = bUnder ? fZero - u : u - fZero;
            const double fRise = (fHigh - fTip) / max(1.0, fRun);
            const double fSlope = (v - fTip - fRise * fAway) / sqrt(1.0 + fRise * fRise);
            const double fEnd = fAway - fRun;
            const double fBack = bBoth ? -1000.0 : -fAway;
            const double fOut = max({ Corner(fSlope, fEnd, fRadius), Corner(-v, fEnd, fRadius), fBack });

            // The light is under it, on the lip of what was cut.
            if (look.nCatch && fOut > 0.0)
            {
                const double vLit = v + 1.0;
                const double fLip = max({ Corner((vLit - fTip - fRise * fAway) / sqrt(1.0 + fRise * fRise), fEnd, fRadius), Corner(-vLit, fEnd, fRadius), fBack });
                if (!bStanding)
                    Blend(pDst, x, y, look.nCatch, Cover(fLip) * (1.0 - Cover(fOut)));
            }

            if (fOut < 0.5)
            {
                const double fLo = min(fZero, fAt), fHi = max(fZero, fAt);
                const double fLit = clamp(u - fLo + 0.5, 0.0, 1.0) * clamp(fHi - u + 0.5, 0.0, 1.0);
                const int32_t nPct = (int32_t)clamp(100.0 * fAway / max(1.0, fabs(fAt - fZero)), 0.0, 100.0);
                const uint32_t nLit = ZGUI::MixCol(bUnder ? look.nUnderLow : look.nFillLow, bUnder ? look.nUnder : look.nFill, nPct);
                Blend(pDst, x, y, look.nRest, Cover(fOut));
                if (look.bRound)    // a shallow recess: the slope throws a shadow in
                    Blend(pDst, x, y, 0x38000000, Cover(fOut) * (1.0 - fLit) * clamp(1.0 + fSlope / max(2.0, fHigh * 0.18), 0.0, 1.0));
                Blend(pDst, x, y, nLit, Cover(fOut) * fLit);
                Blend(pDst, x, y, look.nLine, Cover(fOut) * clamp(1.5 + fOut, 0.0, 1.0) * (fLit > 0.5 ? 0.35 : 1.0));
            }

            // A notch under the default, and the center line of one that goes both ways.
            if (bBoth)
                Blend(pDst, x, y, look.nTick, Cover(fabs(u - fZero) - 0.5) * Cover(-v - fMargin * 0.6) * Cover(v - fHigh * 0.55));
            else if (fDefault > fBar * 2)
                Blend(pDst, x, y, look.nTick, Cover(fabs(u - fDefault) - 0.5) * Cover(v) * Cover(-v - fMargin));

            // The thumb: a bar from just under the flat side to just over the slope.
            const double fThumb = Box(u - fAt, v - (fPillLow + fPillTop) / 2, fBar, (fPillTop - fPillLow) / 2, look.bRound ? fBar : 0.0);
            if (Focused())
                Blend(pDst, x, y, WithAlpha(look.nFill, 0xb0), Cover(fThumb - fBar - 1.5));
            Blend(pDst, x, y, look.nMarkEdge, Cover(fThumb - 1.0));
            Blend(pDst, x, y, look.nMark, Cover(fThumb));
        }
    }
}

// The value is where the press is: the shape shows how much each place stands for. A press on the thumb
// itself only takes hold of it.
double ZWinWedge::DragFrom(int64_t x, int64_t y)
{
    const ZRect r(ShapeArea());
    const double fInset = (double)Inset(r);
    const double fLong = max(1.0, (double)(Standing(r) ? r.Height() : r.Width()) - fInset * 2);
    const double fAt = (Standing(r) ? (double)(r.bottom - y) : (double)(x - r.left)) - fInset;
    if (fabs(fAt - Norm(GetValue()) * fLong) <= max(4.0, fInset))
        return GetValue();
    return mfMin + clamp(fAt / fLong, 0.0, 1.0) * (mfMax - mfMin);
}

double ZWinWedge::DragBy(int64_t x, int64_t y, int64_t xWas, int64_t yWas)
{
    const ZRect r(ShapeArea());
    const double fLong = max(1.0, (double)(Standing(r) ? r.Height() : r.Width()) - Inset(r) * 2);
    return (Standing(r) ? yWas - y : x - xWas) / fLong * (mfMax - mfMin);
}

double ZWinWedge::Detent() const
{
    return BothWays() ? (mfMax - mfMin) * 0.015 : 0.0;
}


//////////////////////////////////////////////////////////////////////////////////////////////////
// ZWinDial

void ZWinDial::SetAngle(double fMin, double fMax, double fDefault)
{
    mbAngle = true;
    mbWraps = fMax - fMin >= 360.0;
    SetRange(fMin, fMax, fDefault);
}

// Degrees clockwise from the top.
double ZWinDial::AngleOf(double fValue) const
{
    return mbAngle ? fValue : -135.0 + 270.0 * Norm(fValue);
}

void ZWinDial::PaintShape(ZBuffer* pDst, const ZRect& r)
{
    const double fRadius = min(r.Width(), r.Height()) / 2.0 - 2.5;      // the ring's outside; the focus goes round it
    if (fRadius < 8.0)
        return;
    const Look look(GetLook());
    const double cx = (r.left + r.right) / 2.0, cy = (r.top + r.bottom) / 2.0;
    const double fRing = max(2.5, fRadius * 0.11);
    const double fInner = fRadius - fRing;
    const double fTickOut = fInner - max(1.5, fRadius * 0.05), fTickIn = fTickOut - max(2.0, fRadius * 0.09);
    const double fDisc = fTickIn - max(2.0, fRadius * 0.07);
    const double fTurn = mbWraps ? 360.0 : AngleOf(mfMax) - AngleOf(mfMin);
    const double fFirst = AngleOf(mfMin);
    const double fZero = AngleOf(BothWays() || mbAngle ? 0.0 : mfMin);
    const double fAt = AngleOf(GetValue());
    const double fEvery = mbAngle ? (fTurn > 180.0 ? 30.0 : 15.0) : 27.0;   // between ticks

    // How many degrees past an arc's ends an angle is, as a length at that distance from the middle.
    auto Past = [](double fAngle, double fFrom, double fTo, double fAway)
    {
        const double fMiddle = (fFrom + fTo) / 2, fHalf = (fTo - fFrom) / 2;
        const double d = fabs(remainder(fAngle - fMiddle, 360.0)) - fHalf;
        return d * kPi / 180.0 * fAway;
    };

    const double fPointerW = max(1.5, fRadius * 0.055) + (Hot() ? 0.4 : 0.0);
    const double fPointerFrom = fTickIn, fPointerTo = fRadius + 0.5;
    const double sinAt = sin(fAt * kPi / 180.0), cosAt = cos(fAt * kPi / 180.0);
    const double fTickW = max(0.5, fRadius * 0.013);
    const bool bHorizon = mbAngle && !mbWraps && mTextPlace == kTextNone;

    for (int64_t y = r.top; y < r.bottom; y++)
    {
        for (int64_t x = r.left; x < r.right; x++)
        {
            const double dx = x + 0.5 - cx, dy = y + 0.5 - cy;
            const double fAway = hypot(dx, dy);
            if (fAway > fRadius + 4.0)
                continue;
            const double fAngle = atan2(dx, -dy) * 180.0 / kPi;

            // The ring: cut in all the way round for a whole turn, and only as far as the value goes for less.
            const double fBand = fabs(fAway - fRadius + fRing / 2) - fRing / 2;
            const double fEnds = fTurn >= 360.0 ? -1000.0 : Past(fAngle, fFirst, fFirst + fTurn, fAway);
            const double fOut = look.bRound ? Corner(fBand, fEnds, min(fRing / 2, 2.0)) : max(fBand, fEnds);
            if (look.nCatch && dy > 0)
                Blend(pDst, x, y, look.nCatch, Cover(max(fabs(fAway - fRadius - 0.5) - 0.5, fEnds)) * clamp(dy / fRadius, 0.0, 1.0));
            if (mbAngle && fTurn < 360.0)       // the rest of the turn, out of reach
                Blend(pDst, x, y, look.nLine, Cover(fabs(fAway - fRadius + fRing / 2) - 0.5) * 0.45 * (1.0 - Cover(fEnds - 3.0)));
            if (fOut < 0.5)
            {
                const double fLo = min(fZero, fAt), fHi = max(fZero, fAt);
                const double fLit = fHi - fLo < 0.05 ? 0.0 : Cover(Past(fAngle, fLo, fHi, fAway));
                const bool bUnder = fAt < fZero;
                const double fAlong = clamp(fabs(remainder(fAngle - fZero, 360.0)) / max(1.0, min(180.0, fHi - fLo)), 0.0, 1.0);
                const uint32_t nLit = fHi - fLo > 180.0 ? look.nFill : ZGUI::MixCol(bUnder ? look.nUnderLow : look.nFillLow, bUnder ? look.nUnder : look.nFill, (int32_t)(fAlong * 100));
                Blend(pDst, x, y, look.nRest, Cover(fOut));
                if (look.bRound)
                    Blend(pDst, x, y, 0x30000000, Cover(fOut) * clamp(1.5 + fAway - fRadius, 0.0, 1.0));
                Blend(pDst, x, y, nLit, Cover(fOut) * fLit);
                Blend(pDst, x, y, look.nLine, Cover(fOut) * clamp(1.5 + fOut, 0.0, 1.0) * (1.0 - 0.65 * fLit));
            }

            // Ticks, heavier where the fill starts.
            if (fAway < fTickOut + 1.0 && fAway > fTickIn - 1.0)
            {
                const double fNearest = fZero + round((fAngle - fZero) / fEvery) * fEvery;
                const double fSide = fabs(sin((fAngle - fNearest) * kPi / 180.0)) * fAway;
                const bool bInside = fTurn >= 360.0 || Past(fNearest, fFirst - 0.5, fFirst + fTurn + 0.5, 1.0) <= 0.0;
                const bool bMain = fabs(remainder(fNearest - fZero, 360.0)) < 0.5;
                if (bInside)
                    Blend(pDst, x, y, bMain ? look.nDim : look.nTick, Cover(fSide - fTickW * (bMain ? 2.0 : 1.0)) * Cover(max(fAway - fTickOut, fTickIn - fAway)));
            }

            // With no number in it, a tilt's disc is a horizon that leans as the pointer does, between two marks that stay level.
            if (bHorizon && fAway < fDisc)
            {
                const double fIn = Cover(fAway - fDisc);
                const double fUp = dx * sinAt - dy * cosAt;
                Blend(pDst, x, y, look.nRest, Cover(fUp) * fIn);
                if (fAway < fDisc * 0.74)
                    Blend(pDst, x, y, fAt != 0.0 ? (fAt < 0.0 ? look.nUnder : look.nFill) : look.nDim, Cover(fabs(fUp) - fTickW - 0.25) * Cover(fAway - fDisc * 0.7));
                Blend(pDst, x, y, look.nDim, Cover(fabs(dy) - fTickW) * Cover(fDisc * 0.8 - fAway) * fIn);
            }

            // The disc: a hairline, in Studio lit from below as the ring is.
            Blend(pDst, x, y, look.nLine, Cover(fabs(fAway - fDisc) - 0.5) * 0.6);
            if (look.nCatch && dy > 0)
                Blend(pDst, x, y, look.nCatch, Cover(fabs(fAway - fDisc - 1.0) - 0.5) * clamp(dy / fDisc, 0.0, 1.0));

            // The pointer, over the ring and the ticks.
            const double fAlong = dx * sinAt - dy * cosAt, fAcross = dx * cosAt + dy * sinAt;
            const double fPointer = Box(fAcross, fAlong - (fPointerFrom + fPointerTo) / 2, fPointerW, (fPointerTo - fPointerFrom) / 2, look.bRound ? fPointerW : 0.0);
            Blend(pDst, x, y, look.nMarkEdge, Cover(fPointer - 1.0));
            Blend(pDst, x, y, look.nMark, Cover(fPointer));

            if (Focused())
                Blend(pDst, x, y, WithAlpha(look.nFill, 0xc0), Cover(fabs(fAway - fRadius - 1.75) - 0.6) * (fTurn >= 360.0 ? 1.0 : Cover(fEnds)));
        }
    }

    if (mTextPlace != kTextInside)
        return;

    // The value in the disc with the label under it, in the largest type that fits, if any does.
    const string sValue(ValueText());
    const double fWide = fDisc * 1.62;
    for (const ZGUI::eTextRole role : { ZGUI::kTextSection, ZGUI::kTextSubsection, ZGUI::kTextBody, ZGUI::kTextCaption, ZGUI::kTextMicro })
    {
        if (D::TextW(sValue, role, 600) > fWide * 0.92 || D::TextPx(role) > fDisc * 0.8)
            continue;
        const int64_t h = D::TextPx(role) * 12 / 10;
        const int64_t nLabelH = D::TextPx(ZGUI::kTextMicro) * 12 / 10;
        const bool bLabel = !msLabel.empty() && D::TextW(msLabel, ZGUI::kTextMicro) <= fWide * 0.85 && h + nLabelH < fDisc * 1.5;
        const int64_t nTop = (int64_t)(cy - (h + (bLabel ? nLabelH : 0)) / 2.0);
        D::DrawLabel(pDst, sValue, ZRect((int64_t)(cx - fWide / 2), nTop, (int64_t)(cx + fWide / 2) + 1, nTop + h), role, look.nText, ZGUI::C, 600);
        if (bLabel)
            D::DrawLabel(pDst, msLabel, ZRect((int64_t)(cx - fWide / 2), nTop + h, (int64_t)(cx + fWide / 2) + 1, nTop + h + nLabelH), ZGUI::kTextMicro, look.nDim, ZGUI::C);
        break;
    }
}

// The dial is turned, and doesn't jump to where it was pressed: what it turns could be a picture.
double ZWinDial::DragFrom(int64_t, int64_t)
{
    return GetValue();
}

// By the angle the pointer went round the middle, so a long arm turns it more finely than a short one.
double ZWinDial::DragBy(int64_t x, int64_t y, int64_t xWas, int64_t yWas)
{
    const ZRect r(ShapeArea());
    const double cx = (r.left + r.right) / 2.0, cy = (r.top + r.bottom) / 2.0;
    const double ax = xWas + 0.5 - cx, ay = yWas + 0.5 - cy, bx = x + 0.5 - cx, by = y + 0.5 - cy;
    if (hypot(ax, ay) < 3.0 || hypot(bx, by) < 3.0)
        return 0.0;
    const double fDegrees = atan2(ax * by - ay * bx, ax * bx + ay * by) * 180.0 / kPi;
    return mbAngle ? fDegrees : fDegrees / 270.0 * (mfMax - mfMin);
}

double ZWinDial::Detent() const
{
    return mbAngle ? (mbWraps ? 2.0 : 0.6) : BothWays() ? (mfMax - mfMin) * 0.015 : 0.0;
}
