#include "ZWinMenu.h"
#include "ZDockSkin.h"
#include "ZFont.h"
#include "ZGraphicSystem.h"
#include "ZInput.h"
#include "ZMainWin.h"
#include "ZMessageSystem.h"
#include "ZTimer.h"
#include <algorithm>
#include <atomic>
#include <cmath>

using namespace std;
namespace D = ZGUI::Dock;

namespace
{
    // The open menu. One closing (its kill_child still queued) no longer counts, so a menu can
    // open another; each has its own name so that kill_child takes the right one.
    std::atomic<ZWinMenu*> gpOpenMenu{ nullptr };
    std::atomic<int64_t> gnMenuSerial{ 0 };

    const int64_t kFlyoutOpenMS = 180;      // the pointer crossing a row isn't asking for its flyout
    const int64_t kFlyoutLeaveMS = 350;     // and on its way over to an open one it crosses others
}

// A menu's rows, or a flyout's: laid out once, painted by its window and hit tested by the menu's.
struct ZWinMenu::MenuColumn
{
    std::vector<Item>       items;
    ZRect                   rAbs;
    int64_t                 nPct = 100;     // of a row's height: less where the monitor is too short for them all
    std::atomic<int64_t>    nHover{ -1 };
    std::atomic<int64_t>    nOpen{ -1 };    // the row whose flyout is up

    bool Heading(int64_t nRow) const { return items[nRow].bHeading; }
    bool HasFlyout(int64_t nRow) const { return Picks(nRow) && !items[nRow].sub.empty(); }

    int64_t RowHeight(int64_t nRow) const
    {
        const int64_t t = D::TextPx(ZGUI::kTextBody);
        if (nRow < 0 || nRow >= (int64_t)items.size())
            return 0;
        if (Heading(nRow))
            return t * 16 / 10 * nPct / 100;
        if (items[nRow].sText.empty())
            return t * 7 / 10 * nPct / 100;
        return (D::Studio() ? t * 21 / 10 : t * 18 / 10) * nPct / 100;
    }

    int64_t RowTop(int64_t nRow) const
    {
        const D::Metrics m(D::Measure());
        int64_t y = m.nPad / 2 + 1;
        for (int64_t i = 0; i < nRow; i++)
            y += RowHeight(i);
        return y;
    }

    bool Picks(int64_t nRow) const
    {
        return nRow >= 0 && nRow < (int64_t)items.size() && !items[nRow].sText.empty() && !items[nRow].bHeading && items[nRow].bEnabled;
    }

    int64_t RowAt(int64_t y) const
    {
        for (int64_t i = 0; i < (int64_t)items.size(); i++)
        {
            const int64_t nTop = RowTop(i);
            if (y >= nTop && y < nTop + RowHeight(i))
                return Picks(i) ? i : -1;
        }
        return -1;
    }

    // The next row down (or up) from n that can be picked, round the end.
    int64_t Step(int64_t n, int64_t nStep) const
    {
        const int64_t nCount = (int64_t)items.size();
        if (n < 0 && nStep < 0)
            n = 0;
        for (int64_t nTries = 0; nTries < nCount; nTries++)
        {
            n = (n + nStep + nCount) % nCount;
            if (Picks(n))
                return n;
        }
        return -1;
    }

    // The widest a name and a place are drawn: a path can be any length.
    static int64_t MaxPlaceW(const D::Metrics& m, bool bPlace) { return m.nText * (bPlace ? 20 : 18); }

