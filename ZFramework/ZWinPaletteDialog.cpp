#pragma once

#include "ZWinPaletteDialog.h"
#include "Resources.h"
#include "ZMainWin.h"

using namespace std;

const string kPaletteDialogName("PaletteDialog");


namespace PaletteLayout
{
    const int64_t kHSVSideInM = 13;        // SV square's side and Hue/Alpha bars' height, in units of gM
    const int64_t kListWidthInM = 15;      // palette list card's ideal width, in units of gM

    inline int64_t RowFontScale() { return ZGUI::TextScalePoints(ZGUI::kTextBody); }

    // What ComputeAreas(), which lays the dialog out at the size it ended up, and
    // DefaultPaletteDialogArea(), which only has to know how big it wants to be, both go by. Nothing here
    // reads the dialog's current size, since one of the two runs before the dialog has one.
    struct ContentMetrics
    {
        int64_t nRowFontHeight;     // list rows, hex field and footer buttons
        int64_t nRowMin;            // one row of that text plus breathing room
        int64_t nHeaderHeight;      // the "COLORS" / "ADJUSTMENTS" heading row inside a card
        int64_t nCardPadding;       // card border to its contents
        int64_t nListInset;         // the list card's own, smaller inset
        int64_t nSchemeCell;        // one square in the scheme strip
        int64_t nHSVSide;           // SV square's side, and the Hue/Alpha bars' height
        int64_t nBarWidth;
        int64_t nBarGap;            // SV|Hue and Hue|Alpha
        int64_t nControlsGap;       // above the hex field
        int64_t nHexFieldHeight;
        int64_t nAdjustContentHeight;   // below the adjustments header: controls + gap + hex field
        int64_t nAdjustCardHeight;      // that, plus its header and padding: the card's natural height
        int64_t nAdjustCardWidth;
        int64_t nTitleHeight;
        int64_t nFooterHeight;
    };

    inline ContentMetrics Metrics()
    {
        const int64_t nSpaceXS = ZGUI::Space(ZGUI::kSpaceXS);
        const int64_t nSpaceSM = ZGUI::Space(ZGUI::kSpaceSM);
        const int64_t nSpaceMD = ZGUI::Space(ZGUI::kSpaceMD);
        const int64_t nSpaceLG = ZGUI::Space(ZGUI::kSpaceLG);

        ContentMetrics m;

        m.nRowFontHeight = ZGUI::TextHeight(ZGUI::kTextBody);
        m.nRowMin = m.nRowFontHeight + nSpaceSM * 2;
        m.nHeaderHeight = ZGUI::CardHeadingHeight();     // whatever DrawCardHeading will actually draw at

        // Between a card's contents and its rounded border. The controls are square, so this has to clear
        // the corner radius or their corners overhang the curve.
        m.nCardPadding = std::max<int64_t>(nSpaceLG, ZGUI::CardRadius() + nSpaceXS);

        // The list card's rows carry their own rounded highlight, so they only need to clear the difference
        // between the two radii.
        m.nListInset = std::max<int64_t>(nSpaceSM, ZGUI::CardRadius() - ZGUI::CornerRadius() + nSpaceXS);

        m.nSchemeCell = m.nHeaderHeight;    // square, matching the heading row it sits under

        m.nHSVSide = gM * kHSVSideInM;
        m.nBarWidth = gM;
        m.nBarGap = nSpaceLG;               // anything tighter reads as no gap at all
        m.nControlsGap = nSpaceMD;
        m.nHexFieldHeight = m.nRowFontHeight + nSpaceSM * 2 + 4;

        m.nAdjustContentHeight = m.nHSVSide + m.nControlsGap + m.nHexFieldHeight;
        m.nAdjustCardHeight = m.nHeaderHeight + m.nCardPadding + m.nAdjustContentHeight + m.nCardPadding;
        m.nAdjustCardWidth = m.nHSVSide + m.nBarGap + m.nBarWidth + m.nBarGap + m.nBarWidth + m.nCardPadding * 2;

        m.nTitleHeight = gDefaultTitleFont.Height() + nSpaceSM * 2;
        m.nFooterHeight = m.nRowFontHeight + nSpaceSM * 2 + nSpaceMD / 2;

        return m;
    }

}

namespace
{
    // This dialog's own chrome follows the app palette, whichever palette it is editing, so editing
    // gAppPalette repaints the dialog live as you drag.
    inline uint32_t Role(ZGUI::eColorRole r) { return gAppPalette.Get(r); }

    // The transparency checkerboard, shared by the alpha bar and the swatches. Cell size scales with gM.
    // Colors step toward contrast from Base so the pattern stays legible on a light theme as well as a dark
    // one.
    inline int64_t CheckerCell() { return std::max<int64_t>(3, gM / 8); }

    inline void CheckerColors(uint32_t& colA, uint32_t& colB)
    {
        const uint32_t nBase = Role(ZGUI::kRoleBase);
        colA = ZGUI::Shade(nBase, +5);
        colB = ZGUI::Shade(nBase, +3);
    }

    inline uint32_t CheckerAt(int64_t x, int64_t y, uint32_t colA, uint32_t colB)
    {
        const int64_t nCell = CheckerCell();
        return (((x / nCell) + (y / nCell)) & 1) ? colA : colB;
    }

    // Picker thumbs don't follow the theme: they sit on top of arbitrary user colors (the SV gradient, the
    // hue ramp), and a white fill inside a dark ring stays visible against all of them.
    const uint32_t kThumbRing = 0xff1a1a1a;
    const uint32_t kThumbFill = 0xffffffff;

    // How far a rounded outline sits outside the thing it rings: the SV square, the Hue and Alpha bars, and
    // the scheme strip's cells. Scheme cell spacing also has to clear twice this, or adjacent rings touch.
    const int64_t kControlOutlinePx = 2;

    // The radius a control's own fill has to be corner-masked to for that outline to survive.
    //
    // The outline is drawn on the control rect inflated by kControlOutlinePx, at CornerRadius(), so its
    // curve passes through the corners of the control rect itself. A plain rectangular fill would paint its
    // square corners over the border.
    inline int64_t ControlFillRadius() { return std::max<int64_t>(0, ZGUI::CornerRadius() - kControlOutlinePx); }

    inline int64_t SchemeCellGap() { return std::max<int64_t>(ZGUI::Space(ZGUI::kSpaceSM), kControlOutlinePx * 2 + 2); }

