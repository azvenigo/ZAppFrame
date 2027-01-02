#pragma once

#include <atomic>

#include "ZWin.h"
#include "ZBuffer.h"
#include "ZTypes.h"
#include "ZAnimObjects.h"
#include "ZGUIElements.h"

class ZWinImage : public ZWin
{
public:


    enum eBehavior : uint32_t
    {
        kNone                   = 0,
        kScrollable             = 1,
        kZoom                   = 1 << 1,
        kHotkeyZoom             = 1 << 2,
        kShowZoomCaption        = 1 << 3,
        kShowZoomIcon           = 1 << 4,
        kShowCaption            = 1 << 5,
        kShowCaptionOnMouseOver = 1 << 6,
        kSelectableArea         = 1 << 7,
        kNotifyOnClick          = 1 << 8,
        kLaunchGeolocation      = 1 << 9,
        kCheckerUnderAlpha      = 1 << 10,  // a picture with see-through pixels is blended over a checkerboard, not copied over the fill
    };

    enum eViewState : uint32_t
    {
        kNoState                = 0,
        kFitToWindow            = 1,
        kZoom100                = 2,
        kZoomedInToSmallImage   = 3,
        kZoomedOutOfLargeImage  = 4,
        kFitOrActualSize        = 5,    // fits a large image, shows a small one at 100%
    };

    ZWinImage();
    ~ZWinImage();

    bool        Init();
    void        Clear();

    bool        Paint();
    bool        OnMouseUpL(int64_t x, int64_t y);
    bool        OnMouseDownL(int64_t x, int64_t y);
    bool        OnMouseDownR(int64_t x, int64_t y);
    virtual eCursor CursorWanted();     // says what a drag, the wheel or a click will do right now
    bool        OnMouseMove(int64_t x, int64_t y);
    bool        OnMouseWheel(int64_t x, int64_t y, int64_t nDelta);
    bool        OnMouseIn();
    bool        OnMouseOut();
    bool        OnKeyDown(uint32_t c);
    bool        OnKeyUp(uint32_t c);


    void        ToggleZoom(int64_t x, int64_t y);   // between the fit and 100%, which keeps what is at x, y there
    void        ToggleZoom();                       // the same at the pointer, or the middle when it is elsewhere
    void        FitImageToWindow();
    void        FitOrActualSize();      // kFitOrActualSize; like FitImageToWindow, it sticks for later images
    void        Refit();                // applies the current view state again, e.g. after the image was rotated
    void        CenterImage();
    bool        IsSizedToWindow();

    void        SetZoom(double fZoom);
    double      GetZoom();
    bool        IsZoomed();             // in or out, from the fit
    bool        GetView(double& fZoom, ZFPoint& center);        // false while the picture is fitted; center is the middle of the window as a fraction of the picture
    void        SetView(double fZoom, const ZFPoint& center);   // what GetView gave

    void        ScrollTo(int64_t nX, int64_t nY);

    bool        LoadImage(const std::string& sName);
    void        SetImage(tZBufferPtr pImage, bool bSamePicture = false);    // bSamePicture: the one showing, treated
                                                                            // differently, so the view and the crop stay

    ZRect       GetSelection();   // in window
    void        ClearSelection();

    ZRect       WithRoom(int64_t nAside);    // where a crop with room around it, clear of the right nAside pixels, puts the picture
    std::atomic<int64_t> mnKeepRoom = -1;    // as WithRoom's nAside, for every picture until it is -1 again: the owner's panel stays up between crops
    ZRect       ImageToWindow(const ZRect& rImage);    // image coordinates to ours, at the zoom and pan of the moment


    void        SetArea(const ZRect& newArea);
    bool        OnParentAreaChange();

    uint32_t    mBehavior;
    uint32_t    mZoomHotkey;
    bool        mbConditionalPaintCaptions;
    double      mfMinZoom;
    double      mfMaxZoom;
    std::string msMouseUpLMessage;
    std::string msCloseButtonMessage;
    std::string msLoadButtonMessage;
    std::string msSaveButtonMessage;

    // A picture that is picked by clicking it. msClickMessage is posted by a click on the picture
    // itself, not on the empty window round it, and by nothing else: not by a drag, which still pans
    // one zoomed past the window, nor with the zoom key held. The pointer over it is the pointing
    // hand. msHoverMessage is posted as the pointer comes over the picture (on=1) and goes (on=0).
    // Both are set before Init and left alone.
    std::string msClickMessage;
    std::string msHoverMessage;

    tZBufferPtr mpImage;
    uint32_t    nSubsampling;