    // Sizes rAbs, for a monitor that tall.
    void Measure(int64_t nScreenH)
    {
        const D::Metrics m(D::Measure());
        int64_t nTextW = 0, nKeyW = 0;
        bool bPlaces = false;
        for (const Item& item : items)
        {
            int64_t w = D::TextW(item.sText, ZGUI::kTextBody);
            int64_t wKey = item.sKey.empty() ? 0 : D::TextW(item.sKey, ZGUI::kTextCaption);
            if (!item.sIcon.empty())
            {
                bPlaces |= wKey > 0;
                w = std::min(w, MaxPlaceW(m, false));
                wKey = std::min(wKey, MaxPlaceW(m, true));
            }
            if (!item.sub.empty())
                wKey = std::max(wKey, m.nIcon);
            nTextW = std::max(nTextW, w);
            nKeyW = std::max(nKeyW, wKey);
        }
        const int64_t nW = m.nPad + m.nIcon + m.nPad * 6 / 10 + nTextW + (nKeyW ? m.nPad * (bPlaces ? 6 : 3) + nKeyW : m.nPad) + m.nPad;

        auto Height = [&]() { return RowTop((int64_t)items.size()) + m.nPad / 2 + 1; };
        nPct = 100;
        while (nPct > 60 && Height() > nScreenH)
            nPct -= 2;
        rAbs.Set(0, 0, std::max<int64_t>(nW, m.nText * 12), Height());
    }

    void Paint(ZBuffer* pDst, const ZRect& r) const
    {
        PaintGround(pDst, r);
        PaintRows(pDst, r);
    }

    static void PaintGround(ZBuffer* pDst, const ZRect& r)
    {
        const D::Colors c(D::Palette());
        const D::Metrics m(D::Measure());
        const bool bStudio = D::Studio();

        D::FillRect(pDst, r, bStudio ? c.border : c.panel);
        if (bStudio)
        {
            ZRect rIn(r);
            rIn.Deflate(1, 1);
            pDst->FillRounded(rIn, c.panel, std::max<int64_t>(1, m.nRadius - 1));
        }
        else
        {
            D::Outline(pDst, r, c.border);
        }
    }

    void PaintRows(ZBuffer* pDst, const ZRect& r) const
    {
        const D::Colors c(D::Palette());
        const D::Metrics m(D::Measure());

        // With none under the pointer, the row whose flyout it is in, or on its way to.
        const int64_t nUnder = nHover;
        const int64_t nHot = nUnder >= 0 ? nUnder : nOpen.load();
        const int64_t nInset = m.nPad / 3 + 1;
        for (int64_t i = 0; i < (int64_t)items.size(); i++)
        {
            const Item& item = items[i];
            const int64_t nTop = r.top + RowTop(i);
            const ZRect rRow(r.left + nInset, nTop, r.right - nInset, nTop + RowHeight(i));
            if (Heading(i))
            {
                D::DrawLabel(pDst, item.sText, ZRect(rRow.left + m.nPad * 6 / 10, rRow.top, rRow.right, rRow.bottom), ZGUI::kTextCaption, c.dim, ZGUI::LC);
                continue;
            }
            if (item.sText.empty())
            {
                D::Hairline(pDst, rRow.left + m.nPad / 2, rRow.top + rRow.Height() / 2, rRow.right - m.nPad / 2, rRow.top + rRow.Height() / 2, c.border);
                continue;
            }

            const bool bHot = i == nHot;
            if (bHot)
                D::Selected(pDst, rRow);

            const uint32_t nInk = !item.bEnabled ? c.faint : (bHot ? c.selectText : c.text);
            int64_t x = rRow.left + m.nPad * 6 / 10;
            const ZRect rIcon(x, rRow.top, x + m.nIcon, rRow.bottom);
            if (item.bChecked)
                D::DrawIcon(pDst, "check", rIcon, bHot ? c.selectText : c.accent, m.nIcon * 85 / 100);
            else if (!item.sIcon.empty())
                D::DrawIcon(pDst, item.sIcon, rIcon, bHot ? c.selectText : c.dim, m.nIcon * 85 / 100);
            x += m.nIcon + m.nPad * 6 / 10;

            int64_t xr = rRow.right - m.nPad * 6 / 10;
            if (!item.sub.empty())
            {
                D::DrawIcon(pDst, "chev_r", ZRect(xr - m.nIcon, rRow.top, xr, rRow.bottom), !item.bEnabled ? c.faint : (bHot ? c.selectText : c.dim), m.nIcon * 85 / 100);
                xr -= m.nIcon + m.nPad;
            }
            if (!item.sKey.empty())
            {
                const string sKey(item.sIcon.empty() ? item.sKey : D::FitMiddle(item.sKey, ZGUI::kTextCaption, 100, MaxPlaceW(m, true)));
                const int64_t w = D::TextW(sKey, ZGUI::kTextCaption);
                D::DrawLabel(pDst, sKey, ZRect(xr - w, rRow.top, xr, rRow.bottom), ZGUI::kTextCaption, item.bEnabled ? c.dim : c.faint, ZGUI::RC);
                xr -= w + m.nPad;
            }
            D::DrawLabel(pDst, item.sText, ZRect(x, rRow.top, xr, rRow.bottom), ZGUI::kTextBody, nInk, ZGUI::LC);
        }
    }
};

