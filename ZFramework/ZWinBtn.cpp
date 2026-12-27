#include "ZWinBtn.h"
#include "ZBuffer.h"
#include "ZMessageSystem.h"
#include "ZGraphicSystem.h"
#include "ZFont.h"
#include "ZDockSkin.h"
#include "zhelpers/StringHelpers.h"
#include "ZStringHelpers.h"
#include "Resources.h"
#include "ZWinText.h"

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif
using namespace std;


namespace
{
    // The "this control is not active right now" wash, shared by a disabled button and an unchecked check
    // box.
    //
    // A single pass at 53%, so the button's edge art still reads through it: a second one would wipe out
    // the outline and turn the control into a flat slab.
    //
    // The razor finish washes with the key's own color, and only over the key. An unavailable key is
    // already drawn flat (see ZWinBtn::KeySurface), so this changes only what sits on it: the icon and
    // caption fade back into the key, which stays the same material as its neighbors.
    void MuteFace(ZBuffer* pSurface, const ZRect& rFace, int64_t nRadius, uint32_t nCorners)
    {
        if (ZGUI::DrawnFinish())
            pSurface->FillRounded(rFace, 0x88000000 | (ZGUI::SurfaceColor(ZGUI::kSurfaceKeyFlat) & 0x00ffffff), nRadius, nCorners);
        else
            pSurface->FillAlpha(0x88000000 | (gAppPalette.Get(ZGUI::kRoleTextDisabled) & 0x00ffffff));
    }
}

ZWinCheck::ZWinCheck(bool* pbChecked)
{
   
    mbInternal = false;
    mbIndicator = false;
    mbSwitch = false;

    if (!pbChecked)
        mpbChecked = &mbInternal;
    else
        mpbChecked = pbChecked;

    if (msWinName.empty())
        msWinName = "ZWinCheck_" + gMessageSystem.GenerateUniqueTargetName();
}

ZWinCheck::~ZWinCheck()
{
    Shutdown();
}

void ZWinCheck::ComputeLooks()
{
    if (!mbStyleFromOwner)
    {
        mCheckedStyle = gStyleToggleChecked;
        mUncheckedStyle = gStyleToggleUnchecked;
    }

    ZWinBtn::ComputeLooks();
}

bool ZWinCheck::Init() 
{  
    // Init must be called after image, font, and captions are set.
    ZWinBtn::Init();
    gMessageSystem.AddNotification("radio_check", this);

    ZASSERT(!msWinName.empty())

    return true;
}

bool ZWinCheck::Paint()
{
    if (!PrePaintCheck())
        return false;

    if (mbSwitch && ZGUI::DrawnFinish())
    {
        const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface->GetMutex());
        if (!PaintFromParent())
            return true;        // the parent is mid-paint; it invalidates us when it is done

        PaintSwitch();
        return ZWin::Paint();
    }

    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);

        // With an indicator the light says "on", so the face stays up. Without one the state art is all the
        // toggle has to show that it is on.
        mDrawState = (*mpbChecked && !mbIndicator) ? kDown : kUp;
        mCaption.style = *mpbChecked ? mCheckedStyle : mUncheckedStyle;

        // A lit razor key carries the accent itself, and accent-colored text on an accent-tinted key is
        // hard to read. So the caption is full-strength text in both states; an off key then fades its
        // caption and icon together (see PaintOverlay).
        if (mbIndicator && ZGUI::DrawnFinish())
            mCaption.style.look.SetCol(gAppPalette.Get(ZGUI::kRoleText));
    }

    // Off, the icon goes gray at half strength: the key's tint alone is too quiet.
    mSVGImage.faded = !*mpbChecked;

    return ZWinBtn::Paint();
}

// An off key's contents recede with it. One wash of the key's own color over the face takes the icon and
// the caption down by the same amount. 40% lands the caption where kRoleTextSubtle sits.
void ZWinCheck::PaintOverlay()
{
    if (!mbEnabled || !mbIndicator || !ZGUI::DrawnFinish())
        return;

    if (!*mpbChecked)
    {
        mpSurface->FillRounded(FaceRect(), 0x66000000 | (ZGUI::SurfaceColor(ZGUI::kSurfaceKeyFlat) & 0x00ffffff), FaceRadius(), FaceCorners());
        return;
    }

    // On: a glowing checkmark in the lead, centered between the face's left edge and the icon. Two lit keys
    // side by side otherwise read as one long lit bar. Studio's lit keys stand apart, each with its own
    // glint, so they need no check.
    if (ZGUI::gFinish != ZGUI::kFinishRazor)
        return;

    const ZRect rFace(FaceRect());
    const int64_t nIconLeft = mSVGImage.area.left + mSVGImage.style.pad.h + mnLeadShift;
    const int64_t nGap = nIconLeft - rFace.left;
    const int64_t nSize = std::min<int64_t>(nGap * 3 / 4, rFace.Height() * 2 / 5);
    ZGUI::PaintIndicatorCheck(mpSurface.get(), rFace.left + nGap / 2, (rFace.top + rFace.bottom) / 2, nSize);
}

