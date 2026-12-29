#include "ZWinList.h"
#include "ZBuffer.h"
#include "ZFont.h"
#include "ZInput.h"
#include "ZMessageSystem.h"
#include "ZStringHelpers.h"
#include "ZVirtualKeys.h"
#include <algorithm>
#include <cmath>

using namespace std;

namespace
{
    // What a list and a drop-down are drawn in unless their owner gives them a style.
    ZGUI::Style DefaultStyle()
    {
        ZGUI::Style style(gStyleGeneralText);
        style.fp = ZGUI::TextFont(ZGUI::kTextBody, gStyleGeneralText.fp.sFacename);
        style.look.SetCol(gAppPalette.Get(ZGUI::kRoleText));
        style.look.decoration = ZGUI::ZTextLook::kNormal;
        style.wrap = false;
        return style;
    }

    // One line at the left of r, cut short with dots if it is too long for it.
    void DrawItem(ZBuffer* pDest, const ZListItem& item, const ZRect& r, ZGUI::Style style, ZRect rClip)
    {
        if (!item.sFacename.empty())
            style.fp.sFacename = item.sFacename;
        tZFontPtr pFont = style.Font();
        if (!pFont || !rClip.Intersect(r))
            return;

        string sText(item.sText);
        if (pFont->StringWidth(sText) > r.Width())
        {
            while (!sText.empty() && pFont->StringWidth(sText + "...") > r.Width())
                sText.pop_back();
            sText += "...";
        }
        pFont->DrawText(pDest, sText, pFont->Arrange(r, sText, ZGUI::LC), &style.look, &rClip);
    }
}


ZWinList::ZWinList(int64_t* pnSelected) : mpnSelected(pnSelected), mnHot(-1), mnTop(0)
{
    ZASSERT(mpnSelected);
    mbAcceptsCursorMessages = true;
    mbAcceptsFocus = true;
    mIdleSleepMS = 10000;
    mScrollbar.mbSlim = true;
}

void ZWinList::ComputeLooks()
{
    if (!mbStyleFromOwner)
        mStyle = DefaultStyle();
    PlaceScrollbar();
    ZWin::ComputeLooks();
}

bool ZWinList::Init()
{
    if (mStyle.Uninitialized())
        mStyle = DefaultStyle();
    PlaceScrollbar();
    ScrollToPixel(*mpnSelected * RowHeight() - (RowsArea().Height() - RowHeight()) / 2);     // the choice in the middle
    return ZWin::Init();
}

void ZWinList::SetArea(const ZRect& newArea)
{
    ZWin::SetArea(newArea);
    PlaceScrollbar();
}

void ZWinList::SetItems(const tListItems& items)
{
    {
        const lock_guard<recursive_mutex> lock(mItemsMutex);
        mItems = items;
        mnHot = -1;
    }
    PlaceScrollbar();
    Invalidate();
}

int64_t ZWinList::Count()
{
    const lock_guard<recursive_mutex> lock(mItemsMutex);
    return (int64_t)mItems.size();
}

int64_t ZWinList::RowHeight()
{
    if (mStyle.Uninitialized())
        mStyle = DefaultStyle();
    const int64_t h = mStyle.fp.Height();
    return h + max<int64_t>(4, h / 3);
}

int64_t ZWinList::HeightFor(int64_t nRows)
{
    return nRows * RowHeight() + ZGUI::Space(ZGUI::kSpaceXS) * 2;
}

ZRect ZWinList::RowsArea()
{
    ZRect r(mAreaLocal);
    r.Deflate(ZGUI::Space(ZGUI::kSpaceXS), ZGUI::Space(ZGUI::kSpaceXS));
    return r;
}

