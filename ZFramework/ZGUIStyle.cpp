#include "ZGUIStyle.h"
#include "ZBuffer.h"
#include "ZDockSkin.h"
#include "zhelpers/StringHelpers.h"
#include <array>
#include <cmath>
#include <cstring>
#include <format>

using namespace std;

// The two authored colors, the Nocturne Amber scheme's pair: deep indigo and amber. They seed gAppPalette
// below, and every other role derives from them. They are what a fresh install and the palette dialog's
// Reset give; a saved palette keeps whatever it holds.
//
// Keep them equal to the first entry of GetSchemes(): a fresh palette takes its finish from the scheme it
// matches, and matching none leaves it on the classic one.
uint32_t        gDefaultDialogFill(0xff1e2130);
uint32_t        gDefaultHighlight(0xffe8a13a);

// Outputs, not inputs: ComputeLooks() overwrites each from its role, so these values only matter between
// static init and the first ComputeLooks().
uint32_t        gDefaultText(0xfff4f2ec);
uint32_t        gDefaultTextAreaFill(0xff888888);
uint32_t        gDefaultTooltipFill(0xaa000088);
uint32_t        gDefaultButtonUnchecked(0x00000000);

int64_t         gM; // see ZGUIStyle.h
int64_t         gnMonitorHeight = 0;
int64_t         gSpacer;
int64_t         gnDPI = 96; // set by the platform's main before anything is laid out

ZFontParams     gDefaultTitleFont;
ZFontParams     gDefaultTextFont;

ZGUI::Style gStyleTooltip;
ZGUI::Style gStyleCaption;
ZGUI::Style gStyleImageCaption;
ZGUI::Style gStyleButton;
ZGUI::Style gStyleSlider;
ZGUI::Style gStyleToggleChecked;
ZGUI::Style gStyleToggleUnchecked;
ZGUI::Style gStyleGeneralText;
ZGUI::Style gDefaultDialogStyle;
ZGUI::Style gDefaultWinTextEditStyle;
ZGUI::Style gDefaultGroupingStyle;
ZGUI::Style gDefaultPanelStyle;

ZGUI::RA_Descriptor gDefaultRAD({}, "full", ZGUI::C, 0.25, 0.25);   

// In role order: entry i is eColorRole i, which makes Palette::GetByRole a plain index and lets
// ResolveDerived work as a single forward pass. The first two are authored; everything below derives from
// them until the user pins it in the palette dialog.
ZGUI::Palette gAppPalette{
{
    { "Base",             gDefaultDialogFill },                                     // kRoleBase
    { "Accent",           gDefaultHighlight },                                      // kRoleAccent

    // Text derives too: a light Base with a pinned pale Text would make the whole app illegible. It
    // resolves to the pole contrasting with Base, pulled slightly back toward Base so it picks up the
    // theme's hue and isn't flat #fff/#000.
    ZGUI::EditableColor::Derived("Text",             ZGUI::kRoleBase,    0),        // kRoleText

    ZGUI::EditableColor::Derived("Surface Raised",  ZGUI::kRoleBase,   +1),         // kRoleSurfaceRaised
    ZGUI::EditableColor::Derived("Surface Sunken",  ZGUI::kRoleBase,   -3),         // kRoleSurfaceSunken
    ZGUI::EditableColor::Derived("Surface Well",    ZGUI::kRoleBase,   -5),         // kRoleSurfaceWell
    ZGUI::EditableColor::Derived("Border",          ZGUI::kRoleBase,   +2),         // kRoleBorder
    ZGUI::EditableColor::Derived("Border Soft",     ZGUI::kRoleBase,   +1),         // kRoleBorderSoft
    ZGUI::EditableColor::Derived("Text Subtle",     ZGUI::kRoleText,    0),         // kRoleTextSubtle
    ZGUI::EditableColor::Derived("Text Disabled",   ZGUI::kRoleText,    0),         // kRoleTextDisabled
    ZGUI::EditableColor::Derived("Highlight Fill",  ZGUI::kRoleAccent,  0),         // kRoleHighlightBg
    ZGUI::EditableColor::Derived("Accent Ink",      ZGUI::kRoleAccent,  0),         // kRoleAccentInk

} };


namespace ZGUI
{
    const char* RoleName(eColorRole role)
    {
        switch (role)
        {
        case kRoleBase:             return "Base";
        case kRoleAccent:           return "Accent";
        case kRoleText:             return "Text";
        case kRoleSurfaceRaised:    return "Surface Raised";
        case kRoleSurfaceSunken:    return "Surface Sunken";
        case kRoleSurfaceWell:      return "Surface Well";
        case kRoleBorder:           return "Border";
        case kRoleBorderSoft:       return "Border Soft";
        case kRoleTextSubtle:       return "Text Subtle";
        case kRoleTextDisabled:     return "Text Disabled";
        case kRoleHighlightBg:      return "Highlight Fill";
        case kRoleAccentInk:        return "Accent Ink";
        default:                    break;
        }
        return "?";
    }

    namespace
    {
        struct TypeStep
        {
            int64_t nScale;     // thousandths of gM (see ZFontParams::Height())
            int64_t nWeight;
            int64_t nMinPx;     // below this, legibility beats proportion
            int64_t nMaxPx;
        };

        // A 1.25 ratio from Body=750: 480 / 600 / 750 / 940 / 1170 / 1465.
        const TypeStep kTypeRamp[kTextRoleCount] =
        {
            {  480, 600,  9, 18 },   // kTextMicro
            {  600, 400, 10, 22 },   // kTextCaption
            {  750, 400, 12, 28 },   // kTextBody
            {  940, 600, 14, 34 },   // kTextSubsection
            { 1170, 600, 16, 42 },   // kTextSection
            { 1465, 700, 20, 54 },   // kTextTitle
        };

        struct SpaceStep
        {
            int64_t nNumer, nDenom;     // of gM
            int64_t nMinPx, nMaxPx;
        };

        // Where white ink and black ink give equal WCAG contrast: sqrt(1.05 * 0.05) - 0.05, in the
        // 0-1000 units RelLuma returns. Above it black wins, below it white does.
        const uint32_t kInkCrossoverLuma = 179;

        const SpaceStep kSpaceRamp[kSpaceCount] =
        {
            { 1, 8,  2, 10 },   // kSpaceXS
            { 1, 4,  4, 18 },   // gSpacer
            { 1, 2,  6, 32 },   // kSpaceMD
            { 3, 4, 10, 48 },   // kSpaceLG
            { 1, 1, 14, 64 },   // kSpaceXL
            { 3, 2, 20, 96 },   // kSpaceXXL
        };
    }

    // Solves back for the scale points that give a clamped pixel height at the current gM, so the clamp
    // works through nScalePoints and no consumer of ZFontParams has to know about minimums.
    int64_t TextScalePoints(eTextRole role)
    {
        if (role < 0 || role >= kTextRoleCount)
        {
            assert(false);
            role = kTextBody;
        }

        const TypeStep& step = kTypeRamp[role];
        if (gM <= 0)
            return step.nScale;     // before ComputeLooks there is nothing to solve against

        const int64_t nRawPx = (step.nScale * gM) / 1000;

        int64_t nClampedPx = nRawPx;
        limit<int64_t>(nClampedPx, step.nMinPx, step.nMaxPx);

        if (nClampedPx == nRawPx)
            return step.nScale;     // proportional range: the exact ramp value

        return std::max<int64_t>(1, (nClampedPx * 1000) / gM);
    }

    int64_t TextHeight(eTextRole role)
    {
        return (TextScalePoints(role) * gM) / 1000;   // as in ZFontParams::Height()
    }

    int64_t TextWeight(eTextRole role)
    {
        if (role < 0 || role >= kTextRoleCount)
        {
            assert(false);
            role = kTextBody;
        }
        return kTypeRamp[role].nWeight;
    }

    ZFontParams TextFont(eTextRole role, const std::string& sFacename, int64_t nWeightOverride)
    {
        return ZFontParams(sFacename, TextScalePoints(role),
                           nWeightOverride < 0 ? TextWeight(role) : nWeightOverride);
    }