int64_t ZWinCheck::LeadReserve()
{
    if (!mbIndicator || mbSwitch || ZGUI::gFinish != ZGUI::kFinishRazor || mSVGImage.imageFilename.empty())
        return 0;
    return IndicatorLead(mAreaLocal.Height());
}

// A switch: a slot a little under two of its own heights long, at the right of the window, drawn by
// ZGUI::PaintSwitch.
void ZWinCheck::PaintSwitch()
{
    const int64_t h = mAreaLocal.Height();
    int64_t nSlotH = h * 2 / 3;
    nSlotH = std::max<int64_t>(12, std::min<int64_t>(nSlotH, mAreaLocal.Width() / 2));
    const int64_t nSlotW = nSlotH * 19 / 10;
    const int64_t cy = mAreaLocal.top + h / 2;
    ZGUI::PaintSwitch(mpSurface.get(), ZRect(mAreaLocal.right - nSlotW, cy - nSlotH / 2, mAreaLocal.right, cy - nSlotH / 2 + nSlotH), *mpbChecked, mbEnabled);
}

ZGUI::eSurface ZWinCheck::KeySurface()
{
    if (!mbEnabled || !mbIndicator)
        return ZWinBtn::KeySurface();

    return *mpbChecked ? ZGUI::kSurfaceKeyLit : ZGUI::kSurfaceKeyFlat;
}

// Paints the button's face, under the caption: a fill over the finished button would dim the caption too.
void ZWinCheck::PaintFace()
{
    if (!mbEnabled)
        return;

    if (mbIndicator)
    {
        // Classic only: in the razor finish the whole key is the light, see KeySurface.
        if (*mpbChecked && !ZGUI::DrawnFinish())
            PaintIndicator();

        return;
    }

    // Classic only: a razor well is already the darker state, and a wash over it buries its edge.
    if (mDrawState == kDown && !ZGUI::DrawnFinish())
        mpSurface->FillAlpha(0x88000000|(gStyleToggleChecked.bgCol&0x00ffffff));    // 50% alpha
}

// The classic finish's "on" light: a bar of the accent down the left of the face, brightest at its middle,
// with a glow spreading off it across the key. Beside the caption and not under it, because a toolbar key
// has width to spare and no height. The glow goes down before the caption, so the text stays crisp over it.
void ZWinCheck::PaintIndicator()
{
    const ZRect rFace(FaceRect());
    const uint32_t nLight = ZGUI::Vivid(gAppPalette.Get(ZGUI::kRoleAccent)) & 0x00ffffff;

    const int64_t nBarW = std::max<int64_t>(2, rFace.Height() / 14);
    const int64_t nGlowW = rFace.Height() * 2 / 5;
    const int64_t nLeft = rFace.left + std::max<int64_t>(3, rFace.Height() / 10);   // clear of the face's own edge
    const int64_t nTop = rFace.top + ZGUI::CornerRadius();
    const int64_t nBottom = rFace.bottom - ZGUI::CornerRadius();
    const int64_t nHalfH = (nBottom - nTop) / 2;
    if (nHalfH <= 0 || nGlowW <= 0)
        return;

    for (int64_t y = nTop; y < nBottom; y++)
    {
        // 255 at the middle of the bar, falling away as the square of the distance toward either end.
        const int64_t nOff = y - (nTop + nHalfH);
        const int64_t nAlong = 255 - (255 * nOff * nOff) / (nHalfH * nHalfH);

        for (int64_t x = nLeft; x < nLeft + nBarW + nGlowW; x++)
        {
            int64_t nAlpha = 0x66 + (0x99 * nAlong) / 255;      // the bar itself

            if (x >= nLeft + nBarW)
            {
                // The glow: strongest against the bar, gone by nGlowW beyond it.
                const int64_t nFade = nGlowW - (x - (nLeft + nBarW));
                nAlpha = (0x58 * nAlong * nFade * nFade) / (255 * nGlowW * nGlowW);
            }

            if (nAlpha <= 0)
                continue;

            ZRect rPixel(x, y, x + 1, y + 1);
            mpSurface->FillAlpha(((uint32_t)nAlpha << 24) | nLight, &rPixel);
        }
    }
}


bool ZWinCheck::HandleMessage(const ZMessage& message)
{
    string sType = message.GetType();
    if (sType == "radio_check")
    {
        string sGroupName = message.GetParam("group");
        if (sGroupName == msRadioGroup)
        {
            string sCheckedName = message.GetParam("checked");
            if (sCheckedName != msWinName && *mpbChecked)
            {
                // another in our group was checked, and we are
                SetState(false, true);
            }
            else if (sCheckedName == msWinName && !*mpbChecked)
            {
                SetState(true);
            }
        }
        return true;
    }
    else if (sType == "set_checked")
    {
        // A state pushed in from outside, applied here on this window's own thread. Set from another, it
        // could land part way through a paint that had already read the old state, and stay unseen.
        SetState(SH::ToBool(message.GetParam("checked")), false);
        return true;
    }
    return ZWinBtn::HandleMessage(message);
}


