#pragma once

#include "ZTypes.h"
#include "ZFont.h"
#include "ZGUIHelpers.h"
#include "json.hpp"
#include <map>
#include <vector>

class ZBuffer;



// Default styles, set up by the app

extern ZRect        grFullArea;

extern int64_t      gM; // the measure all scaled GUI elements are based on: the monitor's height / 64 (the window's when the monitor is unknown)
extern int64_t      gnMonitorHeight;    // pixels; set by the platform's main to the monitor the window is on, 0 when unknown
extern int64_t      gSpacer;
extern int64_t      gnDPI;  // the display's DPI as the OS reports it; 96 is 100% scaling. A size authored in pixels is authored at 96 and scales by this

extern uint32_t     gDefaultDialogFill;
extern uint32_t     gDefaultTextAreaFill;
extern uint32_t     gDefaultHighlight;


extern ZFontParams gDefaultButtonFont;
extern ZFontParams gDefaultTitleFont;
extern ZFontParams gDefaultTextFont;

extern ZGUI::Style gStyleTooltip;
extern ZGUI::Style gStyleCaption;
extern ZGUI::Style gStyleImageCaption;  // text laid over a picture: white and shadowed whatever the theme, since the picture isn't themed
extern ZGUI::Style gStyleButton;
extern ZGUI::Style gStyleSlider;
extern ZGUI::Style gStyleToggleChecked;
extern ZGUI::Style gStyleToggleUnchecked;
extern ZGUI::Style gStyleGeneralText;
extern ZGUI::Style gDefaultDialogStyle;
extern ZGUI::Style gDefaultWinTextEditStyle;
extern ZGUI::Style gDefaultGroupingStyle;
extern ZGUI::Style gDefaultPanelStyle;
extern ZGUI::RA_Descriptor gDefaultRAD;

namespace ZGUI
{
    void ComputeLooks();    // the application calls this at startup and whenever the screen size or palette changes

    // Bumped by every ComputeLooks(). Anything holding a value derived from the globals above (a rasterized
    // icon themed from the palette, a scaled or tinted bitmap) stamps the generation it was built at and
    // rebuilds when it no longer matches, so one counter invalidates every such cache.
    extern uint64_t gnLookGeneration;


    class ZTextLook
    {
    public:
        enum eDeco : uint8_t
        {
            kNormal = 0,
            kShadowed = 1,
            kEmbossed = 2
        };

        ZTextLook(eDeco _decoration = kNormal, uint32_t _colTop = 0xffffffff, uint32_t _colBottom = 0xffffffff);
        ZTextLook(const std::string& s);

        void SetCol(uint32_t col)
        {
            colTop = col;
            colBottom = col;
        }

        void SetCol(uint32_t top, uint32_t bottom)
        {
            colTop = top;
            colBottom = bottom;
        }


        operator std::string() const;
        bool operator == (const ZTextLook& rhs) const
        {
            return (colTop == rhs.colTop && colBottom == rhs.colBottom && decoration == rhs.decoration);
        }

        uint32_t    colTop;
        uint32_t    colBottom;
        eDeco       decoration;
    };

    class Padding
    {
    public:
        Padding(int32_t _h = 0, int32_t _v = 0, uint32_t _col = 0) : h(_h), v(_v), col(_col) {}
        Padding(const std::string& s);

        operator std::string() const;
        void operator = (const Padding& rhs);
        bool operator == (const Padding& rhs) const
        {
            return (h == rhs.h && v == rhs.v && col == rhs.col);
        }

        int32_t h;
        int32_t v;
        int32_t col;
    };


    class Style
    {
    public:
        Style(const ZFontParams& _fp = {}, const ZTextLook& _look = {}, ePosition _pos = ePosition::Unknown, Padding _pad = {}, uint32_t _bgCol = 0, bool _wrap = false);
        Style(const std::string& s);

        tZFontPtr Font();
        bool Uninitialized() { return fp.sFacename.empty() || fp.nScalePoints == 0; }