    namespace
    {
        // The widest whitespace-delimited token. With wrapping, this is the piece that still has to fit
        // between the box's edges; measuring the whole string would shrink a two-word caption far more than
        // it needs.
        int64_t WidestWord(ZFont* pFont, const std::string& sText)
        {
            int64_t nWidest = 0;

            for (size_t nStart = 0; nStart <= sText.length(); )
            {
                size_t nEnd = sText.find_first_of(" \t\r\n", nStart);
                if (nEnd == std::string::npos)
                    nEnd = sText.length();

                if (nEnd > nStart)
                    nWidest = std::max<int64_t>(nWidest, pFont->StringWidth(sText.substr(nStart, nEnd - nStart)));

                nStart = nEnd + 1;
            }

            return nWidest;
        }
    }

    int64_t FitScalePoints(Style style, const std::string& sText, int64_t nBoxW, int64_t nBoxH, bool bWrap)
    {
        const int64_t nStartScale = style.fp.nScalePoints;

        if (sText.empty() || nBoxW <= 0 || nBoxH <= 0 || nStartScale <= 0 || gM <= 0)
            return nStartScale;

        // Fits against rather less than the raw box, for two reasons.
        //
        // Padding: TextBox::Paint sizes the label with ZFont::Arrange, which measures the text and then
        // inflates by the padding. DrawTextParagraph deflates by it again, but only when pos != C. So the
        // width the renderer wraps against differs from the box by up to twice the horizontal padding, in a
        // direction that depends on the alignment. Reserving too much costs a few percent of glyph height;
        // too little costs a broken word.
        //
        // Measure mismatch: StringWidth is not the function the renderer breaks lines with
        // (CalculateWordsThatFitInWidth) nor the one it truncates with (CalculateLettersThatFitOnLine), and
        // they disagree by a pixel or two, so a fit landing exactly on the boundary still wraps.
        const int64_t nSlack = style.pad.h * 2 + std::max<int64_t>(2, nBoxW / 32);
        const int64_t nFitW = std::max<int64_t>(1, nBoxW - nSlack);
        const int64_t nFitH = std::max<int64_t>(1, nBoxH - style.pad.v * 2);

        // What the text costs in each axis at a given size. With wrap on, the width that matters is the
        // widest word's, and the height is however many lines wrapping produces, counted with the
        // renderer's own CalculateNumberOfLines. A short caption in a narrow button easily runs to three.
        auto Measure = [&](ZFont* pFont, int64_t& nNeedW, int64_t& nNeedH)
        {
            if (bWrap)
            {
                nNeedW = WidestWord(pFont, sText);
                const std::string sGlyphs(ZFont::ToGlyphs(sText));
                nNeedH = pFont->Height() * std::max<int64_t>(1,
                            pFont->CalculateNumberOfLines(nFitW, (const uint8_t*)sGlyphs.data(), sGlyphs.length()));
            }
            else
            {
                nNeedW = pFont->StringWidth(sText);
                nNeedH = pFont->Height();
            }
        };

        tZFontPtr pFont = style.Font();
        if (!pFont)
            return nStartScale;

        const int64_t nGlyphH = pFont->Height();
        if (nGlyphH <= 0)
            return nStartScale;

        int64_t nNeedW = 0, nNeedH = 0;
        Measure(pFont.get(), nNeedW, nNeedH);

        if (nNeedW <= nFitW && nNeedH <= nFitH)
            return nStartScale;     // already fits: never grow

        // A floor, like each ramp step's own nMinPx: below this the caption isn't readable, and clipping a
        // glyph is the better failure.
        const int64_t nMinPx = kTypeRamp[kTextMicro].nMinPx;

        // A first estimate, from whichever axis is over budget.
        int64_t nTryH = nGlyphH;
        if (nNeedW > nFitW && nNeedW > 0)
            nTryH = std::min<int64_t>(nTryH, (nGlyphH * nFitW) / nNeedW);
        if (nNeedH > nFitH && nNeedH > 0)
            nTryH = std::min<int64_t>(nTryH, (nGlyphH * nFitH) / nNeedH);

        // Then verified, as that ratio is only an estimate: glyph advances are integers and carry hinting
        // and kerning, so width does not scale linearly with height, and the line count moves in steps. It
        // is measured again at each candidate size until it is inside the box.
        //
        // Fonts are cached by ZFontSystem, and it converges in a couple of passes; the cap is for a
        // pathological face.
        for (int nGuard = 0; nGuard < 12 && nTryH > nMinPx; nGuard++)
        {
            Style trial(style);
            trial.fp.nScalePoints = std::max<int64_t>(101, (nTryH * 1000) / gM);

            tZFontPtr pTrial = trial.Font();
            if (!pTrial)
                break;

            int64_t nW = 0, nH = 0;
            Measure(pTrial.get(), nW, nH);

            if (nW <= nFitW && nH <= nFitH)
                break;

            // The tighter of "one pixel smaller" and a fresh ratio, so a badly wrong estimate converges
            // quickly.
            int64_t nNext = nTryH - 1;
            if (nW > nFitW && nW > 0)
                nNext = std::min<int64_t>(nNext, (nTryH * nFitW) / nW);
            if (nH > nFitH && nH > 0)
                nNext = std::min<int64_t>(nNext, (nTryH * nFitH) / nH);

            nTryH = std::max<int64_t>(nMinPx, nNext);
        }

        nTryH = std::max<int64_t>(nTryH, nMinPx);

        // Style::Font() asserts scale points above 100.
        return std::max<int64_t>(101, std::min<int64_t>(nStartScale, (nTryH * 1000) / gM));
    }

    int64_t Space(eSpace step)
    {
        if (step < 0 || step >= kSpaceCount)
        {
            assert(false);
            step = kSpaceMD;
        }

        const SpaceStep& s = kSpaceRamp[step];
        int64_t nPx = (gM * s.nNumer) / s.nDenom;
        limit<int64_t>(nPx, s.nMinPx, s.nMaxPx);
        return nPx;
    }


    // Anything much smaller reads as square: it leaves out only a couple of corner pixels.
    int64_t CornerRadius()
    {
        int64_t r = gM / 3;
        limit<int64_t>(r, 5, 10);
        return r;
    }

    // Cards are the biggest rounded shapes on screen, so they read as more rounded than the rows and
    // swatches inside them.
    int64_t CardRadius()
    {
        return CornerRadius() + gM / 4;
    }

    void DrawCard(ZBuffer* pSurface, const ZRect& r)
    {
        if (!pSurface)
            return;

        // DrawRoundedOutline paints the ring and the interior together, in one pass.
        pSurface->DrawRoundedOutline(r, gAppPalette.Get(kRoleBorderSoft), gAppPalette.Get(kRoleSurfaceSunken), CardRadius());
    }

    int64_t CardHeadingHeight()
    {
        return TextHeight(kCardHeadingRole) + Space(kSpaceMD);
    }

    void DrawCardHeading(ZBuffer* pSurface, const ZRect& rHeader, const ZRect& rCardBounds, const std::string& sHeading)
    {
        if (!pSurface)
            return;

        Style headingStyle(gDefaultDialogStyle);
        headingStyle.fp = TextFont(kCardHeadingRole, gDefaultDialogStyle.fp.sFacename, kCardHeadingWeight);
        headingStyle.pos = ILIC;
        headingStyle.look.SetCol(gAppPalette.Get(kRoleTextSubtle));

        ZRect rHeading(rHeader);
        rHeading.left += Space(kSpaceMD);
        headingStyle.Font()->DrawText(pSurface, sHeading, rHeading, &headingStyle);

        ZRect rHeaderLine(rCardBounds.left, rHeader.bottom, rCardBounds.right, rHeader.bottom + 1);
        pSurface->DrawRectAlpha(gAppPalette.Get(kRoleBorderSoft), rHeaderLine);
    }


    eFinish gFinish = kFinishClassic;

