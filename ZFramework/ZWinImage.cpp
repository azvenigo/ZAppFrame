#include "ZWinImage.h"
#include <format>
#include <cmath>
#include <thread>
#include "ZAnimator.h"
#include "ZStringHelpers.h"
#include "ZRasterizer.h"
#include "ZGraphicSystem.h"

#include "Resources.h"
#include "ZGUIStyle.h"
#include "ZDebug.h"
#include "ZGuard.h"
#include "ZInput.h"

extern ZAnimator gAnimator;
using namespace std;

static const double kDegree = 3.14159265358979323846 / 180.0;
static const uint32_t kCropDim = 0xc0000000;    // over what a crop would cut

ZWinImage::ZWinImage()
{
    mbAcceptsCursorMessages = true;
    mbAcceptsFocus = true;
    mbConditionalPaintCaptions = false;
    mpImage.reset();
    mfZoom = 1.0;
    mfPerfectFitZoom = 1.0;
    mViewState = kNoState;
    mfMinZoom = 0.01;
    mfMaxZoom = 100.0;
    mZoomHotkey = 0;
    nSubsampling = 0;
    mpTable = nullptr;
    mFillColor = 0xff000000;
    mFrameColor = 0;
    mIdleSleepMS = 10000;

    mBehavior = eBehavior::kNone;

    if (msWinName.empty())
        msWinName = "ZWinImage_" + gMessageSystem.GenerateUniqueTargetName();
}

ZWinImage::~ZWinImage()
{
}

bool ZWinImage::Init()
{
    if (mbInitted)
        return true;

    return ZWin::Init();
}



bool ZWinImage::OnParentAreaChange()
{
    SetArea(mpParentWin->GetArea());    // refits, or keeps a zoomed view's middle where it was
    return ZWin::OnParentAreaChange();
}


void ZWinImage::Clear()
{
    const std::lock_guard<std::recursive_mutex> transformSurfaceLock(mpSurface.get()->GetMutex());

    mpImage.reset();
    mCaptionMap.clear();
    Invalidate();
}


bool ZWinImage::OnMouseUpL(int64_t x, int64_t y)
{
    if (mnCropDrag)
    {
        const bool bClick = mnCropDrag == kCropMove && !mbCropMoved;
        mnCropDrag = 0;
        mnCropHover = CropEdgesAt(x, y);
        ReleaseCapture();
        if (bClick)
            NotifyClick(x, y);
        else
            SettleCrop();
        return true;
    }

    if (mbCropTurning)
    {
        mbCropTurning = false;
        mbTurnGuides = false;
        ReleaseCapture();
        if (mbCropTurnMoved)
            SettleCrop();
        else if (!mbTurnKnobHot)
            NotifyClick(x, y);      // it was a click after all
        return true;
    }

    if (mbClickDown)
    {
        mbClickDown = false;
        ReleaseCapture();
        if (mbClickMoved)
        {
            mbClickMoved = false;
            Invalidate();
        }
        else if (OnPicture(x, y))
            gMessageSystem.Post(ZMessage(msClickMessage));
        return true;
    }

    if (AmCapturing())
    {
        if ((mBehavior & kSelectableArea) != 0 && gInput.IsKeyDown(VK_SHIFT))
        {
            mrSelection = GetSelection();
            ZRect rImageCoords(mrSelection);
            ToImageCoords(rImageCoords);
            gMessageSystem.Post(ZMessage("image_selection", mpParentWin, "r", RectToString(rImageCoords)));
        }

        Invalidate();
        ReleaseCapture();
    }
    if (!msMouseUpLMessage.empty() && mImageArea.PtInRect(x, y))
        gMessageSystem.Post(msMouseUpLMessage);
    return ZWin::OnMouseUpL(x, y);
}

// What a left drag or click would do, given what is held down. Read on the main thread (see
// ZWin::CursorWanted), so flags and key state only: nothing here touches the image.
eCursor ZWinImage::CursorWanted()
{
    const uint32_t nEdges = mnCropHover;
    if ((nEdges & (kEdgeL | kEdgeT)) == (kEdgeL | kEdgeT) || (nEdges & (kEdgeR | kEdgeB)) == (kEdgeR | kEdgeB))
        return kCursorSizeNWSE;
    if ((nEdges & (kEdgeR | kEdgeT)) == (kEdgeR | kEdgeT) || (nEdges & (kEdgeL | kEdgeB)) == (kEdgeL | kEdgeB))
        return kCursorSizeNESW;
    if (nEdges & (kEdgeL | kEdgeR))
        return kCursorSizeWE;
    if (nEdges & (kEdgeT | kEdgeB))
        return kCursorSizeNS;

    if ((mBehavior & kHotkeyZoom) != 0 && mZoomHotkey != 0 && gInput.IsKeyDown((uint8_t)mZoomHotkey))
        return kCursorZoom;

    if ((mBehavior & kSelectableArea) != 0 && gInput.IsKeyDown(VK_SHIFT))
        return kCursorCrop;

    if (nEdges & kTurnHover)
        return kCursorRotate;
    if (nEdges & kCropMove)
        return kCursorHand;

    if (!msClickMessage.empty())
        return mbClickMoved ? kCursorHand : mbOnPicture ? kCursorPoint : kCursorArrow;

    if ((mBehavior & kScrollable) != 0 && AmCapturing())
        return kCursorHand;

    return kCursorArrow;
}

bool ZWinImage::OnMouseDownL(int64_t x, int64_t y)
{
    // An edge or corner of an adjustable crop takes the drag first, SHIFT included, which here means "off
    // the grid" and not "select".
    if (mpImage && mbCropEditable && mrCropPreview.Area() > 0)
    {
        const uint32_t nEdges = CropEdgesAt(x, y);
        if (nEdges == kTurnHover)
        {
            // With SHIFT, CTRL or the zoom key held a drag means what it does anywhere else.
            if (!gInput.IsKeyDown(VK_SHIFT) && !gInput.IsKeyDown(VK_CONTROL) && !(mZoomHotkey != 0 && gInput.IsKeyDown((uint8_t)mZoomHotkey)) && SetCapture())
            {
                mbCropTurning = true;
                mbCropTurnMoved = false;
                mfTurnStartAngle = mfCropAngle;
                mTurnStart.Set(x, y);
                return true;
            }
        }
        else if (nEdges == kCropMove && (gInput.IsKeyDown(VK_SHIFT) || gInput.IsKeyDown(VK_CONTROL) || (mZoomHotkey != 0 && gInput.IsKeyDown((uint8_t)mZoomHotkey))))
        {
            // SHIFT selects and the zoom key zooms, as anywhere. CTRL pans a picture larger than the window.
        }
        else if (nEdges && SetCapture())
        {
            mbCropMoved = false;
            mCropMoveStart.Set(x, y);
            mnCropDrag = nEdges;
            mnCropHover = nEdges;
            mrCropDragStart = mrCropPreview;
            mCropDragAnchor = ZFPoint((x - mImageArea.left) / mfZoom, (y - mImageArea.top) / mfZoom);
            Invalidate();
            return true;
        }
    }

    // A click anywhere on the picture drops the selection. Whoever was handed it (image_selection) is told,
    // to take down what it put up for it.
    if (mrSelection.Area() > 0 && mpParentWin)
        gMessageSystem.Post(ZMessage("image_selection_cleared", mpParentWin));
    ClearSelection();

    // With the zoom key held the cursor is a magnifier and the wheel zooms, so a click zooms too: the same
    // 100% / fit toggle as a right click.
    if (mpImage && (mBehavior & kHotkeyZoom) != 0 && mZoomHotkey != 0 && gInput.IsKeyDown((uint8_t)mZoomHotkey))
        return OnMouseDownR(x, y);

    if (!msClickMessage.empty())
    {
        // Beside the picture there is only a pan to start, of one zoomed past the window.
        const bool bOnPicture = OnPicture(x, y);
        if (mpImage && (bOnPicture || PastWindow()) && SetCapture())
        {
            mbClickDown = true;
            mbClickMoved = !bOnPicture;
            mClickStart.Set(x, y);
            mMouseDownOffset.Set(mImageArea.left - x, mImageArea.top - y);
            return true;
        }
        return ZWin::OnMouseDownL(x, y);    // the parent's
    }

    // With or without an image: what the parent lays over us, such as a caption it makes clickable,
    // is there either way.
    NotifyClick(x, y);

    if (mpImage)
    {
        if ((mBehavior & kSelectableArea) != 0 && gInput.IsKeyDown(VK_SHIFT))
        {
            if (SetCapture())
            {
                if (x < 0)
                    x = 0;
                if (y < 0)
                    y = 0;

                mMouseDownOffset.Set(x, y);
                return true;
            }
        }

        if ((mBehavior & kLaunchGeolocation) != 0)
        {
            easyexif::EXIFInfo& exif = mpImage->GetEXIF();
            bool bHasGeoLocation = exif.GeoLocation.Latitude != 0.0 || exif.GeoLocation.Longitude != 0.0;

#ifdef _WIN32
            if (((mBehavior & kShowCaption) != 0) && bHasGeoLocation && mpTable && mpTable->mrAreaToDrawTo.PtInRect(x, y))
            {
                // open geolocation https://maps.google.com/?q=<lat>,<lng>
                string sURL;
                Sprintf(sURL, "https://maps.google.com/?t=k&q=%f,%f", exif.GeoLocation.Latitude, exif.GeoLocation.Longitude);
                ShellExecute(0, "open", sURL.c_str(), 0, 0, SW_SHOWNORMAL);

                return true;
            }
#endif
        }
        if ((mBehavior & kScrollable) && mImageArea.PtInRect(x, y))
        {
            if (SetCapture())
            {
                mMouseDownOffset.Set(mImageArea.left - x, mImageArea.top - y);
                return true;
            }
        }
    }

    return ZWin::OnMouseDownL(x, y);
}

// A click handed on to the parent, in its own frame, if it asked for them.
void ZWinImage::NotifyClick(int64_t x, int64_t y)
{
    if ((mBehavior & kNotifyOnClick) == 0 || !mpParentWin)
        return;

    LocalToAbs(x, y);
    mpParentWin->AbsToLocal(x, y);
    mpParentWin->OnMouseDownL(x, y);
}

bool ZWinImage::OnMouseDownR(int64_t x, int64_t y)
{
    ToggleZoom(x, y);
    return ZWin::OnMouseDownR(x, y);
}

void ZWinImage::ToggleZoom()
{
    int64_t x = gInput.lastMouseMove.x;
    int64_t y = gInput.lastMouseMove.y;
    AbsToLocal(x, y);
    if (!mAreaLocal.PtInRect(x, y))
    {
        x = mAreaLocal.Width() / 2;
        y = mAreaLocal.Height() / 2;
    }
    ToggleZoom(x, y);
}

void ZWinImage::ToggleZoom(int64_t x, int64_t y)
{
    if (mpImage)
    {
        // Toggles between 100% and the fit. Under kFitOrActualSize a large image is showing fitted.
        const bool bShowingFit = (mViewState == kFitToWindow) || (mViewState == kFitOrActualSize && mfZoom != 1.0);
        if (!bShowingFit)
        {
            FitImageToWindow();
        }
        else
        {
            double fZoomPointX = (double)(x - mImageArea.left);
            double fZoomPointY = (double)(y - mImageArea.top);

            double fZoomPointU = fZoomPointX / (double)mImageArea.Width();
            double fZoomPointV = fZoomPointY / (double)mImageArea.Height();

            ZRect rImage(mpImage.get()->GetArea());

            SetZoom(1.0);

            if (rImage.Width() > mAreaLocal.Width() || rImage.Height() > mAreaLocal.Height())
            {
                int64_t nNewLeft = (int64_t)(x - (rImage.Width() * fZoomPointU));
                int64_t nNewRight = nNewLeft + (int64_t)rImage.Width();

                int64_t nNewTop = (int64_t)(y - (rImage.Height() * fZoomPointV));
                int64_t nNewBottom = nNewTop + (int64_t)rImage.Height();

                ZRect rNewArea(nNewLeft, nNewTop, nNewRight, nNewBottom);

                mImageArea.Set(rNewArea);
            }
            else
            {
                CenterImage();
            }

        }
    }
}


