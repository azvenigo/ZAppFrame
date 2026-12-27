#include "ZTypes.h"
#include "Resources.h"
#include "ZBuffer.h"
#include "zhelpers/Registry.h"
#include "zhelpers/StringHelpers.h"
#include "ZWinPaletteDialog.h"
#include "lunasvg.h"
#include "ZColor.h"


using namespace std;

cResources  gResources;

tZBufferPtr     gDefaultDialogBackground;
tZBufferPtr     gSliderThumbHorizontal;
tZBufferPtr     gSliderThumbVertical;
tZBufferPtr     gSliderBackground;
tZBufferPtr     gDimRectBackground;
tZBufferPtr     gStandardButtonUpEdgeImage;
tZBufferPtr     gStandardButtonDownEdgeImage;


ZRect           grSliderBgEdge(16, 16, 16 *3, 16 *3);
ZRect           grSliderThumbEdge(9, 8, 43, 44);
ZRect           grDimRectEdge(4, 4, 60, 60);
ZRect           grStandardButtonEdge(5, 5, 50, 50);
ZRect           grDefaultDialogBackgroundEdgeRect(3, 3, 53, 52);


ZRect           grControlPanelArea;
ZRect           grControlPanelTrigger;
int64_t         gnControlPanelButtonHeight;
int64_t         gnControlPanelEdge;


cResources::cResources()
{
}

cResources::~cResources()
{
}

bool cResources::Init(const string& sDefaultResourcePath)
{
    bool bResult = true;

    // A persisted palette is only adopted when its version matches: a matching color count alone says
    // nothing. AdoptFrom takes just the user's own choices (current color, and whether it is pinned) and
    // leaves this build's default_color and derivation rules, so Reset restores the current defaults.
    if (gRegistry.Contains("resources", "palette"))
    {
        ZGUI::Palette persisted(gRegistry.GetValue("resources", "palette"));

        if (persisted.IsCompatible() && persisted.mColorMap.size() == gAppPalette.mColorMap.size())
            gAppPalette.AdoptFrom(persisted);
        else
            gRegistry.Remove(string("resources"), string("palette"));
    }

    gAppPalette.ResolveDerived();
    // Set, not SetDefault: the key is still there when a compatible palette was adopted above, and
    // SetDefault asserts on an existing key.
    gRegistry.Set("resources", "palette", (string)gAppPalette);

    // Kept beside the palette because a hand-edited palette cannot say which finish it wants. Only a scheme
    // can (see ZGUI::eFinish).
    if (gRegistry.Contains("resources", "finish"))
        ZGUI::gFinish = (ZGUI::eFinish)SH::ToInt(gRegistry.GetValue("resources", "finish"));



    // Adjust font sizes based on screen resolution


    gDefaultDialogBackground.reset(new ZBuffer());
    bResult &= AddResource(sDefaultResourcePath + "dialog_edge.png", gDefaultDialogBackground);
    assert(bResult);


    gSliderBackground.reset(new ZBuffer());
    bResult &= AddResource(sDefaultResourcePath+"slider_bg.png",gSliderBackground);
    assert(bResult);

    gSliderThumbHorizontal.reset(new ZBuffer());
    bResult &= AddResource(sDefaultResourcePath+"slider_thumb_h.png",gSliderThumbHorizontal);
    assert(bResult);

    gSliderThumbVertical.reset(new ZBuffer());
    bResult &= AddResource(sDefaultResourcePath + "slider_thumb_v.png", gSliderThumbVertical);
    assert(bResult);


    gStandardButtonUpEdgeImage.reset(new ZBuffer());
    bResult &= AddResource(sDefaultResourcePath+"btnsizable_up.png", gStandardButtonUpEdgeImage);
    assert(bResult);

    gStandardButtonDownEdgeImage.reset(new ZBuffer());
    bResult &= AddResource(sDefaultResourcePath+"btnsizable_down.png", gStandardButtonDownEdgeImage);
    assert(bResult);

    gDimRectBackground.reset(new ZBuffer());
    bResult &= AddResource(sDefaultResourcePath+"slider_bg.png", gDimRectBackground);
    assert(bResult);

    uint32_t nCol = 0;
    if (gAppPalette.GetByRole(ZGUI::kRoleBase, nCol))
        ColorizeResources(nCol);


    gMessageSystem.AddNotification("colorize", this);
    gMessageSystem.AddNotification("show_app_palette", this);
    
    return bResult;
}