    // The scheme strip wraps: square cells laid left to right, on as many rows as ZGUI::GetSchemes() needs.
    inline int64_t SchemeCellStride(const PaletteLayout::ContentMetrics& m) { return m.nSchemeCell + SchemeCellGap(); }

    inline int64_t SchemeCellsPerRow(const PaletteLayout::ContentMetrics& m, int64_t nStripWidth)
    {
        // The last cell in a row needs no trailing gap, hence the +gap on the available width.
        return std::max<int64_t>(1, (nStripWidth + SchemeCellGap()) / SchemeCellStride(m));
    }

    inline int64_t SchemeStripHeight(const PaletteLayout::ContentMetrics& m, int64_t nStripWidth, size_t nSchemes)
    {
        if (nSchemes == 0)
            return 0;

        const int64_t nPerRow = SchemeCellsPerRow(m, nStripWidth);
        const int64_t nRows = ((int64_t)nSchemes + nPerRow - 1) / nPerRow;

        return nRows * m.nSchemeCell + (nRows - 1) * SchemeCellGap();
    }

    // What the list card needs for its own contents. The two cards share a bottom edge, so the taller of
    // this and nAdjustCardHeight is what the body wants.
    inline int64_t ListCardHeight(const PaletteLayout::ContentMetrics& m, size_t nColors, int64_t nListWidth, size_t nSchemes)
    {
        int64_t nHeight = m.nHeaderHeight + m.nListInset;
        if (nSchemes > 0)
            nHeight += SchemeStripHeight(m, nListWidth - m.nListInset * 2, nSchemes) + m.nListInset;

        return nHeight + (int64_t)nColors * m.nRowMin + m.nListInset;
    }
}

namespace
{
    // The two cards side by side: the taller one decides, at whatever width the list card gets.
    int64_t BodyHeight(const PaletteLayout::ContentMetrics& m, const ZGUI::tColorMap* pColorMap, int64_t nListWidth)
    {
        const size_t nColors = pColorMap ? pColorMap->size() : 0;
        const size_t nSchemes = (pColorMap && ZGUI::IsRoleOrdered(*pColorMap)) ? ZGUI::GetSchemes().size() : 0;
        return std::max<int64_t>(m.nAdjustCardHeight, ListCardHeight(m, nColors, nListWidth, nSchemes));
    }

    ZRect DefaultPaletteDialogArea(const ZRect& rMain, const ZGUI::tColorMap* pColorMap)
    {
        using namespace PaletteLayout;

        const ContentMetrics m = Metrics();
        const int64_t nSpaceXL = ZGUI::Space(ZGUI::kSpaceXL);   // outer margin and inter-block gap, as in ComputeAreas

        // The same stack ComputeAreas() builds, at its natural size: margin, title, body, footer, margin.
        // The list width is a preference, not a measurement: the list card takes whatever is left.
        const int64_t nListWidth = gM * kListWidthInM;
        const int64_t nBodyHeight = BodyHeight(m, pColorMap, nListWidth);

        int64_t nWantW = nSpaceXL * 2 + nListWidth + nSpaceXL + m.nAdjustCardWidth;
        int64_t nWantH = nSpaceXL * 2                       // top and bottom margins
                        + m.nTitleHeight + nSpaceXL         // title + gap
                        + nBodyHeight + nSpaceXL            // the cards + gap
                        + m.nFooterHeight;                  // OK/Cancel strip

        int64_t nAvailW = std::max<int64_t>(rMain.Width() - gM * 2, gM * 2);
        int64_t nAvailH = std::max<int64_t>(rMain.Height() - gM * 2, gM * 2);

        ZRect r(std::min<int64_t>(nWantW, nAvailW), std::min<int64_t>(nWantH, nAvailH));
        return ZGUI::Arrange(r, rMain, ZGUI::C);
    }
}

ZWinPaletteDialog::ZWinPaletteDialog()
{
    mpColorMap = nullptr;
    mbSelectingSV = false;
    mbSelectingH = false;
    mbSelectingA = false;
    mbResetArmed = false;
    mbAlphaLocked = false;
    mbEmbedded = false;
    mCurH = 0;
    mCurS = 0;
    mCurV = 0;
    mCurA = 255;
    msWinName = kPaletteDialogName;
    mbAcceptsCursorMessages = true;
    mbTransformable = true;
    mbAcceptsFocus = true;
    mpRGBEdit = nullptr;
    mpOkBtn = nullptr;
    mpCancelBtn = nullptr;
    mnSelectingColorIndex = 0;
    mnPaletteEntryHeight = 0;
    mnSchemeCellSize = 0;
    mnSchemeCellsPerRow = 0;
    mnHoverScheme = -1;
}

namespace
{
    // Small, sized to its own text by ComputeAreas() and not stretched to fill a row; shared by
    // Reset/Cancel/OK so the three match.
    ZWinBtn* MakeSmallButton(const std::string& sCaption, const ZMessage& msg)
    {
        ZWinBtn* pBtn = new ZWinBtn();
        pBtn->mCaption.sText = sCaption;
        pBtn->SetCaptionStyle(gStyleButton);
        pBtn->OwnCaptionStyle().fp.nScalePoints = PaletteLayout::RowFontScale();
        pBtn->OwnCaptionStyle().bgCol = 0;   // the button art paints the surface; an opaque caption bg would draw a box behind the text
        pBtn->msButtonMessage = msg;
        return pBtn;
    }
}

bool ZWinPaletteDialog::Init()
{
    mpRGBEdit = new ZWinTextEdit(&msRGBTextValue);
    mpRGBEdit->SetStyle(gStyleButton);
    mpRGBEdit->OwnStyle().fp.nScalePoints = PaletteLayout::RowFontScale();   // match the row/label text size, not a full button's
    ChildAdd(mpRGBEdit);

    // Reset is plain text (see mrResetArea/OnMouseDownL/OnMouseUpL below), not a ZWinBtn.

    // Not ZWinDialog's own OKButton/CancelButton behavior, which stretches them to fill the button row.
    // ZWinDialog::OnKeyDown handles VK_RETURN/VK_ESCAPE all the same, and these post the
    // "dlg_ok"/"dlg_cancel" messages ZWinDialog::HandleMessage listens for.
    if (!mbEmbedded)
    {
        mpCancelBtn = MakeSmallButton("Cancel", ZMessage("dlg_cancel", this));
        ChildAdd(mpCancelBtn);

        mpOkBtn = MakeSmallButton("OK", ZMessage("dlg_ok", this));
        ChildAdd(mpOkBtn);
    }

    ComputeAreas();


    SelectPaletteIndex(0);

    // Embedded, there is no dialog to be: ZWinDialog's Init would take the keyboard from the parent.
    return mbEmbedded ? ZWin::Init() : ZWinDialog::Init();
}