// By where the pointer is now: a move is queued, and can get here after the pointer has gone.
void ZWinImage::CheckOnPicture()
{
    if (!msClickMessage.empty() || !msHoverMessage.empty())
        SetOnPicture(gInput.mouseOverWin == this && OnPicture(gInput.lastMouseMove.x - mAreaAbsolute.left, gInput.lastMouseMove.y - mAreaAbsolute.top));
}

void ZWinImage::SetOnPicture(bool bOn)
{
    if (mbOnPicture.exchange(bOn) == bOn || msHoverMessage.empty())
        return;
    ZMessage hover(msHoverMessage);
    hover.SetParam("on", bOn ? "1" : "0");
    gMessageSystem.Post(hover);
}

bool ZWinImage::OnMouseMove(int64_t x, int64_t y)
{
    CheckOnPicture();

    if ((mBehavior & kShowCaptionOnMouseOver) != 0)
    {
        if (gInput.lastMouseMove.x < 20 || gInput.lastMouseMove.x > mAreaLocal.right - 20 || gInput.lastMouseMove.y < 20 || gInput.lastMouseMove.y > mAreaLocal.bottom - 20 ||
            mrHoldCaptions.PtInRect(x, y))
        {
            if (mbConditionalPaintCaptions == false)
                Invalidate();
            mbConditionalPaintCaptions = true;
        }
        else
        {
            if (mbConditionalPaintCaptions == true)
                Invalidate();
            mbConditionalPaintCaptions = false;
        }
    }



    if (mnCropDrag)
    {
        // A few pixels of slop before the whole crop moves, so a click doesn't nudge it.
        const int64_t nSlop = std::max<int64_t>(3, 4 * gnDPI / 96);
        if (mnCropDrag == kCropMove && !mbCropMoved && std::abs(x - mCropMoveStart.x) < nSlop && std::abs(y - mCropMoveStart.y) < nSlop)
            return true;
        mbCropMoved = true;
        DragCrop(x, y);
        return true;
    }

    if (mbCropTurning)
    {
        // Turned by as much as the pointer has gone around the middle of the crop. A few pixels of
        // slop first, so a click doesn't nudge it.
        const int64_t nSlop = std::max<int64_t>(3, 4 * gnDPI / 96);
        if (!mbCropTurnMoved && std::abs(x - mTurnStart.x) < nSlop && std::abs(y - mTurnStart.y) < nSlop)
            return true;
        if (!mbCropTurnMoved)
        {
            mbCropTurnMoved = true;
            mbTurnGuides = true;
            mTurnStart.Set(x, y);
        }

        const ZRect rKeep(ImageToWindow(mrCropPreview));
        const double fMidX = (rKeep.left + rKeep.right) / 2.0;
        const double fMidY = (rKeep.top + rKeep.bottom) / 2.0;
        const double fTurn = (atan2(y - fMidY, x - fMidX) - atan2(mTurnStart.y - fMidY, mTurnStart.x - fMidX)) / kDegree;
        TurnCrop(mfTurnStartAngle + std::remainder(fTurn, 360.0));
        return true;
    }

    if (mbCropEditable && !AmCapturing())
    {
        SetCropNear(NearCropEdge(x, y));
        const uint32_t nEdges = mrCropPreview.Area() > 0 ? CropEdgesAt(x, y) : 0;
        mnCropHover = nEdges;

        const ZFPoint knob(TurnKnob(ImageToWindow(mrCropPreview)));
        const bool bHot = nEdges == kTurnHover && hypot(x - knob.x, y - knob.y) <= TurnKnobRadius() * 1.5;
        if (bHot != mbTurnKnobHot)
        {
            mbTurnKnobHot = bHot;
            Invalidate();
        }
    }

    if (mbClickDown && !mbClickMoved)
    {
        // A picture all on screen has nothing to pan, so there a press that slides is still a click.
        const int64_t nSlop = std::max<int64_t>(4, 6 * gnDPI / 96);
        if (!PastWindow() || (std::abs(x - mClickStart.x) < nSlop && std::abs(y - mClickStart.y) < nSlop))
            return true;
        mbClickMoved = true;
    }

    if (AmCapturing())
    {
        if ((mBehavior & kSelectableArea) != 0 && gInput.IsKeyDown(VK_SHIFT))
        {
            mrSelection = GetSelection();
            Invalidate();
            return true;
        }

        int32_t dX = (int32_t) (x+mMouseDownOffset.x);
        int32_t dY = (int32_t) (y+mMouseDownOffset.y);
        ScrollTo(dX, dY);
    }

    return ZWin::OnMouseMove(x, y);
}


bool ZWinImage::OnMouseIn()
{
    CheckOnPicture();
    return ZWin::OnMouseIn();
}

bool ZWinImage::OnMouseOut()
{
    if (!AmCapturing())
        SetCropNear(false);
    SetOnPicture(false);
    return ZWin::OnMouseOut();
}

bool ZWinImage::OnMouseWheel(int64_t x, int64_t y, int64_t nDelta)
{
    // With a zoom hotkey set, only while it is held. A crop being adjusted is looked at closely, so there
    // the wheel zooms without the key; one not begun leaves it to the owner, for the next picture.
    bool bEnableZoom = (mBehavior & kZoom) || (mBehavior & kHotkeyZoom && gInput.IsKeyDown(mZoomHotkey)) || (mbCropEditable && mrCropPreview.Area() > 0 && !CropUntouched());
    if (bEnableZoom && mpImage)
    {
        // Outside the image, zoom around its closest pixel.
        limit<int64_t>(x, mImageArea.left, mImageArea.right);
        limit<int64_t>(y, mImageArea.top, mImageArea.bottom);

        const bool bIn = nDelta < 0;
        if (bIn ? mfZoom >= mfMaxZoom : mfZoom <= mfMinZoom)
            return true;

        // Each notch goes to the next of a fixed set of sizes, plus the fit. A size within 5% of the fit
        // gives way to it, so the two are not a notch apart; all but 100%, which is always a stop.
        static const double kStops[] = { 0.05, 0.10, 0.15, 0.20, 0.25, 1.0 / 3.0, 0.50, 2.0 / 3.0, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0, 24.0, 32.0, 48.0, 64.0 };
        double fNewZoom = bIn ? mfMaxZoom : mfMinZoom;
        auto Consider = [&](double fStop)
        {
            if (bIn ? (fStop > mfZoom * 1.01 && fStop < fNewZoom) : (fStop < mfZoom / 1.01 && fStop > fNewZoom))
                fNewZoom = fStop;
        };
        for (double fStop : kStops)
        {
            if (fStop == 1.0 || std::fabs(fStop / mfPerfectFitZoom - 1.0) > 0.05)
                Consider(fStop);
        }
        Consider(mfPerfectFitZoom);

        ZRect rImage(mpImage.get()->GetArea());

        double fZoomPointX = (double)(x - mImageArea.left);
        double fZoomPointY = (double)(y - mImageArea.top);

        double fZoomPointU = fZoomPointX / (double)mImageArea.Width();
        double fZoomPointV = fZoomPointY / (double)mImageArea.Height();

        double fNewWidth = rImage.Width() * fNewZoom;
        double fNewHeight = rImage.Height() * fNewZoom;


        int64_t nNewLeft = (int64_t)(x - (fNewWidth * fZoomPointU));
        int64_t nNewRight = nNewLeft + (int64_t)fNewWidth;

        int64_t nNewTop = (int64_t)(y - (fNewHeight * fZoomPointV));
        int64_t nNewBottom = nNewTop + (int64_t)fNewHeight;

        ZRect rNewArea(nNewLeft, nNewTop, nNewRight, nNewBottom);

        mImageArea.Set(rNewArea);
        SetZoom(fNewZoom);
        if (fNewZoom == mfPerfectFitZoom)       // back at the fit: centered, and fitted again when the window changes
            fNewZoom < 1.0 ? FitOrActualSize() : FitImageToWindow();
        return true;
    }

    if (mpParentWin)
        mpParentWin->OnMouseWheel(x, y, nDelta);

    return true;
}

bool ZWinImage::OnKeyDown(uint32_t c)
{
    if (mbCropEditable && mrCropPreview.Area() > 0 && !mnCropDrag)
    {
        const bool bExact = gInput.IsKeyDown(VK_SHIFT);

        // The whole picture, as it is, has nowhere to go: the arrows are the owner's, for the next one.
        const bool bUntouched = CropUntouched() && (mnCropHover & kEdgeAll) == 0;
        switch (bUntouched && c >= VK_LEFT && c <= VK_DOWN ? 0 : c)
        {
        case VK_LEFT:   NudgeCrop(-1, 0, bExact);   return true;
        case VK_RIGHT:  NudgeCrop(1, 0, bExact);    return true;
        case VK_UP:     NudgeCrop(0, -1, bExact);   return true;
        case VK_DOWN:   NudgeCrop(0, 1, bExact);    return true;
        case VK_OEM_4:      // [ and ]. With CTRL they are the parent's quarter turns
        case VK_OEM_6:
            if (!gInput.IsKeyDown(VK_CONTROL) && !gInput.IsKeyDown(VK_MENU) && !mbCropTurning)
            {
                const double fStep = (c == VK_OEM_6 ? 1.0 : -1.0) * (bExact ? 1.0 : 0.1);
                mbTurnGuides = true;
                TurnCrop(std::round(mfCropAngle * 10.0) / 10.0 + fStep);
                SettleCrop();
                return true;
            }
            break;
        }
    }

    if (mpParentWin)
    {
        if (c == mZoomHotkey)
            mpParentWin->InvalidateChildren();
        return mpParentWin->OnKeyDown(c);
    }

    return ZWin::OnKeyDown(c);
}

bool ZWinImage::OnKeyUp(uint32_t c)
{
    if (mbTurnGuides && !mbCropTurning && (c == VK_OEM_4 || c == VK_OEM_6))
    {
        mbTurnGuides = false;
        Invalidate();
    }

    if (AmCapturing() && !mnCropDrag && !mbCropTurning && (mBehavior & kSelectableArea) != 0 && c == VK_SHIFT)
    {
        ReleaseCapture();
        mpParentWin->InvalidateChildren();
    }


    if (c == mZoomHotkey)
        mpParentWin->InvalidateChildren();

    return mpParentWin->OnKeyUp(c);
}


void ZWinImage::ScrollTo(int64_t nX, int64_t nY)
{
    const int32_t kSnapDistance = 10;
    if (abs(nX - mAreaLocal.left) < kSnapDistance)
    {
        nX = mAreaLocal.left;    // snap left
    }
    else if (abs(nX + mImageArea.Width() - mAreaLocal.right) < kSnapDistance)
    {
        nX = mAreaLocal.right - mImageArea.Width(); // snap right
    }

    if (abs(nY - mAreaLocal.top) < kSnapDistance)
    {
        nY = mAreaLocal.top;    // snap top
    }
    else if (abs(nY + mImageArea.Height() - mAreaLocal.bottom) < kSnapDistance)
    {
        nY = mAreaLocal.bottom - mImageArea.Height(); // snap bottom
    }

    mImageArea.Move(nX, nY);
    Invalidate();
}

bool ZWinImage::LoadImage(const string& sName)
{
    mbVisible = false;
    const std::lock_guard<std::recursive_mutex> transformSurfaceLock(mpSurface.get()->GetMutex());

    tZBufferPtr newImage(new ZBuffer());

    if (!newImage->LoadBuffer(sName))
    {
        ZERROR("ERROR: Failed to load image:", sName);
        return false;
    }

    if (mpImage)
    {
        const std::lock_guard<std::recursive_mutex> imageLock(mpImage.get()->GetMutex());
        cout << "ZWinImage::swapping...\n";
        mpImage.swap(newImage);
    }
    else
        mpImage = newImage;

    FitImageToWindow();
    mbVisible = true;
    return true;
}

