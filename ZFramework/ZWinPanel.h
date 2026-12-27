#pragma once

#include "ZWin.h"
#include <string>
#include <algorithm>
#include <unordered_set>
#include "ZMessageSystem.h"
#include "ZWinBtn.h"
#include "zhelpers/Registry.h"   // for resolving environment tokens like $apppath$


namespace tinyxml2 { class XMLElement; }

class RowElement
{
public:
    RowElement(const std::string& _winname, const std::string& _groupname, int32_t _row = 0, ZGUI::Style _style = {}, float _aspectratio = 1.0) : winname(_winname), groupname(_groupname), row(_row), style(_style), aspectratio(_aspectratio)
    {
    }
    std::string     winname;
    std::string     groupname;
    int32_t         row;
    float           aspectratio;
    ZGUI::Style     style;
    bool            isbutton = false;   // a ZWinBtn (or subclass), so it has a caption worth fitting

    // How a row that doesn't fit gives way (see ZWinPanel::UpdateUI). A wide element first squeezes from
    // aspectratio down toward minaspect; only once every element is at its floor are elements hidden,
    // highest drop first. drop == 0, the default, means never hidden.
    float           minaspect = -1.0f;  // < 0: derived from aspectratio, see MinAspect()
    int32_t         drop = 0;

    float           MinAspect() const { return (minaspect > 0.0f) ? std::min(minaspect, aspectratio) : std::max(std::min(aspectratio, 1.0f), aspectratio * 0.6f); }
};

typedef std::vector<RowElement> tRowElements;

class ZWinPanel : public ZWin
{
public:

    enum eBehavior : uint32_t
    {
        kNone               = 0,
        kDrawBorder         = 1,
        kRelativeArea       = 1 << 1,
        kShowOnTrigger      = 1 << 2,
        kHideOnMouseExit    = 1 << 3,
        kHideOnButton       = 1 << 4,
        kCloseOnButton      = 1 << 5,
        kDrawGroupFrames    = 1 << 6,
    };

    ZWinPanel();
    ~ZWinPanel();

   bool                 Init(); 
   bool                 Shutdown();
   void                 SetVisible(bool bVisible = true);

   bool                 HandleMessage(const ZMessage& message);

   void                 SetRelativeArea(const ZGUI::RA_Descriptor& rad); // sets up relative area to automatically adjust when parent area changes


   // Set this to well-formed XML before Init(), with quoted attribute values. Attributes may be
   // URL-encoded for messages, styles and nested layouts. It is parsed once, and the windows it describes then live until this panel is
   // shut down.
   //
   // There is deliberately no way to replace it on a running panel. The styles a layout carries are
   // serialized, colors and sizes already resolved, so it does go stale when the theme moves. But parsing
   // it again would destroy and recreate every child, which nothing here can hold safely: a panel scans its
   // own children by name on its own thread (FitCaptions, and the visibility pass in Process), and every
   // other window that configures a child keeps the pointer it was given. An owner re-themes a live panel
   // by pushing new styles into the children that already exist.
   std::string          mPanelLayout;

   uint32_t             mBehavior;
   ZGUI::RA_Descriptor  mRAD;
   ZRect                mrTrigger;

   // With kShowOnTrigger: while this key is held the trigger doesn't show the panel, and takes it down if
   // it had. For a key that means the pointer is busy with what's under the panel, such as a selection
   // dragged out on an image from its top edge. 0 for none.
   uint8_t              mnTriggerSuppressKey = 0;

   inline bool          IsSet(uint32_t flag) { return (mBehavior & flag) != 0; }

   // drop / minaspect: how the element gives way when its row doesn't fit; see RowElement.
   static std::string   MakeButton(const std::string& id, const std::string& group, const std::string& caption, const std::string& svgpath, const std::string& tooltip, const std::string& message, float aspect, ZGUI::Style btnstyle, ZGUI::Style captionstyle, int32_t drop = 0, float minaspect = -1.0f);
   static std::string   MakeSubmenu(const std::string& id, const std::string& group, const std::string& caption, const std::string& svgpath, const std::string& tooltip, const std::string& panellayout, ZGUI::RA_Descriptor rad, float aspect, ZGUI::Style style, ZGUI::Style captionstyle = {}, float minaspect = -1.0f);
   static std::string   MakeRadio(const std::string& id, const std::string& group, const std::string& radiogroup, const std::string& caption, const std::string& svgpath, const std::string& tooltip, const std::string& checkmessage, const std::string& uncheckmessage, float aspect, ZGUI::Style checkedStyle, ZGUI::Style uncheckedStyle, int32_t drop = 0, float minaspect = -1.0f, bool indicator = false);