void ZWinCheck::SetState(bool bChecked, bool bPostNotifications)
{
    *mpbChecked = bChecked;

    if (bPostNotifications)
    {
        if (*mpbChecked)
        {
            gMessageSystem.Post(msButtonMessage);
        }
        else
        {
            gMessageSystem.Post(msUncheckMessage);
        }

        if (bChecked && !msRadioGroup.empty())
        {
            // uncheck all others in the group
            gMessageSystem.Post(ZMessage("radio_check", "group", msRadioGroup, "checked", msWinName));
        }
    }

    Invalidate();
}


bool ZWinCheck::OnMouseUpL(int64_t, int64_t)
{
    return true;
}

bool ZWinCheck::OnMouseDownL(int64_t, int64_t)
{
    if (!mbEnabled)
        return true;

    // the one checked in a radio group stays checked
    if (!msRadioGroup.empty() && *mpbChecked)
        return true;

    SetState(!*mpbChecked);
    return true;
}


ZWinBtn::ZWinBtn()
{
    mpUpEdgeImage       = NULL;
    mpDownEdgeImage     = NULL;
    mDrawState          = kUp;
    mbEnabled           = true;
    mnFaceTint          = 0;
    msButtonMessage     = ZMessage("btn_pressed");

    mpUpEdgeImage = gStandardButtonUpEdgeImage;
    mpDownEdgeImage = gStandardButtonDownEdgeImage;

    mrEdge = grStandardButtonEdge;

    mnCaptionAuthoredScale = 0;
    mnCaptionFittedScale = 0;

    // Centered unless someone says otherwise. ComputeLooks sets this too, but only on a button whose styles
    // nobody has claimed, and a toggle's always are.
    mSVGImage.style.pos = ZGUI::C;

    if (msWinName.empty())
        msWinName = "ZWinBtn_" + gMessageSystem.GenerateUniqueTargetName();

    gMessageSystem.AddNotification("set_caption", this);
    gMessageSystem.AddNotification("set_enabled", this);
    gMessageSystem.AddNotification("set_font_scale", this);
}

void ZWinBtn::ComputeLooks()
{
    // The edge bitmaps are rebuilt in place by cResources on a theme change, so these pointers stay good
    // and are not fetched again here. The rendered SVG takes care of itself: ZGUI::ImageBox rasterizes
    // again once the look generation moves.
    if (!mbStyleFromOwner)
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        mBtnStyle       = gStyleButton;
        mCaption.style  = gStyleCaption;
        mSVGImage.style = gStyleCaption;
    }

    ZWin::ComputeLooks();
}

bool ZWinBtn::HandleMessage(const ZMessage& message)
{
    string sType = message.GetType();
    if (sType == "set_caption")
    {
        SetCaptionText(message.GetParam("text"));
        return true;
    }
    else if (sType == "set_image")
    {
        mSVGImage.imageFilename = message.GetParam("image");    // reloaded on the next paint
        Invalidate();
        return true;

    }
    else if (sType == "set_enabled")
    {
        bool bNew = SH::ToBool(message.GetParam("enabled"));
        if (bNew != mbEnabled)
        {
            mbEnabled = bNew;
            Invalidate();
        }
        return true;
    }
    else if (sType == "set_font_scale")
    {
        // A caption size worked out from gM has to be pushed again whenever gM changes.
        //
        // This sets what the caption asks for. A containing ZWinPanel decides what it renders at
        // (ZWinPanel::FitCaptions), and picks this change up on its next Process(). Virtual, so ZWinCheck
        // can move both of its state styles together.
        SetCaptionAuthoredScalePoints((int64_t)SH::ToInt(message.GetParam("scale")));
        return true;
    }

    return ZWin::HandleMessage(message);
}

bool ZWinBtn::Init()
{
    mbAcceptsCursorMessages = true;
    mIdleSleepMS = 30000;

    return ZWin::Init();
}

// The size the caption was asked to be, which is not always the one it renders at: ApplyCaptionFit may have
// shrunk it to fit a narrow box. Every fit has to start from this value and not from the last fitted
// result, or a caption that shrank in a narrow window could never grow back.
//
// Anything in the style other than what we last wrote means someone else assigned it (construction,
// set_font_scale, or a container setting a new authored size), and that becomes the new baseline.
std::string ZWinBtn::CaptionText() const
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
    return mCaption.sText;
}

bool ZWinBtn::CaptionEmpty() const
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
    return mCaption.sText.empty();
}

void ZWinBtn::SetCaptionStyle(const ZGUI::Style& style)
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
    mCaption.style = style;
    mbStyleFromOwner = true;
}