void ZWinImage::SetArea(const ZRect& newArea)
{
    if (mpSurface)
    {
        mpSurface->mMutex.lock();
        mpSurface->mRenderState = ZBuffer::kBusy_SkipRender;
        mpSurface->mMutex.unlock();
    }
    const ZRect rOld(mAreaLocal);
    ZWin::SetArea(newArea);

    if (mViewState == kFitToWindow)
        FitImageToWindow();
    else if (mViewState == kFitOrActualSize)
        FitOrActualSize();
    else if (mpImage && rOld.Width() > 0 && rOld.Height() > 0 && (rOld.Width() != mAreaLocal.Width() || rOld.Height() != mAreaLocal.Height()))
    {
        // Laid out again at the size it was, the picture stays where it was put. Zoomed,
        // what was in the middle of the view stays there (the docks coming and going would
        // otherwise slide it), and a side that fits the view is centered in it.
        mImageArea.Offset((mAreaLocal.Width() - rOld.Width()) / 2, (mAreaLocal.Height() - rOld.Height()) / 2);
        if (mImageArea.Width() <= mAreaLocal.Width())
            mImageArea.Offset((mAreaLocal.Width() - mImageArea.Width()) / 2 - mImageArea.left, 0);
        if (mImageArea.Height() <= mAreaLocal.Height())
            mImageArea.Offset(0, (mAreaLocal.Height() - mImageArea.Height()) / 2 - mImageArea.top);
        Invalidate();
    }
}


void ZWinImage::FitImageToWindow()
{
    mViewState = kFitToWindow;

    if (!mpImage)
        return;

    mImageArea = ZGUI::ScaledFit(mpImage->GetArea(), mAreaLocal);
    mfZoom = (double)mImageArea.Width() / (double)mpImage->GetArea().Width();
    mfPerfectFitZoom = mfZoom;

    Invalidate();
}

void ZWinImage::FitOrActualSize()
{
    if (!mpImage)
    {
        mViewState = kFitOrActualSize;
        return;
    }

    ZRect rImage(mpImage->GetArea());
    if (rImage.Width() > mAreaLocal.Width() || rImage.Height() > mAreaLocal.Height())
    {
        FitImageToWindow();
    }
    else
    {
        mImageArea = rImage.CenterInRect(mAreaLocal);
        mfZoom = 1.0;
        mfPerfectFitZoom = (double)ZGUI::ScaledFit(rImage, mAreaLocal).Width() / (double)rImage.Width();     // wheel zoom still snaps to fit
        Invalidate();
    }

    mViewState = kFitOrActualSize;
}

void ZWinImage::Refit()
{
    if (mViewState == kFitToWindow)
        FitImageToWindow();
    else if (mViewState == kFitOrActualSize)
        FitOrActualSize();
    else
        SetZoom(mfZoom);
}

void ZWinImage::CenterImage()
{
    mImageArea.Set(ZGUI::Arrange(mImageArea, mAreaLocal, ZGUI::C));
    Invalidate();
}



bool ZWinImage::IsSizedToWindow()
{
    if (!mpImage)
        return false;

    return (mAreaInParent.Width() == mImageArea.Width() || mAreaInParent.Height() == mImageArea.Height());  // if either width or height matches window, then it's sized
}


void ZWinImage::SetZoom(double fZoom)
{ 
    mfZoom = fZoom;
    limit<double>(mfZoom, mfMinZoom, mfMaxZoom);

    if (mpImage)
    {
        ZRect rImageArea(mpImage->GetArea());
        double fRatio = (double)rImageArea.Width() / (double)rImageArea.Height();
        int64_t nImageWidth = (int64_t)(rImageArea.Width() * mfZoom);
        int64_t nImageHeight = (int64_t)(nImageWidth / fRatio);

        ZPoint tl(((mImageArea.left + mImageArea.right) - nImageWidth) / 2, ((mImageArea.top + mImageArea.bottom) - nImageHeight) / 2);
        mImageArea.Set(tl.x, tl.y, tl.x + nImageWidth, tl.y + nImageHeight);

        if (mfZoom == 1.0)
            mViewState = kZoom100;
        else
            mViewState = (mfZoom > 1.0) ? kZoomedInToSmallImage : kZoomedOutOfLargeImage;   // never still "fit", which would undo it at the next layout
    }

    Invalidate(); 
}

bool ZWinImage::IsZoomed()
{
    return mpImage && mfPerfectFitZoom > 0.0 && std::fabs(mfZoom / mfPerfectFitZoom - 1.0) > 0.01;
}

bool ZWinImage::GetView(double& fZoom, ZFPoint& center)
{
    const std::lock_guard<std::recursive_mutex> lock(mpSurface.get()->GetMutex());
    const bool bRoom = mfRoomZoom != 0.0 && mfZoom == mfRoomZoom;       // made for a crop's panel, not chosen
    const eViewState state = bRoom ? mViewStateBefore : mViewState;
    const ZRect rImage(bRoom ? mrAreaBefore : mImageArea);
    if (!mpImage || state == kFitToWindow || state == kFitOrActualSize || state == kNoState || rImage.Width() <= 0 || rImage.Height() <= 0)
        return false;

    fZoom = bRoom ? mfZoomBefore : mfZoom;
    center = ZFPoint((mAreaLocal.Width() / 2.0 - rImage.left) / rImage.Width(), (mAreaLocal.Height() / 2.0 - rImage.top) / rImage.Height());
    return true;
}

void ZWinImage::SetView(double fZoom, const ZFPoint& center)
{
    const std::lock_guard<std::recursive_mutex> lock(mpSurface.get()->GetMutex());
    if (!mpImage)
        return;
    SetZoom(fZoom);
    mImageArea.Offset(llround(mAreaLocal.Width() / 2.0 - center.x * mImageArea.Width()) - mImageArea.left,
                      llround(mAreaLocal.Height() / 2.0 - center.y * mImageArea.Height()) - mImageArea.top);
    Invalidate();
}

double ZWinImage::GetZoom() 
{ 
    return mfZoom; 
}


void ZWinImage::SetImage(tZBufferPtr pImage, bool bSamePicture)
{
    // The surface lock is taken before the new image goes in. SetImage runs on the caller's thread and
    // Paint on this window's, and Paint reads mpImage, mImageArea and the crop preview together under this
    // lock; otherwise a paint could land in between and draw the new picture squeezed into the old one's
    // rect.
    const std::lock_guard<std::recursive_mutex> transformSurfaceLock(mpSurface.get()->GetMutex());

    if (bSamePicture && mpImage && pImage && pImage->GetArea() == mpImage->GetArea())
    {
        mpImage = pImage;
        Invalidate();
        return;
    }

    if (pImage != mpImage)
        ClearCrop(false);       // proposed for the image being replaced

    mpImage = pImage;
    const std::lock_guard<std::recursive_mutex> imageSurfaceLock(mpImage.get()->GetMutex());

    if (mViewState == kNoState)
    {
        if (mpImage->GetArea().Width() > mAreaLocal.Width() || mpImage->GetArea().Height() > mAreaLocal.Height())
            FitImageToWindow();
        else
        {
            SetZoom(1.0);
            mImageArea = pImage->GetArea();
            mImageArea = mImageArea.CenterInRect(mAreaLocal);
        }
    }
    else
    {
        Refit();
    }

    // Not one zoomed in on.
    if (mnKeepRoom >= 0 && mImageArea.Width() <= mAreaLocal.Width() && mImageArea.Height() <= mAreaLocal.Height())
        MakeRoom(mnKeepRoom);

    Invalidate();
}

// A line nThick pixels wide, as a run of small squares: there are only ever a handful of outlines.
static void DrawThickLine(ZBuffer* pDest, const ZFPoint& a, const ZFPoint& b, int64_t nThick, uint32_t nCol, const ZRect& rClip)
{
    const int64_t nSteps = std::max<int64_t>(1, (int64_t)std::max(std::abs(b.x - a.x), std::abs(b.y - a.y)));
    for (int64_t i = 0; i <= nSteps; i++)
    {
        const double t = (double)i / (double)nSteps;
        const int64_t x = (int64_t)(a.x + (b.x - a.x) * t) - nThick / 2;
        const int64_t y = (int64_t)(a.y + (b.y - a.y) * t) - nThick / 2;
        ZRect r(x, y, x + nThick, y + nThick);
        r.Intersect(rClip);
        if (r.Width() > 0 && r.Height() > 0)
            pDest->Fill(nCol, &r);
    }
}

static string ZoomText(double fZoom)
{
    return std::format("{}%", (int32_t)std::lround(fZoom * 100.0));
}

// Where the badge goes, and over it the map, which is empty when there is none to show.
void ZWinImage::ZoomBadgeAreas(ZRect& rBadge, ZRect& rMap)
{
    ZGUI::Style style(gStyleImageCaption);
    tZFontPtr pFont(style.Font());
    const int64_t nH = pFont->Height();
    const int64_t nEdge = nH / 2;
    const int64_t nBottom = mAreaLocal.Height() - mnZoomBadgeLift - nEdge;
    rBadge.Set(nEdge, nBottom - nH * 14 / 10, nEdge + pFont->StringWidth(ZoomText(mfZoom)) + nH, nBottom);

    rMap.Set(0, 0, 0, 0);
    if (mbZoomMap && mImageArea.Width() > 0 && mImageArea.Height() > 0)
    {
        const double fScale = (double)(nH * 6) / (double)std::max(mImageArea.Width(), mImageArea.Height());
        const int64_t nMapW = std::max<int64_t>(4, (int64_t)(mImageArea.Width() * fScale));
        const int64_t nMapH = std::max<int64_t>(4, (int64_t)(mImageArea.Height() * fScale));
        rMap.Set(nEdge, rBadge.top - nEdge / 2 - nMapH, nEdge + nMapW, rBadge.top - nEdge / 2);
    }
}

// Only while the image runs past the window.
bool ZWinImage::MapShows(const ZRect& rMap) const
{
    ZRect rShowing(mImageArea);
    rShowing.Intersect(mAreaLocal);
    return rMap.Area() > 0 && rShowing != mImageArea && rShowing.Area() > 0;
}

int64_t ZWinImage::ZoomBadgeTop()
{
    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface->GetMutex());
    ZRect rBadge, rMap;
    ZoomBadgeAreas(rBadge, rMap);
    return MapShows(rMap) ? rMap.top : rBadge.top;
}

// Averaged from a few points in each cell: GetScaledDown remembers one size per buffer, and asking it
// for another would throw away the window's.
static tZBufferPtr MapThumb(ZBuffer* pImage, int64_t w, int64_t h)
{
    const int64_t kTaps = 4;
    const int64_t nSrcW = pImage->GetArea().Width();
    const int64_t nSrcH = pImage->GetArea().Height();
    tZBufferPtr pThumb(new ZBuffer());
    pThumb->Init(w, h);
    const uint32_t* pSrc = pImage->GetPixels();
    uint32_t* pDst = pThumb->GetPixels();
    for (int64_t y = 0; y < h; y++)
    {
        for (int64_t x = 0; x < w; x++)
        {
            uint32_t r = 0, g = 0, b = 0;
            for (int64_t j = 0; j < kTaps; j++)
            {
                const uint32_t* pRow = pSrc + ((y * kTaps + j) * nSrcH / (h * kTaps)) * nSrcW;
                for (int64_t i = 0; i < kTaps; i++)
                {
                    const uint32_t c = pRow[(x * kTaps + i) * nSrcW / (w * kTaps)];
                    const uint32_t a = ARGB_A(c);       // what is see-through goes to black
                    r += ARGB_R(c) * a / 255;
                    g += ARGB_G(c) * a / 255;
                    b += ARGB_B(c) * a / 255;
                }
            }
            const uint32_t n = (uint32_t)(kTaps * kTaps);
            pDst[y * w + x] = ARGB(0xff, r / n, g / n, b / n);
        }
    }
    return pThumb;
}