void ZWinPaletteDialog::ShowRecentColors(size_t nCount)
{
}

bool ZWinPaletteDialog::OnMouseDownL(int64_t x, int64_t y)
{
    if (mrSVArea.PtInRect(x, y))
    {
        SetCapture();
        mbSelectingSV = true;
        SelectSV(x-mrSVArea.left, y-mrSVArea.top);
        Invalidate();
        return false;
    }
    else if (mrHArea.PtInRect(x, y))
    {
        SetCapture();
        mbSelectingH = true;
        SelectH(y-mrHArea.top);
        Invalidate();
        return false;
    }
    else if (mrAArea.PtInRect(x, y))
    {
        // Shown either way (so it still reads as "this color's alpha"), but not draggable when locked.
        if (!mbAlphaLocked)
        {
            SetCapture();
            mbSelectingA = true;
            SelectA(y-mrAArea.top);
            Invalidate();
        }
        return false;
    }
    else if (mrSchemeArea.Height() > 0 && mrSchemeArea.PtInRect(x, y))
    {
        SelectScheme(x, y);
        return false;
    }
    else if (mrPaletteEntryArea.PtInRect(x, y))
    {
        SelectFromPalette(x, y);
        return false;
    }
    else if (mrResetArea.PtInRect(x, y))
    {
        SetCapture();
        mbResetArmed = true;
        Invalidate();
        return false;
    }

    return ZWinDialog::OnMouseDownL(x, y);
}

bool ZWinPaletteDialog::OnMouseUpL(int64_t x, int64_t y)
{
    if (AmCapturing())
    {
        ReleaseCapture();
        if (mbSelectingH || mbSelectingSV || mbSelectingA)
            Changed();
        mbSelectingH = false;
        mbSelectingSV = false;
        mbSelectingA = false;

        // Only if the release is still over the link: dragging off cancels, same as a button.
        if (mbResetArmed && mrResetArea.PtInRect(x, y))
            gMessageSystem.Post(ZMessage("reset_all_colors", this));
        mbResetArmed = false;
        Invalidate();

        return true;
    }
    return ZWinDialog::OnMouseUpL(x, y);
}

void ZWinPaletteDialog::SelectSV(int64_t x, int64_t y)
{
    if (x < 0)
        x = 0;
    else if (x > mrSVArea.Width())
        x = mrSVArea.Width();

    if (y < 0)
        y = 0;
    else if (y > mrSVArea.Height())
        y = mrSVArea.Height();

    // Not always square: see ComputeAreas.
    mCurS = (uint32_t)(x * 1023.0 / (double)mrSVArea.Width());
    mCurV = (uint32_t)(y * 1023.0 / (double)mrSVArea.Height());
    UpdatePalette();
    UpdateTextEdit();
}

void ZWinPaletteDialog::SelectH(int64_t y)
{
    if (y < 0)
        y = 0;
    else if (y > mrHArea.Height())
        y = mrHArea.Height();

    double fScalar = 1023.0 / (double)mrSVArea.Height();

    mCurH = (uint32_t)(y * fScalar);
    UpdatePalette();
    UpdateTextEdit();
}

void ZWinPaletteDialog::SelectA(int64_t y)
{
    if (y < 0)
        y = 0;
    else if (y > mrAArea.Height())
        y = mrAArea.Height();

    mCurA = (uint32_t)(y * 255.0 / (double)mrAArea.Height());
    UpdatePalette();
    UpdateTextEdit();
}

// The user is editing this color (dragging SV/Hue/Alpha). Not SetCurColor, which also syncs the picker to
// whatever row got selected: pinning a color there would override every entry the user merely clicked on.
void ZWinPaletteDialog::UpdatePalette()
{
    if (!mpColorMap)
        return;

    ZGUI::EditableColor& col = (*mpColorMap)[mnSelectingColorIndex];
    col.col = COL::AHSV_To_ARGB((uint8_t)mCurA, mCurH, mCurS, mCurV);
    col.overridden = true;      // hand-picked now; stop tracking whatever it derived from

    ZGUI::ResolveDerived(*mpColorMap);   // an authored color moving re-derives everything downstream
}

void ZWinPaletteDialog::UpdateTextEdit()
{
    ZGUI::EditableColor& col = (*mpColorMap)[mnSelectingColorIndex];

    string s = SH::ToHexString(col.col).substr(2);  // strip off 0X
    if (msRGBTextValue != s)
    {
        msRGBTextValue = s;
        if (mpRGBEdit)
            mpRGBEdit->Invalidate();
    }
}


ZRect ZWinPaletteDialog::EntryRect(int64_t nIndex) const
{
    return ZRect(mrPaletteEntryArea.left, mrPaletteEntryArea.top + nIndex * mnPaletteEntryHeight,
                 mrPaletteEntryArea.right, mrPaletteEntryArea.top + (nIndex + 1) * mnPaletteEntryHeight);
}

// The current-color box at the left end of a row: a square, inlaid within the row.
ZRect ZWinPaletteDialog::SwatchRect(int64_t nIndex) const
{
    ZRect r(EntryRect(nIndex));
    int64_t nSide = r.Height() - gSpacer * 2;
    return ZRect(r.left + gSpacer, r.top + gSpacer, r.left + gSpacer + nSide, r.bottom - gSpacer);
}

void ZWinPaletteDialog::SelectFromPalette(int64_t x, int64_t y)
{
    if (!mpColorMap)
        return;

    size_t nIndex = (y - mrPaletteEntryArea.top) / mnPaletteEntryHeight;
    if (nIndex >= mpColorMap->size())
        return;

    SelectPaletteIndex(nIndex);    // clicking anywhere in the row, name or swatch, selects it for editing
}

// Square cells on a wrapping grid, computed from the index so nothing has to be kept in sync with the
// scheme table. The grid is the one ComputeAreas sized the strip for (see mnSchemeCellsPerRow).
ZRect ZWinPaletteDialog::SchemeCellRect(int64_t nIndex) const
{
    if (mnSchemeCellsPerRow < 1 || mnSchemeCellSize < 1)
        return ZRect();

    const int64_t nStride = mnSchemeCellSize + SchemeCellGap();
    const int64_t nLeft = mrSchemeArea.left + (nIndex % mnSchemeCellsPerRow) * nStride;
    const int64_t nTop = mrSchemeArea.top + (nIndex / mnSchemeCellsPerRow) * nStride;

    return ZRect(nLeft, nTop, nLeft + mnSchemeCellSize, nTop + mnSchemeCellSize);
}