    namespace
    {
        // A surface is two vertical gradients: the body, and the 1px hairline around it. The hairline is
        // given as three ARGB overlays (at the top, at nEdgeMidPercent of the way down, and at the bottom),
        // blended over the body color of the same row, so it tracks the fill.
        struct SurfaceLook
        {
            uint32_t nFillTop;
            uint32_t nFillBottom;
            uint32_t nEdgeTop;
            uint32_t nEdgeMid;
            uint32_t nEdgeBottom;
            int64_t  nEdgeMidPercent;
            bool     bStreak;           // specular line along the top edge
            bool     bInnerShadow;      // the lip above a well shading its first few rows
            int32_t  nSheenPercent;     // peak of a soft bright band a third of the way down, which makes a key read as metal
            uint32_t nTint;             // a lit key's light
            int32_t  nTintPercent;      // how far the whole fill leans toward it
            int32_t  nGlowPercent;      // and how far the bottom row does, where the light comes up off the lit edge
        };

        // The studio finish: flat fills and an even hairline, the line light over a dark ground and
        // shade over a light one. A panel (bar, tray) is Base itself and the frame under it a step
        // darker; a key is a step lighter. A key that is on keeps the raised fill and takes the light
        // instead of the accent: a hairline bright along the top and falling away down the sides,
        // with the glint over its middle.
        SurfaceLook StudioLookFor(eSurface kind)
        {
            const uint32_t nBase = gAppPalette.Get(kRoleBase);
            const bool bDark = IsDarkCol(nBase);
            const uint32_t nLine = bDark ? 0x12ffffffu : 0x30000000u;

            auto Flat = [](uint32_t nFill, uint32_t nEdge) { return SurfaceLook{ nFill, nFill, nEdge, nEdge, nEdge, 50, false, false, 0 }; };

            switch (kind)
            {
            case kSurfaceFrame:     return Flat(MixCol(nBase, 0xff000000, bDark ? 30 : 10), bDark ? 0x0dffffffu : 0x1a000000u);
            case kSurfaceKey:       return Flat(MixCol(nBase, 0xffffffff, bDark ? 6 : 70), bDark ? 0x17ffffffu : 0x2b000000u);
            case kSurfaceThumb:     return Flat(MixCol(nBase, 0xffffffff, bDark ? 16 : 100), bDark ? 0x1fffffffu : 0x40000000u);
            case kSurfaceWell:      return Flat(MixCol(nBase, 0xff000000, bDark ? 22 : 6), bDark ? 0x40000000u : 0x24000000u);
            case kSurfaceKeyFlat:   return Flat(nBase, bDark ? 0x0dffffffu : 0x1f000000u);

            case kSurfaceKeyLit:
            {
                SurfaceLook look = Flat(MixCol(nBase, 0xffffffff, bDark ? 9 : 100), 0);
                look.nEdgeTop    = bDark ? 0x29ffffffu : 0x38000000u;
                look.nEdgeMid    = bDark ? 0x12ffffffu : 0x1a000000u;
                look.nEdgeBottom = bDark ? 0x08ffffffu : 0x14000000u;
                look.bStreak = true;
                return look;
            }

            case kSurfaceBar:
            case kSurfaceTray:
            default:                return Flat(nBase, nLine);
            }
        }

        SurfaceLook LookFor(eSurface kind)
        {
            if (gFinish == kFinishStudio)
                return StudioLookFor(kind);

            // The razor's frame is its bar, and its trays are wells sunk into it.
            if (kind == kSurfaceFrame)
                kind = kSurfaceBar;
            else if (kind == kSurfaceTray)
                kind = kSurfaceWell;

            const uint32_t nBase = gAppPalette.Get(kRoleBase);
            const uint32_t nRaised = gAppPalette.Get(kRoleSurfaceRaised);
            const uint32_t nSunken = gAppPalette.Get(kRoleSurfaceSunken);
            const bool bDark = IsDarkCol(nBase);

            SurfaceLook look{};
            switch (kind)
            {
            // The hairlines are light and shade laid over the fill, and which of the two shows depends on
            // the ground: a white catch-light is invisible on a light Base, and the shadow that reads
            // as a soft edge on a dark one is a hard black rule there. So each surface has its edges
            // twice: on a light Base a raised one is outlined in shade all the way round, deepest
            // underneath, and a sunk one is shaded far more gently.
            case kSurfaceKey:
                look = { MixCol(nBase, nRaised, 62), MixCol(nBase, nSunken, 22), bDark ? 0x4dffffffu : 0x1f000000u, bDark ? 0x0dffffffu : 0x2b000000u, bDark ? 0x80000000u : 0x57000000u, 50, false, false, 6 };
                break;

            case kSurfaceWell:
                look = { MixCol(nBase, gAppPalette.Get(kRoleSurfaceWell), 80), MixCol(nBase, nSunken, 60), bDark ? 0xbf000000u : 0x61000000u, bDark ? 0xb0000000u : 0x42000000u, bDark ? 0x17ffffffu : 0xb3ffffffu, 50, false, true, 0 };
                break;

            // The same key with the light off it: half the fall from top to bottom, no sheen, and a
            // fainter catch along its top edge.
            case kSurfaceKeyFlat:
                look = { MixCol(nBase, nRaised, 36), MixCol(nBase, nSunken, 6), bDark ? 0x26ffffffu : 0x14000000u, bDark ? 0x08ffffffu : 0x1c000000u, bDark ? 0x66000000u : 0x38000000u, 50, false, false, 0 };
                break;

            // A key, but one that sits in a well, which is darker than a key's own shaded lower half and
            // the shadow line under it: on a dark Base the bottom of an ordinary key vanishes into the
            // track. So this one stays above Base all the way down and is edged in light all the way round.
            case kSurfaceThumb:
                look = { MixCol(nBase, nRaised, 95), MixCol(nBase, nRaised, 35), bDark ? 0x59ffffffu : 0x38000000u, bDark ? 0x2bffffffu : 0x45000000u, bDark ? 0x24ffffffu : 0x6b000000u, 50, false, false, 6 };
                break;

            // The key at rest with the accent in it: the fill leans toward it, and the bottom edge
            // that is a shadow on every other key is the light here, glowing up into the face.
            case kSurfaceKeyLit:
                look = LookFor(kSurfaceKey);
                look.nTint = 0xff000000 | Vivid(gAppPalette.Get(kRoleAccent));
                look.nTintPercent = 20;
                look.nGlowPercent = 42;
                look.nEdgeBottom = 0xe6000000 | (look.nTint & 0x00ffffff);
                break;

            // White hairlines vanish on a light ground, so there the sides and the bottom edge are
            // drawn in shade instead.
            case kSurfaceBar:
            default:
                look = { nBase, MixCol(nBase, nSunken, 40), 0x38ffffff, bDark ? 0x0bffffffu : 0x14000000u, bDark ? 0x12ffffffu : 0x38000000u, 30, true, false, 0 };
                break;
            }

            // Lit from above: a raised surface is lighter at the top and a sunk one darker, whichever way
            // round the roles fall. On a light Base "sunken" is the lighter color.
            const bool bLighterOnTop = (kind != kSurfaceWell);
            if ((LumaOf(look.nFillTop) < LumaOf(look.nFillBottom)) == bLighterOnTop)
                std::swap(look.nFillTop, look.nFillBottom);

            return look;
        }

        // How far up from the bottom edge a lit key's glow reaches, as a percent of its height.
        const int64_t kGlowReachPercent = 45;

        // An ARGB overlay laid over an opaque color.
        uint32_t Over(uint32_t nGround, uint32_t nOverlay)
        {
            return MixCol(nGround, nOverlay, (int32_t)(ARGB_A(nOverlay) * 100 / 255));
        }
    }