        operator std::string() const;
        void operator = (const Style& rhs);
        bool operator == (const Style& rhs) const
        {
            return (
                fp == rhs.fp &&
                look == rhs.look &&
                pos == rhs.pos &&
                pad == rhs.pad &&
                bgCol == rhs.bgCol &&
                wrap == rhs.wrap);
        }

        ZFontParams fp;
        ZTextLook   look;
        ePosition   pos;
        Padding     pad;
        uint32_t    bgCol;
        bool        wrap;

    protected:
        tZFontPtr   mpFont;
    };

    // Semantic color roles.
    //
    // The names are those of ZLibraries' ColorScheme (zhelpers/FormatHelpers.h), so a role means the same
    // thing in the CLI tools and here.
    //
    // Only kRoleBase and kRoleAccent are authored. Everything else derives from those until the user
    // overrides it in the palette dialog.
    enum eColorRole : int32_t
    {
        kRoleBase = 0,          // the ground everything else is measured against
        kRoleAccent,            // the one bold color
        kRoleText,

        kRoleSurfaceRaised,     // buttons, tooltips: steps toward contrast
        kRoleSurfaceSunken,     // cards, panels: steps into the base's own end
        kRoleSurfaceWell,       // text fields, deepest inset
        kRoleBorder,            // visible hairlines and outlines
        kRoleBorderSoft,        // dividers inside a surface
        kRoleTextSubtle,        // secondary labels, card headings
        kRoleTextDisabled,      // unavailable / off states
        kRoleHighlightBg,       // selected row fill
        kRoleAccentInk,         // text on an accent fill

        kColorRoleCount,
        kRoleNone = -1          // authored, not derived
    };

    const char* RoleName(eColorRole role);

    // Type scale.
    //
    // A modular scale, ratio 1.25, anchored on Body = 750, with a floor and a ceiling per step. Sizes are
    // relative (ZFontParams::Height() is nScalePoints * gM / 1000), so text is proportional through the
    // middle, stays legible in a small window and doesn't grow absurd full screen on a 4K panel. The clamp
    // is applied by solving back for scale points against the current gM, so nothing downstream of
    // ZFontParams has to know about limits.
    enum eTextRole : int32_t
    {
        kTextMicro = 0,     // uppercase section labels ("COLORS"), densest legible size
        kTextCaption,       // slider and secondary labels
        kTextBody,          // list rows, compact-dialog buttons, general reading text
        kTextSubsection,
        kTextSection,       // toolbar buttons, dialog captions
        kTextTitle,         // dialog titles

        kTextRoleCount
    };

    int64_t     TextScalePoints(eTextRole role);
    int64_t     TextHeight(eTextRole role);         // in pixels, at the current gM
    int64_t     TextWeight(eTextRole role);         // the ramp's weight for the role

    // nWeightOverride < 0 takes the ramp's weight.
    ZFontParams TextFont(eTextRole role, const std::string& sFacename, int64_t nWeightOverride = -1);

    // Shrinks a caption until it fits the box it is drawn into.
    //
    // A font taken from the ramp tracks the window's height and knows nothing about how wide the control
    // ended up, so a control whose width is a share of a row can get large text in a narrow box, and its
    // caption breaks mid-word.
    //
    // Returns the scale points that fit sText into nBoxW x nBoxH, never larger than the style already asks
    // for.
    //
    // bWrap must match the style the text will be drawn with. A wrapping caption only has to fit its widest
    // word across, and its height is that of however many lines the wrapping produces.
    int64_t FitScalePoints(Style style, const std::string& sText, int64_t nBoxW, int64_t nBoxH, bool bWrap);


    // Space scale, clamped like the type ramp. gSpacer is kSpaceSM.
    enum eSpace : int32_t
    {
        kSpaceXS = 0,   // hairline insets, gaps adjacent to a 1px line
        kSpaceSM,       // inside a control
        kSpaceMD,       // padding within a card, gaps between sibling controls
        kSpaceLG,       // generous internal padding
        kSpaceXL,       // between major blocks
        kSpaceXXL,      // dialog outer margin

        kSpaceCount
    };

    int64_t Space(eSpace step);