// These two hand back a reference without holding the lock, as ZWin::OwnStyle does. They are for an owner
// configuring a button it has just made, before anything else can see it, not for changing a live one from
// another thread.
ZGUI::Style& ZWinBtn::OwnCaptionStyle()
{
    mbStyleFromOwner = true;
    return mCaption.style;
}

ZGUI::Style& ZWinBtn::OwnImageStyle()
{
    mbStyleFromOwner = true;
    return mSVGImage.style;
}

void ZWinCheck::SetCheckedStyle(const ZGUI::Style& style)
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
    mCheckedStyle = style;
    mbStyleFromOwner = true;
}

void ZWinCheck::SetUncheckedStyle(const ZGUI::Style& style)
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
    mUncheckedStyle = style;
    mbStyleFromOwner = true;
}

size_t ZWinBtn::CaptionHash() const
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
    return std::hash<std::string>{}(mCaption.sText);
}

void ZWinBtn::SetCaptionText(const std::string& sText)
{
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        if (sText == mCaption.sText)
            return;

        mCaption.sText = sText;
    }

    Invalidate();
}

int64_t ZWinBtn::CaptionAuthoredScalePoints()
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);

    const int64_t nCur = CaptionTemplateStyle().fp.nScalePoints;

    if (mnCaptionAuthoredScale <= 0 || nCur != mnCaptionFittedScale)
        mnCaptionAuthoredScale = nCur;

    return mnCaptionAuthoredScale;
}

int64_t ZWinBtn::CaptionFitScalePoints(int64_t nBoxW, int64_t nBoxH)
{
    // Copy everything the fit reads, then let go of the lock: this runs on the container's thread, and
    // measuring text costs enough (it can generate glyphs) that holding the caption lock would stall the
    // button's own painting. The live sText can be reassigned by a set_caption on this button's thread at
    // any moment.
    std::string sText;
    ZGUI::Style fitFrom;
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        if (mCaption.sText.empty())
            return 0;

        sText = mCaption.sText;
        fitFrom = CaptionTemplateStyle();
        fitFrom.fp.nScalePoints = CaptionAuthoredScalePoints();
    }

    // The rect the caption will be painted into. ZGUI::FitScalePoints subtracts the style's own padding
    // from it.
    const ZRect rCaption(CaptionRect(nBoxW, nBoxH));
    return ZGUI::FitScalePoints(fitFrom, sText, rCaption.Width(), rCaption.Height(), fitFrom.wrap);
}

ZRect ZWinBtn::CaptionRect(int64_t nBtnW, int64_t nBtnH)
{
    ZRect rCaption(0, 0, nBtnW, nBtnH);
    rCaption.Deflate(FaceInsetH(nBtnH) + nBtnH / 10, FaceInsetV(nBtnH));

    // A caption-only razor key keeps its text clear of its capsule ends (a rounded end takes about a third
    // of the key's height before text sits comfortably beside it) and, in a tray, a little way off the
    // seams between butted keys.
    const uint32_t nSegment = mnSegment;
    const bool bTray = (nSegment & kSegInTray) != 0;
    const bool bColumn = bTray && (nSegment & kSegVertical) != 0;
    if (bColumn)
    {
        // A key in a column has the tray's straight sides, inset by the tray and its lip, and no
        // rounded end beside the caption to keep clear of.
        rCaption.left = TrayFaceInsetV(nBtnH) + nBtnH / 10;
        rCaption.right = nBtnW - TrayFaceInsetV(nBtnH) - nBtnH / 10;
    }
    else if (bTray)
    {
        rCaption.top = TrayFaceInsetV(nBtnH);
        rCaption.bottom = nBtnH - TrayFaceInsetV(nBtnH);
    }

    if (ZGUI::gFinish == ZGUI::kFinishRazor && mSVGImage.imageFilename.empty() && !bColumn)
    {
        const int64_t nRound = TrayLip(nBtnH) + nBtnH * 30 / 100;
        const int64_t nSeam = nBtnH / 5;
        const int64_t nLeft = (!bTray || (nSegment & kSegFirst)) ? nRound : nSeam;
        const int64_t nRight = (!bTray || (nSegment & kSegLast)) ? nRound : nSeam;

        // Only where the button is wide enough to have any caption left inside those margins.
        if (nBtnW - nLeft - nRight > 0)
        {
            rCaption.left = nLeft;
            rCaption.right = nBtnW - nRight;
        }
    }

    // Beside an icon: the icon has the square at the left of the button, and the caption starts
    // half the icon's own padding short of that square's edge, so the two sit as a pair.
    if (!mSVGImage.imageFilename.empty())
        rCaption.left = std::max<int64_t>(rCaption.left, nBtnH - mSVGImage.style.pad.h / 2 + (bColumn ? TrayFaceInsetV(nBtnH) : 0));

    if (rCaption.right <= rCaption.left || rCaption.bottom <= rCaption.top)
        return ZRect(0, 0, nBtnW, nBtnH);

    return rCaption;
}