// The scheme cell under a point, or -1. Shared by the click and the hover, so the cell that names
// itself is always the one a click would pick.
int64_t ZWinPaletteDialog::SchemeIndexAt(int64_t x, int64_t y)
{
    if (mrSchemeArea.Height() <= 0 || !mrSchemeArea.PtInRect(x, y))
        return -1;

    const int64_t nSchemes = (int64_t)ZGUI::GetSchemes().size();
    for (int64_t i = 0; i < nSchemes; i++)
    {
        ZRect rCell(SchemeCellRect(i));
        if (rCell.bottom > mrSchemeArea.bottom)
            break;      // strip was clamped short: not drawn, so not clickable either (see Paint)

        if (rCell.PtInRect(x, y))
            return i;   // a point in the gaps between cells is on none
    }

    return -1;
}

void ZWinPaletteDialog::SelectScheme(int64_t x, int64_t y)
{
    const int64_t nIndex = SchemeIndexAt(x, y);
    if (!mpColorMap || nIndex < 0)
        return;

    // Sets the two authored colors and re-derives everything downstream, so the dialog's own
    // chrome (which reads the app palette live) re-themes as soon as this repaints.
    ZGUI::ApplyScheme(*mpColorMap, ZGUI::GetSchemes()[nIndex]);

    if (mbAlphaLocked)
    {
        for (auto& col : *mpColorMap)
            col.col |= 0xff000000;
    }

    // Sync the picker and the hex field: whatever row is selected almost certainly holds a different color
    // now, and thumbs left on the old one would make the next drag jump.
    SelectPaletteIndex(mnSelectingColorIndex);
    Invalidate();
    Changed();
}

void ZWinPaletteDialog::SelectPaletteIndex(size_t nIndex)
{
    if (!mpColorMap)
        return;

    if (nIndex < mpColorMap->size())
    {
        mnSelectingColorIndex = nIndex;
        SetCurColor((*mpColorMap)[mnSelectingColorIndex].col);    // sync the SV/H/A picker to this entry's live value
        UpdateTextEdit();
    }
}

void ZWinPaletteDialog::SetCurColor(uint32_t col)
{
    if (mbAlphaLocked)
        col |= 0xff000000;

    ZGUI::EditableColor& editCol = (*mpColorMap)[mnSelectingColorIndex];
    editCol.col = col;

    uint32_t hsv = COL::ARGB_To_AHSV(col);

    mCurH = AHSV_H(hsv);
    mCurS = AHSV_S(hsv);
    mCurV = AHSV_V(hsv);
    mCurA = ARGB_A(col);   // AHSV only carries 2 bits of alpha, so take it from the source color

    Invalidate();
}


bool ZWinPaletteDialog::OnMouseMove(int64_t x, int64_t y)
{
    if (AmCapturing() && (mbSelectingSV || mbSelectingH || mbSelectingA))
    {
        if (mbSelectingSV)
        {
            SelectSV(x - mrSVArea.left, y - mrSVArea.top);
            Invalidate();
            return false;
        }
        else if (mbSelectingH)
        {
            SelectH(y-mrHArea.top);
            Invalidate();
            return false;
        }
        else if (mbSelectingA)
        {
            SelectA(y-mrAArea.top);
            Invalidate();
            return false;
        }

        return false;
    }

    const int64_t nHover = SchemeIndexAt(x, y);
    if (nHover != mnHoverScheme)
    {
        mnHoverScheme = nHover;
        Invalidate();       // the header names the scheme under the cursor, see Paint
    }

    return ZWinDialog::OnMouseMove(x, y);
}

bool ZWinPaletteDialog::OnMouseOut()
{
    if (mnHoverScheme >= 0)
    {
        mnHoverScheme = -1;
        Invalidate();
    }

    return ZWinDialog::OnMouseOut();
}

bool ZWinPaletteDialog::OnMouseWheel(int64_t x, int64_t y, int64_t nDelta)
{
    return ZWinDialog::OnMouseWheel(x, y, nDelta);
}

void ZWinPaletteDialog::OnOK()
{
    if (mbEmbedded)
        return;     // its parent closes, not it
    ZWinDialog::OnOK();     // posts msOnOKMessage
}

void ZWinPaletteDialog::OnCancel()
{
    if (!mpColorMap || mbEmbedded)
        return;

    *mpColorMap = mOriginalColorMap;

    ZDEBUG_OUT("palette dialog on cancel\n");

    ZWinDialog::OnCancel();
}


bool ZWinPaletteDialog::Process()
{
    return ZWinDialog::Process();
}

