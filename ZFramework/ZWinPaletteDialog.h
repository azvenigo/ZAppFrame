#pragma once

#include "ZWin.h"
#include "ZWinText.h"
#include "ZWinBtn.h"
#include <string>
#include "ZGUIStyle.h"
#include <list>

typedef std::list<uint32_t> tColorList;

class ZWinPaletteDialog : public ZWinDialog
{
public:

    ZWinPaletteDialog();
    bool        Init();

    void        SetCurColor(uint32_t col);

    void        ShowRecentColors(size_t nCount);

    bool        OnMouseDownL(int64_t x, int64_t y);
    bool        OnMouseUpL(int64_t x, int64_t y);
    bool        OnMouseMove(int64_t x, int64_t y);
    bool        OnMouseOut();
    bool        OnMouseWheel(int64_t x, int64_t y, int64_t nDelta);

    bool        HandleMessage(const ZMessage& message);

    // bLockAlpha: for palettes that must stay fully opaque (the app chrome palette). The alpha slider still
    // shows where the color's alpha sits, it just can't be dragged or typed away from full opaque.
    static ZWinPaletteDialog* ShowPaletteDialog(std::string sCaption, ZGUI::tColorMap* pColorMap, std::string sOnOKMeessage = "", size_t nRecentColors = 0, bool bLockAlpha = false);

    // The editor alone, for another window to hold as a child (an app's settings page): no title, no
    // OK/Cancel, its parent's ground showing through, and no keys of its own, so Esc and Enter reach
    // the parent. There is no OK to wait for, so each finished edit (a drag let go, a scheme, Reset, a
    // complete hex value) posts sOnChangeMessage. Give it EmbeddedHeight() for the width it gets; with
    // less, its rows and its color square get shorter.
    static ZWinPaletteDialog* CreateEmbedded(ZGUI::tColorMap* pColorMap, const std::string& sOnChangeMessage, bool bLockAlpha = false);
    static int64_t EmbeddedMinWidth();
    static int64_t EmbeddedHeight(const ZGUI::tColorMap* pColorMap, int64_t nWidth);
    void        ColorsReplaced();       // the map was written from outside: the picker takes the selected color's new value

    void        ComputeLooks();
    bool        OnKeyDown(uint32_t key);

protected:
    void        OnOK();
    void        OnCancel();
    void        Changed();      // embedded: an edit is finished; tell whoever applies it
    void        ApplyStyle();

    bool        Process();
    bool        Paint();

    void        SelectSV(int64_t x, int64_t y); // relative to mrSVArea
    void        SelectH(int64_t y); // relative to mrHArea.top
    void        SelectA(int64_t y); // relative to mrAArea.top

    void        SelectFromPalette(int64_t x, int64_t y);
    void        SelectPaletteIndex(size_t nIndex);

    // The scheme strip: one cell per ZGUI::GetSchemes() entry, shown only when the map being edited is
    // role-ordered (see ComputeAreas). Picking one sets Base and Accent together and lets every derived
    // role follow.
    void        SelectScheme(int64_t x, int64_t y);
    int64_t     SchemeIndexAt(int64_t x, int64_t y);    // the cell under a point, -1 for none
    ZRect       SchemeCellRect(int64_t nIndex) const;
    ZRect       EntryRect(int64_t nIndex) const;    // one row: swatch + name, single line
    ZRect       SwatchRect(int64_t nIndex) const;   // the current-color box at the left end of a row
    void        DrawSwatch(ZRect r, uint32_t col);  // checkerboards partially-transparent colors so they read as see-through, not muddy

    void        UpdatePalette();        // based on selected changes
    void        UpdateTextEdit();

    void        ComputeAreas();

    ZGUI::tColorMap* mpColorMap;

    ZGUI::tColorMap mOriginalColorMap;

    tColorList      mRecentColors;

    bool            mbSelectingSV;
    bool            mbSelectingH;
    bool            mbSelectingA;
    bool            mbResetArmed;       // mouse went down on the reset link; it fires on mouse-up only if still over it, so dragging off cancels
    bool            mbAlphaLocked;      // alpha slider shown but not editable; colors always come out fully opaque
    bool            mbEmbedded;         // see CreateEmbedded
    std::string     msOnChangeMessage;

    uint32_t        mCurH;
    uint32_t        mCurS;
    uint32_t        mCurV;
    uint32_t        mCurA;      // 0-255. AHSV only carries 2 bits of alpha, so this is tracked apart from mCurH/S/V.


    std::string     msCaption;

    ZRect           mrSVArea;
    ZRect           mrHArea;
    ZRect           mrAArea;
    ZRect           mrTitleArea;
    ZRect           mrListCardArea;         // the whole bordered card: header + list
    ZRect           mrListHeaderArea;       // "COLORS" label + the reset link, inside the card
    ZRect           mrSchemeArea;           // the scheme swatch strip, between that header and the rows; zero-height when not shown
    ZRect           mrPaletteEntryArea;     // just the rows, below the header
    ZRect           mrResetArea;            // click target for the reset link
    ZRect           mrAdjustCardArea;       // the matching card on the right: header + SV/Hue/Alpha/hex
    ZRect           mrAdjustHeaderArea;     // "ADJUSTMENTS" label, inside that card, as mrListHeaderArea is in the other

    ZWinTextEdit*   mpRGBEdit;
    std::string     msRGBTextValue;

    ZWinBtn*        mpOkBtn;
    ZWinBtn*        mpCancelBtn;            // small, right-aligned, same width, in that order: not ZWinDialog's own full-width OK/Cancel (see Init())

    size_t          mnSelectingColorIndex;
    int64_t         mnPaletteEntryHeight;

    // The scheme strip's grid, as ComputeAreas laid it out. Cached, so painting and hit-testing cannot
    // disagree about which cell is where.
    int64_t         mnSchemeCellSize;
    int64_t         mnSchemeCellsPerRow;
    int64_t         mnHoverScheme;          // cell under the cursor, -1 for none; its name is shown in the header
};