    // The shared "card" look: a rounded, slightly sunken panel with a hairline outline and a small
    // uppercase heading over a divider.
    int64_t CornerRadius();     // rows, swatches, small rounded things
    int64_t CardRadius();       // the cards themselves: larger, so they read as the outer shape

    // Caption, not Micro: Micro is clamped to 18px, so on a large display an uppercase label at that size
    // gets lost against the card it titles. Its weight is an override, as Caption's own (400) is too light
    // for a small label.
    const eTextRole kCardHeadingRole = kTextCaption;
    const int64_t   kCardHeadingWeight = 600;

    // The height of the header row DrawCardHeading expects.
    int64_t CardHeadingHeight();

    void DrawCard(ZBuffer* pSurface, const ZRect& r);
    void DrawCardHeading(ZBuffer* pSurface, const ZRect& rHeader, const ZRect& rCardBounds, const std::string& sHeading);


    // Finish: how the chrome is drawn, as opposed to what color it is.
    //
    // kFinishClassic is the colorized chrome bitmaps (btnsizable_*.png, slider_*.png, dialog_edge.png).
    //
    // kFinishRazor draws the same controls procedurally: a vertical fill gradient inside a 1px hairline
    // that is bright where light catches the top edge and falls away down the sides, with controls either
    // raised out of the surface (keys) or sunk into it (wells). Everything derives from the palette's
    // roles, so it follows Base and Accent.
    //
    // kFinishStudio is the razor's machinery drawn flat: panels a step off a darker frame, each edged in a
    // hairline and slightly rounded, with keys that show only when pressed or switched on. What marks the
    // one that is on is a catch-light along its top edge (PaintGlint), the same light that marks the
    // current item elsewhere.
    //
    // A scheme names its finish (see NamedScheme), and ComputeLooks() takes it from whichever scheme the
    // palette currently matches. A hand-edited palette matches none and keeps the finish it had.
    enum eFinish : int32_t
    {
        kFinishClassic = 0,
        kFinishRazor,
        kFinishStudio
    };

    extern eFinish gFinish;

    // Razor and studio both draw the chrome where classic blits bitmaps, and most of what follows from that
    // (trays, inset faces, flat captions) doesn't depend on which of the two.
    inline bool DrawnFinish() { return gFinish != kFinishClassic; }

    enum eSurface : int32_t
    {
        kSurfaceBar = 0,    // popup panels, dialog grounds; razor's also carries the specular streak
        kSurfaceKey,        // raised: a button at rest, a slider thumb
        kSurfaceWell,       // sunk: a pressed button, a slider track
        kSurfaceKeyFlat,    // a key with the light off it: a toggle that is off, a button that is unavailable
        kSurfaceKeyLit,     // a key that is switched on: razor tints it toward the accent and lights its bottom edge, studio glints its top
        kSurfaceThumb,      // a key riding in a well: a slider or scrollbar thumb
        kSurfaceFrame,      // a toolbar's own ground: razor's bar; studio's frame, a step darker than the panels on it
        kSurfaceTray        // what a run of keys sits in: razor sinks it as a well, studio raises it as a bordered panel
    };

    // Fills r with the razor finish for that kind of surface. nRadius > 0 rounds the corners named in
    // nCorners (ZBuffer::eCorners) and leaves what is outside them untouched, so the caller must
    // already have the ground there.
    //
    // nSideEdges says which of the left (1) and right (2) sides get the hairline. A key butted against
    // its neighbours in a tray leaves them off where a second line beside the neighbour's would only
    // double the seam.
    void PaintSurface(ZBuffer* pSurface, const ZRect& r, eSurface kind, int64_t nRadius = 0, uint32_t nCorners = 0xf, uint32_t nSideEdges = 3);

    // A small accent light with a soft glow, centered at (cx, cy): a switch knob's "on".
    void PaintIndicatorLight(ZBuffer* pSurface, int64_t cx, int64_t cy, int64_t nRadius);

    // The same light drawn as a checkmark nSize across, centered at (cx, cy): a toggle key's "on".
    void PaintIndicatorCheck(ZBuffer* pSurface, int64_t cx, int64_t cy, int64_t nSize);