    void PaintSurface(ZBuffer* pSurface, const ZRect& r, eSurface kind, int64_t nRadius, uint32_t nCorners, uint32_t nSideEdges)
    {
        const int64_t w = r.Width();
        const int64_t h = r.Height();
        if (!pSurface || w <= 2 || h <= 2)
            return;

        const SurfaceLook look(LookFor(kind));

        // Both gradients only vary down the surface, so one color per row is resolved up front.
        //
        // Percent black, from the lip down. A light ground takes far less of it before it reads as dirt.
        const bool bDarkGround = IsDarkCol(gAppPalette.Get(kRoleBase));
        const int64_t kInnerShadow[] = { bDarkGround ? 40 : 15, bDarkGround ? 26 : 9, bDarkGround ? 14 : 5, bDarkGround ? 6 : 2 };
        const int64_t nMidRow = std::max<int64_t>(1, (h - 1) * look.nEdgeMidPercent / 100);

        // What a row does to whatever fill it is given: the sheen, the tint, the glow, the lip's shade.
        auto ShadeRow = [&](int64_t y, uint32_t nCol)
        {
            // The sheen: nothing at the top edge, full at 36% of the way down, gone again by 72%.
            // So the fill brightens before it darkens.
            const int64_t nFromBand = std::abs(y * 100 / (h - 1) - 36);
            if (look.nSheenPercent > 0 && nFromBand < 36)
                nCol = LerpCol(nCol, 0xffffffff, look.nSheenPercent * (36 * 36 - nFromBand * nFromBand), 100 * 36 * 36);

            if (look.nTintPercent > 0)
                nCol = MixCol(nCol, look.nTint, look.nTintPercent);

            // The glow: full on the bottom row, falling away as the square of the distance up from it.
            const int64_t nGlowLeft = kGlowReachPercent - (h - 1 - y) * 100 / (h - 1);
            if (look.nGlowPercent > 0 && nGlowLeft > 0)
                nCol = LerpCol(nCol, look.nTint, look.nGlowPercent * nGlowLeft * nGlowLeft, 100 * kGlowReachPercent * kGlowReachPercent);

            if (look.bInnerShadow && y >= 1 && y <= (int64_t)std::size(kInnerShadow))
                nCol = MixCol(nCol, 0xff000000, (int32_t)kInnerShadow[y - 1]);

            return nCol;
        };

        std::vector<uint32_t> fill((size_t)h);
        std::vector<uint32_t> edge((size_t)h);
        for (int64_t y = 0; y < h; y++)
        {
            fill[y] = ShadeRow(y, MixCol(look.nFillTop, look.nFillBottom, (int32_t)(y * 100 / (h - 1))));

            const uint32_t nOverlay = (y <= nMidRow) ? LerpCol(look.nEdgeTop, look.nEdgeMid, y, nMidRow)
                                                     : LerpCol(look.nEdgeMid, look.nEdgeBottom, y - nMidRow, (h - 1) - nMidRow);
            edge[y] = Over(fill[y], nOverlay);
        }

        if (nRadius > 0)
        {
            // As in ZBuffer::DrawRoundedOutline: the whole shape in the hairline, then the body inset by a
            // pixel, leaving only the ring showing.
            pSurface->FillRounded(r, nRadius, [&edge](int64_t, int64_t y) { return edge[y]; }, nCorners);

            ZRect rBody(r);
            rBody.Deflate(0, 1);
            if (nSideEdges & 1)
                rBody.left++;
            if (nSideEdges & 2)
                rBody.right--;

            // A rounded key is lit from its upper left: the fill runs from the light there to the
            // shade at the far corner in a circle round that corner, rather than straight down. A
            // long key finishes the fall within two of its heights, so a wide one is a soft
            // highlight at its left end and not a wash across its whole length. Subtle: it is the
            // key's own fall, or for a flat studio key a few percent either way.
            // Only under the docked chrome (Dock, Studio); the classic layout keeps the straight fall.
            const bool bKey = ZGUI::Dock::gActive && (kind == kSurfaceKey || kind == kSurfaceKeyFlat || kind == kSurfaceKeyLit);
            if (bKey)
            {
                uint32_t nLight = look.nFillTop;
                uint32_t nShade = look.nFillBottom;
                if (nLight == nShade)
                {
                    nLight = MixCol(nLight, 0xffffffff, bDarkGround ? 9 : 40);
                    nShade = MixCol(nShade, 0xff000000, bDarkGround ? 9 : 5);
                }

                // Pull both ends a quarter of the way toward their midpoint.
                const uint32_t nMid = MixCol(nLight, nShade, 50);
                nLight = MixCol(nLight, nMid, 25);
                nShade = MixCol(nShade, nMid, 25);

                const double fReach = std::min(sqrt((double)(w * w + h * h)), (double)h * 2.5);
                const int64_t nX0 = (nSideEdges & 1) ? 1 : 0;

                // One color per step of the fall; each row's own sheen, tint and glow go over it.
                constexpr int64_t kSteps = 64;
                uint32_t ramp[kSteps + 1];
                for (int64_t i = 0; i <= kSteps; i++)
                    ramp[i] = MixCol(nLight, nShade, (int32_t)(i * 100 / kSteps));

                pSurface->FillRounded(rBody, nRadius - 1, [&](int64_t x, int64_t y)
                {
                    const double fDX = (double)(x + nX0);
                    const double fDY = (double)(y + 1);
                    const double t = std::min(1.0, sqrt(fDX * fDX + fDY * fDY) / fReach);
                    return ShadeRow(y + 1, ramp[(int64_t)(t * kSteps + 0.5)]);
                }, nCorners);
            }
            else
            {
                pSurface->FillRounded(rBody, nRadius - 1, [&fill](int64_t, int64_t y) { return fill[y + 1]; }, nCorners);
            }
        }
        else
        {
            // Square: whole rows at a time. A toolbar is the full width of the window, and FillRounded's
            // per-pixel callback is far more work than it needs.
            for (int64_t y = 0; y < h; y++)
            {
                ZRect rRow(r.left, r.top + y, r.right, r.top + y + 1);
                pSurface->Fill(edge[y], &rRow);

                if (y > 0 && y < h - 1)
                {
                    if (nSideEdges & 1)
                        rRow.left++;
                    if (nSideEdges & 2)
                        rRow.right--;
                    pSurface->Fill(fill[y], &rRow);
                }
            }
        }

        if (look.bStreak)
            PaintGlint(pSurface, r);
    }

    void PaintGlint(ZBuffer* pSurface, const ZRect& r)
    {
        const int64_t nInset = r.Width() * 16 / 100;
        const int64_t nSpan = r.Width() - nInset * 2;
        if (!pSurface || nSpan <= 1)
            return;

        for (int64_t x = 0; x < nSpan; x++)
        {
            const int64_t nFromEnd = std::min(x, nSpan - 1 - x);
            const uint32_t nAlpha = (uint32_t)(0xbf * nFromEnd * 2 / nSpan);

            ZRect rPixel(r.left + nInset + x, r.top, r.left + nInset + x + 1, r.top + 1);
            pSurface->FillAlpha((nAlpha << 24) | 0x00ffffff, &rPixel);
        }
    }

    int64_t StudioKeyRadius(int64_t nKeyHeight)
    {
        return std::clamp<int64_t>(nKeyHeight * 2 / 15, 2, 8);
    }

    uint32_t SurfaceColor(eSurface kind)
    {
        const SurfaceLook look(LookFor(kind));
        return MixCol(look.nFillTop, look.nFillBottom, 50);
    }