class ZWinMenu::FlyoutWin : public ZWin
{
public:
    FlyoutWin(const std::shared_ptr<MenuColumn>& pColumn) : mpColumn(pColumn)
    {
        msWinName = "menu_" + std::to_string(++gnMenuSerial);
        mbAcceptsCursorMessages = false;
        mbAcceptsFocus = false;
        mIdleSleepMS = 16;
        SetDropShadow();
    }

    bool Process() override
    {
        if (mpColumn->nHover.load() == mnPainted && mpColumn->nOpen.load() == mnPaintedOpen)
            return false;
        Invalidate();
        return true;
    }

    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;
        const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());
        mnPainted = mpColumn->nHover;
        mnPaintedOpen = mpColumn->nOpen;
        SetCornerRadius(D::FloatingRadius());
        mpColumn->Paint(mpSurface.get(), mAreaLocal);
        return ZWin::Paint();
    }

private:
    std::shared_ptr<MenuColumn> mpColumn;
    int64_t     mnPainted = -1;
    int64_t     mnPaintedOpen = -1;
};

ZWinMenu::ZWinMenu()
{
    msWinName = "menu_" + std::to_string(++gnMenuSerial);
    mbAcceptsCursorMessages = true;
    mbAcceptsFocus = true;
    mIdleSleepMS = 16;
    SetDropShadow();
}

ZWinMenu::~ZWinMenu()
{
    ZWinMenu* pSelf = this;
    gpOpenMenu.compare_exchange_strong(pSelf, nullptr);
}

bool ZWinMenu::Up()
{
    return gpOpenMenu.load() != nullptr;
}

void ZWinMenu::Show(const std::vector<Item>& items, const ZRect& rAnchorAbs, const tBar& bar, int64_t nBarIndex, bool bBeside)
{
    if (!gpMainWin || items.empty() || Up())
        return;

    ZWinMenu* pMenu = new ZWinMenu();
    pMenu->mpColumn = std::make_shared<MenuColumn>();
    pMenu->mpColumn->items = items;
    pMenu->mBar = bar;
    pMenu->mnBarIndex = nBarIndex;

    const ZRect rMain(ZScreens::AreaAt(rAnchorAbs.left, rAnchorAbs.top));    // the monitor it was opened on
    // One with flyouts can be long: it goes beside what opened it, not over it.
    const bool bLong = std::any_of(items.begin(), items.end(), [](const Item& item) { return !item.sub.empty(); });
    pMenu->mpColumn->Measure(bLong && !bBeside ? std::max(rMain.bottom - rAnchorAbs.bottom - 2, rAnchorAbs.top - 2 - rMain.top) : rMain.Height());
    pMenu->mrAnchor = rAnchorAbs;
    ZRect r(pMenu->mpColumn->rAbs);
    if (bBeside)
        r.Offset(rAnchorAbs.right + 2, std::min(rAnchorAbs.top - pMenu->mpColumn->RowTop(0), rMain.bottom - r.Height()));
    else
        r.Offset(rAnchorAbs.left, rAnchorAbs.bottom + 2);
    if (r.right > rMain.right)
        r.Offset(rMain.right - r.right - 2, 0);
    if (r.bottom > rMain.bottom)
        r.Offset(0, rAnchorAbs.top - 2 - r.bottom);
    r.Offset(std::max<int64_t>(0, rMain.left - r.left), std::max<int64_t>(0, rMain.top - r.top));

    pMenu->mpColumn->rAbs = r;
    pMenu->SetArea(r);
    gpOpenMenu = pMenu;
    gpMainWin->ChildAdd(pMenu);
}