    // A switch drawn in rSlot (about 1.9 of its height wide): the knob right and lit when on, left and dark
    // when off.
    void PaintSwitch(ZBuffer* pSurface, const ZRect& rSlot, bool bOn, bool bEnabled = true);

    // The one color that surface averages out to, for fading something back into it.
    uint32_t SurfaceColor(eSurface kind);

    // The razor's catch-light: a 1px line of white along the top edge of r, brightest at the middle and
    // gone 16% in from each end, so it clears any rounded corner. On a razor bar it is light on the metal;
    // in the studio finish it marks the current item (the key that is on, the selected thumbnail, the
    // selected folder).
    void PaintGlint(ZBuffer* pSurface, const ZRect& r);

    // The studio finish's corner radius for a key nKeyHeight tall: about 4px at toolbar sizes. A
    // panel holding keys rounds concentric round them, this plus the gap between.
    int64_t StudioKeyRadius(int64_t nKeyHeight);

    // Direction-aware color derivation.
    //
    // A color's "pole" is whichever end of the luminance range it already sits nearer. Steps are signed
    // relative to that pole, never absolute:
    //      negative -> deeper into the color's own end (darker on a dark theme, lighter on a light one)
    //      positive -> toward the contrasting end
    //
    // An absolute rule ("always darker") inverts the visual hierarchy on a light Base.
    uint32_t LumaOf(uint32_t col);                                  // 0-255, perceptual (Rec.709), gamma-encoded
    bool     IsDarkCol(uint32_t col);                               // luma < 50%

    // WCAG relative luminance, 0-1000: the same Rec.709 weights, but over linearized channels. LumaOf
    // answers "does this color look dark" (which pole it belongs to); this one answers "which of black or
    // white reads better on it". They disagree for saturated mid-luminance colors.
    uint32_t RelLuma(uint32_t col);
    uint32_t LerpCol(uint32_t a, uint32_t b, int64_t n, int64_t d);  // n/d of the way from a to b, alpha too
    uint32_t MixCol(uint32_t a, uint32_t b, int32_t nPercentB);     // nPercentB of the way, keeping a's alpha
    uint32_t Shade(uint32_t col, int32_t nSteps);                   // kShadeStepPercent per step

    // The same hue at full brightness, for a state that has to read as "on" at a glance. An authored accent
    // can be a muted olive or a deep teal, which on a toggle reads as off.
    uint32_t Vivid(uint32_t col);

    const int32_t kShadeStepPercent = 15;

    // Theme-aware icons.
    //
    // An SVG opts in by carrying a <style id="theme"> block and drawing with these classes:
    //      ink / ink-fill          the object       -> kRoleText
    //      accent / accent-fill    the action       -> kRoleAccent
    //      danger / danger-fill    destructive      -> fixed red, not a palette role
    // The block's own contents are the colors the file shows in any other viewer; ThemeSVG replaces them
    // with the active palette's. Files without the block are left untouched, so photo overlays keep their
    // own colors.
    bool ThemeSVG(std::string& sSVG);   // true if the file was themable and has been rewritten
    const uint32_t kIconDangerCol = 0xfff0605d;


    class EditableColor
    {
    public:
        EditableColor(const std::string& _name, uint32_t _default_color) : col(_default_color), name(_name), default_color(_default_color), derive_from(kRoleNone), derive_steps(0), overridden(true) {}
        EditableColor(const std::string& _name, uint32_t _col, uint32_t _default_color) : col(_col), name(_name), default_color(_default_color), derive_from(kRoleNone), derive_steps(0), overridden(true) {}
        EditableColor(const std::string& _encoded_string);
        EditableColor() : col(0), default_color(0), derive_from(kRoleNone), derive_steps(0), overridden(true) {}

        // Recomputed from _from until the user pins it by editing it.
        static EditableColor Derived(const std::string& _name, eColorRole _from, int32_t _steps)
        {
            EditableColor e(_name, 0);
            e.derive_from = _from;
            e.derive_steps = _steps;
            e.overridden = false;
            return e;
        }