// The whole photo in small, the part off screen dimmed and the part on screen outlined. The outline has a
// dark line either side of it, so it shows whatever is behind.
void ZWinImage::PaintMap(const ZRect& rMap, const ZRect& rShowing)
{
    if (!mpImage || !mpImage->GetPixels() || rMap.Width() <= 0 || rMap.Height() <= 0)
        return;

    const uint64_t nVersion = mpImage->mnContentVersion;
    if (!mpMapThumb || mpMapThumbOf != mpImage.get() || mnMapThumbVersion != nVersion || mpMapThumb->GetArea().Width() != rMap.Width() || mpMapThumb->GetArea().Height() != rMap.Height())
    {
        mpMapThumb = MapThumb(mpImage.get(), rMap.Width(), rMap.Height());
        mpMapThumbOf = mpImage.get();
        mnMapThumbVersion = nVersion;
    }

    const int64_t nLine = std::max<int64_t>(1, gnDPI / 96);
    auto Frame = [&](ZRect r, int64_t nThick, uint32_t nCol)
    {
        ZRect rSides[4] =
        {
            ZRect(r.left, r.top, r.right, r.top + nThick),
            ZRect(r.left, r.bottom - nThick, r.right, r.bottom),
            ZRect(r.left, r.top + nThick, r.left + nThick, r.bottom - nThick),
            ZRect(r.right - nThick, r.top + nThick, r.right, r.bottom - nThick),
        };
        for (ZRect& rSide : rSides)
        {
            if (rSide.Width() > 0 && rSide.Height() > 0)
                mpSurface->FillAlpha(nCol, &rSide);
        }
    };

    ZRect rOuter(rMap);
    rOuter.Inflate(nLine, nLine);
    Frame(rOuter, nLine, 0xb0ffffff);
    rOuter.Inflate(nLine, nLine);
    Frame(rOuter, nLine, 0xa0000000);
    mpSurface->Blt(mpMapThumb.get(), mpMapThumb->GetArea(), rMap);

    const double fScaleX = (double)rMap.Width() / (double)mImageArea.Width();
    const double fScaleY = (double)rMap.Height() / (double)mImageArea.Height();
    ZRect rView((int64_t)((rShowing.left - mImageArea.left) * fScaleX), (int64_t)((rShowing.top - mImageArea.top) * fScaleY),
                (int64_t)std::ceil((rShowing.right - mImageArea.left) * fScaleX), (int64_t)std::ceil((rShowing.bottom - mImageArea.top) * fScaleY));
    rView.Offset(rMap.left, rMap.top);

    // Zoomed far in, the part on screen is a dot; kept big enough to be a box.
    const int64_t nLeast = nLine * 8;
    if (rView.Width() < nLeast)
        rView.left = (rView.left + rView.right - nLeast) / 2, rView.right = rView.left + nLeast;
    if (rView.Height() < nLeast)
        rView.top = (rView.top + rView.bottom - nLeast) / 2, rView.bottom = rView.top + nLeast;
    rView.Intersect(rMap);

    ZRect rBands[4] =
    {
        ZRect(rMap.left, rMap.top, rMap.right, rView.top),
        ZRect(rMap.left, rView.bottom, rMap.right, rMap.bottom),
        ZRect(rMap.left, rView.top, rView.left, rView.bottom),
        ZRect(rView.right, rView.top, rMap.right, rView.bottom),
    };
    for (ZRect& rBand : rBands)
    {
        if (rBand.Width() > 0 && rBand.Height() > 0)
            mpSurface->FillAlpha(0x90000000, &rBand);
    }

    Frame(rView, nLine * 4, 0xc0000000);
    ZRect rLine(rView);
    rLine.Deflate(nLine, nLine);
    Frame(rLine, nLine * 2, 0xffe5484d);
}

bool ZWinImage::Paint()
{
    if (!PrePaintCheck())
        return false;

    const std::lock_guard<std::recursive_mutex> transformSurfaceLock(mpSurface.get()->GetMutex());


    ZASSERT(mpSurface.get()->GetPixels() != nullptr);

    ZRect rDest(mpSurface.get()->GetArea());

      mpSurface.get()->Fill(mFillColor);

    ZASSERT(mpSurface.get()->GetPixels() != nullptr);

    // Another picture may have come up under a pointer that hasn't moved.
    CheckOnPicture();

    tZBufferPtr pRenderImage = mpImage;
    ZRect rRenderArea = mImageArea;

    if (pRenderImage)
    {
        if (pRenderImage->GetPixels())
        {
            ZRect rSource(pRenderImage->GetArea());

            // Zoomed out (fit-to-window being the common case): paint a copy area-averaged to exactly the
            // on-screen size, remembered on the image, so a repaint is a plain blit. The image cache
            // usually has it ready before the image is shown (see ImageCache::LoadProc). Only while the
            // scaled image is not much bigger than the window: partway between fit and 100% a scaled copy
            // of the whole image would cost more than rasterizing the visible part. While the zoom hotkey
            // is held the zoom changes every step, so only use one that already exists.
            tZBufferPtr pScaled;
            const int64_t nScaledW = rRenderArea.Width();
            const int64_t nScaledH = rRenderArea.Height();
            if (mfZoom < 1.0 && nScaledW * nScaledH <= 2 * mAreaLocal.Width() * mAreaLocal.Height())
                pScaled = pRenderImage->GetScaledDown(nScaledW, nScaledH, true, !gInput.IsKeyDown(mZoomHotkey));

            if (CropTurned())
            {
                PaintTurned(pScaled ? pScaled.get() : pRenderImage.get(), ImageToWindow(mrCropPreview));
            }
            else if ((mBehavior & kCheckerUnderAlpha) && pRenderImage->mbHasAlphaPixels)
            {
                PaintChecker(rRenderArea);
                PaintBlended(pScaled ? pScaled.get() : pRenderImage.get(), rRenderArea);
            }
            else if (pScaled)
            {
                ZRect rScaledSrc(pScaled->GetArea());
                mpSurface.get()->Blt(pScaled.get(), rScaledSrc, rRenderArea, &mAreaLocal);
            }
            else if (mfZoom == 1.0f && rDest == rSource)  // a plain blit
            {
                mpSurface.get()->Blt(pRenderImage.get(), rSource, rDest);
            }
            else
            {
                tUVVertexArray verts;
                gRasterizer.RectToVerts(rRenderArea, verts);
                ZASSERT(mpSurface.get()->GetPixels() != nullptr);

                if (nSubsampling == 0 || AmCapturing() || gInput.IsKeyDown(mZoomHotkey) || mfZoom == 1.00)
                    gRasterizer.RasterizeWithAlpha(mpSurface.get(), pRenderImage.get(), verts, &mAreaLocal);
                else
                    gRasterizer.MultiSampleRasterizeWithAlpha(mpSurface.get(), pRenderImage.get(), verts, &mAreaLocal, nSubsampling);
            }
        }
    }

    // The frame runs along the inside of whatever part of the image is showing. Inside, because an
    // image fitted to the window touches its edge on two sides and a frame outside it would be
    // clipped away there; the showing part, so it is still there when zoomed in past the window.
    if (ARGB_A(mFrameColor) > 0 && pRenderImage && !CropTurned())
    {
        ZRect rFrame(mImageArea);
        rFrame.Intersect(mAreaLocal);

        const int64_t nThick = std::max<int64_t>(2, 3 * gnDPI / 96);
        if (rFrame.Width() > nThick * 2 && rFrame.Height() > nThick * 2)
        {
            ZRect rSides[4] =
            {
                ZRect(rFrame.left, rFrame.top, rFrame.right, rFrame.top + nThick),
                ZRect(rFrame.left, rFrame.bottom - nThick, rFrame.right, rFrame.bottom),
                ZRect(rFrame.left, rFrame.top + nThick, rFrame.left + nThick, rFrame.bottom - nThick),
                ZRect(rFrame.right - nThick, rFrame.top + nThick, rFrame.right, rFrame.bottom - nThick)
            };
            for (ZRect& rSide : rSides)
                mpSurface->Fill(mFrameColor, &rSide);
        }
    }

    if (mrSelection.Area())
    {
        mpSurface->FillAlpha(0x88555588, &mrSelection);
        mpSurface->DrawRectAlpha(0xff555588, &mrSelection);
    }

    if (mrCropPreview.Area() > 0 && pRenderImage && CropFrameShows())
    {
        ZRect rKeep((int64_t)(mrCropPreview.left * mfZoom), (int64_t)(mrCropPreview.top * mfZoom), (int64_t)(mrCropPreview.right * mfZoom), (int64_t)(mrCropPreview.bottom * mfZoom));
        rKeep.Offset(mImageArea.left, mImageArea.top);

        // Dim what would be cut, as four bands around what's kept. Turned, PaintTurned did it.
        ZRect rBands[4] =
        {
            ZRect(mImageArea.left, mImageArea.top, mImageArea.right, rKeep.top),
            ZRect(mImageArea.left, rKeep.bottom, mImageArea.right, mImageArea.bottom),
            ZRect(mImageArea.left, rKeep.top, rKeep.left, rKeep.bottom),
            ZRect(rKeep.right, rKeep.top, mImageArea.right, rKeep.bottom)
        };
        for (ZRect& rBand : rBands)
        {
            rBand.Intersect(mAreaLocal);
            if (!CropTurned() && rBand.Width() > 0 && rBand.Height() > 0)
                mpSurface->FillAlpha(kCropDim, &rBand);
        }

        ZRect rOutline(rKeep);
        rOutline.Intersect(mAreaLocal);
        if (rOutline.Width() > 0 && rOutline.Height() > 0)
            mpSurface->DrawRectAlpha(0xffffcc00, rOutline);

        // Handles on the corners and the middles of the sides say it can be taken hold of.
        if (mbCropEditable)
        {
            const int64_t nHandle = std::max<int64_t>(6, 8 * gnDPI / 96);
            const int64_t xs[3] = { rKeep.left, (rKeep.left + rKeep.right) / 2, rKeep.right };
            const int64_t ys[3] = { rKeep.top, (rKeep.top + rKeep.bottom) / 2, rKeep.bottom };
            for (int64_t i = 0; i < 3; i++)
            {
                for (int64_t j = 0; j < 3; j++)
                {
                    if (i == 1 && j == 1)
                        continue;
                    ZRect rHandle(xs[i] - nHandle / 2, ys[j] - nHandle / 2, xs[i] + nHandle / 2, ys[j] + nHandle / 2);
                    ZRect rEdge(rHandle);
                    rEdge.Inflate(1, 1);
                    rEdge.Intersect(mAreaLocal);
                    rHandle.Intersect(mAreaLocal);
                    if (rEdge.Width() > 0 && rEdge.Height() > 0)
                        mpSurface->Fill(0xff000000, &rEdge);
                    if (rHandle.Width() > 0 && rHandle.Height() > 0)
                        mpSurface->Fill(0xffffcc00, &rHandle);
                }
            }
        }

        if (mbTurnGuides)
            PaintTurnGuides(rKeep);
        if (mbCropEditable && !mnCropDrag)
            PaintTurnKnob(rKeep);
        if (mnCropDrag & kEdgeAll)
            PaintLoupe(pRenderImage.get());
    }

    if (mCropQuads.size() >= 4 && pRenderImage)
    {
        // Gold over a dark edge, so the outline shows on a white scanner bed and across a dark
        // print alike.
        const int64_t nThick = std::max<int64_t>(2, 2 * gnDPI / 96);
        for (size_t q = 0; q + 4 <= mCropQuads.size(); q += 4)
        {
            ZFPoint corners[4];
            for (size_t i = 0; i < 4; i++)
                corners[i] = ZFPoint(mImageArea.left + mCropQuads[q + i].x * mfZoom, mImageArea.top + mCropQuads[q + i].y * mfZoom);

            for (size_t i = 0; i < 4; i++)
                DrawThickLine(mpSurface.get(), corners[i], corners[(i + 1) % 4], nThick + 2, 0xff000000, mAreaLocal);
            for (size_t i = 0; i < 4; i++)
                DrawThickLine(mpSurface.get(), corners[i], corners[(i + 1) % 4], nThick, 0xffffcc00, mAreaLocal);
        }
    }


    bool bPaintCaptions = mbConditionalPaintCaptions || (mBehavior & kShowCaption) != 0;

    if (bPaintCaptions)
    {
        ZGUI::TextBox::Paint(mpSurface.get(), mCaptionMap);

        if (pRenderImage && mpTable)
            mpTable->Paint(mpSurface.get());
    }
    ZGUI::ImageBox::Paint(mpSurface.get(), mIconMap);

    // The zoom badge: a translucent pill at the bottom left, and above it while the photo runs past
    // the window, the whole photo in small with an outline around the part on screen.
    mrZoomBadge.Set(0, 0, 0, 0);
    if (pRenderImage)
    {
        ZRect rBadge, rNav;
        ZoomBadgeAreas(rBadge, rNav);

        if (mbZoomBadge || (bPaintCaptions && mZoomHotkey != 0 && gInput.IsKeyDown(mZoomHotkey)))
        {
            ZGUI::Style style(gStyleImageCaption);
            style.pos = ZGUI::C;
            mrZoomBadge = rBadge;
            mpSurface->FillRounded(mrZoomBadge, 0xa0101418, mrZoomBadge.Height() / 2);
            style.Font()->DrawTextParagraph(mpSurface.get(), ZoomText(mfZoom), mrZoomBadge, &style);
        }

        if (MapShows(rNav))
        {
            ZRect rShowing(mImageArea);
            rShowing.Intersect(mAreaLocal);
            PaintMap(rNav, rShowing);
        }
    }

    if (mpCornerBadge && pRenderImage)
    {
        ZRect rShowing(mImageArea);
        rShowing.Intersect(mAreaLocal);
        const ZRect rSrc(mpCornerBadge->GetArea());
        const int64_t nInset = std::max<int64_t>(6, 10 * gnDPI / 96);
        if (rShowing.Width() > rSrc.Width() + nInset * 2 && rShowing.Height() > rSrc.Height() + nInset * 2)
        {
            ZRect rDst(rSrc);
            rDst.Offset(rShowing.right - nInset - rSrc.Width(), rShowing.top + nInset);
            mpSurface->Blt(mpCornerBadge.get(), rSrc, rDst);
        }
    }

    if (!msNotice.empty())
    {
        ZGUI::Style style(gStyleImageCaption);
        style.pos = ZGUI::C;
        style.fp.nScalePoints *= 3;     // big enough to read over a busy picture
        style.fp.nWeight = 600;
        tZFontPtr pFont(style.Font());
        const int64_t nH = pFont->Height();
        const int64_t nW = pFont->StringWidth(msNotice) + nH * 2;
        ZRect rNotice(0, 0, nW, nH * 2);
        rNotice.Offset((mAreaLocal.Width() - nW) / 2, nH);     // at the top, clear of the subject
        mpSurface->FillRounded(rNotice, 0xe0101418, rNotice.Height() / 2);
        pFont->DrawTextParagraph(mpSurface.get(), msNotice, rNotice, &style);
    }

    // A button sitting on the image repaints over the new picture without being asked from here:
    // see ZWin::InvalidateDependents.
    return ZWin::Paint();
}