void ZWinMenu::ShowSidecar(const std::vector<Item>& items, const ZRect& rPanelAbs, const tBar& rows, int64_t nRow, eSide side)
{
    if (!gpMainWin || items.empty() || Up() || nRow < 0 || nRow >= (int64_t)rows.size())
        return;

    ZWinMenu* pMenu = new ZWinMenu();
    pMenu->SetDropShadow(0, ZPoint(), 0);       // part of the panel, not over it
    pMenu->mpColumn = std::make_shared<MenuColumn>();
    pMenu->mpColumn->items = items;
    pMenu->mBar = rows;
    pMenu->mnBarIndex = nRow;
    pMenu->mrAnchor = rows[nRow].rAbs;

    const ZRect rMain(ZScreens::AreaAt(rPanelAbs.left, rPanelAbs.top));
    pMenu->mpColumn->Measure(rMain.Height());
    ZRect r(pMenu->mpColumn->rAbs);
    const int64_t w = r.Width(), h = r.Height();

    if (side == kRight && rPanelAbs.right + w > rMain.right && rPanelAbs.left - w >= rMain.left)
        side = kLeft;
    else if (side == kLeft && rPanelAbs.left - w < rMain.left && rPanelAbs.right + w <= rMain.right)
        side = kRight;
    else if (side == kBottom && rPanelAbs.bottom + h > rMain.bottom && rPanelAbs.top - h >= rMain.top)
        side = kTop;
    else if (side == kTop && rPanelAbs.top - h < rMain.top && rPanelAbs.bottom + h <= rMain.bottom)
        side = kBottom;

    // Along the panel's side, level with its row (or under the row's end, where the value is), and between
    // the panel's own corners while it fits there. A cove goes where there's the room for one.
    std::unique_ptr<Sidecar> pSide(std::make_unique<Sidecar>());
    pSide->rPanel = rPanelAbs;
    pSide->side = side;
    pSide->nRadius = D::FloatingRadius();
    const bool bBeside = side == kRight || side == kLeft;
    const int64_t nPanelStart = bBeside ? rPanelAbs.top : rPanelAbs.left, nPanelEnd = bBeside ? rPanelAbs.bottom : rPanelAbs.right;
    const int64_t nScreenStart = bBeside ? rMain.top : rMain.left, nScreenEnd = bBeside ? rMain.bottom : rMain.right;
    const int64_t nLength = bBeside ? h : w;
    const int64_t nCove = pSide->nRadius * 2, nKeep = pSide->nRadius + nCove;
    int64_t nAt = bBeside ? pMenu->mrAnchor.top - pMenu->mpColumn->RowTop(0) : pMenu->mrAnchor.right - w;
    nAt = std::max(std::min(nAt, nPanelEnd - nKeep - nLength), nPanelStart + nKeep);
    nAt = std::max(std::min(nAt, nScreenEnd - nLength), nScreenStart);
    pSide->nStart = nAt - nPanelStart >= nKeep ? nCove : 0;
    pSide->nEnd = nPanelEnd - nAt - nLength >= nKeep ? nCove : 0;

    // The window is over the panel's hairline, which the opening takes away, and as long as the coves.
    ZRect rWindow;
    if (bBeside)
    {
        r.Offset(side == kRight ? rPanelAbs.right : rPanelAbs.left - w, nAt);
        rWindow.Set(r.left - (side == kRight ? 1 : 0), r.top - pSide->nStart, r.right + (side == kLeft ? 1 : 0), r.bottom + pSide->nEnd);
    }
    else
    {
        r.Offset(nAt, side == kBottom ? rPanelAbs.bottom : rPanelAbs.top - h);
        rWindow.Set(r.left - pSide->nStart, r.top - (side == kBottom ? 1 : 0), r.right + pSide->nEnd, r.bottom + (side == kTop ? 1 : 0));
    }

    // Behind shows through beside the coves and at the corners.
    if (pSide->nRadius > 0)
    {
        const int64_t n = pSide->nRadius, wAll = rWindow.Width(), hAll = rWindow.Height();
        const ZRect rBody(r.OffsetRect(ZPoint(-rWindow.left, -rWindow.top)));
        std::vector<ZRect> areas;
        if (bBeside)
        {
            const int64_t x = side == kRight ? wAll - n : 0;
            areas = { ZRect(0, 0, wAll, rBody.top), ZRect(0, rBody.bottom, wAll, hAll), ZRect(x, rBody.top, x + n, rBody.top + n), ZRect(x, rBody.bottom - n, x + n, rBody.bottom) };
        }
        else
        {
            const int64_t y = side == kBottom ? hAll - n : 0;
            areas = { ZRect(0, 0, rBody.left, hAll), ZRect(rBody.right, 0, wAll, hAll), ZRect(rBody.left, y, rBody.left + n, y + n), ZRect(rBody.right - n, y, rBody.right, y + n) };
        }
        areas.erase(std::remove_if(areas.begin(), areas.end(), [](const ZRect& rArea) { return rArea.Width() <= 0 || rArea.Height() <= 0; }), areas.end());
        pMenu->SetSeeThrough(areas);
    }

    pMenu->mpColumn->rAbs = r;
    pMenu->mpSidecar = std::move(pSide);
    pMenu->SetArea(rWindow);
    gpOpenMenu = pMenu;
    gpMainWin->ChildAdd(pMenu);
}