// Changing what the caption asks for must not go through ApplyCaptionFit: that records its argument as the
// fitted result, so the next fit would conclude nothing had been assigned from outside and keep measuring
// against the stale baseline. Clear the fit and let it be recomputed.
void ZWinBtn::SetCaptionAuthoredScalePoints(int64_t nScalePoints)
{
    if (nScalePoints <= 0)
        return;

    bool bChanged = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        mnCaptionAuthoredScale = nScalePoints;
        mnCaptionFittedScale = 0;

        if (mCaption.style.fp.nScalePoints != nScalePoints)
        {
            mCaption.style.fp.nScalePoints = nScalePoints;
            bChanged = true;
        }
    }

    if (bChanged)
        Invalidate();
}

// Paint() copies mCaption.style from whichever of these two matches the current state, so both have
// to move together or the caption would change size as it is toggled.
void ZWinCheck::SetCaptionAuthoredScalePoints(int64_t nScalePoints)
{
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        if (nScalePoints <= 0 || (mCheckedStyle.fp.nScalePoints == nScalePoints && mUncheckedStyle.fp.nScalePoints == nScalePoints))
            return;

        mnCaptionAuthoredScale = nScalePoints;
        mnCaptionFittedScale = 0;

        mCheckedStyle.fp.nScalePoints = nScalePoints;
        mUncheckedStyle.fp.nScalePoints = nScalePoints;
        mCaption.style.fp.nScalePoints = nScalePoints;
    }

    Invalidate();
}

void ZWinBtn::ApplyCaptionFit(int64_t nScalePoints)
{
    if (nScalePoints <= 0)
        return;

    bool bChanged = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        mnCaptionFittedScale = nScalePoints;

        if (mCaption.style.fp.nScalePoints != nScalePoints)
        {
            mCaption.style.fp.nScalePoints = nScalePoints;
            bChanged = true;
        }
    }

    if (bChanged)
        Invalidate();
}

void ZWinCheck::ApplyCaptionFit(int64_t nScalePoints)
{
    if (nScalePoints <= 0)
        return;

    bool bChanged = false;
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        mnCaptionFittedScale = nScalePoints;

        if (mCheckedStyle.fp.nScalePoints != nScalePoints)
        {
            mCheckedStyle.fp.nScalePoints = nScalePoints;
            bChanged = true;
        }
        if (mUncheckedStyle.fp.nScalePoints != nScalePoints)
        {
            mUncheckedStyle.fp.nScalePoints = nScalePoints;
            bChanged = true;
        }

        if (bChanged)
            mCaption.style.fp.nScalePoints = nScalePoints;  // Paint copies this again; kept consistent meanwhile
    }

    if (bChanged)
        Invalidate();
}

bool ZWinBtn::Shutdown()
{
    return ZWin::Shutdown();
}