bool cResources::Shutdown()
{
    gMessageSystem.RemoveAllNotifications(this);
    gRegistry.Set("resources", "palette", (string)gAppPalette);
    gRegistry.Set("resources", "finish", SH::FromInt((int64_t)ZGUI::gFinish));

    for (auto bufferIt : mBufferResourceMap)
    {
        tZBufferPtr pBuffer = bufferIt.second;
        pBuffer->Shutdown();
    }

    mBufferResourceMap.clear();


    gSliderBackground = nullptr;

    gSliderThumbHorizontal = nullptr;
    gSliderThumbVertical = nullptr;

    gStandardButtonUpEdgeImage = nullptr;

    gStandardButtonDownEdgeImage = nullptr;

    ZOUT_LOCKLESS("cResources::Shutdown() complete");

    return true;
}

bool cResources::AddResource(const string& sName, tZBufferPtr pBuffer)
{
    bool bResult = pBuffer->LoadBuffer(sName);
    ZASSERT(bResult);

    mBufferResourceMap[sName] = pBuffer;

    // An untouched copy of what came off disk, for re-deriving.
    if (bResult && mRawResourceMap.find(sName) == mRawResourceMap.end())
    {
        tZBufferPtr pRaw(new ZBuffer());
        if (pRaw->Init(pBuffer->GetArea().Width(), pBuffer->GetArea().Height()) && pRaw->CopyPixels(pBuffer.get()))
            mRawResourceMap[sName] = pRaw;
    }

    mDerivedResources.push_back(std::make_pair(sName, pBuffer));

    return bResult;
}

tZBufferPtr cResources::GetBuffer(const string& sName)
{
    tBufferResourceMap::iterator it = mBufferResourceMap.find(sName);
    if (it != mBufferResourceMap.end())
    {
        return (*it).second;
    }

    ZASSERT_MESSAGE(false, "No buffer mapped");
    return NULL;
}

namespace
{
    // Mean value (AHSV V, 0-1023) of the mostly-opaque pixels: a bitmap's overall brightness.
    int64_t MeanValue(ZBuffer* pBuf)
    {
        int64_t nTotal = 0, nCount = 0;
        const int64_t nPixels = pBuf->GetArea().Width() * pBuf->GetArea().Height();
        for (int64_t i = 0; i < nPixels; i++)
        {
            const uint32_t nCol = pBuf->mpPixels[i];
            if (ARGB_A(nCol) < 0x80)
                continue;
            nTotal += AHSV_V(COL::ARGB_To_AHSV(nCol));
            nCount++;
        }
        return nCount ? nTotal / nCount : 0;
    }

    // Shifts every pixel's value by nDelta, keeping hue, saturation and alpha. A shift, not a scale, so a
    // bevel's highlight/shadow keep the same contrast with the face.
    void ShiftValue(ZBuffer* pBuf, int64_t nDelta)
    {
        if (nDelta == 0)
            return;

        const int64_t nPixels = pBuf->GetArea().Width() * pBuf->GetArea().Height();
        for (int64_t i = 0; i < nPixels; i++)
        {
            const uint32_t nCol = pBuf->mpPixels[i];
            const uint32_t nHSV = COL::ARGB_To_AHSV(nCol);
            const int64_t nV = std::clamp<int64_t>((int64_t)AHSV_V(nHSV) + nDelta, 0, 1023);     // AHSV's V is 10-bit
            pBuf->mpPixels[i] = COL::AHSV_To_ARGB(ARGB_A(nCol), AHSV_H(nHSV), AHSV_S(nHSV), (uint32_t)nV);
        }
    }
}