bool ZWinMenu::Init()
{
    if (!ZWin::Init())
        return false;
    gInput.ShowTooltip("");     // the tip of the button that opened it would sit over the first row
    const string sFocus = gInput.FocusWinName();
    if (!sFocus.empty() && gInput.keyboardFocusWin != this)
        msPrevFocusWin = sFocus;
    SetCapture();
    SetFocus();
    Invalidate();
    return true;
}

bool ZWinMenu::Process()
{
    if (mnFlyoutAtMS == 0 || mbClosing || gTimer.GetMSSinceEpoch() < mnFlyoutAtMS)
        return false;
    mnFlyoutAtMS = 0;
    if (mnHoverLevel < 0 || mnHoverLevel > (int64_t)mFlyouts.size())
        return true;
    const int64_t nRow = Column(mnHoverLevel).nHover;
    if (Column(mnHoverLevel).HasFlyout(nRow))
        OpenFlyout(mnHoverLevel, nRow, false);
    else
        CloseFlyouts(mnHoverLevel);
    return true;
}

bool ZWinMenu::Paint()
{
    if (!PrePaintCheck())
        return false;

    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());
    if (mpSidecar)
    {
        PaintSidecar(mpSurface.get());
        return ZWin::Paint();
    }
    SetCornerRadius(D::FloatingRadius());
    mpColumn->Paint(mpSurface.get(), mAreaLocal);
    return ZWin::Paint();
}