bool ZWinBtn::Paint()
{
    if (!PrePaintCheck())
        return false;

    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());

    if (mAreaLocal.right == 0 || mAreaLocal.bottom == 0)
        return false;

    if (mpParentWin && !mpParentWin->mbVisible)
        return false;

    tZBufferPtr pBufferToUse;

    if (mDrawState == kUp)
        pBufferToUse = mpUpEdgeImage;
    else
        pBufferToUse = mpDownEdgeImage;
    ZASSERT(pBufferToUse);

    // A drawn key is rounded and inset, so the parent always shows around it.
    const bool bDrawn = ZGUI::DrawnFinish();

    if (bDrawn || pBufferToUse->mbHasAlphaPixels)
    {
        if (!PaintFromParent())
            return true;
    }

    if (bDrawn)
        PaintRazorKey();
    else
        mpSurface.get()->BltEdge(pBufferToUse.get(), mrEdge, mAreaLocal, ZBuffer::kEdgeBltMiddle_Stretch|ZBuffer::kEdgeBltSides_Stretch);

    if (ARGB_A(mnFaceTint) > 0)
    {
        if (bDrawn)
            mpSurface->FillRounded(FaceRect(), mnFaceTint, FaceRadius(), FaceCorners());
        else
            mpSurface->FillAlpha(mnFaceTint);
    }

    PaintFace();

    ZRect rCaption(CaptionRect(mAreaLocal.Width(), mAreaLocal.Height()));
    ZRect rIcon(mAreaLocal);
    const int64_t nLead = LeadReserve();    // the key was made this much wider to hold it
    bool bPairCentered = false;

    int64_t nOffset;
    {
        const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
        nOffset = max((int)mCaption.style.fp.Height() / 16, (int)1);

        // An icon alone has the whole button. With a caption it takes the square at the left and the
        // caption has the rest (see CaptionRect).
        if (!mCaption.sText.empty() && !mSVGImage.imageFilename.empty())
        {
            rIcon.right = std::min<int64_t>(rIcon.right, rIcon.left + rIcon.Height());

            // A key in a column (a menu) has its face inset at the sides, not top and bottom, so the icon
            // moves in with it and sits as far from the face's left edge as from its top.
            if (mnSegment & kSegVertical)
                rIcon.Offset(TrayFaceInsetV(mAreaLocal.Height()), 0);

            // A centered caption centers with its icon, as one thing in the middle of the button. Left
            // where CaptionRect puts it, a short caption would float in the middle of its own rect, away
            // from the icon.
            //
            // One line only: a wrapped caption fills its rect and has no slack to share.
            const int64_t nTextW = mCaption.style.Font()->StringWidth(mCaption.sText);
            if ((mCaption.style.pos & ZGUI::HC) != 0 && mCaption.sText.find('\n') == string::npos && nTextW < rCaption.Width())
            {
                const int64_t nIconPad = mSVGImage.style.pad.h;
                const int64_t nPairW = (rCaption.left - nIconPad) + nTextW;         // the icon as drawn, the gap, the text
                const int64_t nPairLeft = (mAreaLocal.Width() - nPairW) / 2;
                const int64_t nTextLeft = rCaption.left + (rCaption.Width() - nTextW) / 2;      // where centering in its rect puts it

                if (nPairLeft > nIconPad)
                {
                    rIcon.Offset(nPairLeft - nIconPad, 0);
                    rCaption.Offset(nPairLeft + (rCaption.left - nIconPad) - nTextLeft, 0);
                    bPairCentered = true;
                }
            }
        }
    }

    // The icon and caption stay centered on the key; the lead only says where the checkmark goes.
    // Centering already put half of it before the icon, so the check's room ends that far past it.
    mnLeadShift = (nLead > 0) ? (bPairCentered ? nLead / 2 : nLead) : 0;

    if (mDrawState == kDown)
    {
        rCaption.Offset(nOffset, nOffset);
        rIcon.Offset(nOffset, nOffset);
    }

    // A toolbar key wider than it is tall keeps its icon square, centered: the icon is drawn to fill the
    // rect it is given, which would stretch it.
    if (CaptionEmpty() && (mnSegment & kSegInTray) && rIcon.Width() > rIcon.Height())
    {
        const int64_t nSide = rIcon.Height();
        rIcon.left += (rIcon.Width() - nSide) / 2;
        rIcon.right = rIcon.left + nSide;
    }

    const int64_t nOptical = OpticalShiftX();
    rCaption.Offset(nOptical, 0);
    rIcon.Offset(nOptical, 0);

    mSVGImage.area = rIcon;
    if (!mSVGImage.Paint(mpSurface.get()))
    {
        return false;
    }

    if (!PaintCaption(rCaption))
        return false;

    PaintOverlay();

    if (!mbEnabled)
        MuteFace(mpSurface.get(), FaceRect(), FaceRadius(), FaceCorners());  // the edge art has to show through

    return ZWin::Paint();
}

// Where the button's face is drawn. The whole window in the classic finish, whose edge art fills it. A
// razor key sits a little inside: panels pack their buttons edge to edge, and the margin is what lets
// neighbors read as separate keys and gives the contact shadow somewhere to fall.
//
// More above and below than at the sides: in a row of keys that margin separates the key's top highlight
// from the bar's own, while the same at the sides would only spread the row out.
int64_t ZWinBtn::FaceInsetH(int64_t nButtonHeight)
{
    return ZGUI::DrawnFinish() ? std::clamp<int64_t>(nButtonHeight / 16, 2, 6) : 0;
}

int64_t ZWinBtn::FaceInsetV(int64_t nButtonHeight)
{
    return ZGUI::DrawnFinish() ? std::clamp<int64_t>(nButtonHeight / 10, 2, 10) : 0;
}

// The tray stands a little in from the top and bottom of the bar, so the bar shows around it, and its lip
// shows around the keys. The bar is drawn taller to make room for that.
int64_t ZWinBtn::TrayInsetV(int64_t nButtonHeight)
{
    return std::clamp<int64_t>(nButtonHeight / 11, 2, 12);
}

int64_t ZWinBtn::TrayLip(int64_t nButtonHeight)
{
    return std::max<int64_t>(1, FaceInsetV(nButtonHeight) - FaceInsetV(nButtonHeight) / 2);
}

int64_t ZWinBtn::TrayFaceInsetV(int64_t nButtonHeight)
{
    return TrayInsetV(nButtonHeight) + TrayLip(nButtonHeight);
}

void ZWinBtn::SetSegment(uint32_t nSegment)
{
    if (mnSegment.exchange(nSegment) != nSegment)
        Invalidate();
}