bool ZWinPaletteDialog::Paint()
{
    if (!PrePaintCheck())
        return false;

    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());

    if (mbEmbedded)
    {
        if (!PaintFromParent())
            return true;    // the parent is mid-paint; it invalidates us when it is done
    }
    else
    {
        ZWinDialog::Paint();

        ZGUI::Style titleStyle(gStyleCaption);
        titleStyle.look.SetCol(Role(ZGUI::kRoleText));
        titleStyle.look.decoration = ZGUI::ZTextLook::kShadowed;
        titleStyle.pos = ZGUI::CT;
        titleStyle.fp.nWeight = 700;   // bold

        titleStyle.Font()->DrawText(mpSurface.get(), msCaption, mrTitleArea, &titleStyle);
    }

    // Thin divider under the cards and not anchored up from the OK/Cancel row: the cards are sized to their
    // own content, so a taller dialog would open a gap above it.
    if (mpOkBtn)
    {
        // Its right edge tracks the card it underlines, not the alpha bar inside it.
        ZRect rDivider(mrListCardArea.left, mrListCardArea.bottom + gSpacer * 2, mrAdjustCardArea.right, mrListCardArea.bottom + gSpacer * 2 + 1);
        mpSurface->DrawRectAlpha(Role(ZGUI::kRoleBorderSoft), rDivider);
    }

    // Two matching cards: the list on the left, the adjustments on the right. Backgrounds first, controls
    // and text on top.
    ZGUI::DrawCard(mpSurface.get(), mrListCardArea);
    ZGUI::DrawCard(mpSurface.get(), mrAdjustCardArea);

    ZGUI::DrawCardHeading(mpSurface.get(), mrListHeaderArea, mrListCardArea, "COLORS");
    ZGUI::DrawCardHeading(mpSurface.get(), mrAdjustHeaderArea, mrAdjustCardArea, "ADJUSTMENTS");

    // Scheme strip. Each cell is a scheme's Base and Accent side by side: the only two colors a scheme
    // carries. The active scheme is ringed in the accent; a hand-edited palette matches no entry and rings
    // nothing.
    if (mrSchemeArea.Height() > 0)
    {
        const std::vector<ZGUI::NamedScheme>& schemes = ZGUI::GetSchemes();
        const int64_t nActive = mpColorMap ? ZGUI::FindSchemeIndex(*mpColorMap) : -1;

        for (size_t i = 0; i < schemes.size(); i++)
        {
            ZRect rCell(SchemeCellRect((int64_t)i));
            if (rCell.bottom > mrSchemeArea.bottom)
                break;      // strip was clamped short: what's drawn and what's clickable have to agree (see SelectScheme)

            // Ring first, on an inflated rect, and the swatch over it: DrawRoundedOutline paints its
            // own interior, so drawing it around a finished swatch would erase the swatch.
            ZRect rRing(rCell);
            rRing.Inflate(kControlOutlinePx, kControlOutlinePx);
            mpSurface->DrawRoundedOutline(rRing, (int64_t)i == nActive ? Role(ZGUI::kRoleAccent) : Role(ZGUI::kRoleBorder), Role(ZGUI::kRoleSurfaceSunken), ZGUI::CornerRadius());

            const uint32_t nSchemeBase = schemes[i].base | 0xff000000;
            const uint32_t nSchemeAccent = schemes[i].accent | 0xff000000;
            const int64_t nSplit = rCell.Width() / 2;   // colorAt's coordinates are cell-relative

            mpSurface->FillRounded(rCell, ZGUI::CornerRadius(), [nSchemeBase, nSchemeAccent, nSplit](int64_t x, int64_t) {
                return x < nSplit ? nSchemeBase : nSchemeAccent;
            });
        }

        // The swatches alone don't say which scheme is which, so the header row names one: the
        // cell under the cursor, or failing that the scheme in force.
        const int64_t nNamed = (mnHoverScheme >= 0) ? mnHoverScheme : nActive;
        if (nNamed >= 0 && nNamed < (int64_t)schemes.size())
        {
            ZGUI::Style nameStyle(gDefaultDialogStyle);
            nameStyle.fp = ZGUI::TextFont(ZGUI::kCardHeadingRole, gDefaultDialogStyle.fp.sFacename, ZGUI::kCardHeadingWeight);
            nameStyle.pos = ZGUI::C;
            nameStyle.look.SetCol(Role(mnHoverScheme >= 0 ? ZGUI::kRoleText : ZGUI::kRoleTextSubtle));
            nameStyle.Font()->DrawText(mpSurface.get(), schemes[nNamed].name, mrListHeaderArea, &nameStyle);
        }
    }

    // The reset link dims a little while the mouse is held down on it, like a button's pressed state.
    {
        ZGUI::Style resetStyle(mStyle);
        resetStyle.fp.nScalePoints = PaletteLayout::RowFontScale();
        resetStyle.pos = ZGUI::C;
        // Pressed state is the accent stepped one notch into its own pole, so it dims on a light theme as
        // it does on a dark one.
        const uint32_t nAccent = Role(ZGUI::kRoleAccent);
        resetStyle.look.SetCol(mbResetArmed ? ZGUI::Shade(nAccent, -2) : nAccent);
        resetStyle.Font()->DrawText(mpSurface.get(), "Reset", mrResetArea, &resetStyle);
    }


    const double fScalar = 1023.0 / (double)mrSVArea.Height();
    const double fScalarS = 1023.0 / (double)mrSVArea.Width();

    // A thin flat outline, matching the cards. The interior is the card surface these sit on; the gradients
    // below overwrite it.
    const uint32_t nBorder = Role(ZGUI::kRoleBorder);
    const uint32_t nCardSurface = Role(ZGUI::kRoleSurfaceSunken);

    // Each control is painted through FillRounded, so its own corners follow the outline drawn around it
    // (see ControlFillRadius).
    const int64_t nFillRadius = ControlFillRadius();
    const uint32_t nCurH = mCurH;   // by value into the callbacks below

    ZRect rSVOutline(mrSVArea);
    rSVOutline.Inflate(kControlOutlinePx, kControlOutlinePx);
    mpSurface->DrawRoundedOutline(rSVOutline, nBorder, nCardSurface, ZGUI::CornerRadius());

    mpSurface->FillRounded(mrSVArea, nFillRadius, [fScalar, fScalarS, nCurH](int64_t x, int64_t y) {
        return COL::AHSV_To_ARGB(0xff, nCurH, (uint32_t)(x * fScalarS), (uint32_t)(y * fScalar));
    });


    ZRect rHOutline(mrHArea);
    rHOutline.Inflate(kControlOutlinePx, kControlOutlinePx);
    mpSurface->DrawRoundedOutline(rHOutline, nBorder, nCardSurface, ZGUI::CornerRadius());

    mpSurface->FillRounded(mrHArea, nFillRadius, [fScalar](int64_t, int64_t y) {
        return COL::AHSV_To_ARGB(0xff, (uint32_t)(y * fScalar), 1024, 1024);
    });


    // Alpha bar: current hue/sat/val faded over a checkerboard, transparent at the top, opaque at the
    // bottom.
    ZRect rAOutline(mrAArea);
    rAOutline.Inflate(kControlOutlinePx, kControlOutlinePx);
    mpSurface->DrawRoundedOutline(rAOutline, nBorder, nCardSurface, ZGUI::CornerRadius());

    uint32_t nCheckA, nCheckB;
    CheckerColors(nCheckA, nCheckB);

    const uint32_t nFullCol = COL::AHSV_To_ARGB(0xff, mCurH, mCurS, mCurV);
    const double fAHeight = (double)mrAArea.Height();

    mpSurface->FillRounded(mrAArea, nFillRadius, [nFullCol, nCheckA, nCheckB, fAHeight](int64_t x, int64_t y) {
        const uint32_t nAlpha = (uint32_t)(y * 255.0 / fAHeight);
        return COL::AlphaBlend_Col2Alpha(nFullCol, CheckerAt(x, y, nCheckA, nCheckB), nAlpha);
    });

    // Locked: still shown (so it reads as "this color is opaque"), but visibly not interactive. The scrim
    // fades toward the theme's own ground, so it dims on dark and washes out on light. Rounded like the bar
    // it covers, whose outline a square one would paint over.
    if (mbAlphaLocked)
    {
        const uint32_t nScrim = ZGUI::IsDarkCol(Role(ZGUI::kRoleBase)) ? 0x88000000 : 0x88ffffff;
        mpSurface->FillRounded(mrAArea, nScrim, nFillRadius);
    }


    // Small ringed markers: a dark ring behind a white fill.
    ZPoint svCur((int64_t) (mrSVArea.left + mCurS / fScalarS), (int64_t)(mrSVArea.top +mCurV / fScalar));
    mpSurface->DrawCircle(svCur, 6, kThumbRing);
    mpSurface->DrawCircle(svCur, 4, kThumbFill);


    ZPoint hCur(mrHArea.left, (int64_t)(mrHArea.top +mCurH / fScalar));
    mpSurface->FillRounded(ZRect(mrHArea.left - 3, hCur.y - 3, mrHArea.right + 3, hCur.y + 3), kThumbRing, 2);
    mpSurface->FillRounded(ZRect(mrHArea.left - 3, hCur.y - 1, mrHArea.right + 3, hCur.y + 1), kThumbFill, 1);


    if (!mbAlphaLocked)
    {
        ZPoint aCur(mrAArea.left, (int64_t)(mrAArea.top + mCurA * mrAArea.Height() / 255.0));
        mpSurface->FillRounded(ZRect(mrAArea.left - 3, aCur.y - 3, mrAArea.right + 3, aCur.y + 3), kThumbRing, 2);
        mpSurface->FillRounded(ZRect(mrAArea.left - 3, aCur.y - 1, mrAArea.right + 3, aCur.y + 1), kThumbFill, 1);
    }

    if (mpColorMap)
    {
        for (size_t i = 0; i < mpColorMap->size(); i++)
        {
            ZGUI::EditableColor& col = (*mpColorMap)[i];

            ZRect rRow(EntryRect((int64_t)i));
            ZRect rSwatch(SwatchRect((int64_t)i));
            ZRect rName(rSwatch.right + gSpacer * 2, rRow.top, rRow.right - gSpacer, rRow.bottom);

            if (i == mnSelectingColorIndex)
                mpSurface->FillRounded(rRow, Role(ZGUI::kRoleHighlightBg), ZGUI::CornerRadius());

            ZGUI::Style nameStyle(mStyle);
            nameStyle.pos = ZGUI::ILIC;
            nameStyle.look.SetCol(Role(ZGUI::kRoleText));
            nameStyle.Font()->DrawText(mpSurface.get(), col.name, rName, &nameStyle);

            DrawSwatch(rSwatch, col.col);
        }
    }

    return ZWin::Paint();
}