    // Painted on this window's thread under PaintMutex(); another thread changing them takes it first,
    // or it can free a buffer or string that Paint is in the middle of drawing.
    ZGUI::tTextboxMap   mCaptionMap;
    ZGUI::tSVGImageMap  mIconMap;
    ZGUI::ZTable*       mpTable;
    std::recursive_mutex& PaintMutex() { return mpSurface->GetMutex(); }   // once Init has run

    uint32_t            mFillColor;
    uint32_t            mCheckerColor = 0;  // kCheckerUnderAlpha's squares: this and a step off it; 0 takes the app palette's base
    uint32_t            mFrameColor;    // a thin outline around the image, to mark it without tinting everything around it; 0 for none

    // kShowCaptionOnMouseOver shows the captions only near the window's edges. A caption meant to be
    // clicked can reach further in than that, so while the pointer is over this rect they stay up
    // too. Local space; empty for none.
    ZRect               mrHoldCaptions;

    // The zoom as a badge at the window's bottom left, painted whatever the captions are doing, and
    // above it, while the image runs past the window, a map with an outline of the part on screen.
    // Without mbZoomBadge the badge still comes up in the same place while the zoom hotkey is held.
    // mrZoomBadge is where it landed, in this window's space, for a click on it; empty when not shown.
    bool                mbZoomBadge = false;
    bool                mbZoomMap = true;
    int64_t             mnZoomBadgeLift = 0;    // off the window's bottom, over whatever else is in that corner
    ZRect               mrZoomBadge;
    int64_t             ZoomBadgeTop();         // of the badge, whether or not it is up, and of the map when it is

    // Also painted whatever the captions are doing. The corner badge sits inside the top right of the
    // part of the image showing; the notice is a pill in the middle of the window. Empty for none.
    tZBufferPtr         mpCornerBadge;
    std::string         msNotice;

protected:
    bool HandleMessage(const ZMessage& message);
    void ToImageCoords(ZRect& r);


private:
    double              mfZoom;
    double              mfPerfectFitZoom;
    void                ZoomBadgeAreas(ZRect& rBadge, ZRect& rMap);
    bool                MapShows(const ZRect& rMap) const;
    void                PaintMap(const ZRect& rMap, const ZRect& rShowing);
    bool                PastWindow() const { return mImageArea.Width() > mAreaLocal.Width() || mImageArea.Height() > mAreaLocal.Height(); }
    tZBufferPtr         mpMapThumb;             // the picture in small for the map, made when a map is first painted
    const ZBuffer*      mpMapThumbOf = nullptr; // compared by address only
    uint64_t            mnMapThumbVersion = 0;
    bool                mbClickDown = false;    // a press that is a click until it moves
    std::atomic<bool>   mbClickMoved = false;   // it has: a pan. CursorWanted reads this on the main thread
    std::atomic<bool>   mbOnPicture = false;    // the pointer is, for one with a click or hover message; so is this
    bool                OnPicture(int64_t x, int64_t y) const { return mpImage && mImageArea.PtInRect(x, y) && mAreaLocal.PtInRect(x, y); }
    void                CheckOnPicture();
    void                SetOnPicture(bool bOn);
    ZPoint              mClickStart;
    ZRect               mImageArea;
    ZRect               mrSelection;

    // A proposed crop, shown by dimming everything outside it. In image coordinates, so it follows zoom and
    // pan. Set by the "set_crop_preview" message (r=), so it only ever changes on this window's thread;
    // cleared by "clear_crop_preview", "clear_selection", or a new image.
    ZRect               mrCropPreview;

    // Prints to be cut out of a scan, outlined where they lie, turned when they are to be straightened.
    // Four corners each, in image coordinates. Set by "set_crop_quads" (q=, eight numbers a print) and
    // cleared with mrCropPreview.
    std::vector<ZFPoint> mCropQuads;
    eViewState          mViewState;

    // A crop that can be adjusted: "set_crop_preview" with edit=1. Its edges and corners drag (a magnified
    // inset of the pixels around what is being dragged shows while zoomed out), the arrow keys nudge the
    // edge under the pointer or, with none, the whole crop, and the wheel zooms without the zoom key. While
    // it is still the whole picture, the arrows and the wheel are the parent's. Each change goes to the
    // parent as "crop_adjusted" (r=, image coordinates). With quiet=1 the frame and its handles stay away
    // until the crop is changed or the pointer comes to an edge of the picture.
    //
    // A lossless crop can only put some edges on a grid (a JPEG's blocks): grid= says where, per axis, and
    // those edges snap to it unless SHIFT is held.
    //
    // The picture also turns under the crop, which stays upright: a drag outside the crop turns it freely,
    // as does the round handle over its top edge, which goes around with the turn. [ and ] turn it by a
    // tenth of a degree (SHIFT: a whole one), and "turn_crop" to an angle (angle=) or by one (by=). It
    // turns about the middle of the crop, and what the turn leaves empty inside the crop shows the fill=
    // color. Angles are in degrees, clockwise.
    //
    // So once turned, mrCropPreview is in view coordinates: the image's own, turned by mfCropAngle about
    // mTurnFrom and set down with that point at mTurnTo. The two are the same while it is square.
    // set_crop_preview takes a turned crop as angle= and its middle in the image, cx= and cy=, and
    // crop_adjusted gives them back.
    enum eCropEdge : uint32_t
    {
        kEdgeL = 1,
        kEdgeT = 2,
        kEdgeR = 4,
        kEdgeB = 8,
        kEdgeAll = 15,
        kTurnHover = 16,    // outside the crop, where a drag turns the picture
        kCropMove = 32,     // inside it, where a drag moves the whole crop
    };