// In a tray the keys butt together: no inset at the sides except at the two ends of the run, where the
// tray's lip shows. Studio's keys keep a pixel apart at the seams, so two that are on read as two, each
// with its own corners and its own glint.
ZRect ZWinBtn::FaceRect()
{
    ZRect rFace(mAreaLocal);
    const int64_t h = mAreaLocal.Height();
    const uint32_t nSegment = mnSegment;
    const int64_t nSeam = (ZGUI::gFinish == ZGUI::kFinishStudio) ? 1 : 0;

    if (nSegment & kSegVertical)
    {
        rFace.Deflate(TrayFaceInsetV(h), 0);
        rFace.top += (nSegment & kSegFirst) ? TrayLip(h) : nSeam;
        rFace.bottom -= (nSegment & kSegLast) ? TrayLip(h) : nSeam;
        return rFace;
    }

    if (nSegment & kSegInTray)
    {
        rFace.Deflate(0, TrayFaceInsetV(h));
        rFace.left += (nSegment & kSegFirst) ? TrayLip(h) : nSeam;
        rFace.right -= (nSegment & kSegLast) ? TrayLip(h) : nSeam;
        return rFace;
    }

    rFace.Deflate(FaceInsetH(h), FaceInsetV(h));
    return rFace;
}

// Every razor key is a capsule, in a tray or on its own. A studio key has the same small corners
// everywhere.
int64_t ZWinBtn::FaceRadius()
{
    // Under the docked chrome every key has its skin's corners, the dialogs' too.
    if (ZGUI::Dock::gActive && ZGUI::DrawnFinish())
        return ZGUI::Dock::KeyRadius();

    if (ZGUI::gFinish == ZGUI::kFinishStudio)
    {
        const ZRect rFace(FaceRect());
        return ZGUI::StudioKeyRadius(std::min(rFace.Width(), rFace.Height()));
    }

    if (ZGUI::DrawnFinish())
    {
        const ZRect rFace(FaceRect());
        const int64_t nCapsule = std::min(rFace.Width(), rFace.Height()) / 2;

        // A column's ends take the dialogs' card radius: rounded by half a key, its end keys would push
        // their icons into the curve.
        if (mnSegment & kSegVertical)
            return std::min(nCapsule, ZGUI::CardRadius());

        return nCapsule;
    }

    return ZGUI::CornerRadius();
}

uint32_t ZWinBtn::FaceCorners()
{
    const uint32_t nSegment = mnSegment;
    if (!(nSegment & kSegInTray) || ZGUI::gFinish == ZGUI::kFinishStudio)
        return ZBuffer::kCornersAll;

    const bool bColumn = (nSegment & kSegVertical) != 0;
    uint32_t nCorners = 0;
    if (nSegment & kSegFirst)
        nCorners |= bColumn ? (ZBuffer::kCornerTL | ZBuffer::kCornerTR) : ZBuffer::kCornersLeft;
    if (nSegment & kSegLast)
        nCorners |= bColumn ? (ZBuffer::kCornerBL | ZBuffer::kCornerBR) : ZBuffer::kCornersRight;
    return nCorners;
}

// A key rounded at one end only (the first or last in a tray) looks off-center with its contents
// centered in its window: the face starts a lip in from the rounded end, and a D-shape's weight sits
// toward its flat side. So the contents move that way, by half the lip and a little more. A studio
// key is rounded all round, and only moves to the middle of its face.
int64_t ZWinBtn::OpticalShiftX()
{
    const uint32_t nSegment = mnSegment;
    if (!(nSegment & kSegInTray) || (nSegment & kSegVertical))
        return 0;

    const bool bFirst = (nSegment & kSegFirst) != 0;
    const bool bLast = (nSegment & kSegLast) != 0;
    if (bFirst == bLast)
        return 0;

    const int64_t h = mAreaLocal.Height();
    const int64_t nShift = (ZGUI::gFinish == ZGUI::kFinishStudio) ? (TrayLip(h) - 1) / 2 : TrayLip(h) / 2 + h / 25;
    return bFirst ? nShift : -nShift;
}

// Which razor surface the face is, when it isn't pressed in. An unavailable button keeps its key and
// loses the light on it.
ZGUI::eSurface ZWinBtn::KeySurface()
{
    return mbEnabled ? ZGUI::kSurfaceKey : ZGUI::kSurfaceKeyFlat;
}