// Fills with checkerboard first when the color isn't fully opaque, so a transparent swatch reads as
// "see-through" and not as a dark, muddy block. Square, which sets it apart from the rounded row it sits
// in.
void ZWinPaletteDialog::DrawSwatch(ZRect r, uint32_t col)
{
    mpSurface->Fill(Role(ZGUI::kRoleBorder), &r);

    ZRect rInner(r);
    rInner.Deflate(1, 1);

    if (ARGB_A(col) < 0xff)
    {
        uint32_t nCheckA, nCheckB;
        CheckerColors(nCheckA, nCheckB);

        mpSurface->FillRounded(rInner, 0, [nCheckA, nCheckB](int64_t x, int64_t y) {
            return CheckerAt(x, y, nCheckA, nCheckB);
        });
    }

    mpSurface->FillAlpha(col, &rInner);
}

void ZWinPaletteDialog::ComputeAreas()
{
    using namespace PaletteLayout;

    const int64_t nSpaceSM = ZGUI::Space(ZGUI::kSpaceSM);
    const int64_t nSpaceMD = ZGUI::Space(ZGUI::kSpaceMD);
    const int64_t nSpaceXL = ZGUI::Space(ZGUI::kSpaceXL);

    // Content sizing shared with DefaultPaletteDialogArea(): see PaletteLayout::Metrics().
    const ContentMetrics m = Metrics();

    // Embedded, the cards are the whole window: no margin, title or footer, as the parent has those.
    ZRect rFull = mAreaLocal;
    if (!mbEmbedded)
        rFull.Deflate(nSpaceXL, nSpaceXL);

    if (rFull.Width() <= 0 || rFull.Height() <= 0)
        return;     // not sized yet

    ZRect rFooterArea(rFull.left, rFull.bottom, rFull.right, rFull.bottom);
    ZRect rBody(rFull);
    if (mbEmbedded)
    {
        mrTitleArea.Set(rFull.left, rFull.top, rFull.right, rFull.top);
    }
    else
    {
        mrTitleArea = ZGUI::Arrange(ZRect(rFull.Width(), m.nTitleHeight), rFull, ZGUI::ICIT);

        // Our own footer strip: small OK/Cancel, not ZWinDialog's full-width pair (see Init()).
        rFooterArea.top = rFull.bottom - m.nFooterHeight;

        rBody.Set(rFull.left, mrTitleArea.bottom + nSpaceXL, rFull.right, rFooterArea.top - nSpaceXL);
        if (rBody.Height() <= 0)
            rBody.bottom = rBody.top + nSpaceXL;
    }

    // The scheme picker is shown only for a role-ordered map. A scheme sets Base and Accent, which mean
    // nothing to a palette that is just a list of colors.
    const size_t nSchemes = (mpColorMap && ZGUI::IsRoleOrdered(*mpColorMap)) ? ZGUI::GetSchemes().size() : 0;

    // Width first: the strip wraps against the list card's width, so how tall the card needs to be
    // depends on how wide it turned out.
    const int64_t nMinListWidth = gM * 8;
    const int64_t nListWidth = std::max<int64_t>(rBody.Width() - nSpaceXL - m.nAdjustCardWidth, nMinListWidth);

    // Both cards end at the same bottom edge, which the taller of the two decides, at its natural content
    // height: not stretched to fill what's left of rBody.
    const int64_t nBodyHeight = std::max<int64_t>(m.nAdjustCardHeight,
                                                  ListCardHeight(m, mpColorMap ? mpColorMap->size() : 0, nListWidth, nSchemes));

    // Never past the footer, on a dialog too short to give the cards what they asked for.
    const int64_t nCardBottom = std::min<int64_t>(rBody.top + nBodyHeight, rBody.bottom);

    mrListCardArea.Set(rBody.left, rBody.top, rBody.left + nListWidth, nCardBottom);

    mrAdjustCardArea.Set(mrListCardArea.right + nSpaceXL, rBody.top, rBody.right, nCardBottom);

    ZRect rContentInner(mrAdjustCardArea.left + m.nCardPadding, mrAdjustCardArea.top + m.nHeaderHeight + m.nCardPadding,
                         mrAdjustCardArea.right - m.nCardPadding, mrAdjustCardArea.bottom - m.nCardPadding);

    // A square, unless the card was cut short: then as tall as what is left over the hex field.
    const int64_t nControlsBottom = rContentInner.top + std::clamp<int64_t>(rContentInner.Height() - m.nControlsGap - m.nHexFieldHeight, m.nBarWidth, m.nHSVSide);
    mrSVArea.Set(rContentInner.left, rContentInner.top, rContentInner.left + m.nHSVSide, nControlsBottom);
    mrHArea.Set(mrSVArea.right + m.nBarGap, rContentInner.top, mrSVArea.right + m.nBarGap + m.nBarWidth, nControlsBottom);
    mrAArea.Set(mrHArea.right + m.nBarGap, rContentInner.top, mrHArea.right + m.nBarGap + m.nBarWidth, nControlsBottom);

    // Anchored to rContentInner.bottom, not stacked below the SV square, so there's no gap left over even
    // if nCardBottom got clamped on a small dialog. It ends at the hue bar: an 8-digit hex value doesn't
    // need the full width.
    if (mpRGBEdit)
    {
        ZRect rEdit(mrSVArea.left, rContentInner.bottom - m.nHexFieldHeight, mrHArea.right, rContentInner.bottom);
        mpRGBEdit->SetArea(rEdit);
        mpRGBEdit->mnCharacterLimit = 8;
        mpRGBEdit->msOnChangeMessage = ZMessage("rgb_edit", this);
    }

    // List card: the header row (heading and reset link), then, for the app palette, the scheme strip, then
    // the color rows filling the rest.
    mrListHeaderArea.Set(mrListCardArea.left, mrListCardArea.top, mrListCardArea.right, mrListCardArea.top + m.nHeaderHeight);
    mrAdjustHeaderArea.Set(mrAdjustCardArea.left, mrAdjustCardArea.top, mrAdjustCardArea.right, mrAdjustCardArea.top + m.nHeaderHeight);

    // Rows get the same corner-clearing inset as the adjustments card's controls, so the selected row's
    // rounded highlight doesn't overhang the card's curve at the top and bottom of the list.
    const int64_t nListInset = m.nListInset;

    // Zero height, not merely hidden, when there are no schemes to show: Paint and hit-testing both go by
    // that.
    if (nSchemes > 0)
    {
        const int64_t nStripWidth = mrListCardArea.Width() - nListInset * 2;

        // Cached, not derived again at every hit-test and repaint: SchemeCellRect has to lay out exactly
        // the grid this sized the strip for, or clicks land on the wrong preset.
        mnSchemeCellSize = m.nSchemeCell;
        mnSchemeCellsPerRow = SchemeCellsPerRow(m, nStripWidth);

        const int64_t nStripTop = mrListHeaderArea.bottom + nListInset;
        mrSchemeArea.Set(mrListCardArea.left + nListInset, nStripTop,
                          mrListCardArea.right - nListInset, nStripTop + SchemeStripHeight(m, nStripWidth, nSchemes));
    }
    else
    {
        mrSchemeArea = ZRect();
        mnSchemeCellSize = 0;
        mnSchemeCellsPerRow = 0;
    }

    const int64_t nRowsTop = (nSchemes > 0) ? mrSchemeArea.bottom + nListInset : mrListHeaderArea.bottom + nListInset;

    mrPaletteEntryArea.Set(mrListCardArea.left + nListInset, nRowsTop,
                            mrListCardArea.right - nListInset, mrListCardArea.bottom - nListInset);

    // From the shared metrics and not mStyle, which is the same size but doesn't have the ramp's clamps at
    // extreme window sizes, and is not what DefaultPaletteDialogArea sized the dialog by.
    const int64_t nRowMin = m.nRowMin;
    const int64_t nRowMax = nRowMin * 3 / 2;    // don't let a short palette stretch into giant rows

    if (mpColorMap && mpColorMap->size() > 0)
    {
        mnPaletteEntryHeight = mrPaletteEntryArea.Height() / (int64_t)mpColorMap->size();
        limit<int64_t>(mnPaletteEntryHeight, m.nRowFontHeight, nRowMax);    // under nRowMin only in a card cut short
    }
    else
    {
        mnPaletteEntryHeight = nRowMin;
    }

    // Reset link: sized to its own text at the row font, not a button.
    {
        ZGUI::Style resetMeasureStyle(mStyle);
        resetMeasureStyle.fp.nScalePoints = RowFontScale();
        ZRect rReset(resetMeasureStyle.Font()->StringRect("Reset"));
        rReset.Inflate(nSpaceSM, nSpaceSM);
        ZRect rHeaderInner(mrListHeaderArea);
        rHeaderInner.right -= nListInset;
        mrResetArea = ZGUI::Arrange(rReset, rHeaderInner, ZGUI::IRIC);
    }

    // Footer: small, right-aligned Cancel and OK, of the same width, OK nearest the edge.
    if (mpOkBtn && mpCancelBtn)
    {
        ZRect rOkText(mpOkBtn->mCaption.style.Font()->StringRect(mpOkBtn->mCaption.sText));
        ZRect rCancelText(mpCancelBtn->mCaption.style.Font()->StringRect(mpCancelBtn->mCaption.sText));
        const int64_t nBtnWidth = std::max<int64_t>(rOkText.Width(), rCancelText.Width()) + nSpaceXL * 2;

        ZRect rOkArea(rFooterArea.right - nBtnWidth, rFooterArea.top, rFooterArea.right, rFooterArea.bottom);
        ZRect rCancelArea(rOkArea.left - nSpaceMD - nBtnWidth, rFooterArea.top, rOkArea.left - nSpaceMD, rFooterArea.bottom);

        mpOkBtn->SetArea(rOkArea);
        mpCancelBtn->SetArea(rCancelArea);
    }

    ZWin::ComputeAreas();
}