void ZWinImage::ClearSelection()
{
    mrSelection.Set(-1, -1, -1, -1);
    Invalidate();
}

ZRect ZWinImage::GetSelection()
{
    ZPoint lastMoveWinCoord(gInput.lastMouseMove);
    lastMoveWinCoord.Offset(-mAreaAbsolute.left, -mAreaAbsolute.top);
    int64_t nW = lastMoveWinCoord.x - mMouseDownOffset.x;
    int64_t nH = lastMoveWinCoord.y - mMouseDownOffset.y;

    ZRect rSelection;

    if (gInput.IsKeyDown(VK_CONTROL))
    {
        if (abs(nW) > abs(nH))
            nW = (int64_t)((double)nW / (double)abs(nW) * (double)abs(nH));
        else
            nH = (int64_t)((double)nH / (double)abs(nH) * (double)abs(nW));

        rSelection.Set(mMouseDownOffset.x, mMouseDownOffset.y, mMouseDownOffset.x+nW, mMouseDownOffset.y+nH);
        rSelection.Normalize();

        if (rSelection.Width() > rSelection.Height())
            rSelection.right = rSelection.left + rSelection.Height();
        else
            rSelection.bottom = rSelection.top + rSelection.Width();
    }
    else
    {
        rSelection.Set(mMouseDownOffset.x, mMouseDownOffset.y, mMouseDownOffset.x + nW, mMouseDownOffset.y + nH);
    }

    rSelection.Intersect(mImageArea);   // clip

    return rSelection;
}

void ZWinImage::ToImageCoords(ZRect& r)
{
    r.Offset(-mImageArea.left, -mImageArea.top);
    int64_t nW = r.Width();
    int64_t nH = r.Height();

    r.left = (int64_t)(r.left /mfZoom);
    r.top = (int64_t)(r.top/mfZoom);

    r.right = r.left + (int64_t)(nW / mfZoom);
    r.bottom = r.top + (int64_t)(nH / mfZoom);
}

ZRect ZWinImage::ImageToWindow(const ZRect& rImage)
{
    ZRect r((int64_t)(rImage.left * mfZoom), (int64_t)(rImage.top * mfZoom), (int64_t)(rImage.right * mfZoom), (int64_t)(rImage.bottom * mfZoom));
    r.Offset(mImageArea.left, mImageArea.top);
    return r;
}


bool ZWinImage::HandleMessage(const ZMessage& message)
{
    string sType = message.GetType();
    if (sType == "clear_selection")
    {
        ClearSelection();
        ClearCrop(true);
        return true;
    }
    else if (sType == "set_crop_preview")
    {
        mrCropPreview = StringToRect(message.GetParam("r"));
        mbCropEditable = message.GetParam("edit") == "1";
        mbCropQuiet = message.GetParam("quiet") == "1";
        mnCropHover = 0;

        mfCropAngle = message.HasParam("angle") ? SH::ToDouble(message.GetParam("angle")) : 0.0;
        mTurnTo = ZFPoint((mrCropPreview.left + mrCropPreview.right) / 2.0, (mrCropPreview.top + mrCropPreview.bottom) / 2.0);
        mTurnFrom = mTurnTo;
        if (mfCropAngle != 0.0)
            mTurnFrom = ZFPoint(SH::ToDouble(message.GetParam("cx")), SH::ToDouble(message.GetParam("cy")));
        if (message.HasParam("fill"))
            mCropFill = (uint32_t)SH::ToInt(message.GetParam("fill"));

        mCropQuads.clear();
        if (message.GetParam("room") == "1")
            MakeRoom(SH::ToInt(message.GetParam("aside")));

        std::vector<int64_t> grid;
        StringToInt64Array(message.GetParam("grid"), grid);
        for (int nAxis = 0; nAxis < 2; nAxis++)
        {
            mCropGrid[nAxis] = CropGrid();
            if (grid.size() >= 6)
            {
                mCropGrid[nAxis].nStep = std::max<int64_t>(1, grid[nAxis * 3]);
                mCropGrid[nAxis].nPhase = grid[nAxis * 3 + 1];
                mCropGrid[nAxis].bFar = grid[nAxis * 3 + 2] != 0;
            }
        }
        Invalidate();
        return true;
    }
    else if (sType == "set_crop_quads")
    {
        std::vector<int64_t> coords;
        StringToInt64Array(message.GetParam("q"), coords);

        // In place of a single crop, if one was up.
        if (mnCropDrag || mbCropTurning)
            ReleaseCapture();
        mrCropPreview.Set(0, 0, 0, 0);
        mbCropEditable = false;
        mnCropDrag = 0;
        mfCropAngle = 0.0;
        mbCropTurning = false;
        mbTurnGuides = false;
        mCropQuads.clear();
        for (size_t i = 0; i + 1 < coords.size(); i += 2)
            mCropQuads.push_back(ZFPoint((double)coords[i], (double)coords[i + 1]));
        Invalidate();
        return true;
    }
    else if (sType == "turn_crop")
    {
        if (mbCropEditable && mrCropPreview.Area() > 0 && !mnCropDrag && !mbCropTurning)
        {
            TurnCrop(message.HasParam("by") ? std::round(mfCropAngle * 10.0) / 10.0 + SH::ToDouble(message.GetParam("by")) : SH::ToDouble(message.GetParam("angle")));
            SettleCrop();
        }
        return true;
    }
    else if (sType == "set_crop_fill")
    {
        mCropFill = (uint32_t)SH::ToInt(message.GetParam("fill"));
        if (CropTurned())
            Invalidate();
        return true;
    }
    else if (sType == "clear_crop_preview")
    {
        if (mnCropDrag || mbCropTurning)
            ReleaseCapture();
        ClearCrop(true);
        Invalidate();
        return true;
    }

    return ZWin::HandleMessage(message);
}

// Adjusting a crop

bool ZWinImage::CropUntouched() const
{
    return mpImage && mfCropAngle == 0.0 && mrCropPreview == mpImage->GetArea();
}

bool ZWinImage::CropFrameShows() const
{
    return !mbCropQuiet || mbCropNear || mnCropDrag || CropTurned() || mbTurnGuides || !CropUntouched();
}

// On an edge of the crop, or outside it as far as the turning handle.
bool ZWinImage::NearCropEdge(int64_t x, int64_t y)
{
    if (mrCropPreview.Area() <= 0)
        return false;

    ZRect rOuter(ImageToWindow(mrCropPreview));
    ZRect rInner(rOuter);
    const int64_t nOut = TurnKnobRadius() * 4;
    const int64_t nIn = std::max<int64_t>(6, 8 * gnDPI / 96);
    rOuter.Inflate(nOut, nOut);
    rInner.Deflate(nIn, nIn);
    return rOuter.PtInRect(x, y) && !rInner.PtInRect(x, y);
}

void ZWinImage::SetCropNear(bool bNear)
{
    if (bNear == mbCropNear)
        return;
    mbCropNear = bNear;
    if (mbCropQuiet && mrCropPreview.Area() > 0)
        Invalidate();
}

// The edges of the crop within reach of a window point: one, or two at a corner. Reach is a few screen
// pixels either side of the line whatever the zoom. Anywhere past that, outside the crop, is kTurnHover,
// and inside it kCropMove, or nothing while the crop is the whole picture, with nowhere to go.
uint32_t ZWinImage::CropEdgesAt(int64_t x, int64_t y)
{
    if (!mbCropEditable || mrCropPreview.Area() <= 0)
        return 0;

    const ZRect rKeep(ImageToWindow(mrCropPreview));
    const int64_t nReach = std::max<int64_t>(6, 8 * gnDPI / 96);

    // The turning handle is over whatever it lies on, the crop's inside too.
    const ZFPoint knob(TurnKnob(rKeep));
    if (CropFrameShows() && hypot(x - knob.x, y - knob.y) <= TurnKnobRadius() * 1.5)
        return kTurnHover;

    uint32_t nEdges = 0;
    if (y >= rKeep.top - nReach && y <= rKeep.bottom + nReach)
    {
        const int64_t dL = std::abs(x - rKeep.left);
        const int64_t dR = std::abs(x - rKeep.right);
        if (dL <= nReach && dL <= dR)
            nEdges |= kEdgeL;
        else if (dR <= nReach)
            nEdges |= kEdgeR;
    }
    if (x >= rKeep.left - nReach && x <= rKeep.right + nReach)
    {
        const int64_t dT = std::abs(y - rKeep.top);
        const int64_t dB = std::abs(y - rKeep.bottom);
        if (dT <= nReach && dT <= dB)
            nEdges |= kEdgeT;
        else if (dB <= nReach)
            nEdges |= kEdgeB;
    }
    if (nEdges == 0)
    {
        if (!rKeep.PtInRect(x, y))
            return kTurnHover;
        if (mpImage && CropLimits() != mrCropPreview)
            return kCropMove;
    }
    return nEdges;
}

// Where an edge can go, near v and within nLo..nHi. Off the grid it goes exactly there. On it (the
// edge a lossless crop pins, SHIFT not held) it goes to the nearest line for nDir 0, or to the next
// line past v that way for -1 and +1. v unchanged when no line fits.
int64_t ZWinImage::PlaceCropEdge(int nAxis, bool bFar, int64_t v, int64_t nLo, int64_t nHi, int nDir, bool bExact)
{
    // A turned picture is encoded again wherever its edges are, so the grid is nothing to it.
    const CropGrid& grid = mCropGrid[nAxis];
    if (bExact || mfCropAngle != 0.0 || grid.nStep <= 1 || grid.bFar != bFar)
        return std::clamp<int64_t>(v, nLo, std::max(nLo, nHi));

    const int64_t nStep = grid.nStep;
    auto FloorDiv = [](int64_t a, int64_t b) { return (a >= 0) ? a / b : -((-a + b - 1) / b); };
    auto Line = [&](int64_t k) { return grid.nPhase + k * nStep; };

    int64_t k;
    if (nDir > 0)
        k = FloorDiv(v - grid.nPhase, nStep) + 1;
    else if (nDir < 0)
        k = -FloorDiv(-(v - grid.nPhase), nStep) - 1;     // ceil, less one
    else
        k = FloorDiv(v - grid.nPhase + nStep / 2, nStep);

    // Pulled back inside the limits a line at a time; with none inside them the edge stays where it was.
    if (Line(k) > nHi)
        k = FloorDiv(nHi - grid.nPhase, nStep);
    if (Line(k) < nLo)
        k = FloorDiv(nLo - grid.nPhase + nStep - 1, nStep);
    if (Line(k) < nLo || Line(k) > nHi)
        return v;
    return Line(k);
}