void ZWinBtn::PaintRazorKey()
{
    const ZRect rFace(FaceRect());
    const int64_t nRadius = FaceRadius();
    const uint32_t nCorners = FaceCorners();

    if (mDrawState == kDown)
    {
        ZGUI::PaintSurface(mpSurface.get(), rFace, ZGUI::kSurfaceWell, nRadius, nCorners);
        return;
    }

    const uint32_t nSegment = mnSegment;

    // Studio: a key on a panel is only its icon and caption until it is pressed or switched on, the
    // way a Visual Studio toolbar is. One standing on its own is outlined, and none casts a shadow.
    if (ZGUI::gFinish == ZGUI::kFinishStudio)
    {
        const ZGUI::eSurface surface = KeySurface();
        if ((nSegment & kSegInTray) && surface != ZGUI::kSurfaceKeyLit)
            return;

        ZGUI::PaintSurface(mpSurface.get(), rFace, surface, nRadius, nCorners);
        return;
    }

    // A key in a tray sits flush with its neighbors and casts nothing. A lit one leaves off its side
    // hairlines at the seams, where they would double up with its neighbor's.
    if (nSegment & kSegInTray)
    {
        const ZGUI::eSurface surface = KeySurface();
        uint32_t nSides = 3;
        if (surface == ZGUI::kSurfaceKeyLit && !(nSegment & kSegVertical))
            nSides =((nSegment & kSegFirst) ? 1u : 0u) | ((nSegment & kSegLast) ? 2u : 0u);

        ZGUI::PaintSurface(mpSurface.get(), rFace, surface, nRadius, nCorners, nSides);
        return;
    }

    // Contact shadow: the key's own shape, laid down a pixel lower each pass and darkest nearest the key,
    // which then covers all of it but the sliver underneath. An unavailable key casts none, as it sits
    // flush with the bar.
    // On a light ground the same shadow is a black smear; a third of it is the same weight to the eye.
    const bool bDark = ZGUI::IsDarkCol(gAppPalette.Get(ZGUI::kRoleBase));
    const uint32_t kShadow[] = { bDark ? 0x60000000u : 0x24000000u, bDark ? 0x30000000u : 0x12000000u, bDark ? 0x1c000000u : 0x0a000000u };
    for (int64_t i = mbEnabled ? std::min<int64_t>(rFace.top - mAreaLocal.top, (int64_t)std::size(kShadow)) : 0; i > 0; i--)
    {
        ZRect rShadow(rFace);
        rShadow.Offset(0, i);
        mpSurface->FillRounded(rShadow, kShadow[i - 1], nRadius);
    }

    ZGUI::PaintSurface(mpSurface.get(), rFace, KeySurface(), nRadius);
}

bool ZWinBtn::PaintCaption(const ZRect& rCaption)
{
    const std::lock_guard<std::recursive_mutex> lock(mCaptionMutex);
    mCaption.area = rCaption;

    // A shadow or an emboss is there to lift a caption off whatever is behind it. A razor key is a solid
    // ground of its own, and at toolbar sizes the extra copies of each glyph only thicken and blur it. The
    // authored look goes straight back, so it is still there for classic.
    const ZGUI::ZTextLook::eDeco authored = mCaption.style.look.decoration;
    if (ZGUI::DrawnFinish())
        mCaption.style.look.decoration = ZGUI::ZTextLook::kNormal;

    const bool bPainted = mCaption.Paint(mpSurface.get());
    mCaption.style.look.decoration = authored;
    return bPainted;
}

bool ZWinBtn::OnMouseDownL(int64_t /*x*/, int64_t /*y*/)
{
    if (mbEnabled)
    {
        SetCapture();
        mDrawState = kDown;
        Invalidate();
    }

    return true;
}

bool ZWinBtn::OnMouseUpL(int64_t x, int64_t y)
{
    if (AmCapturing())
    {
        ReleaseCapture();
        if ( x > 0 && x < mAreaInParent.Width() && y > 0 && y < mAreaInParent.Height() )
        {
            gMessageSystem.Post(msButtonMessage);
        }

        mDrawState = kUp;
        Invalidate();

        return true;
    }

    return ZWin::OnMouseUpL(x, y);
}

bool ZWinBtn::OnMouseMove(int64_t x, int64_t y)
{
    if (AmCapturing())
    {
        if ( x > 0 && x < mAreaInParent.Width() && y > 0 && y < mAreaInParent.Height() )
        {
            if (mDrawState != kDown)
            {
                // back over it, so press it again
                mDrawState = kDown;
                Invalidate();
            }
        }
        else
        {
            if (mDrawState == kDown)
            {
                // dragged off it, so let it up
                mDrawState = kUp;
                Invalidate();
            }
        }
        return true;
    }

    return ZWin::OnMouseMove(x, y);
}

string ZWinBtn::FitCaptionInWidth(int64_t nWidth, const string& sUTF8, tZFontPtr pFont)
{
    const string sCaption(ZFont::ToGlyphs(sUTF8));     // cut by glyph, never inside a UTF-8 sequence
    int64_t nFrontChars = 0;
    int64_t nBackChars = 0;
    int64_t nTotalLength = sCaption.length();
    int64_t nWidthSoFar = pFont->StringWidth("...");
    string sFront;
    string sBack;

    bool bFront = true;
    while (nWidthSoFar < nWidth && nFrontChars+nBackChars < nTotalLength)
    {
        if (bFront)
        {
            char c = sCaption[nFrontChars++];
            sFront += c;
            nWidthSoFar += pFont->CharWidth( c );
        }
        else
        {
            char c = sCaption[ nTotalLength - ++nBackChars ];
            sBack = c + sBack;
            nWidthSoFar += pFont->CharWidth( c );
        }

        bFront = !bFront;
    }

    if (nFrontChars + nBackChars == nTotalLength)
        return sUTF8;

    return sFront + "..." + sBack;
}