bool ZWinPaletteDialog::HandleMessage(const ZMessage& message)
{
    if (message.GetType() == "rgb_edit")
    {
        if (!mpColorMap)
            return true;

        // Only a complete, valid hex value is accepted: a half-typed value or a stray non-hex character
        // would parse as garbage and stick.
        string sHex = msRGBTextValue;
        if (sHex.length() != 6 && sHex.length() != 8)
            return true;
        if (sHex.find_first_not_of("0123456789abcdefABCDEF") != string::npos)
            return true;
        if (sHex.length() == 6)
            sHex = "FF" + sHex;

        // Deliberately not followed by UpdatePalette(). SetCurColor stores exactly the value typed;
        // UpdatePalette recomputes it from the picker's HSV, and ARGB->AHSV->ARGB is lossy (AHSV packs
        // H/S/V into 10 bits each), so the color would drift from what was entered.
        SetCurColor((uint32_t)SH::ToInt("0x" + sHex));

        (*mpColorMap)[mnSelectingColorIndex].overridden = true;
        ZGUI::ResolveDerived(*mpColorMap);
        Changed();
        return true;
    }
    else if (message.GetType() == "reset_all_colors")
    {
        // No confirmation: Cancel undoes everything back to how it was when the dialog opened.
        if (mpColorMap)
        {
            // ResetToDefault un-pins a derived color and doesn't freeze it at a literal, so reset entries
            // go back to tracking Base/Accent/Text.
            for (auto& col : *mpColorMap)
                col.ResetToDefault();

            ZGUI::ResolveDerived(*mpColorMap);

            if (mbAlphaLocked)
            {
                for (auto& col : *mpColorMap)
                    col.col |= 0xff000000;
            }

            SetCurColor((*mpColorMap)[mnSelectingColorIndex].col);    // sync the picker to the reset selection
            Invalidate();
            Changed();
        }
        return true;
    }

    return ZWinDialog::HandleMessage(message);
}

