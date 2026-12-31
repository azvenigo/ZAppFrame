#pragma once

#include "ZTypes.h"
#include "ZBuffer.h"
#include "ZGUIStyle.h"
#include <string>

// Docked-panel chrome, after Photoshop and Lightroom: a tool rail, panels stacked in docks either
// side of a document, a filmstrip and a status bar. Two skins draw the same layout.
//
//   Studio: panels as cards on a darker frame, a few pixels apart with softly rounded corners. The
//             panel with the focus has its header in the accent, and so does the status bar.
//   Dock:   panels edge to edge with hairline gutters and square corners. A panel's title sits on
//             a tab in a darker header strip, with a menu at the right, and the status bar is dark.
//
// Everything is measured from the type ramp, so it scales with the window the way the rest of the
// UI does. Colors are derived from the app palette each time they are asked for, so a scheme change
// re-themes on the next paint.
//
// The item that is current (the selected row, the active tab, the image on screen in a strip) is
// marked with the glint (PaintGlint) in Studio, as the studio finish marks a lit key; Dock fills it
// with the accent.
namespace ZGUI
{
    namespace Dock
    {
        enum eSkin : int32_t
        {
            kSkinAuto   = 0,    // Studio under the studio finish, Dock under any other
            kSkinStudio = 1,
            kSkinDock   = 2
        };

        extern eSkin gSkinChoice;   // what the user picked; Skin() resolves Auto
        extern bool  gActive;       // the app is showing the docked chrome: its dialogs' keys take the skin's corners too
        eSkin       Skin();
        inline bool Studio() { return Skin() == kSkinStudio; }
        const char* SkinName(eSkin skin);

        struct Metrics
        {
            int64_t nText;      // body text height
            int64_t nGap;       // between panels: a card gap in Studio, a hairline in Dock
            int64_t nRadius;    // card corners; 0 in Dock
            int64_t nPad;       // panel edge to content
            int64_t nRow;       // a list row
            int64_t nHeader;    // a panel's title bar
            int64_t nIcon;      // icons in rows and headers
            int64_t nMenuBar;
            int64_t nTopBar;
            int64_t nRail;      // the tool rail's width
            int64_t nRailBtn;
            int64_t nStatus;
            int64_t nLeftDock;
            int64_t nRightDock;
            int64_t nFilmstrip;
        };
        Metrics     Measure();
        int64_t     KeyRadius();     // a key's corners, in docked panels and dialogs alike: square in Dock, a little under a card's in Studio
        int64_t     FloatingRadius();    // of a card over other windows, for ZWin::SetCornerRadius

        struct Colors
        {
            uint32_t frame;     // behind everything: the gaps between Studio's cards, Dock's gutters
            uint32_t panel;     // a panel's body
            uint32_t header;    // a panel's title bar
            uint32_t tab;       // Dock: the title's tab, which is the body's own color
            uint32_t well;      // sunk: the document's ground, a segmented control's tray
            uint32_t border;
            uint32_t edge;      // Dock: a panel's outline, just visible (the palette's Border Soft)
            uint32_t text;
            uint32_t title;     // a panel's name: a step brighter than text
            uint32_t dim;       // secondary text, icons at rest
            uint32_t faint;     // counts, disabled
            uint32_t accent;
            uint32_t accentInk; // on the accent
            uint32_t hover;
            uint32_t select;    // the current row's fill
            uint32_t selectText;
            uint32_t status;    // status bar ground
            uint32_t statusInk;
            uint32_t star;      // favorite gold
            uint32_t ok;        // just-OK slate
            uint32_t del;       // delete red
        };
        Colors      Palette();

        // Text in the chrome's face: one face throughout, hierarchy from size, weight and gray. Larger than
        // the app's own ramp, as panels are read at a glance, beside a photo.
        int64_t     TextPoints(eTextRole role);
        int64_t     TextPx(eTextRole role);
        ZGUI::Style Text(eTextRole role, uint32_t nCol, ePosition pos = LC, int64_t nWeight = -1, int64_t nPct = 100);    // nPct scales the role's size
        int64_t     TextW(const std::string& s, eTextRole role, int64_t nWeight = -1, int64_t nPct = 100);
        std::string Fit(const std::string& s, tZFontPtr pFont, int64_t nMaxW);     // ellipsized to fit
        std::string FitMiddle(const std::string& s, eTextRole role, int64_t nPct, int64_t nMaxW);  // loses its middle instead: a path's end says more
        int64_t     DrawLabel(ZBuffer* pDst, const std::string& s, const ZRect& r, eTextRole role, uint32_t nCol, ePosition pos = LC, int64_t nWeight = -1, int64_t nPct = 100);   // returns the width drawn

        // A themable icon by name (see IconPaths in ZDockSkin.cpp), rendered once per size and color.
        tZBufferPtr Icon(const std::string& sName, int64_t nSize, uint32_t nCol);
        void        DrawIcon(ZBuffer* pDst, const std::string& sName, const ZRect& r, uint32_t nCol, int64_t nSize = 0);  // centered in r

        void        FillRect(ZBuffer* pDst, const ZRect& r, uint32_t nCol);
        void        Hairline(ZBuffer* pDst, int64_t x0, int64_t y0, int64_t x1, int64_t y1, uint32_t nCol);   // axis-aligned, inclusive
        void        Outline(ZBuffer* pDst, const ZRect& r, uint32_t nCol, int64_t nWidth = 1);
        void        Card(ZBuffer* pDst, const ZRect& r, uint32_t nCol, uint32_t nCorners = ZBuffer::kCornersAll);       // a panel's ground
        void        Selected(ZBuffer* pDst, const ZRect& r);   // the current row: glint in Studio, accent fill in Dock
        void        Hovered(ZBuffer* pDst, const ZRect& r);
        void        Chip(ZBuffer* pDst, const ZRect& r, const std::string& sText, uint32_t nInk, uint32_t nBorder, uint32_t nFill);    // a key cap: "1", "D", "Tab"
        int64_t     ChipWidth(const std::string& sText);
    }
}
