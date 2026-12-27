
#pragma once

#include "ZWin.h"
#include <string>
#include "ZMessageSystem.h"
#include "ZFont.h"
#include "ZGUIStyle.h"
#include "ZGUIElements.h"
#include <list>
#include <atomic>

class ZBuffer;
class ZFont;

// Sizable push button.
class ZWinBtn : public ZWin
{
public:
    enum eSizablePushBtnState
    {
        kUp   = 0,
        kDown = 1
    };

public:
    ZWinBtn();

    virtual void            ComputeLooks();

    virtual bool            Init();
    virtual bool            Shutdown();

public:
    virtual bool            OnMouseDownL(int64_t x, int64_t y);
    virtual bool            OnMouseUpL(int64_t x, int64_t y);
    virtual bool            OnMouseMove(int64_t x, int64_t y);

    // mCaption is the one member of a button that two threads share.
    //
    // This window's own thread writes it (the set_caption message, ZWinCheck::Paint swapping in the
    // checked/unchecked style) while the container's thread both reads and writes it:
    // ZWinPanel::FitCaptions measures every caption in a row and pushes a common size back. Both halves
    // hold a std::string (sText, and the style's facename), so an unguarded overlap is a use-after-free.
    //
    // Touch it directly only before the window is running: construction and layout parsing. Once it is
    // live, go through the accessors below.
    //
    // LOCK ORDER: this one is innermost. Paint() already holds the surface mutex when it reaches the
    // caption, so nothing may hold the caption lock and then take the surface. Every writer here closes its
    // scope first and invalidates after.
    ZGUI::TextBox           mCaption;
    mutable std::recursive_mutex mCaptionMutex;

    std::string             CaptionText() const;                        // a copy, safe to hold and measure
    bool                    CaptionEmpty() const;
    size_t                  CaptionHash() const;                        // for detecting a change without a copy
    void                    SetCaptionText(const std::string& sText);

    // Styling a button from outside claims it, as ZWin::SetStyle does for the window's own style:
    // ComputeLooks then leaves these alone. Assigning the member directly skips the claim, and every
    // caption goes back to gStyleCaption's size the moment ChildAdd styles the button.
    void                    SetCaptionStyle(const ZGUI::Style& style);
    ZGUI::Style&            OwnCaptionStyle();      // for owners that adjust individual fields
    ZGUI::Style&            OwnImageStyle();

    ZGUI::ImageBox       mSVGImage;

    ZGUI::Style             mBtnStyle;
    bool                    mbEnabled;

    // A color laid over the whole face, under the icon and caption; its alpha is how much of the face's own
    // shading shows through. For the one button on a bar that must not be mistaken for its neighbors: a
    // destructive action in red. 0 for none.
    uint32_t                mnFaceTint;


    tZBufferPtr             mpUpEdgeImage;
    tZBufferPtr             mpDownEdgeImage;
    ZRect                   mrEdge;
    std::string             msButtonMessage;

    // Caption auto-fit, driven from the outside (see ZWinPanel::FitCaptions).
    //
    // The right size is not a property of one button: fitting each to its own box makes the type sizes
    // ragged across a row. Only the container can see the whole row, so the container decides.
    int64_t                 CaptionAuthoredScalePoints();                           // the size the caption was asked to be, whatever it currently renders at
    int64_t                 CaptionFitScalePoints(int64_t nBoxW, int64_t nBoxH);    // the largest size that fits this box, 0 if there is no caption
    virtual void            ApplyCaptionFit(int64_t nScalePoints);                  // adopt a size decided by the container
    virtual void            SetCaptionAuthoredScalePoints(int64_t nScalePoints);    // changes what the caption asks for, and resets the fit, which is then recomputed from it

    // How far the face sits inside a window nButtonHeight tall, at the sides and at the top and
    // bottom: 0 in the classic finish. A layout that sizes a button from its contents, or places
    // something on its face, has to allow for these.
    static int64_t          FaceInsetH(int64_t nButtonHeight);

    // Room kept clear at the left of the face, before the icon, for a toggle key's checkmark. Zero except
    // on an indicator ZWinCheck in the razor finish.
    static int64_t          IndicatorLead(int64_t nButtonHeight) { return nButtonHeight * 3 / 10; }
    virtual int64_t         LeadReserve() { return 0; }
    int64_t                 mnLeadShift = 0;    // set by Paint: how far past the icon's left the lead's room ends
    static int64_t          FaceInsetV(int64_t nButtonHeight);

    // Where a button sits in a tray of keys butted together: a toolbar group in the razor finish. Set by
    // the container that draws the tray (see ZWinPanel::AssignSegments). A key in a tray casts no shadow,
    // is a capsule, and is rounded only on the ends of the run.
    //
    // kSegVertical: the run goes down a column (a menu) and not along a row. First is then the top key and
    // last the bottom one, and the tray's lip shows down the sides.
    enum eSegment : uint32_t
    {
        kSegNone     = 0,
        kSegInTray   = 1,
        kSegFirst    = 2,
        kSegLast     = 4,
        kSegVertical = 8
    };
    void                    SetSegment(uint32_t nSegment);     // invalidates if it changed
    uint32_t                Segment() const { return mnSegment; }
    // The tray those keys sit in: how far it is inset from the top and bottom of the buttons' windows, the
    // lip of it showing around the keys, and the two together, which is how far a key's face in a tray is
    // from the top and bottom of its window.
    static int64_t          TrayInsetV(int64_t nButtonHeight);
    static int64_t          TrayLip(int64_t nButtonHeight);
    static int64_t          TrayFaceInsetV(int64_t nButtonHeight);

protected:
    // The style the caption is really authored in. ZWinCheck keeps that in mCheckedStyle /
    // mUncheckedStyle and only copies it into mCaption.style while painting, so it overrides this.
    virtual const ZGUI::Style& CaptionTemplateStyle() const { return mCaption.style; }