void ZWinPaletteDialog::ColorsReplaced()
{
    SelectPaletteIndex(mnSelectingColorIndex);
}

void ZWinPaletteDialog::Changed()
{
    if (mbEmbedded && !msOnChangeMessage.empty())
        gMessageSystem.Post(msOnChangeMessage);
}

bool ZWinPaletteDialog::OnKeyDown(uint32_t key)
{
    // Embedded, Esc and Enter belong to the dialog around it, not to this.
    return mbEmbedded ? ZWin::OnKeyDown(key) : ZWinDialog::OnKeyDown(key);
}

// Our own style and the hex field's are both set here, so a theme change has to apply them again (see
// ZWin::mStyle on ownership) or they keep the old theme's colors.
void ZWinPaletteDialog::ComputeLooks()
{
    ApplyStyle();
    ZWinDialog::ComputeLooks();
}

void ZWinPaletteDialog::ApplyStyle()
{
    SetStyle(gDefaultDialogStyle);
    OwnStyle().fp = gStyleButton.fp;
    OwnStyle().fp.nScalePoints = PaletteLayout::RowFontScale();   // row names: gStyleButton's 1200 is sized for buttons, not a list
    OwnStyle().pad.v = (int32_t)gSpacer;
    OwnStyle().pad.h = (int32_t)gSpacer;

    if (mpRGBEdit)
    {
        mpRGBEdit->SetStyle(gStyleButton);
        mpRGBEdit->OwnStyle().fp.nScalePoints = PaletteLayout::RowFontScale();   // the row/label text size, not a full button's
    }
}

ZWinPaletteDialog* ZWinPaletteDialog::CreateEmbedded(ZGUI::tColorMap* pColorMap, const std::string& sOnChangeMessage, bool bLockAlpha)
{
    assert(pColorMap);
    ZWinPaletteDialog* pEditor = new ZWinPaletteDialog();
    pEditor->mbEmbedded = true;
    pEditor->msWinName = "PaletteEditor";
    pEditor->mbAcceptsFocus = false;
    pEditor->mpColorMap = pColorMap;
    pEditor->mOriginalColorMap = *pColorMap;
    pEditor->mbAlphaLocked = bLockAlpha;
    pEditor->msOnChangeMessage = sOnChangeMessage;
    pEditor->ApplyStyle();
    return pEditor;
}

int64_t ZWinPaletteDialog::EmbeddedMinWidth()
{
    using namespace PaletteLayout;
    return gM * kListWidthInM + ZGUI::Space(ZGUI::kSpaceXL) + Metrics().nAdjustCardWidth;
}

int64_t ZWinPaletteDialog::EmbeddedHeight(const ZGUI::tColorMap* pColorMap, int64_t nWidth)
{
    // Same list width ComputeAreas() will give it at this width.
    const PaletteLayout::ContentMetrics m = PaletteLayout::Metrics();
    const int64_t nListWidth = std::max<int64_t>(nWidth - ZGUI::Space(ZGUI::kSpaceXL) - m.nAdjustCardWidth, gM * 8);
    return BodyHeight(m, pColorMap, nListWidth);
}


ZWinPaletteDialog* ZWinPaletteDialog::ShowPaletteDialog(std::string sCaption, ZGUI::tColorMap* pColorMap, std::string sOnOKMeessage, size_t nRecentColors, bool bLockAlpha)
{
    ZDEBUG_OUT_LOCKLESS("ShowPalette Called\n");

    assert(pColorMap);
    ZWinPaletteDialog* pDialog = (ZWinPaletteDialog*)gpMainWin->GetChildWindowByWinName(kPaletteDialogName);

    if (pDialog)
    {
        // The dialog is a singleton reused across callers (the app palette, an app's own color list), so
        // the lock is applied every time and not just at construction.
        ZRect rMain(gpMainWin->GetArea());
        pDialog->mbAlphaLocked = bLockAlpha;
        pDialog->SetArea(DefaultPaletteDialogArea(rMain, pColorMap));
        pDialog->SetVisible();
        return pDialog;
    }

    pDialog = new ZWinPaletteDialog();

    ZRect rMain(gpMainWin->GetArea());
    ZRect r = DefaultPaletteDialogArea(rMain, pColorMap);

    // Not eBehavior::OKButton/CancelButton: this dialog makes its own small OK/Cancel (see Init()).
    pDialog->mBehavior |= ZWinDialog::eBehavior::Draggable;
    pDialog->ApplyStyle();

    pDialog->mpColorMap = pColorMap;
    pDialog->mOriginalColorMap = *pColorMap;
    pDialog->mbAlphaLocked = bLockAlpha;

    pDialog->SetArea(r);
    pDialog->msOnOKMessage = sOnOKMeessage;
    pDialog->msCaption = sCaption;

    gpMainWin->ChildAdd(pDialog);
    return pDialog;
}