// Every pixel from its distance to the outline of the panel and the sidecar together. Where the two meet
// that is an arc, a cove, which starts along the one and ends along the other. The line is in the accent
// for as far as the sidecar goes, and the panel's own from there.
void ZWinMenu::PaintSidecar(ZBuffer* pDst)
{
    const D::Colors c(D::Palette());
    const Sidecar& s = *mpSidecar;
    const ZRect& rBody = mpColumn->rAbs;
    const bool bBeside = s.side == kRight || s.side == kLeft;

    auto Box = [](double x, double y, double l, double t, double r, double b, double fRadius)
    {
        const double dx = fabs(x - (l + r) / 2) - (r - l) / 2 + fRadius, dy = fabs(y - (t + b) / 2) - (b - t) / 2 + fRadius;
        return std::min(std::max(dx, dy), 0.0) + hypot(std::max(dx, 0.0), std::max(dy, 0.0)) - fRadius;
    };

    ZRect rInside(rBody);
    rInside.Deflate(s.nRadius + 1, s.nRadius + 1);
    const double fMiddle = bBeside ? (rBody.top + rBody.bottom) / 2.0 : (rBody.left + rBody.right) / 2.0;
    const double fPanelStart = (double)(bBeside ? s.rPanel.top : s.rPanel.left) + s.nRadius, fPanelEnd = (double)(bBeside ? s.rPanel.bottom : s.rPanel.right) - s.nRadius;
    for (int64_t j = 0; j < mAreaLocal.Height(); j++)
    {
        for (int64_t i = 0; i < mAreaLocal.Width(); i++)
        {
            const int64_t xAbs = mAreaAbsolute.left + i, yAbs = mAreaAbsolute.top + j;
            if (rInside.PtInRect(xAbs, yAbs))
            {
                pDst->SetPixel(i, j, c.panel);
                continue;
            }

            // The sidecar runs on into the panel, but for a part of it that is past the panel's end.
            const double x = xAbs + 0.5, y = yAbs + 0.5, fAlong = bBeside ? y : x;
            const double fInto = fAlong > fPanelStart && fAlong < fPanelEnd ? 100.0 : 1.0;
            const double fBody = Box(x, y, rBody.left - (s.side == kRight ? fInto : 0), rBody.top - (s.side == kBottom ? fInto : 0),
                rBody.right + (s.side == kLeft ? fInto : 0), rBody.bottom + (s.side == kTop ? fInto : 0), (double)s.nRadius);
            const double fPanel = Box(x, y, (double)s.rPanel.left, (double)s.rPanel.top, (double)s.rPanel.right, (double)s.rPanel.bottom, (double)s.nRadius);
            const double fCove = (double)(fAlong < fMiddle ? s.nStart : s.nEnd);
            const double fOut = std::max(fCove, std::min(fBody, fPanel)) - hypot(std::max(fCove - fBody, 0.0), std::max(fCove - fPanel, 0.0));

            const double fShape = std::clamp(0.5 - fOut, 0.0, 1.0), fFill = std::clamp(-0.5 - fOut, 0.0, 1.0);
            const uint32_t nCol = fFill >= 1.0 ? c.panel : COL::AlphaBlend_Col2Alpha(c.panel, c.accent, (uint32_t)(fFill * 255.0 + 0.5));
            pDst->SetPixel(i, j, (nCol & 0x00ffffff) | ((uint32_t)(fShape * 255.0 + 0.5) << 24));
        }
    }
    mpColumn->PaintRows(pDst, rBody.OffsetRect(ZPoint(-mAreaAbsolute.left, -mAreaAbsolute.top)));
}

ZWinMenu::MenuColumn& ZWinMenu::Column(int64_t nLevel)
{
    return nLevel == 0 ? *mpColumn : *mFlyouts[nLevel - 1].pColumn;
}

// Lights that row, and no other but those with a flyout open. A flyout's window sees to itself.
void ZWinMenu::Hover(int64_t nLevel, int64_t nRow)
{
    mnHoverLevel = nLevel;
    for (int64_t i = 0; i <= (int64_t)mFlyouts.size(); i++)
        Column(i).nHover = i == nLevel ? nRow : -1;
    Invalidate();
}

// Beside its row, over the menu's edge a little: to the right, or the left where only that has the room.
// With room on neither it is at the right edge, over the ends of the menu's rows and not their names.
void ZWinMenu::OpenFlyout(int64_t nLevel, int64_t nRow, bool bEnter)
{
    mnFlyoutAtMS = 0;
    if (mbClosing || !Column(nLevel).HasFlyout(nRow))
        return;

    if (Column(nLevel).nOpen != nRow)
    {
        CloseFlyouts(nLevel);
        MenuColumn& from = Column(nLevel);
        std::shared_ptr<MenuColumn> pColumn(std::make_shared<MenuColumn>());
        pColumn->items = from.items[nRow].sub;

        const ZRect& rMenu = from.rAbs;
        const ZRect rMain(ZScreens::AreaAt(rMenu.left, rMenu.top));
        pColumn->Measure(rMain.Height());
        const int64_t nLap = D::Measure().nPad / 3;
        ZRect r(pColumn->rAbs);
        r.Offset(rMenu.right - nLap, rMenu.top + from.RowTop(nRow) - pColumn->RowTop(0));
        if (r.right > rMain.right)
        {
            if (rMenu.left + nLap - r.Width() >= rMain.left)
                r.Offset(rMenu.left + nLap - r.right, 0);
            else
                r.Offset(rMain.right - r.right, 0);
        }
        r.Offset(std::max<int64_t>(0, rMain.left - r.left), std::min<int64_t>(0, rMain.bottom - r.bottom));
        r.Offset(0, std::max<int64_t>(0, rMain.top - r.top));
        pColumn->rAbs = r;

        FlyoutWin* pWin = new FlyoutWin(pColumn);
        pWin->SetArea(r);
        from.nOpen = nRow;
        mFlyouts.push_back({ pColumn, pWin->GetTargetName() });
        gpMainWin->ChildAdd(pWin);
    }
    if (bEnter)
        Hover(nLevel + 1, Column(nLevel + 1).Step(-1, 1));
    Invalidate();
}