    virtual bool            HandleMessage(const ZMessage& message);
    virtual bool            Paint();
    ZRect                   FaceRect();         // the part of the window the button's face covers: inset in the razor finish
    int64_t                 FaceRadius();       // its corner radius: a capsule's in the razor finish
    uint32_t                FaceCorners();      // which of its corners are rounded (ZBuffer::eCorners)
    int64_t                 OpticalShiftX();    // how far a half-round key's contents move toward its flat end
    void                    PaintRazorKey();    // the drawn finishes' stand-in for the edge art; surface is locked
    virtual ZGUI::eSurface  KeySurface();       // which drawn surface the face is while it is up
    virtual void            PaintFace() {}      // between the button's edge and its icon/caption; surface is locked
    virtual void            PaintOverlay() {}   // over the icon/caption, under the disabled gray-out; surface is locked

    // Where the caption goes on a button nBtnW x nBtnH: on the face and clear of its edge, and to the right
    // of the icon when the button has both. This one rect is both what the caption is fitted against
    // (CaptionFitScalePoints) and what it is painted into, or a caption that "fits" would still wrap.
    ZRect                   CaptionRect(int64_t nBtnW, int64_t nBtnH);
    virtual bool            PaintCaption(const ZRect& rCaption);    // draws mCaption into rCaption; surface is locked
    std::string             FitCaptionInWidth(int64_t nWidth, const std::string& sCaption, tZFontPtr pFont);        // the longest text that fits, with "..." in the middle and as many characters before it as after

    eSizablePushBtnState    mDrawState;

    // Caption auto-fit bookkeeping (see ZWinBtn::Paint). The fit has to be recomputed from the authored
    // size every frame, never from its own previous result, or a caption that shrank to fit a narrow window
    // could never grow back. mnCaptionFittedScale is what we last wrote; anything else showing up in
    // mCaption.style means someone assigned the style from outside (construction, set_font_scale, or
    // ZWinCheck pushing mCheckedStyle/mUncheckedStyle in every paint) and that value is the new authored
    // size.
    int64_t                 mnCaptionAuthoredScale;
    int64_t                 mnCaptionFittedScale;

    std::atomic<uint32_t>   mnSegment{ kSegNone };     // written by the container's thread, read by this one's
};


// Check box button.
class ZWinCheck : public ZWinBtn
{
public:
    ZWinCheck(bool* pbChecked = nullptr);
    ~ZWinCheck();

public:
    virtual void            ComputeLooks();
    virtual bool            Init(void);
    virtual bool            OnMouseDownL(int64_t x, int64_t y);
    virtual bool            OnMouseUpL(int64_t x, int64_t y);

    // IMessageTarget
    virtual bool            HandleMessage(const ZMessage& message);

    // Both state styles have to move together, or the caption would change size as it is toggled.
    virtual void            ApplyCaptionFit(int64_t nScalePoints);
    virtual void            SetCaptionAuthoredScalePoints(int64_t nScalePoints);

public:

    bool                    GetState() { return *mpbChecked; }
    void                    SetState(bool bChecked, bool bPostNotifications = true);    // this window's thread only; from any other, post "set_checked" (checked=0/1, no notifications)

    ZGUI::Style             mCheckedStyle;
    ZGUI::Style             mUncheckedStyle;

    // The same claim as ZWinBtn::SetCaptionStyle: a check button's authored look is this pair, not
    // mCaption.style, which Paint overwrites from whichever of them matches the state.
    void                    SetCheckedStyle(const ZGUI::Style& style);
    void                    SetUncheckedStyle(const ZGUI::Style& style);
    std::string             msRadioGroup;   // only one in the group should be checked
    std::string             msUncheckMessage;
    bool                    mbIndicator;    // shows "on" with a light and not by pressing the face in: the key itself lit in the razor finish, a bar at the left of the face in classic

    // Drawn as a switch at the right of the window in the razor finish: a capsule slot with a round knob
    // that slides across, a glowing dot in it when on. The caption is not shown there; classic draws the
    // key.
    bool                    mbSwitch;

protected:
    virtual bool            Paint();
    void                    PaintSwitch();      // surface is locked
    virtual void            PaintFace();
    virtual void            PaintOverlay();
    virtual ZGUI::eSurface  KeySurface();
    void                    PaintIndicator();
    virtual int64_t         LeadReserve();
    virtual const ZGUI::Style& CaptionTemplateStyle() const { return mUncheckedStyle; }

    bool*                   mpbChecked;
    bool                    mbInternal;     // the state, when the control isn't given an external bool
};


