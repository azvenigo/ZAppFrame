#pragma once

#include "ZWin.h"
#include "ZGUIStyle.h"
#include "ZGUIElements.h"
#include <mutex>
#include <string>
#include <vector>

struct ZListItem
{
    ZListItem(const std::string& _sText = "", const std::string& _sFacename = "") : sText(_sText), sFacename(_sFacename) {}

    std::string sText;
    std::string sFacename;      // drawn in this face, or in the list's own if empty
};

typedef std::vector<ZListItem> tListItems;


// A list box: a scrolling column of rows, one of them selected.
//
// Like a slider's value, the selected row is a variable of the owner's: -1 for none. After changing it from
// outside, Invalidate() the list, and ScrollTo() if it should be in view.
//
// Click, wheel, and with the focus: up, down, page up, page down, home and end.
class ZWinList : public ZWin
{
public:
    ZWinList(int64_t* pnSelected);

    void            SetItems(const tListItems& items);
    int64_t         Count();
    void            ScrollTo(int64_t nItem);            // as little as brings it into view

    int64_t         RowHeight();                        // from the style's font
    int64_t         HeightFor(int64_t nRows);           // of a list that shows that many

    std::string     msOnChangeMessage;                  // posted when a different row is selected

    virtual void    ComputeLooks();
    virtual bool    Init();
    virtual void    SetArea(const ZRect& newArea);

    virtual bool    OnMouseDownL(int64_t x, int64_t y);
    virtual bool    OnMouseUpL(int64_t x, int64_t y);
    virtual bool    OnMouseMove(int64_t x, int64_t y);
    virtual bool    OnMouseOut();
    virtual bool    OnMouseWheel(int64_t x, int64_t y, int64_t nDelta);
    virtual bool    OnKeyDown(uint32_t key);

protected:
    virtual bool    Paint();
    virtual bool    PaintGround();                      // false if it can't be yet; surface is locked
    virtual int64_t MarkedRow() { return *mpnSelected; }

    void            Select(int64_t nItem);
    int64_t         RowAt(int64_t x, int64_t y);        // -1 if none
    int64_t         RowForKey(uint32_t key, int64_t nFrom);     // where a key goes from there; -1 if it isn't one of ours
    void            ScrollToPixel(int64_t nTop);

    int64_t*        mpnSelected;
    int64_t         mnHot;                              // the row under the mouse, or -1

    std::recursive_mutex    mItemsMutex;                // the items and where they are scrolled to
    tListItems              mItems;
    int64_t                 mnTop;                      // pixels scrolled off the top
    ZGUI::Scrollbar         mScrollbar;

private:
    ZRect           RowsArea();
    void            PlaceScrollbar();
};


// A drop-down: one line showing the selected item, which opens a list of them all.
//
// With the focus, up and down change the selection without opening it, and enter or space opens it. The
// open list closes on a pick, on Esc and on a press anywhere else.
class ZWinDropDown : public ZWin
{
public:
    ZWinDropDown(int64_t* pnSelected);

    void            SetItems(const tListItems& items);

    std::string     msOnChangeMessage;
    int64_t         mnMaxRows;                          // the open list scrolls past this many

    virtual void    ComputeLooks();
    virtual bool    Shutdown();

    virtual bool    OnMouseDownL(int64_t x, int64_t y);
    virtual bool    OnMouseIn();
    virtual bool    OnMouseOut();
    virtual bool    OnKeyDown(uint32_t key);

protected:
    virtual bool    Paint();
    virtual bool    HandleMessage(const ZMessage& message);

    void            Open();
    void            Close();
    void            Select(int64_t nItem);

    int64_t*        mpnSelected;
    std::mutex      mItemsMutex;
    tListItems      mItems;
    ZWinList*       mpList;                             // while it is open; a child of the top window
};