    struct CropGrid
    {
        int64_t nStep = 1;      // 1 for none
        int64_t nPhase = 0;     // the lines are at nPhase + k * nStep
        bool    bFar = false;   // the right (bottom) edge is the one on it, not the left (top)
    };

    void        NotifyClick(int64_t x, int64_t y);
    uint32_t    CropEdgesAt(int64_t x, int64_t y);
    int64_t     PlaceCropEdge(int nAxis, bool bFar, int64_t v, int64_t nLo, int64_t nHi, int nDir, bool bExact);
    void        DragCrop(int64_t x, int64_t y);
    void        NudgeCrop(int64_t dX, int64_t dY, bool bExact);
    void        PaintLoupe(ZBuffer* pImage);

    bool        CropTurned() const { return mfCropAngle != 0.0 || mbCropTurning; }
    bool        CropUntouched() const;              // the whole picture, square
    bool        CropFrameShows() const;
    bool        NearCropEdge(int64_t x, int64_t y);
    void        SetCropNear(bool bNear);
    ZFPoint     ViewToImage(const ZFPoint& p) const;
    ZFPoint     ImageToView(const ZFPoint& p) const;
    ZRect       CropLimits() const;                 // in view coordinates: the image, or the box around it turned
    void        TurnCrop(double fDegrees);          // the picture to this angle, about the middle of the crop
    void        SettleCrop();                       // an adjustment is done: square again if it can be, and the parent told
    void        MakeRoom(int64_t nAside);
    void        ClearCrop(bool bRefit);
    void        PaintTurned(ZBuffer* pSource, const ZRect& rKeep);
    void        PaintChecker(const ZRect& rImage);
    void        PaintBlended(ZBuffer* pSource, const ZRect& rImage);
    void        PaintTurnGuides(const ZRect& rKeep);
    int64_t     TurnKnobRadius() const;
    ZFPoint     TurnKnob(const ZRect& rKeep) const; // the middle of the turning handle, in the window
    void        PaintTurnKnob(const ZRect& rKeep);

    bool                    mbCropEditable = false;
    bool                    mbCropQuiet = false;
    bool                    mbCropNear = false;         // the pointer is where a quiet crop's frame shows
    CropGrid                mCropGrid[2];               // x, y
    uint32_t                mnCropDrag = 0;             // the edges being dragged, or kCropMove
    bool                    mbCropMoved = false;        // a kCropMove has moved; until then it is a click
    ZPoint                  mCropMoveStart;             // where it began, in the window
    ZRect                   mrCropDragStart;            // the crop as the drag began
    ZFPoint                 mCropDragAnchor;            // where it began, in image coordinates
    std::atomic<uint32_t>   mnCropHover = 0;            // edges under the pointer (or being dragged); CursorWanted reads it on the main thread

    double                  mfCropAngle = 0.0;
    ZFPoint                 mTurnFrom;                  // in the image
    ZFPoint                 mTurnTo;                    // where that is in the view
    uint32_t                mCropFill = 0xffffffff;
    bool                    mbCropTurning = false;      // a drag outside the crop
    bool                    mbCropTurnMoved = false;    // and it has moved; until then it is a click
    double                  mfTurnStartAngle = 0.0;
    ZPoint                  mTurnStart;                 // where it began, in the window
    bool                    mbTurnKnobHot = false;      // the pointer is on the turning handle
    bool                    mbTurnGuides = false;       // the grid shows: while turning, or a turning key is down

    // Zoomed out a little from the fit, to leave somewhere outside a crop of the whole picture to drag
    // (room=1 on set_crop_preview), and clear of the right aside= pixels, for the owner's panel. And what
    // to go back to after.
    double                  mfRoomZoom = 0.0;           // 0 for not
    double                  mfZoomBefore = 1.0;
    eViewState              mViewStateBefore = kNoState;
    ZRect                   mrAreaBefore;
};