void ZWinList::PlaceScrollbar()
{
    if (mAreaLocal.Width() <= 0 || mAreaLocal.Height() <= 0 || gM <= 0)
        return;

    const lock_guard<recursive_mutex> lock(mItemsMutex);
    ZRect rTrack(RowsArea());
    rTrack.left = rTrack.right - max<int64_t>(8, RowHeight() / 3);
    mScrollbar.Set(rTrack, (int64_t)mItems.size() * RowHeight(), rTrack.Height(), mnTop);
    mnTop = clamp<int64_t>(mnTop, 0, max<int64_t>(0, mScrollbar.Max()));
}

void ZWinList::ScrollToPixel(int64_t nTop)
{
    {
        const lock_guard<recursive_mutex> lock(mItemsMutex);
        mnTop = nTop;
        PlaceScrollbar();
    }
    Invalidate();
}

void ZWinList::ScrollTo(int64_t nItem)
{
    const lock_guard<recursive_mutex> lock(mItemsMutex);
    if (nItem < 0 || nItem >= (int64_t)mItems.size())
        return;

    const int64_t nRow = RowHeight();
    ScrollToPixel(clamp(mnTop, min(nItem * nRow, (nItem + 1) * nRow - RowsArea().Height()), nItem * nRow));
}

int64_t ZWinList::RowAt(int64_t x, int64_t y)
{
    const lock_guard<recursive_mutex> lock(mItemsMutex);
    const ZRect rRows(RowsArea());
    if (!rRows.PtInRect(x, y))
        return -1;
    const int64_t nRow = (y - rRows.top + mnTop) / RowHeight();
    return nRow < (int64_t)mItems.size() ? nRow : -1;
}

int64_t ZWinList::RowForKey(uint32_t key, int64_t nFrom)
{
    const int64_t nLast = Count() - 1;
    const int64_t nPage = max<int64_t>(1, RowsArea().Height() / RowHeight() - 1);
    switch (key)
    {
    case VK_UP:     nFrom--;            break;
    case VK_DOWN:   nFrom++;            break;
    case VK_PRIOR:  nFrom -= nPage;     break;
    case VK_NEXT:   nFrom += nPage;     break;
    case VK_HOME:   nFrom = 0;          break;
    case VK_END:    nFrom = nLast;      break;
    default:        return -1;
    }
    return nLast < 0 ? -1 : clamp<int64_t>(nFrom, 0, nLast);
}

void ZWinList::Select(int64_t nItem)
{
    if (nItem < 0 || nItem == *mpnSelected)
        return;

    *mpnSelected = nItem;
    ScrollTo(nItem);
    Invalidate();
    if (!msOnChangeMessage.empty())
        gMessageSystem.Post(msOnChangeMessage);
}

bool ZWinList::OnMouseDownL(int64_t x, int64_t y)
{
    if (mScrollbar.Needed() && mScrollbar.Track().PtInRect(x, y))
    {
        const int64_t nTop = mScrollbar.Press(x, y);
        if (mScrollbar.Holding())
            SetCapture();
        ScrollToPixel(nTop);
        return true;
    }

    Select(RowAt(x, y));
    return true;
}

bool ZWinList::OnMouseUpL(int64_t x, int64_t y)
{
    if (mScrollbar.Holding())
    {
        mScrollbar.Release();
        ReleaseCapture();
        Invalidate();
        return true;
    }
    return ZWin::OnMouseUpL(x, y);
}

bool ZWinList::OnMouseMove(int64_t x, int64_t y)
{
    if (mScrollbar.Holding())
    {
        ScrollToPixel(mScrollbar.DragTo(x, y));
        return true;
    }

    // The bar widens under the mouse, and a row lights up.
    const bool bOnBar = mScrollbar.Needed() && mScrollbar.Track().PtInRect(x, y);
    const int64_t nHot = bOnBar ? -2 : RowAt(x, y);
    if (nHot != mnHot)
    {
        mnHot = nHot;
        Invalidate();
    }
    return ZWin::OnMouseMove(x, y);
}

bool ZWinList::OnMouseOut()
{
    if (!mScrollbar.Holding())
    {
        mnHot = -1;
        Invalidate();
    }
    return ZWin::OnMouseOut();
}