        bool IsDerivable() const { return derive_from != kRoleNone; }
        bool IsLive() const { return IsDerivable() && !overridden; }   // still tracking its source

        bool IsDefault() { return IsDerivable() ? !overridden : col == default_color; }

        // Reset puts a derived color back under derivation; pinning it to default_color would freeze
        // whatever Base was when that was set.
        void ResetToDefault()
        {
            if (IsDerivable())
                overridden = false;
            else
                col = default_color;
        }

        uint32_t    col;
        std::string name;

        operator std::string() const;
        uint32_t default_color;

        eColorRole  derive_from;    // kRoleNone: authored
        int32_t     derive_steps;   // signed, relative to derive_from's pole (see Shade)
        bool        overridden;     // pinned by the user, so no longer derived
    };

    typedef std::vector<EditableColor> tColorMap;

    // Works on a color map, not a Palette, as the palette dialog edits a bare tColorMap and has to
    // re-derive after an edit. Single forward pass; an entry may only derive from an earlier role. No-op on
    // a color map that isn't role-ordered.
    void ResolveDerived(tColorMap& colorMap);

    // True only for a map laid out as one entry per eColorRole, in role order: the app palette. Derivation,
    // schemes and GetByRole mean nothing for a palette built from an app's own named colors.
    bool IsRoleOrdered(const tColorMap& colorMap);


    // Selectable schemes: the GUI counterpart of ZLibraries' Style::GetSchemes()/ApplyScheme()
    // (zhelpers/FormatHelpers.h).
    //
    // A scheme carries only the two authored colors. Every other role derives from these, so a scheme can't
    // hold an inconsistent palette, and adding a role doesn't touch the table.
    struct NamedScheme
    {
        const char* name;
        uint32_t    base;
        uint32_t    accent;
        eFinish     finish = kFinishRazor;
    };

    const std::vector<NamedScheme>& GetSchemes();

    // Writes the scheme's two colors into the map's authored entries, pins them (a scheme pick is as
    // deliberate as typing a hex value), and re-derives everything downstream. No-op on a map that isn't
    // role-ordered.
    void ApplyScheme(tColorMap& colorMap, const NamedScheme& scheme);

    // Index of the scheme the map currently matches, or -1 once either authored color has been edited away
    // from it.
    int64_t FindSchemeIndex(const tColorMap& colorMap);

    class Palette
    {
    public:
        // Bump whenever the role set or the meaning of an entry changes. Persistence keys off this and not
        // the color count: a stale payload can have the same number of entries.
        static const int64_t kPaletteVersion = 4;

        Palette() : version(kPaletteVersion) {}
        Palette(const tColorMap& _map);
        Palette(const std::string& _encoded_string);


        bool GetByName(const std::string& name, uint32_t& col);
        uint32_t Get(const std::string& name);

        // Only for role-ordered palettes (the app palette), where entry i is role i. Returns false for one
        // built from an arbitrary color list.
        bool     GetByRole(eColorRole role, uint32_t& col) const;
        uint32_t Get(eColorRole role) const;

        bool IsCompatible() const { return version == kPaletteVersion; }

        // Recomputes every still-live derived entry from its source. Cheap; call after anything changes an
        // authored color.
        void ResolveDerived();

        // Takes the user's choices (current color, and whether it is pinned) from a persisted palette and
        // keeps this one's default_color and derivation rules, so Reset restores the current defaults.
        void AdoptFrom(const Palette& persisted);

        operator std::string() const;

        void to_json(nlohmann::json& j, const Palette& pal)
        {
            j["count"] = pal.mColorMap.size();
            for (int i = 0; i < pal.mColorMap.size(); i++)
            {
                j[i] = (std::string)pal.mColorMap[i];
            }
        }

        void from_json(nlohmann::json& j, Palette& pal)
        {
            mColorMap.clear();
            int count = j["count"];

            mColorMap.resize(count);

            for (int i = 0; i < count; i++)
            {
                mColorMap[i] = EditableColor(j[i]);
            }
        }


        tColorMap mColorMap;
        int64_t   version;
    };
};

// The application chrome palette.
extern ZGUI::Palette gAppPalette;