// The one open from that level, and those open from it.
void ZWinMenu::CloseFlyouts(int64_t nLevel)
{
    mnFlyoutAtMS = 0;
    while ((int64_t)mFlyouts.size() > nLevel)
    {
        gMessageSystem.Post(ZMessage("kill_child", "name", mFlyouts.back().sWin));
        mFlyouts.pop_back();
    }
    Column(nLevel).nOpen = -1;
    Invalidate();
}

// The last one opened is on top.
int64_t ZWinMenu::LevelAt(int64_t x, int64_t y, int64_t& nRow)
{
    LocalToAbs(x, y);
    for (int64_t i = (int64_t)mFlyouts.size(); i >= 0; i--)
    {
        const MenuColumn& column = Column(i);
        if (column.rAbs.PtInRect(x, y))
        {
            nRow = column.RowAt(y - column.rAbs.top);
            return i;
        }
    }
    nRow = -1;
    return -1;
}

bool ZWinMenu::OnMouseMove(int64_t x, int64_t y)
{
    if (mbClosing)
        return true;

    int64_t nRow = -1;
    const int64_t nLevel = LevelAt(x, y, nRow);

    // Along the bar to another title: its menu instead.
    if (!mpSidecar && !mBar.empty() && nLevel < 0)
    {
        ZRect rAbs(x, y, x + 1, y + 1);
        rAbs = LocalToAbs(rAbs);
        for (int64_t i = 0; i < (int64_t)mBar.size(); i++)
        {
            if (i != mnBarIndex && mBar[i].rAbs.PtInRect(rAbs.left, rAbs.top))
            {
                SwitchTo(i);
                return true;
            }
        }
    }

    if (nLevel == mnHoverLevel && (nLevel < 0 || nRow == Column(nLevel).nHover))
        return true;
    Hover(nLevel, nRow);

    // Left where it is by the pointer passing over nothing, or coming back to its row.
    if (nRow < 0 || nRow == Column(nLevel).nOpen)
        mnFlyoutAtMS = 0;
    else if (Column(nLevel).nOpen >= 0)
        mnFlyoutAtMS = gTimer.GetMSSinceEpoch() + kFlyoutLeaveMS;
    else
        mnFlyoutAtMS = Column(nLevel).HasFlyout(nRow) ? gTimer.GetMSSinceEpoch() + kFlyoutOpenMS : 0;
    return true;
}

bool ZWinMenu::OnMouseDownL(int64_t x, int64_t y)
{
    int64_t nRow = -1;
    if (LevelAt(x, y, nRow) < 0)
    {
        // Another row of the panel: its choices instead.
        if (mpSidecar)
        {
            int64_t xAbs = x, yAbs = y;
            LocalToAbs(xAbs, yAbs);
            for (int64_t i = 0; i < (int64_t)mBar.size(); i++)
            {
                if (i != mnBarIndex && mBar[i].rAbs.PtInRect(xAbs, yAbs))
                {
                    SwitchTo(i);
                    return true;
                }
            }
        }
        Close();
        return true;
    }
    mbPressed = true;
    return true;
}

bool ZWinMenu::OnMouseUpL(int64_t x, int64_t y)
{
    if (mbClosing)
        return true;

    int64_t nRow = -1;
    const int64_t nLevel = LevelAt(x, y, nRow);
    if (nLevel < 0)
        return true;

    // The release of the click that opened the menu is not a pick, also where the menu had no room but over it.
    int64_t xAbs = x, yAbs = y;
    LocalToAbs(xAbs, yAbs);
    if (nLevel == 0 && !mbPressed && mrAnchor.PtInRect(xAbs, yAbs))
        return true;
    if (nRow < 0)
        return true;

    if (Column(nLevel).HasFlyout(nRow))
    {
        OpenFlyout(nLevel, nRow, false);
        return true;
    }

    Pick(Column(nLevel).items[nRow]);
    Close();
    return true;
}