bool ZWinList::OnMouseWheel(int64_t, int64_t, int64_t nDelta)
{
    ScrollToPixel(mnTop + nDelta * RowHeight() * 3 / 120);      // a notch is three rows
    return true;
}

bool ZWinList::OnKeyDown(uint32_t key)
{
    const int64_t nRow = RowForKey(key, *mpnSelected);
    if (nRow < 0)
        return ZWin::OnKeyDown(key);
    Select(nRow);
    return true;
}

bool ZWinList::PaintGround()
{
    if (!PaintFromParent())     // for what is outside the rounded corners
        return false;
    ZGUI::PaintSurface(mpSurface.get(), mAreaLocal, ZGUI::kSurfaceWell, ZGUI::CornerRadius());
    return true;
}

bool ZWinList::Paint()
{
    if (!PrePaintCheck())
        return false;

    const lock_guard<recursive_mutex> surfaceLock(mpSurface->GetMutex());
    if (!PaintGround())
        return true;            // the parent is mid-paint; it invalidates us when it is done

    const lock_guard<recursive_mutex> lock(mItemsMutex);
    const ZRect rRows(RowsArea());
    const int64_t nRowH = RowHeight();
    const int64_t nMarked = MarkedRow();
    const int64_t nPad = max<int64_t>(4, nRowH / 4);
    const int64_t nRadius = min<int64_t>(ZGUI::CornerRadius(), nRowH / 4);

    for (int64_t i = mnTop / nRowH; i < (int64_t)mItems.size(); i++)
    {
        ZRect rRow(rRows.left, rRows.top + i * nRowH - mnTop, rRows.right, rRows.top + (i + 1) * nRowH - mnTop);
        if (rRow.top >= rRows.bottom)
            break;

        ZRect rFill(rRow);
        rFill.Intersect(rRows);
        if (i == nMarked)
            mpSurface->FillRounded(rFill, gAppPalette.Get(ZGUI::kRoleHighlightBg), nRadius);
        else if (i == mnHot)
            mpSurface->FillRounded(rFill, (gAppPalette.Get(ZGUI::kRoleText) & 0xffffff) | 0x18000000, nRadius);

        rRow.left += nPad;
        rRow.right = (mScrollbar.Needed() ? mScrollbar.Track().left : rRow.right) - nPad;
        DrawItem(mpSurface.get(), mItems[i], rRow, mStyle, rRows);
    }

    mScrollbar.Paint(mpSurface.get(), mnHot == -2);
    return ZWin::Paint();
}


// The list a drop-down opens. It has the mouse for as long as it is up, so that it hears of a press
// outside it. It picks when the button comes up, so a press, drag and release picks as well.
class ZWinDropList : public ZWinList
{
public:
    ZWinDropList(ZWinDropDown* pOwner, int64_t nCurrent) : ZWinList(&mnCurrent), mpOwner(pOwner), mnCurrent(nCurrent)
    {
        SetDropShadow();
    }

    bool OnMouseDownL(int64_t x, int64_t y) override
    {
        if (!mAreaLocal.PtInRect(x, y))
            Done(-1);
        else if (mScrollbar.Needed() && mScrollbar.Track().PtInRect(x, y))
            ScrollToPixel(mScrollbar.Press(x, y));
        return true;
    }

    bool OnMouseUpL(int64_t x, int64_t y) override
    {
        if (mScrollbar.Holding())
        {
            mScrollbar.Release();
            Invalidate();
            return true;
        }
        if (!mScrollbar.Needed() || !mScrollbar.Track().PtInRect(x, y))
        {
            const int64_t nRow = RowAt(x, y);
            if (nRow >= 0)
                Done(nRow);
        }
        return true;
    }

    bool OnMouseMove(int64_t x, int64_t y) override
    {
        const bool bResult = ZWinList::OnMouseMove(x, y);
        if (mnHot >= 0 && mnHot != mnCurrent)       // the keys carry on from the row under the mouse
        {
            mnCurrent = mnHot;
            Invalidate();
        }
        return bResult;
    }