    void PaintIndicatorCheck(ZBuffer* pSurface, int64_t cx, int64_t cy, int64_t nSize)
    {
        if (!pSurface || nSize < 6)
            return;

        const uint32_t nLight = Vivid(gAppPalette.Get(kRoleAccent)) & 0x00ffffff;
        const uint32_t nHot = MixCol(0xff000000 | nLight, 0xffffffff, 35) & 0x00ffffff;

        // Two strokes, short down and long up, in a box nSize square. The glow reaches as far again
        // as the stroke is wide, so the rect painted is grown by that much.
        const double fS = (double)nSize;
        const double fHalfW = std::max(1.0, fS / 14.0);
        const double fGlow = fHalfW * 3.5;
        const int64_t nPad = (int64_t)ceil(fGlow) + 1;
        const double ax = 0.06 * fS, ay = 0.52 * fS;
        const double bx = 0.38 * fS, by = 0.84 * fS;
        const double qx = 0.94 * fS, qy = 0.14 * fS;

        auto SegDist = [](double px, double py, double x0, double y0, double x1, double y1)
        {
            const double dx = x1 - x0, dy = y1 - y0;
            double t = ((px - x0) * dx + (py - y0) * dy) / (dx * dx + dy * dy);
            t = std::max(0.0, std::min(1.0, t));
            const double ex = px - (x0 + t * dx), ey = py - (y0 + t * dy);
            return sqrt(ex * ex + ey * ey);
        };

        const ZRect r(cx - nSize / 2 - nPad, cy - nSize / 2 - nPad, cx - nSize / 2 + nSize + nPad, cy - nSize / 2 + nSize + nPad);
        pSurface->FillRounded(r, 0, [=](int64_t x, int64_t y)
        {
            const double px = (double)(x - nPad) + 0.5, py = (double)(y - nPad) + 0.5;
            const double d = std::min(SegDist(px, py, ax, ay, bx, by), SegDist(px, py, bx, by, qx, qy));

            // The stroke, antialiased over its last pixel, with a hotter core down its middle.
            if (d <= fHalfW + 0.5)
            {
                const double fCover = std::min(1.0, fHalfW + 0.5 - d);
                const uint32_t nCol = (d < fHalfW * 0.45) ? nHot : nLight;
                return ((uint32_t)(255 * fCover) << 24) | nCol;
            }

            const double fFade = 1.0 - (d - fHalfW) / fGlow;
            const uint32_t nAlpha = (fFade > 0.0) ? (uint32_t)(0x60 * fFade * fFade) : 0;
            return (nAlpha << 24) | nLight;
        }, 0);
    }

    void PaintIndicatorLight(ZBuffer* pSurface, int64_t cx, int64_t cy, int64_t nRadius)
    {
        if (!pSurface || nRadius <= 0)
            return;

        const uint32_t nLight = Vivid(gAppPalette.Get(kRoleAccent)) & 0x00ffffff;

        // The glow: three times the dot's size, falling away as the square of the distance.
        const int64_t nGlow = nRadius * 3;
        const ZRect rGlow(cx - nGlow, cy - nGlow, cx + nGlow + 1, cy + nGlow + 1);
        pSurface->FillRounded(rGlow, nGlow, [=](int64_t x, int64_t y)
        {
            const double fDX = (double)(x - nGlow), fDY = (double)(y - nGlow);
            const double fFade = 1.0 - sqrt(fDX * fDX + fDY * fDY) / (double)nGlow;
            const uint32_t nAlpha = (fFade > 0.0) ? (uint32_t)(0x48 * fFade * fFade) : 0;
            return (nAlpha << 24) | nLight;
        });

        const ZRect rDot(cx - nRadius, cy - nRadius, cx + nRadius + 1, cy + nRadius + 1);
        pSurface->FillRounded(rDot, 0xff000000 | nLight, nRadius);

        // A hot center, so it reads as a light and not a painted dot.
        if (nRadius >= 3)
        {
            const int64_t nHot = nRadius / 2;
            const ZRect rHot(cx - nHot, cy - nHot, cx + nHot + 1, cy + nHot + 1);
            pSurface->FillRounded(rHot, 0xb0000000 | (MixCol(0xff000000 | nLight, 0xffffffff, 45) & 0x00ffffff), nHot);
        }
    }


    // A switch: rSlot is the slot, a little under two of its own heights long, with a round knob
    // riding in it. On, the knob sits at the right with a glowing accent dot at its center and the
    // slot warms toward the left; off, it sits at the left with a dark spot where the light would be.
    void PaintSwitch(ZBuffer* pSurface, const ZRect& rSlot, bool bOn, bool bEnabled)
    {
        if (!pSurface || rSlot.Height() <= 0)
            return;

        const int64_t nSlotH = rSlot.Height();
        const uint32_t nLight = Vivid(gAppPalette.Get(kRoleAccent)) & 0x00ffffff;

        PaintSurface(pSurface, rSlot, kSurfaceWell, nSlotH / 2);

        const int64_t nInset = std::max<int64_t>(2, nSlotH / 10);
        if (bOn && bEnabled)
        {
            // The warmth: a fifth of the accent at the left end, gone by two thirds of the way along.
            ZRect rWarm(rSlot);
            rWarm.Deflate(1, 1);
            const int64_t nFade = rWarm.Width() * 2 / 3;
            pSurface->FillRounded(rWarm, rWarm.Height() / 2, [=](int64_t x, int64_t)
            {
                const uint32_t nAlpha = (x < nFade) ? (uint32_t)(0x33 * (nFade - x) / nFade) : 0;
                return (nAlpha << 24) | nLight;
            });
        }

        const int64_t nKnob = nSlotH - nInset * 2;
        const int64_t nKnobLeft = bOn ? rSlot.right - nInset - nKnob : rSlot.left + nInset;
        const ZRect rKnob(nKnobLeft, rSlot.top + nInset, nKnobLeft + nKnob, rSlot.top + nInset + nKnob);

        ZRect rShadow(rKnob);
        rShadow.Offset(0, 1);
        pSurface->FillRounded(rShadow, 0x70000000, nKnob / 2);
        PaintSurface(pSurface, rKnob, bEnabled ? kSurfaceThumb : kSurfaceKeyFlat, nKnob / 2);

        const int64_t kcx = (rKnob.left + rKnob.right) / 2;
        const int64_t kcy = (rKnob.top + rKnob.bottom) / 2;
        const int64_t nDot = std::max<int64_t>(2, nKnob / 7);
        if (bOn && bEnabled)
            PaintIndicatorLight(pSurface, kcx, kcy, nDot);
        else
            pSurface->FillRounded(ZRect(kcx - nDot, kcy - nDot, kcx + nDot + 1, kcy + nDot + 1), 0xff000000 | Shade(SurfaceColor(kSurfaceThumb), -2), nDot);
    }

    // Rec.709 luma in integer math, weights scaled by 1000.
    uint32_t LumaOf(uint32_t col)
    {
        return (uint32_t)((2126 * ARGB_R(col) + 7152 * ARGB_G(col) + 722 * ARGB_B(col)) / 10000);
    }

    bool IsDarkCol(uint32_t col)
    {
        return LumaOf(col) < 128;
    }

    // WCAG relative luminance, 0-1000: LumaOf with the channels linearized first. Gamma-encoded luma
    // answers "does this look dark"; only the linearized value answers "what reads on it". The two
    // disagree: 0xffe0574a has a LumaOf of 115, which suggests white ink, but white measures 3.7:1 against
    // it and black 6.0:1.
    uint32_t RelLuma(uint32_t col)
    {
        // Built once: sRGB's transfer function is slow to evaluate per lookup, and there are only 256
        // answers.
        static const std::array<uint32_t, 256> kLinear = []
        {
            std::array<uint32_t, 256> table{};
            for (int i = 0; i < 256; i++)
            {
                const double fChannel = i / 255.0;
                const double fLinear = (fChannel <= 0.03928) ? (fChannel / 12.92) : std::pow((fChannel + 0.055) / 1.055, 2.4);
                table[i] = (uint32_t)(fLinear * 100000.0 + 0.5);
            }
            return table;
        }();

        const uint64_t nWeighted = 2126ull * kLinear[ARGB_R(col)] + 7152ull * kLinear[ARGB_G(col)] + 722ull * kLinear[ARGB_B(col)];
        return (uint32_t)(nWeighted / 1000000ull);      // 10000 (weights) * 100000 (table) -> 0-1000
    }

    // Every channel n/d of the way from a to b, n held to 0-d. The one blend: MixCol, the surfaces'
    // gradients and the key caps all come through here.
    uint32_t LerpCol(uint32_t a, uint32_t b, int64_t n, int64_t d)
    {
        if (d <= 0)
            return a;
        limit<int64_t>(n, 0, d);

        auto Channel = [&](uint32_t ca, uint32_t cb) { return (uint32_t)(((int64_t)ca * (d - n) + (int64_t)cb * n) / d); };
        return ARGB(Channel(ARGB_A(a), ARGB_A(b)), Channel(ARGB_R(a), ARGB_R(b)), Channel(ARGB_G(a), ARGB_G(b)), Channel(ARGB_B(a), ARGB_B(b)));
    }

    // Keeps a's alpha: these are opaque surface colors, not blends onto a backdrop.
    uint32_t MixCol(uint32_t a, uint32_t b, int32_t nPercentB)
    {
        return (a & 0xff000000) | (LerpCol(a, b, nPercentB, 100) & 0x00ffffff);
    }

