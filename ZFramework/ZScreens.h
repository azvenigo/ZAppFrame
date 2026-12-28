#pragma once

#include "ZTypes.h"
#include <string>

// The app on more than one monitor. The app draws into one screen buffer; a window on
// another monitor shows a region of that buffer to the right of the main window's. So a ZWin is put
// on another monitor by giving it an area there, and input, menus and tooltips work in the one space.
//
// The app says which monitors it wants a window on (Want). The platform layer opens and closes them
// as monitors come and go, gives each its region, and posts "screens_changed" once that is done;
// Area() is empty for a monitor that is not there, or has no window. A window closed by hand posts
// "screen_closed" with the monitor's number, and stays up until it is no longer wanted.
//
// A main window that is not in full screen can be moved or resized onto a monitor that has one of these:
// both stay. In full screen it has its monitor to itself.
//
// The main window goes to another monitor by posting "move_to_screen" with its number ("screen"), and
// is there when "screens_changed" says so with MainScreen(); a system that places windows itself may
// leave it where it was.
//
// A dialog can be dragged from one monitor to another (ZWinDialog). It holds its monitor, whatever the
// app wants, for as long as it is there. The regions move when the main window is resized or a window
// opens before them: "screens_moved", or "screens_changed", says to place again what is on one.
//
// Monitors are numbered from 1: the primary, then the rest from left to right.
namespace ZScreens
{
    const int64_t   kMaxScreens = 8;

    int64_t     Count();
    int64_t     MainScreen();                   // the monitor the main window is on
    bool        Exists(int64_t nScreen);
    bool        Available(int64_t nScreen);     // a window can be on it now: there, not the only one, and not under the main window in full screen

    void        Want(uint32_t nMask);           // bit n for monitor n; any thread
    uint32_t    Wanted();                       // of those and the held ones, the ones a window can be on now (Available)

    void        Hold(const void* pHolder, int64_t nScreen);     // pHolder is on that monitor, on one at a time; 0 when it no longer is. Any thread
    bool        Holding();                      // anything is

    // A drag that may go from one monitor to another. While there is one, the platform layer follows the
    // pointer everywhere and opens a window on a monitor it reaches; the last thing to leave closes it.
    bool        BeginDrag();                    // false with one monitor: nowhere to go
    void        EndDrag();
    bool        Dragging();

    void        SetTitle(int64_t nScreen, const std::string& sTitle);   // its window's caption: what is on it; any thread
    std::string Title(int64_t nScreen);

    ZRect       Area(int64_t nScreen);          // its region of the screen buffer; empty with no window there
    ZRect       AreaAt(int64_t x, int64_t y);   // the region a point is in: another monitor's, or the main window's
    int64_t     ScreenAt(int64_t x, int64_t y); // the other monitor a point is on; 0 for the main window's region
    ZRect       Canvas();                       // the main window's region and all the others
    ZRect       CarriedTo(const ZRect& r, const ZRect& rFrom, const ZRect& rTo);    // a window on one monitor, at the same place on another and no larger than it

    // For the platform layer. Each is true when something changed.
    bool        SetScreens(int64_t nCount, int64_t nMain, bool bMainFull);
    bool        SetAreaSize(int64_t nScreen, int64_t w, int64_t h);     // 0, 0: no window there
    void        DragOver(int64_t nScreen);      // the pointer is on that monitor: it gets a window until the drag ends
}