// The edges taken hold of follow the pointer: by how far it has moved since the drag began, so
// taking hold a few pixels off the line doesn't make the edge jump to it.
void ZWinImage::DragCrop(int64_t x, int64_t y)
{
    if (!mpImage || mrCropPreview.Area() <= 0 || mfZoom <= 0.0)
        return;

    const ZRect rImage(CropLimits());
    const bool bExact = gInput.IsKeyDown(VK_SHIFT);
    const int64_t dX = llround((x - mImageArea.left) / mfZoom - mCropDragAnchor.x);
    const int64_t dY = llround((y - mImageArea.top) / mfZoom - mCropDragAnchor.y);

    ZRect r(mrCropDragStart);
    if (mnCropDrag == kCropMove)
    {
        // Its size stays. The edge a lossless crop pins goes from line to line, and the other with it.
        auto Move = [&](int nAxis, int64_t nNear, int64_t nSize, int64_t nBy, int64_t nLo, int64_t nHi)
        {
            const int64_t nTo = mCropGrid[nAxis].bFar ? PlaceCropEdge(nAxis, true, nNear + nSize + nBy, nLo + nSize, nHi, 0, bExact) - nSize
                                                      : PlaceCropEdge(nAxis, false, nNear + nBy, nLo, nHi - nSize, 0, bExact);
            return std::clamp<int64_t>(nTo, nLo, std::max(nLo, nHi - nSize)) - nNear;
        };
        r.Offset(Move(0, r.left, r.Width(), dX, rImage.left, rImage.right), Move(1, r.top, r.Height(), dY, rImage.top, rImage.bottom));
    }
    if (mnCropDrag & kEdgeL)
        r.left = PlaceCropEdge(0, false, mrCropDragStart.left + dX, rImage.left, r.right - 1, 0, bExact);
    if (mnCropDrag & kEdgeR)
        r.right = PlaceCropEdge(0, true, mrCropDragStart.right + dX, r.left + 1, rImage.right, 0, bExact);
    if (mnCropDrag & kEdgeT)
        r.top = PlaceCropEdge(1, false, mrCropDragStart.top + dY, rImage.top, r.bottom - 1, 0, bExact);
    if (mnCropDrag & kEdgeB)
        r.bottom = PlaceCropEdge(1, true, mrCropDragStart.bottom + dY, r.top + 1, rImage.bottom, 0, bExact);

    if (r != mrCropPreview)
    {
        mrCropPreview = r;
        Invalidate();
    }
}

// An arrow key: the edge under the pointer moves a pixel, or to the next grid line if it is one a lossless
// crop pins and SHIFT isn't held. With no edge under the pointer the whole crop moves.
void ZWinImage::NudgeCrop(int64_t dX, int64_t dY, bool bExact)
{
    if (!mpImage || mrCropPreview.Area() <= 0)
        return;

    const ZRect rImage(CropLimits());
    ZRect r(mrCropPreview);
    const uint32_t nEdges = mnCropHover & kEdgeAll;

    if (nEdges == 0)
    {
        // A step a grid line wide keeps a pinned edge on its line.
        if (dX)
        {
            const int64_t nStep = (bExact || mfCropAngle != 0.0) ? 1 : mCropGrid[0].nStep;
            const int64_t nMove = std::clamp<int64_t>(dX * nStep, rImage.left - r.left, rImage.right - r.right);
            r.Offset(nMove, 0);
        }
        if (dY)
        {
            const int64_t nStep = (bExact || mfCropAngle != 0.0) ? 1 : mCropGrid[1].nStep;
            const int64_t nMove = std::clamp<int64_t>(dY * nStep, rImage.top - r.top, rImage.bottom - r.bottom);
            r.Offset(0, nMove);
        }
    }
    else
    {
        const int nDirX = (dX > 0) ? 1 : -1;
        const int nDirY = (dY > 0) ? 1 : -1;
        if (dX && (nEdges & kEdgeL))
            r.left = PlaceCropEdge(0, false, r.left + dX, rImage.left, r.right - 1, nDirX, bExact);
        if (dX && (nEdges & kEdgeR))
            r.right = PlaceCropEdge(0, true, r.right + dX, r.left + 1, rImage.right, nDirX, bExact);
        if (dY && (nEdges & kEdgeT))
            r.top = PlaceCropEdge(1, false, r.top + dY, rImage.top, r.bottom - 1, nDirY, bExact);
        if (dY && (nEdges & kEdgeB))
            r.bottom = PlaceCropEdge(1, true, r.bottom + dY, r.top + 1, rImage.bottom, nDirY, bExact);
    }

    if (r != mrCropPreview)
    {
        mrCropPreview = r;
        SettleCrop();
    }
}

// Turning the picture under a crop

static ZFPoint TurnedAbout(const ZFPoint& p, const ZFPoint& from, const ZFPoint& to, double fDegrees)
{
    const double c = cos(fDegrees * kDegree);
    const double s = sin(fDegrees * kDegree);
    const double dx = p.x - from.x;
    const double dy = p.y - from.y;
    return ZFPoint(to.x + dx * c - dy * s, to.y + dx * s + dy * c);
}

ZFPoint ZWinImage::ImageToView(const ZFPoint& p) const
{
    return TurnedAbout(p, mTurnFrom, mTurnTo, mfCropAngle);
}

ZFPoint ZWinImage::ViewToImage(const ZFPoint& p) const
{
    return TurnedAbout(p, mTurnTo, mTurnFrom, -mfCropAngle);
}

ZRect ZWinImage::CropLimits() const
{
    const ZRect rImage(mpImage->GetArea());
    if (mfCropAngle == 0.0)
        return rImage;

    const ZFPoint corners[4] = { ImageToView(ZFPoint(0.0, 0.0)), ImageToView(ZFPoint((double)rImage.right, 0.0)),
                                 ImageToView(ZFPoint((double)rImage.right, (double)rImage.bottom)), ImageToView(ZFPoint(0.0, (double)rImage.bottom)) };
    double l = corners[0].x, t = corners[0].y, r = l, b = t;
    for (const ZFPoint& p : corners)
    {
        l = std::min(l, p.x);
        t = std::min(t, p.y);
        r = std::max(r, p.x);
        b = std::max(b, p.y);
    }

    // The crop as it stands is always allowed: the picture may have turned out from under it.
    return ZRect(std::min<int64_t>((int64_t)floor(l), mrCropPreview.left), std::min<int64_t>((int64_t)floor(t), mrCropPreview.top),
                 std::max<int64_t>((int64_t)ceil(r), mrCropPreview.right), std::max<int64_t>((int64_t)ceil(b), mrCropPreview.bottom));
}

// Past 45 degrees a quarter turn gets there better, without encoding the picture again. Steps of a
// twentieth of a degree, about a pixel across a page on screen.
void ZWinImage::TurnCrop(double fDegrees)
{
    if (!mpImage || mrCropPreview.Area() <= 0)
        return;

    fDegrees = std::clamp(std::round(fDegrees * 20.0) / 20.0, -45.0, 45.0);
    if (std::fabs(fDegrees) < 0.1 - 1e-9)
        fDegrees = 0.0;     // too little to be worth it (kMinTilt in ImageCrop.cpp)

    // Whatever of the picture is in the middle of the crop stays there.
    const ZFPoint mid((mrCropPreview.left + mrCropPreview.right) / 2.0, (mrCropPreview.top + mrCropPreview.bottom) / 2.0);
    mTurnFrom = ViewToImage(mid);
    mTurnTo = mid;
    mfCropAngle = fDegrees;
    Invalidate();
}

void ZWinImage::SettleCrop()
{
    if (!mpImage || mrCropPreview.Area() <= 0)
        return;

    if (mfCropAngle == 0.0 && (mTurnFrom.x != mTurnTo.x || mTurnFrom.y != mTurnTo.y))
    {
        // Back square: the crop goes into the image's own coordinates, and the image moves the other
        // way, so nothing shifts on screen. The crop's edges are then held to the image and to the grid
        // again.
        const int64_t dX = llround(mTurnFrom.x - mTurnTo.x);
        const int64_t dY = llround(mTurnFrom.y - mTurnTo.y);
        mrCropPreview.Offset(dX, dY);
        mImageArea.Offset(-llround(dX * mfZoom), -llround(dY * mfZoom));

        const ZRect rImage(mpImage->GetArea());
        ZRect r(mrCropPreview);
        r.left = std::clamp<int64_t>(r.left, 0, rImage.right - 1);
        r.top = std::clamp<int64_t>(r.top, 0, rImage.bottom - 1);
        r.right = std::clamp<int64_t>(r.right, r.left + 1, rImage.right);
        r.bottom = std::clamp<int64_t>(r.bottom, r.top + 1, rImage.bottom);
        r.left = PlaceCropEdge(0, false, r.left, 0, r.right - 1, 0, false);
        r.right = PlaceCropEdge(0, true, r.right, r.left + 1, rImage.right, 0, false);
        r.top = PlaceCropEdge(1, false, r.top, 0, r.bottom - 1, 0, false);
        r.bottom = PlaceCropEdge(1, true, r.bottom, r.top + 1, rImage.bottom, 0, false);
        mrCropPreview = r;
    }
    if (mfCropAngle == 0.0)
    {
        mTurnFrom = ZFPoint();
        mTurnTo = ZFPoint();
    }

    Invalidate();
    if (mpParentWin)
    {
        const ZFPoint centre(ViewToImage(ZFPoint((mrCropPreview.left + mrCropPreview.right) / 2.0, (mrCropPreview.top + mrCropPreview.bottom) / 2.0)));
        ZMessage adjusted("crop_adjusted", mpParentWin);
        adjusted.SetParam("r", RectToString(mrCropPreview));
        adjusted.SetParam("angle", std::format("{:.4f}", mfCropAngle));
        adjusted.SetParam("cx", std::format("{:.4f}", centre.x));
        adjusted.SetParam("cy", std::format("{:.4f}", centre.y));
        gMessageSystem.Post(adjusted);
    }
}

// The picture where it is, if it has room around it already; else smaller, in the middle, and over to the
// left only when it would reach into nAside.
ZRect ZWinImage::WithRoom(int64_t nAside)
{
    const std::lock_guard<std::recursive_mutex> transformSurfaceLock(mpSurface.get()->GetMutex());
    if (!mpImage)
        return mImageArea;

    ZRect rClear(mAreaLocal);
    if (nAside > 0 && nAside < rClear.Width() / 2)
        rClear.right -= nAside;

    const ZRect rImage(mpImage->GetArea());
    double fRoomy = 0.86 * ZGUI::ScaledFit(rImage, rClear).Width() / (double)rImage.Width();

    // Enough over it for the turning handle (TurnKnob), so that isn't on the picture.
    const double fHigh = mAreaLocal.Height() - 2.0 * (TurnKnobRadius() * 3.6 + 4.0);
    if (fHigh > mAreaLocal.Height() / 2.0)
        fRoomy = std::min(fRoomy, fHigh / (double)rImage.Height());
    if (mfZoom <= fRoomy && mImageArea.right <= rClear.right)
        return mImageArea;

    const double fZoom = std::min(mfZoom, fRoomy);
    const ZRect rSize(0, 0, (int64_t)(rImage.Width() * fZoom), (int64_t)(rImage.Height() * fZoom));
    const ZRect rCentered(ZGUI::Arrange(rSize, mAreaLocal, ZGUI::C));
    return rCentered.right <= rClear.right ? rCentered : ZGUI::Arrange(rSize, rClear, ZGUI::C);
}

void ZWinImage::MakeRoom(int64_t nAside)
{
    if (!mpImage || mfRoomZoom != 0.0)
        return;

    const ZRect rRoomy(WithRoom(nAside));
    if (rRoomy == mImageArea)
        return;

    mfZoomBefore = mfZoom;
    mViewStateBefore = mViewState;
    mrAreaBefore = mImageArea;
    SetZoom((double)rRoomy.Width() / (double)mpImage->GetArea().Width());
    mImageArea.Offset(rRoomy.left - mImageArea.left, rRoomy.top - mImageArea.top);
    mfRoomZoom = mfZoom;
}