    uint32_t Vivid(uint32_t col)
    {
        const uint32_t nHSV = COL::ARGB_To_AHSV(col);

        // Full value, hue untouched, and a floor under the saturation: brightening a near-gray accent
        // without also saturating it walks it to white. S and V are 0-1023.
        const uint32_t nSat = std::max<uint32_t>(AHSV_S(nHSV), 700);

        return COL::AHSV_To_ARGB((uint8_t)ARGB_A(col), AHSV_H(nHSV), nSat, 1023);
    }

    bool ThemeSVG(std::string& sSVG)
    {
        const size_t nID = sSVG.find("id=\"theme\"");
        if (nID == string::npos)
            return false;

        const size_t nTagStart = sSVG.rfind("<style", nID);
        const size_t nOpenEnd = sSVG.find('>', nID);
        const size_t nClose = sSVG.find("</style>", nID);
        if (nTagStart == string::npos || nOpenEnd == string::npos || nClose == string::npos || nOpenEnd > nClose)
            return false;

        auto Hex = [](uint32_t col) { return std::format("#{:06x}", col & 0x00ffffff); };

        const string sInk = Hex(gAppPalette.Get(kRoleText));
        const string sAccent = Hex(gAppPalette.Get(kRoleAccent));
        const string sDanger = Hex(kIconDangerCol);

        const string sCSS =
            ".ink{stroke:" + sInk + "}.ink-fill{fill:" + sInk + "}"
            ".accent{stroke:" + sAccent + "}.accent-fill{fill:" + sAccent + "}"
            ".danger{stroke:" + sDanger + "}.danger-fill{fill:" + sDanger + "}";

        sSVG.replace(nOpenEnd + 1, nClose - (nOpenEnd + 1), sCSS);

        // Drawn keys sit in trays: smaller faces with more ground round them, on which the usual 1.75
        // stroke reads heavy. A fifth lighter.
        if (DrawnFinish())
        {
            for (const char* pKey : { "stroke-width=\"", "stroke-width:" })
            {
                const size_t nKeyLen = strlen(pKey);
                for (size_t nPos = sSVG.find(pKey); nPos != string::npos; nPos = sSVG.find(pKey, nPos + 1))
                {
                    const size_t nNum = nPos + nKeyLen;
                    char* pEnd = nullptr;
                    const double fWidth = strtod(sSVG.c_str() + nNum, &pEnd);
                    const size_t nNumLen = (size_t)(pEnd - (sSVG.c_str() + nNum));
                    if (nNumLen == 0 || fWidth <= 0.0)
                        continue;

                    sSVG.replace(nNum, nNumLen, std::format("{:.2f}", fWidth * 0.8));
                }
            }
        }

        return true;
    }

    uint32_t Shade(uint32_t col, int32_t nSteps)
    {
        if (nSteps == 0)
            return col;

        // The pole is whichever end this color already sits nearer; contrast is the other end. Negative
        // steps go deeper into the color's own end and positive steps head for contrast, so a light Base
        // darkens where a dark Base lightens, and the hierarchy survives either way.
        const bool bDark = IsDarkCol(col);
        const uint32_t nPole = bDark ? 0xff000000 : 0xffffffff;
        const uint32_t nContrast = bDark ? 0xffffffff : 0xff000000;

        const int32_t nMagnitude = (nSteps < 0) ? -nSteps : nSteps;
        return MixCol(col, (nSteps < 0) ? nPole : nContrast, nMagnitude * kShadeStepPercent);
    }


    uint64_t gnLookGeneration = 1;      // 1 so that a default-initialized 0 stamp never matches

    void ComputeLooks()
    {
        gnLookGeneration++;
        // From the monitor, not the window: full screen they are the same, and a window keeps the monitor's
        // sizes, so its type and icons don't shrink below what the screen shows well.
        gM = (gnMonitorHeight > 0 ? gnMonitorHeight : (int64_t)grFullArea.Height()) / 64;
        gSpacer = gM / 5;
        gSpacer = std::max<int64_t>(gSpacer, 4);

        const std::string sTitleFace("Gadugi");
        const std::string sUIFace("Verdana");

        // Size and weight both come off the ramp: each role's weight is part of what the role means.
        gDefaultTitleFont = TextFont(kTextTitle, sTitleFace);
        gDefaultTextFont = TextFont(kTextMicro, sTitleFace);


        gStyleTooltip = ZGUI::Style(TextFont(kTextSubsection, sUIFace), ZGUI::ZTextLook(ZGUI::ZTextLook::kShadowed, 0xffffffff, 0xffffffff), ZGUI::C, ZGUI::Padding(8, 8, 0xff888888), gDefaultTooltipFill);
        gStyleCaption = ZGUI::Style(TextFont(kTextSection, sTitleFace), ZGUI::ZTextLook(ZGUI::ZTextLook::kShadowed, 0xffffffff, 0xffffffff), ZGUI::C, ZGUI::Padding(), 0x00000000);
        // The same caption, for text that sits on a photo or the black round it. It keeps this white:
        // gStyleCaption below takes the Text role, which on a light theme is near-black and disappears
        // against that ground.
        gStyleImageCaption = gStyleCaption;
        // One face and one weight for everything laid over the photo, with hierarchy from size and gray
        // alone: Gadugi's bold and regular side by side read as two fonts.
        gStyleImageCaption.fp = TextFont(kTextSection, "Segoe UI", 400);
        gStyleButton = ZGUI::Style(TextFont(kTextSection, sUIFace), ZGUI::ZTextLook(ZGUI::ZTextLook::kEmbossed, 0xffffffff, 0xffffffff), ZGUI::C, ZGUI::Padding(), gDefaultDialogFill);
        gStyleSlider = ZGUI::Style(TextFont(kTextCaption, sUIFace), ZGUI::ZTextLook(ZGUI::ZTextLook::kEmbossed, 0xffffffff, 0xffffffff), ZGUI::C, ZGUI::Padding(), gDefaultDialogFill);
        // kShadowed, not kEmbossed. Embossing draws a white highlight copy of the text offset one way and a
        // dark one the other, so every glyph is fringed in white, which dulls its color. A drop shadow
        // leaves the color intact and keeps the text legible over image content.
        gStyleToggleChecked = ZGUI::Style(TextFont(kTextBody, sUIFace), ZGUI::ZTextLook(ZGUI::ZTextLook::kShadowed), ZGUI::C, ZGUI::Padding(), 0x00000000);
        gStyleToggleUnchecked = ZGUI::Style(TextFont(kTextBody, sUIFace), ZGUI::ZTextLook(ZGUI::ZTextLook::kShadowed), ZGUI::C, ZGUI::Padding(), 0x00000000);

        // The one exception to its size's weight: this is body copy at a Section size, and callers that
        // want a heading raise the weight themselves.
        gStyleGeneralText = ZGUI::Style(TextFont(kTextSection, sUIFace, TextWeight(kTextBody)), ZGUI::ZTextLook(ZGUI::ZTextLook::kNormal, 0xffffffff, 0xffffffff), ZGUI::LT, ZGUI::Padding(), 0x00000000, true);
        gDefaultDialogStyle = ZGUI::Style(gDefaultTextFont, ZGUI::ZTextLook(), ZGUI::LT, ZGUI::Padding((int32_t)gSpacer, (int32_t)gSpacer), gDefaultDialogFill, true);
        gDefaultWinTextEditStyle = ZGUI::Style(gDefaultTextFont, ZGUI::ZTextLook(), ZGUI::LT, ZGUI::Padding((int32_t)gSpacer, (int32_t)gSpacer), gDefaultTextAreaFill);
        gDefaultGroupingStyle = ZGUI::Style(TextFont(kTextMicro, sUIFace), ZGUI::ZTextLook(ZGUI::ZTextLook::kEmbossed, 0xffffffff, 0xffffffff), ZGUI::LT, ZGUI::Padding(8, 8));
        gDefaultPanelStyle = ZGUI::Style(gDefaultTitleFont, ZGUI::ZTextLook(ZGUI::ZTextLook::kNormal, 0xff000000, 0xff000000), ZGUI::Unknown, ZGUI::Padding((int32_t)gSpacer, (int32_t)gSpacer));














        gStyleButton.pad.h = (int32_t)gSpacer;
        gStyleButton.pad.v = (int32_t)gSpacer;

        gStyleTooltip.pad.h = (int32_t)gSpacer;
        gStyleTooltip.pad.v = (int32_t)gSpacer;


        gDefaultGroupingStyle.pad.h = (int32_t)std::max<int64_t>(4, (int64_t)(gM / 4));
        gDefaultGroupingStyle.pad.v = (int32_t)std::max<int64_t>(4, (int64_t)(gM / 4));


        gDefaultPanelStyle.pad.h = (int32_t)gSpacer;
        gDefaultPanelStyle.pad.v = (int32_t)gSpacer;


        // Roles first: anything the user hasn't pinned is recomputed from the authored colors here, so
        // every assignment below reads a resolved value.
        gAppPalette.ResolveDerived();

        // A scheme brings its finish with it. A hand-edited palette matches no scheme, and keeps
        // whatever finish it was edited from.
        const int64_t nScheme = FindSchemeIndex(gAppPalette.mColorMap);
        if (nScheme >= 0)
            gFinish = GetSchemes()[nScheme].finish;

        gDefaultDialogFill      = gAppPalette.Get(kRoleBase);
        gDefaultHighlight       = gAppPalette.Get(kRoleAccent);
        gDefaultText            = gAppPalette.Get(kRoleText);
        gDefaultTextAreaFill    = gAppPalette.Get(kRoleSurfaceWell);
        gDefaultTooltipFill     = gAppPalette.Get(kRoleSurfaceRaised);
        gDefaultButtonUnchecked = gAppPalette.Get(kRoleTextDisabled);

        gStyleTooltip.bgCol             = gAppPalette.Get(kRoleSurfaceRaised);
        gStyleButton.bgCol              = gAppPalette.Get(kRoleSurfaceRaised);   // raised, not flush with the dialog
        gDefaultDialogStyle.bgCol       = gAppPalette.Get(kRoleBase);
        gDefaultWinTextEditStyle.bgCol  = gAppPalette.Get(kRoleSurfaceWell);
        gDefaultPanelStyle.bgCol        = gAppPalette.Get(kRoleBase);

        const uint32_t nText = gAppPalette.Get(kRoleText);
        const uint32_t nTextSubtle = gAppPalette.Get(kRoleTextSubtle);

        gStyleCaption.look.SetCol(nText);
        gStyleGeneralText.look.SetCol(nText);
        gStyleButton.look.SetCol(nText);
        gStyleSlider.look.SetCol(nTextSubtle);
        gStyleTooltip.look.SetCol(nText);
        // Subtle, not Disabled: an unchecked toggle is a control in its off state, not an unavailable one,
        // so it has to stay readable. Disabled measures 2.1-2.8:1 against Base across the schemes; Subtle
        // clears the large-text floor (3:1) everywhere.
        gStyleToggleUnchecked.look.SetCol(gAppPalette.Get(kRoleTextSubtle));

        // Checked has to read as "on" at a glance. The accent is picked to work as chrome and can be muted;
        // Vivid() keeps its hue at full brightness.
        gStyleToggleChecked.look.SetCol(Vivid(gDefaultHighlight));
    }