    bool OnMouseOut() override { return true; }

    bool OnKeyDown(uint32_t key) override
    {
        if (key == VK_ESCAPE)
            Done(-1);
        else if (key == VK_RETURN || key == VK_SPACE)
            Done(mnCurrent);
        else
        {
            const int64_t nRow = RowForKey(key, mnCurrent);
            if (nRow >= 0)
            {
                mnCurrent = nRow;
                mnHot = -1;
                ScrollTo(nRow);
                Invalidate();
            }
        }
        return true;
    }

    bool OnParentAreaChange() override
    {
        Done(-1);
        return true;
    }

protected:
    bool PaintGround() override
    {
        ZRect r(mAreaLocal);
        mpSurface->Fill(gAppPalette.Get(ZGUI::kRoleBorder), &r);
        r.Deflate(1, 1);
        mpSurface->Fill(gAppPalette.Get(ZGUI::kRoleSurfaceRaised), &r);
        return true;
    }

private:
    void Done(int64_t nPicked)      // the owner deletes this when it gets it
    {
        gMessageSystem.Post(ZMessage("drop_list_done", mpOwner, "picked", nPicked));
    }

    ZWinDropDown*   mpOwner;
    int64_t         mnCurrent;      // the row marked, which isn't the choice until it is picked
};


ZWinDropDown::ZWinDropDown(int64_t* pnSelected) : mnMaxRows(12), mpnSelected(pnSelected), mpList(nullptr)
{
    ZASSERT(mpnSelected);
    mbAcceptsCursorMessages = true;
    mbAcceptsFocus = true;
    mIdleSleepMS = 10000;
}

void ZWinDropDown::ComputeLooks()
{
    if (!mbStyleFromOwner)
        mStyle = DefaultStyle();
    ZWin::ComputeLooks();
}

bool ZWinDropDown::Shutdown()
{
    const bool bResult = ZWin::Shutdown();
    Close();        // after our thread has ended, so it can't open another
    return bResult;
}

void ZWinDropDown::SetItems(const tListItems& items)
{
    {
        const lock_guard<mutex> lock(mItemsMutex);
        mItems = items;
    }
    Invalidate();
}

void ZWinDropDown::Select(int64_t nItem)
{
    if (nItem < 0 || nItem == *mpnSelected)
        return;

    *mpnSelected = nItem;
    Invalidate();
    if (!msOnChangeMessage.empty())
        gMessageSystem.Post(msOnChangeMessage);
}

void ZWinDropDown::Open()
{
    if (mpList)
        return;

    tListItems items;
    {
        const lock_guard<mutex> lock(mItemsMutex);
        items = mItems;
    }
    if (items.empty())
        return;

    ZWin* pTop = GetTopWindow();
    const ZRect rTop(0, 0, pTop->GetArea().Width(), pTop->GetArea().Height());
    const ZRect rField(LocalToAbs(mAreaLocal));

    ZWinDropList* pList = new ZWinDropList(this, *mpnSelected);
    pList->SetStyle(mStyle);

    // Below the field, unless there is more room above it. A whole number of rows, and as wide as the
    // longest item needs.
    const int64_t nBelow = rTop.bottom - rField.bottom, nAbove = rField.top - rTop.top;
    int64_t nRows = min<int64_t>(items.size(), mnMaxRows);
    const bool bUp = pList->HeightFor(nRows) > nBelow && nAbove > nBelow;
    while (nRows > 1 && pList->HeightFor(nRows) > (bUp ? nAbove : nBelow))
        nRows--;
    const int64_t nHeight = pList->HeightFor(nRows);

    int64_t nWidth = 0;
    for (const ZListItem& item : items)
        nWidth = max(nWidth, mStyle.Font()->StringWidth(item.sText));
    nWidth = min(rTop.Width(), max(rField.Width(), nWidth + pList->RowHeight() * 2));
    const int64_t nLeft = max(rTop.left, min(rField.left, rTop.right - nWidth));
    const int64_t nTop = bUp ? rField.top - nHeight : rField.bottom;

    pList->SetArea(ZRect(nLeft, nTop, nLeft + nWidth, nTop + nHeight));
    pList->SetItems(items);
    mpList = pList;
    pTop->ChildAdd(pList, false);
    pList->SetCapture();
    pList->SetFocus();
    pList->SetVisible();
    Invalidate();
}