void ZWinImage::ClearCrop(bool bRefit)
{
    mrCropPreview.Set(0, 0, 0, 0);
    mCropQuads.clear();
    mbCropEditable = false;
    mbTurnKnobHot = false;
    mnCropDrag = 0;
    mnCropHover = 0;
    mfCropAngle = 0.0;
    mTurnFrom = ZFPoint();
    mTurnTo = ZFPoint();
    mbCropTurning = false;
    mbTurnGuides = false;

    if (bRefit && mnKeepRoom >= 0)
        return;     // the room is for the next one too

    // Back to the view the room was made from, unless the zoom has been changed since.
    if (mfRoomZoom != 0.0 && mfZoom == mfRoomZoom)
    {
        mfZoom = mfZoomBefore;
        mViewState = mViewStateBefore;
        mImageArea = mrAreaBefore;
        if (bRefit)
            Refit();
    }
    mfRoomZoom = 0.0;
}

// A checkerboard where the picture goes, for its see-through parts to show against. The squares keep their
// size on screen at any zoom and are counted from the picture's corner, so they move with it.
void ZWinImage::PaintChecker(const ZRect& rImage)
{
    ZRect r(rImage);
    r.Intersect(mAreaLocal);
    r.Intersect(mpSurface->GetArea());
    if (r.Width() <= 0 || r.Height() <= 0)
        return;

    const int64_t nSquare = std::max<int64_t>(6, 8 * gnDPI / 96);

    // One square is the theme's ground and the other a short step toward its contrast: dark squares under
    // a dark theme and light ones under a light, quiet either way.
    const uint32_t nCol = 0xff000000 | (mCheckerColor ? mCheckerColor : gAppPalette.Get(ZGUI::kRoleBase));
    const uint32_t nCols[2] = { nCol, ZGUI::MixCol(nCol, ZGUI::IsDarkCol(nCol) ? 0xffffffff : 0xff000000, 8) };
    const int64_t nW = r.Width();

    // The two kinds of row, once each.
    std::vector<uint32_t> rows[2];
    for (int64_t i = 0; i < 2; i++)
    {
        rows[i].resize((size_t)nW);
        for (int64_t x = 0; x < nW; x++)
            rows[i][x] = (((r.left + x - rImage.left) / nSquare + i) & 1) ? nCols[1] : nCols[0];
    }

    uint32_t* pDst = mpSurface->GetPixels();
    const int64_t nDstW = mpSurface->GetArea().Width();
    for (int64_t y = r.top; y < r.bottom; y++)
        memcpy(pDst + y * nDstW + r.left, rows[((y - rImage.top) / nSquare) & 1].data(), (size_t)nW * sizeof(uint32_t));
}

// The picture over what is already on the surface, each pixel by its own alpha. pSource is the image or a
// copy of it scaled to rImage. The nearest pixel, as when the image is copied; a band of rows to a thread.
void ZWinImage::PaintBlended(ZBuffer* pSource, const ZRect& rImage)
{
    const int64_t nSrcW = pSource->GetArea().Width();
    const int64_t nSrcH = pSource->GetArea().Height();
    ZRect r(rImage);
    r.Intersect(mAreaLocal);
    r.Intersect(mpSurface->GetArea());
    if (!pSource->GetPixels() || nSrcW <= 0 || nSrcH <= 0 || r.Width() <= 0 || r.Height() <= 0)
        return;

    // The source column under the middle of each window column.
    const int64_t nW = r.Width();
    std::vector<int32_t> columns((size_t)nW);
    for (int64_t x = 0; x < nW; x++)
        columns[x] = (int32_t)std::min<int64_t>(((2 * (r.left + x - rImage.left) + 1) * nSrcW) / (2 * rImage.Width()), nSrcW - 1);

    const uint32_t* pSrc = pSource->GetPixels();
    uint32_t* pDst = mpSurface->GetPixels();
    const int64_t nDstW = mpSurface->GetArea().Width();

    auto Rows = [&](int64_t y0, int64_t y1)
    {
        for (int64_t y = y0; y < y1; y++)
        {
            const int64_t nSrcY = std::min<int64_t>(((2 * (y - rImage.top) + 1) * nSrcH) / (2 * rImage.Height()), nSrcH - 1);
            const uint32_t* pFrom = pSrc + nSrcY * nSrcW;
            uint32_t* pRow = pDst + y * nDstW + r.left;
            for (int64_t x = 0; x < nW; x++)
            {
                const uint32_t c = pFrom[columns[x]];
                const uint32_t a = c >> 24;
                if (a == 255)
                {
                    pRow[x] = c;
                }
                else if (a > 0)
                {
                    // Two channels at a time, divided by 255 and rounded: 255 over 255 has to stay 255.
                    const uint32_t d = pRow[x];
                    uint32_t rb = (c & 0xff00ff) * a + (d & 0xff00ff) * (255 - a) + 0x800080;
                    rb = ((rb + ((rb >> 8) & 0xff00ff)) >> 8) & 0xff00ff;
                    uint32_t g = ((c >> 8) & 0xff) * a + ((d >> 8) & 0xff) * (255 - a) + 0x80;
                    g = (g + (g >> 8)) >> 8;
                    pRow[x] = 0xff000000 | rb | (g << 8);
                }
            }
        }
    };

    // A small picture isn't worth starting threads for.
    const int64_t nThreads = nW * r.Height() < 256 * 1024 ? 1 : std::clamp<int64_t>((int64_t)std::thread::hardware_concurrency(), 1, 8);
    const int64_t nBand = std::max<int64_t>(1, (r.Height() + nThreads - 1) / nThreads);
    std::vector<std::thread> workers;
    int64_t yNext = r.top + nBand;
    ZGuarded("start a drawing thread", [&]()
    {
        workers.reserve((size_t)nThreads);
        for (; yNext < r.bottom; yNext += nBand)
            workers.emplace_back(Rows, yNext, std::min(yNext + nBand, r.bottom));
    });
    Rows(r.top, std::min(r.top + nBand, r.bottom));
    if (yNext < r.bottom)
        Rows(yNext, r.bottom);      // the rows no thread was given
    for (std::thread& worker : workers)
        worker.join();
}

// The picture turned, over whatever of the window it reaches. rKeep is the crop, in the window: inside it,
// what the picture doesn't cover is filled, as it will be in the file; outside it the picture is dimmed.
// pSource is the image or a scaled copy of it. Bilinear, in 16.16 fixed point, a band of rows to a thread,
// as this runs every frame of a drag.
void ZWinImage::PaintTurned(ZBuffer* pSource, const ZRect& rKeep)
{
    const int64_t nSrcW = pSource->GetArea().Width();
    const int64_t nSrcH = pSource->GetArea().Height();
    const int64_t nDstW = mpSurface->GetArea().Width();
    if (!pSource->GetPixels() || nSrcW < 2 || nSrcH < 2 || mImageArea.Width() <= 0 || mImageArea.Height() <= 0)
        return;

    // Window to view to image to source: affine, so an origin and a step for each axis. Pixel centers.
    const ZRect rImage(mpImage->GetArea());
    const double fZoomX = (double)mImageArea.Width() / (double)rImage.Width();
    const double fZoomY = (double)mImageArea.Height() / (double)rImage.Height();
    auto Map = [&](double x, double y)
    {
        const ZFPoint p(ViewToImage(ZFPoint((x + 0.5 - mImageArea.left) / fZoomX, (y + 0.5 - mImageArea.top) / fZoomY)));
        return ZFPoint(p.x * nSrcW / rImage.Width() - 0.5, p.y * nSrcH / rImage.Height() - 0.5);
    };
    const ZFPoint origin(Map(0.0, 0.0)), alongX(Map(1.0, 0.0)), alongY(Map(0.0, 1.0));
    const double fOne = 65536.0;
    const int64_t nStepX = llround((alongX.x - origin.x) * fOne);
    const int64_t nStepY = llround((alongX.y - origin.y) * fOne);

    const uint32_t* pSrc = pSource->GetPixels();
    uint32_t* pDst = mpSurface->GetPixels();
    const int64_t nHalf = 32768;
    const uint32_t nFill = mCropFill;
    const ZRect rArea(mAreaLocal);

    auto Rows = [&](int64_t y0, int64_t y1)
    {
        auto Put = [](uint32_t& d, uint32_t c)
        {
            const uint32_t a = c >> 24;
            if (a == 255)
            {
                d = c;
            }
            else if (a > 0)
            {
                const uint32_t rb = ((c & 0xff00ff) * a + (d & 0xff00ff) * (255 - a)) >> 8;
                const uint32_t g = ((c & 0x00ff00) * a + (d & 0x00ff00) * (255 - a)) >> 8;
                d = 0xff000000 | (rb & 0xff00ff) | (g & 0x00ff00);
            }
        };

        // Two channels at a time.
        auto Mix = [](uint32_t a, uint32_t b, uint32_t f) { return ((a * (256 - f) + b * f) >> 8) & 0xff00ff; };

        for (int64_t y = y0; y < y1; y++)
        {
            const bool bKeepRow = y >= rKeep.top && y < rKeep.bottom;
            int64_t sx = llround((origin.x + (alongY.x - origin.x) * y + (alongX.x - origin.x) * rArea.left) * fOne);
            int64_t sy = llround((origin.y + (alongY.y - origin.y) * y + (alongX.y - origin.y) * rArea.left) * fOne);
            uint32_t* pRow = pDst + y * nDstW;
            for (int64_t x = rArea.left; x < rArea.right; x++, sx += nStepX, sy += nStepY)
            {
                if (sx < -nHalf || sy < -nHalf || sx >= (nSrcW << 16) - nHalf || sy >= (nSrcH << 16) - nHalf)
                {
                    if (bKeepRow && x >= rKeep.left && x < rKeep.right)
                        Put(pRow[x], nFill);
                    continue;
                }

                const int64_t cx = std::clamp<int64_t>(sx, 0, ((nSrcW - 1) << 16) - 1);
                const int64_t cy = std::clamp<int64_t>(sy, 0, ((nSrcH - 1) << 16) - 1);
                const uint32_t fx = (uint32_t)(cx >> 8) & 0xff;
                const uint32_t fy = (uint32_t)(cy >> 8) & 0xff;
                const uint32_t* p = pSrc + (cy >> 16) * nSrcW + (cx >> 16);
                const uint32_t* q = p + nSrcW;
                const uint32_t rb = Mix(Mix(p[0] & 0xff00ff, p[1] & 0xff00ff, fx), Mix(q[0] & 0xff00ff, q[1] & 0xff00ff, fx), fy);
                const uint32_t ag = Mix(Mix((p[0] >> 8) & 0xff00ff, (p[1] >> 8) & 0xff00ff, fx), Mix((q[0] >> 8) & 0xff00ff, (q[1] >> 8) & 0xff00ff, fx), fy);
                Put(pRow[x], (ag << 8) | rb);
                if (!bKeepRow || x < rKeep.left || x >= rKeep.right)
                    Put(pRow[x], kCropDim);
            }
        }
    };

    const int64_t nThreads = std::clamp<int64_t>((int64_t)std::thread::hardware_concurrency(), 1, 8);
    const int64_t nBand = std::max<int64_t>(1, (rArea.Height() + nThreads - 1) / nThreads);
    std::vector<std::thread> workers;
    int64_t yNext = rArea.top + nBand;
    ZGuarded("start a drawing thread", [&]()
    {
        workers.reserve((size_t)nThreads);
        for (; yNext < rArea.bottom; yNext += nBand)
            workers.emplace_back(Rows, yNext, std::min(yNext + nBand, rArea.bottom));
    });
    Rows(rArea.top, std::min(rArea.top + nBand, rArea.bottom));
    if (yNext < rArea.bottom)
        Rows(yNext, rArea.bottom);      // the rows no thread was given
    for (std::thread& worker : workers)
        worker.join();
}

int64_t ZWinImage::TurnKnobRadius() const
{
    return std::max<int64_t>(9, 12 * gnDPI / 96);
}