    ZTextLook::ZTextLook(eDeco _decoration, uint32_t _colTop, uint32_t _colBottom)
    {
        decoration = _decoration;
        colTop = _colTop;
        colBottom = _colBottom;
    }

    ZTextLook::ZTextLook(const std::string& s)
    {
        nlohmann::json j = nlohmann::json::parse(s);

        if (j.contains("deco"))
            decoration = j["deco"];

        if (j.contains("colT"))
            colTop = j["colT"];

        if (j.contains("colB"))
            colBottom = j["colB"];
    }

    ZTextLook::operator string() const
    {
        nlohmann::json j;
        j["deco"] = decoration;
        j["colT"] = colTop;
        j["colB"] = colBottom;

        return j.dump();
    }


    Padding::operator string() const
    {
        nlohmann::json j;
        j["v"] = v;
        j["h"] = h;
        j["col"] = col;

        return j.dump();
    }

    Padding::Padding(const std::string& s)
    {
        nlohmann::json j = nlohmann::json::parse(s);

        if (j.contains("h"))
            h = j["h"];

        if (j.contains("v"))
            v = j["v"];

        if (j.contains("col"))
            col = j["col"];
    }

    void Padding::operator = (const Padding& rhs)
    {
        h = rhs.h;
        v = rhs.v;
        col = rhs.col;
    }


    Style::Style(const ZFontParams& _fp, const ZTextLook& _look, ePosition _pos, Padding _pad, uint32_t _bgCol, bool _wrap)
    {
        fp = _fp;
        look = _look;
        pos = _pos;
        pad = _pad;
        bgCol = _bgCol;
        wrap = _wrap;
    }

    Style::Style(const string& s)
    {
        nlohmann::json j = nlohmann::json::parse(s);

        if (j.contains("fp"))
            fp = ZFontParams(j["fp"]);

        if (j.contains("look"))
            look = ZTextLook((string)j["look"]);

        if (j.contains("pos"))
            pos = j["pos"];

        if (j.contains("pad"))
            pad = Padding((string)j["pad"]);

        if (j.contains("bg"))
            bgCol = j["bg"];

        if (j.contains("wrap"))
            wrap = j["wrap"];
    }

    Style::operator string() const
    {
        nlohmann::json j;
        j["fp"] = (string)fp;
        j["look"] = (string)look;
        j["pos"] = pos;
        j["pad"] = (string)pad;
        j["bg"] = bgCol;
        j["wrap"] = wrap;

        return j.dump();
    }

    void Style::operator = (const Style& rhs)
    {
        fp = rhs.fp;
        look = rhs.look;
        pos = rhs.pos;
        pad = rhs.pad;
        bgCol = rhs.bgCol;
        wrap = rhs.wrap;
        if (rhs.mpFont && rhs.mpFont->GetFontParams() == fp)
            mpFont = rhs.mpFont;
    }


    tZFontPtr Style::Font()
    {
        // A style with no font set still draws, in the default one. Not kept in mpFont, so the style picks
        // up its own font as soon as it is given one.
        if (Uninitialized())
            return gpFontSystem->GetFont(fp);

        assert(fp.nScalePoints > 100  && fp.nScalePoints < 500000.0f);
        if (!mpFont || !(mpFont->GetFontParams() == fp))
            mpFont = gpFontSystem->GetFont(fp);

        assert(mpFont);
        assert(mpFont->Height() > 1 && mpFont->Height() < 2000);
        return mpFont;
    }

    EditableColor::EditableColor(const string& _encoded_string)
    {
        nlohmann::json j = nlohmann::json::parse(_encoded_string);

        name = j["n"];
        col = j["c"];
        default_color = j["d"];

        // Payloads from before roles existed carry none of these, and their entries were all authored.
        derive_from  = j.contains("df") ? (eColorRole)(int32_t)j["df"] : kRoleNone;
        derive_steps = j.contains("ds") ? (int32_t)j["ds"] : 0;
        overridden   = j.contains("ov") ? (bool)j["ov"] : true;
    }

    EditableColor::operator string() const
    {
        nlohmann::json j;

        j["n"] = name;
        j["c"] = col;
        j["d"] = default_color;
        j["df"] = (int32_t)derive_from;
        j["ds"] = derive_steps;
        j["ov"] = overridden;

        return j.dump();
    }

    Palette::Palette(const tColorMap& _map)
    {
        mColorMap = _map;
        version = kPaletteVersion;
    }

    bool Palette::GetByRole(eColorRole role, uint32_t& col) const
    {
        if (role < 0 || (size_t)role >= mColorMap.size())
            return false;

        col = mColorMap[role].col;
        return true;
    }

    uint32_t Palette::Get(eColorRole role) const
    {
        uint32_t col = 0xffff8888;   // loud, for when a role is asked of a non-role palette
        if (!GetByRole(role, col))
        {
            assert(false);
        }

        return col;
    }