void ZWinDropDown::Close()
{
    if (!mpList)
        return;

    GetTopWindow()->ChildDelete(mpList);
    mpList = nullptr;
    Invalidate();
}

bool ZWinDropDown::HandleMessage(const ZMessage& message)
{
    if (message.GetType() == "drop_list_done")
    {
        if (mpList)     // a second one can be on its way when the first closes it
        {
            Close();
            SetFocus();
            Select(SH::ToInt(message.GetParam("picked")));
        }
        return true;
    }
    return ZWin::HandleMessage(message);
}

bool ZWinDropDown::OnMouseDownL(int64_t, int64_t)
{
    Open();
    return true;
}

bool ZWinDropDown::OnMouseIn()
{
    Invalidate();
    return ZWin::OnMouseIn();
}

bool ZWinDropDown::OnMouseOut()
{
    Invalidate();
    return ZWin::OnMouseOut();
}

bool ZWinDropDown::OnKeyDown(uint32_t key)
{
    int64_t nLast;
    {
        const lock_guard<mutex> lock(mItemsMutex);
        nLast = (int64_t)mItems.size() - 1;
    }

    if (key == VK_UP)
        Select(max<int64_t>(0, *mpnSelected - 1));
    else if (key == VK_DOWN)
        Select(min(nLast, *mpnSelected + 1));
    else if (key == VK_RETURN || key == VK_SPACE)
        Open();
    else
        return ZWin::OnKeyDown(key);
    return true;
}

bool ZWinDropDown::Paint()
{
    if (!PrePaintCheck())
        return false;

    const lock_guard<recursive_mutex> surfaceLock(mpSurface->GetMutex());
    if (!PaintFromParent())
        return true;            // the parent is mid-paint; it invalidates us when it is done

    const int64_t h = mAreaLocal.Height();
    const int64_t nRadius = min<int64_t>(ZGUI::CornerRadius(), h / 4);
    ZGUI::PaintSurface(mpSurface.get(), mAreaLocal, ZGUI::kSurfaceKey, nRadius);
    if (mpList || gInput.mouseOverWin == this)
        mpSurface->FillRounded(mAreaLocal, (gAppPalette.Get(ZGUI::kRoleText) & 0xffffff) | 0x14000000, nRadius);

    // The triangle
    const double fW = max(6.0, h * 0.28), fH = fW * 0.55;
    const double fMidX = mAreaLocal.right - h * 0.5, fTop = (h - fH) / 2;
    const ZRect rTriangle((int64_t)(fMidX - fW / 2), (int64_t)fTop, (int64_t)ceil(fMidX + fW / 2), (int64_t)ceil(fTop + fH));
    mpSurface->FillShape(rTriangle, 0xff000000 | gAppPalette.Get(ZGUI::kRoleTextSubtle), [&](double x, double y)
    {
        return y >= fTop && y <= fTop + fH && fabs(x - fMidX) <= (fW / 2) * (fTop + fH - y) / fH;
    });

    ZListItem item;
    {
        const lock_guard<mutex> lock(mItemsMutex);
        if (*mpnSelected >= 0 && *mpnSelected < (int64_t)mItems.size())
            item = mItems[*mpnSelected];
    }
    DrawItem(mpSurface.get(), item, ZRect(max<int64_t>(4, h / 4), 0, mAreaLocal.right - h, h), mStyle, mAreaLocal);
    return ZWin::Paint();
}