// Over the middle of the crop's top edge, or under it where there's no room over it, and from there around
// the middle of the crop by as much as the picture is turned. Never out of the window, so there is always a
// handle to take, however far in the view is.
ZFPoint ZWinImage::TurnKnob(const ZRect& rKeep) const
{
    const double fRadius = (double)TurnKnobRadius();
    const double fStem = fRadius * 2.6;
    const double fMidX = (rKeep.left + rKeep.right) / 2.0;
    const double fMidY = (rKeep.top + rKeep.bottom) / 2.0;
    const bool bOver = rKeep.top - fStem - fRadius >= mAreaLocal.top;
    const double fArm = std::max(rKeep.Height() / 2.0 + (bOver ? fStem : -fStem), fStem);

    const double fTurn = mfCropAngle * kDegree;
    const double fEdge = fRadius + 3.0;
    return ZFPoint(std::clamp(fMidX + sin(fTurn) * fArm, mAreaLocal.left + fEdge, std::max(mAreaLocal.left + fEdge, mAreaLocal.right - fEdge)),
                   std::clamp(fMidY - cos(fTurn) * fArm, mAreaLocal.top + fEdge, std::max(mAreaLocal.top + fEdge, mAreaLocal.bottom - fEdge)));
}

// The handle: a stem from the crop's edge, and a disc with an arrow going around in it. It lights up under
// the pointer and while it turns.
void ZWinImage::PaintTurnKnob(const ZRect& rKeep)
{
    const ZFPoint knob(TurnKnob(rKeep));
    const double fR = (double)TurnKnobRadius();
    const bool bHot = mbTurnKnobHot || mbTurnGuides;
    const uint32_t nGold = bHot ? 0xffffe680 : 0xffffcc00;

    const double fRootX = std::clamp((rKeep.left + rKeep.right) / 2.0, (double)mAreaLocal.left, (double)mAreaLocal.right);
    const double fRootY = std::clamp((double)rKeep.top, (double)mAreaLocal.top, (double)mAreaLocal.bottom);
    const int64_t nThick = std::max<int64_t>(2, 2 * gnDPI / 96);
    DrawThickLine(mpSurface.get(), ZFPoint(fRootX, fRootY), knob, nThick + 2, 0xff000000, mAreaLocal);
    DrawThickLine(mpSurface.get(), ZFPoint(fRootX, fRootY), knob, nThick, nGold, mAreaLocal);

    auto Disc = [&](double fRadius, uint32_t nCol)
    {
        const int64_t n = (int64_t)ceil(fRadius) + 1;
        mpSurface->FillShape(ZRect((int64_t)knob.x - n, (int64_t)knob.y - n, (int64_t)knob.x + n + 1, (int64_t)knob.y + n + 1), nCol,
            [&](double x, double y) { return hypot(x - knob.x, y - knob.y) <= fRadius; });
    };
    Disc(fR + 1.5, 0xff000000);
    Disc(fR, nGold);

    // Three quarters of a ring, open at the upper right, with the arrow's head at the opening.
    const double fRing = fR * 0.52;
    const double fHalf = std::max(0.8, fR * 0.09);
    const double fHead = fR * 0.34;
    const int64_t n = (int64_t)ceil(fR);
    mpSurface->FillShape(ZRect((int64_t)knob.x - n, (int64_t)knob.y - n, (int64_t)knob.x + n + 1, (int64_t)knob.y + n + 1), 0xff201800,
        [&](double x, double y)
        {
            const double dx = x - knob.x;
            const double dy = y - knob.y;
            if (std::abs(hypot(dx, dy) - fRing) <= fHalf && !(dx > 0.0 && dy < 0.0))
                return true;
            // The head points right from the top of the ring.
            return dx >= 0.0 && dx <= fHead * 1.3 && std::abs(dy + fRing) <= fHead * (1.0 - dx / (fHead * 1.3));
        });
}

// Lines across the crop to judge the turn by, and the angle. Blue, so they show on a white page and
// over its type alike.
void ZWinImage::PaintTurnGuides(const ZRect& rKeep)
{
    ZRect rShowing(rKeep);
    rShowing.Intersect(mAreaLocal);
    if (rShowing.Width() <= 0 || rShowing.Height() <= 0)
        return;

    const int64_t nLine = std::max<int64_t>(1, gnDPI / 96);
    const int64_t nStep = std::max<int64_t>(40 * gnDPI / 96, std::max(rShowing.Width(), rShowing.Height()) / 14);
    const int64_t nMidX = (rShowing.left + rShowing.right) / 2;
    const int64_t nMidY = (rShowing.top + rShowing.bottom) / 2;
    const uint32_t nBlue = 0x8030a0ff;
    for (int64_t x = nMidX - (nMidX - rShowing.left) / nStep * nStep; x < rShowing.right; x += nStep)
    {
        ZRect r(x, rShowing.top, std::min(x + nLine, rShowing.right), rShowing.bottom);
        mpSurface->FillAlpha(nBlue, &r);
    }
    for (int64_t y = nMidY - (nMidY - rShowing.top) / nStep * nStep; y < rShowing.bottom; y += nStep)
    {
        ZRect r(rShowing.left, y, rShowing.right, std::min(y + nLine, rShowing.bottom));
        mpSurface->FillAlpha(nBlue, &r);
    }

    ZGUI::Style style(gStyleImageCaption);
    style.pos = ZGUI::C;
    tZFontPtr pFont(style.Font());
    const string sAngle(std::format("{:.2f}\xC2\xB0", mfCropAngle));
    const int64_t nH = pFont->Height();
    const int64_t nW = pFont->StringWidth(sAngle) + nH * 2;
    ZRect rPill(nW, nH * 3 / 2);
    rPill.Offset(nMidX - nW / 2, rShowing.top + nH);

    // Under the handle, where that would be over it.
    const ZFPoint knob(TurnKnob(rKeep));
    const int64_t nKnob = TurnKnobRadius() + nH / 2;
    if (knob.x + nKnob > rPill.left && knob.x - nKnob < rPill.right && knob.y + nKnob > rPill.top && knob.y - nKnob < rPill.bottom)
        rPill.Offset(0, (int64_t)knob.y + nKnob - rPill.top);
    mpSurface->FillRounded(rPill, 0xe0101418, rPill.Height() / 2);
    pFont->DrawTextParagraph(mpSurface.get(), sAngle, rPill, &style);
}

// While an edge is dragged with the picture zoomed out, the pixels around it magnified in an inset in the
// far corner from the pointer, with the crop's lines and what it cuts dimmed, so a crop can be set to the
// pixel without zooming in and out. Nearest-neighbor: the point is to see pixels.
void ZWinImage::PaintLoupe(ZBuffer* pImage)
{
    const int64_t nMag = std::max<int64_t>(4, 6 * gnDPI / 96);
    if (!pImage || !pImage->GetPixels() || mfZoom * 2.0 >= (double)nMag)
        return;     // already close enough to see

    const ZRect rImage(pImage->GetArea());
    const int64_t nImageW = rImage.Width();

    // The point being set: a corner, or the middle of the edge nearest the pointer.
    ZPoint mouse(gInput.lastMouseMove);
    mouse.Offset(-mAreaAbsolute.left, -mAreaAbsolute.top);
    const int64_t nMouseX = std::clamp<int64_t>(llround((mouse.x - mImageArea.left) / mfZoom), mrCropPreview.left, mrCropPreview.right);
    const int64_t nMouseY = std::clamp<int64_t>(llround((mouse.y - mImageArea.top) / mfZoom), mrCropPreview.top, mrCropPreview.bottom);
    const int64_t nPX = (mnCropDrag & kEdgeL) ? mrCropPreview.left : (mnCropDrag & kEdgeR) ? mrCropPreview.right : nMouseX;
    const int64_t nPY = (mnCropDrag & kEdgeT) ? mrCropPreview.top : (mnCropDrag & kEdgeB) ? mrCropPreview.bottom : nMouseY;

    const int64_t nSize = std::clamp<int64_t>(std::min(mAreaLocal.Width(), mAreaLocal.Height()) / 3, 120, 360) / nMag * nMag;
    const int64_t nMargin = std::max<int64_t>(8, 16 * gnDPI / 96);
    const bool bMouseLeft = mouse.x < mAreaLocal.left + mAreaLocal.Width() / 2;
    const bool bMouseTop = mouse.y < mAreaLocal.top + mAreaLocal.Height() / 2;
    const int64_t nLeft = bMouseLeft ? mAreaLocal.right - nMargin - nSize : mAreaLocal.left + nMargin;
    const int64_t nTop = bMouseTop ? mAreaLocal.bottom - nMargin - nSize : mAreaLocal.top + nMargin;
    const ZRect rLoupe(nLeft, nTop, nLeft + nSize, nTop + nSize);

    ZRect rDraw(rLoupe);
    rDraw.Intersect(mAreaLocal);
    if (rDraw.Width() <= 0 || rDraw.Height() <= 0)
        return;

    // The image pixel at the inset's top left; P sits on a pixel boundary at its center.
    const int64_t nCells = nSize / nMag;
    const int64_t nSrcX0 = nPX - nCells / 2;
    const int64_t nSrcY0 = nPY - nCells / 2;

    uint32_t* pDst = mpSurface->GetPixels();
    const int64_t nDstW = mpSurface->GetArea().Width();
    const uint32_t* pSrc = pImage->GetPixels();
    for (int64_t y = rDraw.top; y < rDraw.bottom; y++)
    {
        const int64_t sy = nSrcY0 + (y - rLoupe.top) / nMag;
        const bool bRowIn = sy >= 0 && sy < rImage.Height();
        const bool bRowKept = sy >= mrCropPreview.top && sy < mrCropPreview.bottom;
        uint32_t* pRow = pDst + y * nDstW;
        for (int64_t x = rDraw.left; x < rDraw.right; x++)
        {
            const int64_t sx = nSrcX0 + (x - rLoupe.left) / nMag;
            uint32_t c;
            if (mfCropAngle != 0.0)
            {
                const ZFPoint p(ViewToImage(ZFPoint(sx + 0.5, sy + 0.5)));
                const bool bIn = p.x >= 0.0 && p.y >= 0.0 && p.x < (double)nImageW && p.y < (double)rImage.Height();
                c = (bIn ? pSrc[(int64_t)p.y * nImageW + (int64_t)p.x] : mCropFill) | 0xff000000;
            }
            else if (!bRowIn || sx < 0 || sx >= nImageW)
            {
                pRow[x] = 0xff202020;
                continue;
            }
            else
            {
                c = pSrc[sy * nImageW + sx] | 0xff000000;
            }

            if (!bRowKept || sx < mrCropPreview.left || sx >= mrCropPreview.right)
                c = 0xff000000 | (((c >> 2) & 0x3f3f3f));     // a quarter as bright, as the dimming outside is
            pRow[x] = c;
        }
    }

    // The crop's lines, gold over dark, at the pixel boundaries they fall on.
    auto LineX = [&](int64_t nImageX)
    {
        const int64_t x = rLoupe.left + (nImageX - nSrcX0) * nMag;
        ZRect rDark(x - 2, rLoupe.top, x + 2, rLoupe.bottom), rGold(x - 1, rLoupe.top, x + 1, rLoupe.bottom);
        rDark.Intersect(rDraw);
        rGold.Intersect(rDraw);
        if (rDark.Width() > 0 && rDark.Height() > 0)
            mpSurface->Fill(0xff000000, &rDark);
        if (rGold.Width() > 0 && rGold.Height() > 0)
            mpSurface->Fill(0xffffcc00, &rGold);
    };
    auto LineY = [&](int64_t nImageY)
    {
        const int64_t y = rLoupe.top + (nImageY - nSrcY0) * nMag;
        ZRect rDark(rLoupe.left, y - 2, rLoupe.right, y + 2), rGold(rLoupe.left, y - 1, rLoupe.right, y + 1);
        rDark.Intersect(rDraw);
        rGold.Intersect(rDraw);
        if (rDark.Width() > 0 && rDark.Height() > 0)
            mpSurface->Fill(0xff000000, &rDark);
        if (rGold.Width() > 0 && rGold.Height() > 0)
            mpSurface->Fill(0xffffcc00, &rGold);
    };
    LineX(mrCropPreview.left);
    LineX(mrCropPreview.right);
    LineY(mrCropPreview.top);
    LineY(mrCropPreview.bottom);

    ZRect rFrame(rLoupe);
    rFrame.Inflate(2, 2);
    rFrame.Intersect(mAreaLocal);
    mpSurface->DrawRectAlpha(0xffffcc00, rFrame);
}