   bool                 OnParentAreaChange();
   void                 ComputeLooks();

   // Changes one element's width on a running panel. An aspect ratio in a layout can be a resolved
   // measurement (a toggle sized from the width of its own text), and that goes stale on a theme change as
   // a serialized style does. Changing the number in place is the alternative to parsing the layout again,
   // which would destroy the children; see mPanelLayout. minaspect < 0 leaves the element's floor derived,
   // as RowElement does by default. Returns false if no element of that name is registered.
   bool                 SetElementAspect(const std::string& sWinName, float aspect, float minaspect = -1.0f);

protected:
   // Gives every captioned button in a row one common text size, so the row reads as a set. Run from
   // UpdateUI() (boxes just changed) and from Process() (a caption or authored size may have arrived by
   // message since); it costs nothing when nothing has changed.
   void                 FitCaptions();

   // The razor finish's trays: which groups get one, and where each key sits in its run.
   bool                 IsTrayGroup(const std::string& sGroup, const tWinList& members);    // by membership: a named group of buttons
   bool                 TrayBounds(const std::string& sGroup, const tWinList& members, ZRect& rTray, bool* pbVertical = nullptr);
   void                 AssignSegments();

   bool                 Paint();
   bool                 Process();

   bool                 Registered(const std::string& name);
   tRowElements         GetRowElements(int32_t row, ZGUI::ePosition alignment = ZGUI::Unknown);

   void                 UpdateUI();
   void                 UpdateVisibility();

   bool                 ParseLayout();
   bool                 ParseRow(const tinyxml2::XMLElement* pRow);
   std::string          ResolveTokens(std::string full);
   std::string          ResolveToken(std::string token);

   std::string          AppendBehaviorMessages(const std::string& sMsg);

   tRowElements         mRegistered;
   int32_t              mRows;
   int32_t              mSpacers;            // number of gSpacers between controls
   int32_t              mDrawBorder;
   bool                 mbGroupFrames;       // outline and caption each group; off, groups are separated by spacing alone
   float                mfIconInset;         // icon padding inside a button, as a fraction of the button's height
   bool                 mbUniformCaptions;   // one caption size for the whole panel and not per row, for a menu, whose rows are one list
   bool                 mbTransparent;       // no ground of its own: its keys stand on whatever was under it when it opened; see CaptureBackdrop
   bool                 mbGroundFromParent;  // no ground of its own, and the parent's surface, live, is what is under it: a panel over a window that draws a picture (ZWinImage). It follows the picture as it changes, where a backdrop goes stale
   bool                 mbFillRows;          // a row's lone element takes the row's whole width: a menu, whose width its opener decides

   // A small tab with an X, standing up off the top right of the rows, that closes the panel: for a menu
   // that pops up on its own, where there is otherwise nothing to click to put it away. In the layout,
   // close_tab=<its height in pixels>, which the panel's height has to include (the rows fill what is left
   // below it), and close_msg, posted as it closes.
   int64_t              mnCloseTabH;
   std::string          msCloseTabMessage;
   tZBufferPtr          mpBackdrop;          // mbTransparent: the screen under the panel as it opened; guarded by the surface mutex
   void                 CaptureBackdrop();
   std::unordered_set<std::string> mDropped; // elements UpdateUI hid for lack of room, so it knows which to bring back
   bool                 mbMouseWasOver;
   bool                 mbSetVisibility;
   bool                 mbConditionalVisible;
   size_t               mnCaptionFitSignature;   // captions/boxes/authored sizes as of the last FitCaptions
   size_t               mnVisibilitySignature;   // which children were visible at the last layout
   std::recursive_mutex mLayoutMutex;            // UpdateUI runs from our own Process() and from whoever resizes us
};


class ZWinPopupPanelBtn : public ZWinBtn
{
public:
    ZWinPopupPanelBtn();
    ~ZWinPopupPanelBtn();

    bool                Init();
    bool                Shutdown();
    bool                OnMouseUpL(int64_t x, int64_t y);
    bool                OnParentAreaChange();

    void                TogglePanel();

    std::string         mPanelLayout;
    ZGUI::RA_Descriptor panelRAD;

protected:
    void                UpdateUI();
    virtual void        PaintOverlay();     // the small down triangle that says "opens a menu"

    ZWinPanel* mpWinPanel;
};
