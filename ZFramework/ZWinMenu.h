#pragma once

#include "ZWin.h"
#include <memory>
#include <string>
#include <vector>

// A drop-down or right-click menu, in the skin ZDockSkin.h draws. One at a time, in the top window, with
// the capture; a click outside closes it. Picking a row posts its message.
//
// A row's flyout is a window that only paints: the mouse and the keys stay with the menu.
//
// A sidecar is the same menu grown out of the side of the panel whose row opened it, in one outline with it.
class ZWinMenu : public ZWin
{
public:
    struct Item
    {
        std::string sText;      // empty is a separator
        std::string sKey;       // the shortcut, shown at the right
        std::string sMessage;   // posted when it is picked
        bool        bHeading = false;   // sText over the rows below it, not to be picked
        bool        bChecked = false;
        bool        bEnabled = true;
        std::string sIcon;      // a skin icon where the check would be; sKey is then where it is, cut in the middle to fit
        std::vector<Item> sub;  // opens beside the menu, in place of doing anything
    };

    // A menu bar's menu takes the bar's titles (which of them is this one is nBarIndex): the pointer
    // reaching another title, or LEFT and RIGHT, close it and post that title's message, which is to open
    // the other menu, as an OS's do.
    struct Title
    {
        ZRect       rAbs;       // on the screen
        std::string sMessage;
    };
    typedef std::vector<Title> tBar;

    // Under what opened it, or bBeside it.
    static void Show(const std::vector<Item>& items, const ZRect& rAnchorAbs, const tBar& bar = {}, int64_t nBarIndex = -1, bool bBeside = false);

    // The choices for one row of a panel, the current one checked. rPanelAbs is the panel as it is drawn,
    // its hairline included. rows are those of the panel that open a sidecar, and nRow the one this is for:
    // a click on another opens that one's instead, and on this one closes it. Goes to the opposite side
    // where only that has the room.
    enum eSide : int32_t { kRight, kBottom, kLeft, kTop };
    static void ShowSidecar(const std::vector<Item>& items, const ZRect& rPanelAbs, const tBar& rows, int64_t nRow, eSide side = kRight);

    static bool Up();
    ~ZWinMenu();

    bool        Init() override;
    bool        Process() override;
    bool        Paint() override;
    bool        OnMouseMove(int64_t x, int64_t y) override;
    bool        OnMouseDownL(int64_t x, int64_t y) override;
    bool        OnMouseUpL(int64_t x, int64_t y) override;
    bool        OnKeyDown(uint32_t key) override;

private:
    struct MenuColumn;
    class FlyoutWin;
    struct Sidecar      // on the screen
    {
        ZRect   rPanel;
        eSide   side = kRight;
        int64_t nRadius = 0;    // the panel's corners, and the sidecar's
        int64_t nStart = 0;     // of the cove at each of its ends; 0 where there's no room for one
        int64_t nEnd = 0;
    };

    ZWinMenu();
    void        PaintSidecar(ZBuffer* pDst);
    void        Close();
    void        Pick(const Item& item);
    void        SwitchTo(int64_t nBarIndex);     // closes, and has that title's menu opened
    // Level 0 is the menu, 1 the flyout open from it, and so on.
    MenuColumn& Column(int64_t nLevel);
    void        OpenFlyout(int64_t nLevel, int64_t nRow, bool bEnter);  // bEnter: from the keyboard, on its first row
    void        CloseFlyouts(int64_t nLevel);
    int64_t     LevelAt(int64_t x, int64_t y, int64_t& nRow);           // -1 outside them all; nRow -1 on none of its rows
    void        Hover(int64_t nLevel, int64_t nRow);

    struct Flyout
    {
        std::shared_ptr<MenuColumn> pColumn;    // its window has it too
        std::string sWin;
    };

    std::shared_ptr<MenuColumn> mpColumn;
    std::unique_ptr<Sidecar> mpSidecar;         // it is one
    std::vector<Flyout> mFlyouts;               // the open ones, each from a row of the one before
    int64_t     mnHoverLevel = -1;              // where the pointer is, or the keys are
    int64_t     mnFlyoutAtMS = 0;               // when the row under the pointer gets its flyout, or an open one goes; 0 for neither
    ZRect       mrAnchor;                       // what it was opened from
    bool        mbPressed = false;              // since it opened
    bool        mbClosing = false;
    std::string msPrevFocusWin;     // who had the keyboard when it opened; gets it back on close
    tBar        mBar;
    int64_t     mnBarIndex = -1;
};