    void Palette::ResolveDerived()
    {
        ZGUI::ResolveDerived(mColorMap);
    }

    void ResolveDerived(tColorMap& mColorMap)
    {
        for (size_t i = 0; i < mColorMap.size(); i++)
        {
            EditableColor& e = mColorMap[i];
            if (!e.IsLive())
                continue;   // authored, or the user pinned it

            // An entry may reference earlier roles, never later ones.
            if (e.derive_from < 0 || (size_t)e.derive_from >= i)
            {
                assert(false);
                continue;
            }

            const uint32_t nSrc = mColorMap[e.derive_from].col;

            switch ((eColorRole)i)
            {
            // The pole that contrasts with Base, eased 10% back toward it so it carries the theme's hue.
            // This is what keeps a light Base legible.
            case kRoleText:
                e.col = MixCol(IsDarkCol(nSrc) ? 0xffffffff : 0xff000000, nSrc, 10);
                break;

            // Text roles fade toward the ground they sit on, which keeps "subtle" subtle against a dark and
            // a light Base alike.
            case kRoleTextSubtle:
                e.col = MixCol(nSrc, mColorMap[kRoleBase].col, 42);
                break;
            case kRoleTextDisabled:
                e.col = MixCol(nSrc, mColorMap[kRoleBase].col, 66);
                break;

            // Selected rows sit on the sunken card surface, not on Base, so the accent is mixed over that.
            case kRoleHighlightBg:
                e.col = MixCol(mColorMap[kRoleSurfaceSunken].col, nSrc, 26);
                break;

            // Whichever pole reads against the accent fill, by measured contrast. IsDarkCol won't do: a
            // saturated mid-luminance accent (a coral, a lime) can be "dark" by gamma-encoded luma and
            // still need black ink.
            case kRoleAccentInk:
                e.col = RelLuma(nSrc) > kInkCrossoverLuma ? 0xff000000 : 0xffffffff;
                break;

            default:
                e.col = Shade(nSrc, e.derive_steps);
                break;
            }

            e.col |= 0xff000000;   // stands in for real ground, so opaque
        }
    }

    bool IsRoleOrdered(const tColorMap& colorMap)
    {
        if (colorMap.size() < (size_t)kColorRoleCount)
            return false;

        // Matched by name as well as count: an app's own palette of the same length would otherwise be
        // taken for roles and have its colors rewritten by a scheme.
        for (int32_t i = 0; i < kColorRoleCount; i++)
        {
            if (colorMap[i].name != RoleName((eColorRole)i))
                return false;
        }

        return true;
    }

    const std::vector<NamedScheme>& GetSchemes()
    {
        // Dark and light grounds both: the direction-aware rules in Shade()/ResolveDerived() need each.
        //
        // Nocturne Amber is first because its pair is gDefaultDialogFill / gDefaultHighlight, so a fresh
        // palette matches the first entry.
        static const std::vector<NamedScheme> schemes =
        {
            { "Nocturne Amber", 0xff1e2130, 0xffe8a13a },     // the default: indigo, amber
            { "Slate",    0xff2b3540, 0xff5ec8d8 },     // blue-gray, cyan
            { "Charcoal", 0xff55534c, 0xffb7d24a },     // warm charcoal, olive-lime
            { "Ink",      0xff1c1c1c, 0xffe0574a },
            { "Plum",     0xff2a1f33, 0xffd88fd6 },
            { "Nocturne", 0xff1f2233, 0xff9aa8ff },     // deep indigo, periwinkle
            { "Forest",   0xff2f3a33, 0xff8fd694 },     // green-gray, mint
            { "Ocean",    0xff16323c, 0xff4fc3a1 },     // deep teal, aqua
            { "Ember",    0xff33261f, 0xfff0a04b },     // warm brown, amber
            { "Obsidian", 0xff1a1d22, 0xff2f6feb },     // graphite, blue
            { "Graphite", 0xff4a5059, 0xff6f9df3 },     // the same, a step brighter
            { "Paper",    0xfff2efe6, 0xff2f6f4f },     // light
            { "Mist",     0xffe8ecef, 0xff3d6fd1 },     // light
            { "Sand",     0xffece2d0, 0xff9c4a2f },     // light: warm sand, terracotta
            { "Rose",     0xfff4eaea, 0xffa8324f },     // light: pale blush, deep rose

            // The studio finish (see eFinish): flat panels on a darker frame, after Visual Studio.
            { "Studio",       0xff1f1f1f, 0xff7058e8, kFinishStudio },     // near-black, violet just dark enough to take white ink on the status bar
            { "Studio Blue",  0xff2b3d63, 0xffffe27a, kFinishStudio },     // the classic blue, yellow
            { "Studio Light", 0xfff8f8fa, 0xff5b3fd6, kFinishStudio },     // light: cool white, violet
        };

        return schemes;
    }

    void ApplyScheme(tColorMap& colorMap, const NamedScheme& scheme)
    {
        if (!IsRoleOrdered(colorMap))
            return;

        // Pinned, as UpdatePalette() does for a hand-dragged color. Reset is what un-pins, not switching
        // schemes.
        colorMap[kRoleBase].col = scheme.base | 0xff000000;
        colorMap[kRoleBase].overridden = true;

        colorMap[kRoleAccent].col = scheme.accent | 0xff000000;
        colorMap[kRoleAccent].overridden = true;

        ResolveDerived(colorMap);
    }

    int64_t FindSchemeIndex(const tColorMap& colorMap)
    {
        if (!IsRoleOrdered(colorMap))
            return -1;

        // ApplyScheme forces alpha opaque, so it is ignored on the way back, or a palette applied while
        // alpha was locked would never match its own scheme.
        const uint32_t nBase = colorMap[kRoleBase].col | 0xff000000;
        const uint32_t nAccent = colorMap[kRoleAccent].col | 0xff000000;

        const std::vector<NamedScheme>& schemes = GetSchemes();
        for (size_t i = 0; i < schemes.size(); i++)
        {
            if ((schemes[i].base | 0xff000000) == nBase && (schemes[i].accent | 0xff000000) == nAccent)
                return (int64_t)i;
        }

        return -1;
    }

    void Palette::AdoptFrom(const Palette& persisted)
    {
        const size_t nCount = std::min(mColorMap.size(), persisted.mColorMap.size());
        for (size_t i = 0; i < nCount; i++)
        {
            // Matched by name, not position: a reordered payload must not shift saved colors onto the wrong
            // roles.
            if (mColorMap[i].name != persisted.mColorMap[i].name)
                continue;

            mColorMap[i].col = persisted.mColorMap[i].col;
            mColorMap[i].overridden = persisted.mColorMap[i].overridden;
        }

        ResolveDerived();
    }


    bool Palette::GetByName(const string& name, uint32_t& col)
    {
        for (int i = 0; i < mColorMap.size(); i++)
        {
            if (mColorMap[i].name == name)
            {
                col = mColorMap[i].col;
                return true;
            }
        }

        return false;
    }

    uint32_t Palette::Get(const string& name)
    {
        uint32_t col = 0xffff8888;  // loud, for a name that isn't found
        if (!GetByName(name, col))
        {
            assert(false);
        }

        return col;
    }

    Palette::operator string() const
    {
        nlohmann::json j;
        j["ver"] = SH::FromInt(kPaletteVersion);
        j["count"] = SH::FromInt(mColorMap.size());
        for (size_t i = 0; i < mColorMap.size(); i++)
        {
            j[SH::FromInt(i)] = (string)mColorMap[i];
        }

        return j.dump();
    }

    Palette::Palette(const string& _encoded_string)
    {
        mColorMap.clear();
        version = 0;    // an unversioned payload is from before roles; IsCompatible() rejects it
        nlohmann::json j = nlohmann::json::parse(_encoded_string);

        if (j.contains("ver"))
            version = SH::ToInt((std::string)j["ver"]);

        int64_t count = SH::ToInt((std::string)j["count"]);

        mColorMap.resize(count);

        for (int64_t i = 0; i < count; i++)
        {
            mColorMap[i] = EditableColor(j[SH::FromInt(i)]);
        }
    }
};