bool cResources::ColorizeResources(uint32_t nCol)
{
    uint32_t nHSV = COL::ARGB_To_AHSV(nCol);
    uint32_t nH = AHSV_H(nHSV);
    uint32_t nS = AHSV_S(nHSV);

    // Every derivation starts from the raw asset, so any palette can be reached from any other. The
    // ShiftValue pass below is relative and would stack if repeated.
    for (auto& resource : mDerivedResources)
    {
        tBufferResourceMap::iterator itRaw = mRawResourceMap.find(resource.first);
        if (itRaw != mRawResourceMap.end())
            resource.second->CopyPixels((*itRaw).second.get());

        resource.second->Colorize(nH, nS);
    }

    // The chrome bitmaps are drawn dark, and Colorize only sets hue and saturation. On a light Base each
    // bitmap's brightness is shifted to its role's, or dark buttons would sit under dark icons and
    // captions. Dark schemes keep the brightness as drawn.
    if (!ZGUI::IsDarkCol(nCol))
    {
        auto Target = [](ZGUI::eColorRole role) { return (int64_t)AHSV_V(COL::ARGB_To_AHSV(gAppPalette.Get(role))); };

        // Pressed shares the raised button's shift, so it stays exactly as much darker than up as it
        // was drawn. Measuring it separately would bring it up to the same face brightness.
        const int64_t nButtonShift = Target(ZGUI::kRoleSurfaceRaised) - MeanValue(gStandardButtonUpEdgeImage.get());
        ShiftValue(gStandardButtonUpEdgeImage.get(), nButtonShift);
        ShiftValue(gStandardButtonDownEdgeImage.get(), nButtonShift);

        ShiftValue(gDefaultDialogBackground.get(), Target(ZGUI::kRoleBase) - MeanValue(gDefaultDialogBackground.get()));
        ShiftValue(gSliderThumbHorizontal.get(), Target(ZGUI::kRoleSurfaceRaised) - MeanValue(gSliderThumbHorizontal.get()));
        ShiftValue(gSliderThumbVertical.get(), Target(ZGUI::kRoleSurfaceRaised) - MeanValue(gSliderThumbVertical.get()));

        // gSliderBackground and gDimRectBackground load the same file; each is its own buffer.
        ShiftValue(gSliderBackground.get(), Target(ZGUI::kRoleSurfaceWell) - MeanValue(gSliderBackground.get()));
        ShiftValue(gDimRectBackground.get(), Target(ZGUI::kRoleSurfaceWell) - MeanValue(gDimRectBackground.get()));
    }

    return true;
}


void cResources::OnThemeChanged()
{
    gRegistry.Set("resources", "palette", (string)gAppPalette);
    gRegistry.Set("resources", "finish", SH::FromInt((int64_t)ZGUI::gFinish));

    uint32_t nCol = 0;
    if (gAppPalette.GetByRole(ZGUI::kRoleBase, nCol))
        ColorizeResources(nCol);
}


bool cResources::ReceiveMessage(const ZMessage& message)
{
    string sType = message.GetType();

    if (sType == "colorize")
    {
        ColorizeResources((uint32_t)SH::ToInt(message.GetParam("col")));
        return true;
    }
    else if (sType == "show_app_palette")
    {
        // Chrome colors have to stay opaque, so alpha is locked.
        // "theme_changed" re-themes in place: ZMainWin rebuilds the globals and assets, then runs a
        // compute_looks pass over the window tree.
        ZWinPaletteDialog::ShowPaletteDialog("Application Color Palette", &gAppPalette.mColorMap, ZMessage("theme_changed"), 0, true);
        return true;
    }

    return false;
}