void ZWinMenu::SwitchTo(int64_t nBarIndex)
{
    if (mbClosing || nBarIndex < 0 || nBarIndex >= (int64_t)mBar.size())
        return;
    const string sMessage(mBar[nBarIndex].sMessage);
    Close();
    gMessageSystem.Post(sMessage);
}

void ZWinMenu::Pick(const Item& item)
{
    if (!item.sMessage.empty())
        gMessageSystem.Post(item.sMessage);
}

bool ZWinMenu::OnKeyDown(uint32_t key)
{
    if (mbClosing)
        return true;

    // The keys go to the level with a row lit, else to the last with a flyout open.
    int64_t nLevel = (int64_t)mFlyouts.size();
    while (nLevel > 0 && Column(nLevel).nHover < 0 && Column(nLevel).nOpen < 0)
        nLevel--;
    const int64_t nHover = Column(nLevel).nHover;
    const int64_t nOpen = Column(nLevel).nOpen;
    const int64_t nRow = nHover >= 0 ? nHover : nOpen;

    // One flyout back, to the row it was opened from.
    auto Back = [&]()
    {
        const int64_t nTo = nOpen >= 0 ? nLevel : nLevel - 1;
        if (nTo < 0)
            return false;
        const int64_t nFrom = Column(nTo).nOpen;
        CloseFlyouts(nTo);
        Hover(nTo, nFrom);
        return true;
    };

    switch (key)
    {
    case VK_ESCAPE:
        if (!Back())
            Close();
        return true;
    case VK_LEFT:
    case VK_RIGHT:
        if (key == VK_LEFT && Back())
            return true;
        if (key == VK_RIGHT && Column(nLevel).HasFlyout(nRow))
        {
            OpenFlyout(nLevel, nRow, true);
            return true;
        }
        if (key == VK_RIGHT && nLevel > 0)
            return true;
        if (mpSidecar)
        {
            if (key == VK_LEFT)     // back into the panel
                Close();
            return true;
        }
        if (mBar.size() > 1 && mnBarIndex >= 0)
            SwitchTo((mnBarIndex + (key == VK_RIGHT ? 1 : -1) + (int64_t)mBar.size()) % (int64_t)mBar.size());
        return true;
    case VK_DOWN:
    case VK_UP:
        CloseFlyouts(nLevel);
        Hover(nLevel, Column(nLevel).Step(nRow, (key == VK_DOWN) ? 1 : -1));
        return true;
    case VK_RETURN:
        if (Column(nLevel).HasFlyout(nRow))
        {
            OpenFlyout(nLevel, nRow, true);
            return true;
        }
        if (nHover >= 0)
            Pick(Column(nLevel).items[nHover]);
        Close();
        return true;
    default:
        return true;
    }
}

void ZWinMenu::Close()
{
    if (mbClosing)
        return;
    mbClosing = true;
    CloseFlyouts(0);
    ReleaseCapture();

    // The keyboard goes back to whoever had it, else Tab, the arrows and the rest are sent to a
    // window that is about to be gone. Before the command is acted on, so one that wants the
    // focus elsewhere (a dialog) still takes it. And before the menu says it's down, so a text
    // box that opened it never sees the keyboard elsewhere with no menu up, and drops its selection.
    ZWin* pPrev = msPrevFocusWin.empty() ? nullptr : gpMainWin->GetChildWindowByWinNameRecursive(msPrevFocusWin);
    if (pPrev && pPrev != this)
        pPrev->SetFocus();
    else
        gpMainWin->SetFocus();

    ZWinMenu* pSelf = this;
    gpOpenMenu.compare_exchange_strong(pSelf, nullptr);

    gMessageSystem.Post(ZMessage("kill_child", "name", msWinName));
}
