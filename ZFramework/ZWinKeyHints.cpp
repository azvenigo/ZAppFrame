#include "ZWinKeyHints.h"
#include "ZFont.h"
#include "ZMessageSystem.h"
#include <algorithm>
#include <cmath>

using namespace std;

ZWinKeyHints::ZWinKeyHints() : mnKeyH(0)
{
    msWinName = "ZWinKeyHints_" + gMessageSystem.GenerateUniqueTargetName();

    // For its keys: the cursor only reaches a window's children through the window. What misses them
    // is handed down to the window underneath (OnMouseDownL and the rest).
    mbAcceptsCursorMessages = true;
    mIdleSleepMS = 30000;   // nothing to do but paint, and a paint wakes it

    mCaptionStyle = gStyleImageCaption;
    mKeyStyle = gStyleCaption;
}

void ZWinKeyHints::Arrange(int64_t nKeyH, ZPoint ptBottomLeft, int64_t nMaxH)
{
    mnKeyH = nKeyH;

    // A legend as narrow as it can get on its cap, which is what decides whether its key has to widen.
    ZGUI::Style smallest(mKeyStyle);
    smallest.fp.nScalePoints = mKeyStyle.fp.nScalePoints * 7 / 10;
    tZFontPtr pSmallest = smallest.Font();
    auto KeyW = [&](const string& sKey) { return ZWinKeyCap::IsArrow(sKey) ? nKeyH : ZWinKeyCap::WidthFor(nKeyH, pSmallest->StringWidth(sKey)); };

    tZFontPtr pFont = mCaptionStyle.Font();
    const int64_t nShadow = std::max<int64_t>(2, pFont->Height() / 10);    // room for the captions' drop shadow
    const int64_t nRowGap = nKeyH / 4;
    const int64_t nTextGap = nKeyH / 3;     // from the key column to the words

    // A hint's picture: as large as fits six keys across and four down, aspect kept, never enlarged.
    mPictures.assign(mHints.size(), nullptr);
    for (size_t i = 0; i < mHints.size(); i++)
    {
        ZBuffer* pSource = mHints[i].pPicture.get();
        const int64_t nSrcW = pSource ? pSource->GetArea().Width() : 0;
        const int64_t nSrcH = pSource ? pSource->GetArea().Height() : 0;
        if (nSrcW <= 0 || nSrcH <= 0)
            continue;

        const double fScale = std::min({ 1.0, (double)(nKeyH * 6) / nSrcW, (double)(nKeyH * 4) / nSrcH });
        tZBufferPtr pPicture(new ZBuffer());
        pPicture->Init(std::max<int64_t>(1, (int64_t)(nSrcW * fScale)), std::max<int64_t>(1, (int64_t)(nSrcH * fScale)));
        if (!pPicture->BltScaledArea(pSource))
            pPicture->BltScaledFast(pSource);
        mPictures[i] = pPicture;
    }

    // Every caption starts at the same x, past the widest key; a key no wider than square stays square.
    int64_t nColumnW = nKeyH;
    int64_t nCaptionW = 0;
    for (size_t i = 0; i < mHints.size(); i++)
    {
        const Hint& hint = mHints[i];
        if (hint.sIcon.empty())
            nColumnW = std::max<int64_t>(nColumnW, KeyW(hint.sKey));
        nCaptionW = std::max<int64_t>(nCaptionW, pFont->StringWidth(hint.sCaption) + nShadow);
        if (mPictures[i])
            nCaptionW = std::max<int64_t>(nCaptionW, mPictures[i]->GetArea().Width() + nShadow);
    }

    mrKeys.clear();
    mrCaptions.clear();
    mrPictures.clear();
    mrModifiers.clear();
    mrPluses.clear();
    mIcons.clear();
    mIcons.resize(mHints.size());

    auto RowH = [&](size_t i) { return nKeyH + nRowGap + (mPictures[i] ? mPictures[i]->GetArea().Height() + nShadow + nRowGap : 0); };

    // How many columns the hints take when none is taller than nLimit. A hint taller than that has its own.
    auto ColumnsFor = [&](int64_t nLimit)
    {
        int64_t nColumns = 1;
        int64_t nColumnH = 0;
        for (size_t i = 0; i < mHints.size(); i++)
        {
            if (nColumnH > 0 && nColumnH + RowH(i) > nLimit)
            {
                nColumns++;
                nColumnH = 0;
            }
            nColumnH += RowH(i);
        }
        return nColumns;
    };

    int64_t nAllRowsH = 0;
    for (size_t i = 0; i < mHints.size(); i++)
        nAllRowsH += RowH(i);

    // As few columns as fit, and then as even as they go, so that a second one isn't a single key.
    int64_t nLimit = nAllRowsH;
    const int64_t nModifiersH = mModifiers.empty() ? 0 : nRowGap + nKeyH;
    if (nMaxH > 0 && nAllRowsH + nModifiersH + nShadow > nMaxH)
    {
        const int64_t nMostH = std::max<int64_t>(nKeyH + nRowGap, nMaxH - nModifiersH - nShadow);
        const int64_t nColumns = ColumnsFor(nMostH);
        nLimit = std::min<int64_t>(nMostH, nAllRowsH / nColumns);
        while (nLimit < nMostH && ColumnsFor(nLimit) > nColumns)
            nLimit++;
    }

    const int64_t nHintW = nColumnW + nTextGap + nCaptionW;
    int64_t nW = mHints.empty() ? 0 : nHintW;
    int64_t nLeft = 0;
    int64_t nTallest = 0;
    int64_t y = 0;
    for (size_t i = 0; i < mHints.size(); i++)
    {
        if (y > 0 && y + RowH(i) > nLimit)
        {
            y = 0;
            nLeft += nHintW + nKeyH / 2;
            nW = nLeft + nHintW;
        }

        const Hint& hint = mHints[i];
        const int64_t nKeyW = hint.sIcon.empty() ? KeyW(hint.sKey) : nKeyH;
        const int64_t nTextLeft = nLeft + nColumnW + nTextGap;
        mrKeys.push_back(ZRect(nLeft, y, nLeft + nKeyW, y + nKeyH));
        mrCaptions.push_back(ZRect(nTextLeft, y, nTextLeft + nCaptionW, y + nKeyH));

        if (!hint.sIcon.empty())
        {
            mIcons[i].imageFilename = hint.sIcon;
            mIcons[i].area = mrKeys[i];
            mIcons[i].style.pos = ZGUI::C;
            mIcons[i].style.pad.h = 0;
            mIcons[i].style.pad.v = 0;
        }

        y += nKeyH + nRowGap;

        ZRect rPicture;
        if (mPictures[i])
        {
            const ZRect rSize(mPictures[i]->GetArea());
            rPicture.Set(nTextLeft, y, nTextLeft + rSize.Width(), y + rSize.Height());
            y += rSize.Height() + nShadow + nRowGap;
        }
        mrPictures.push_back(rPicture);
        nTallest = std::max<int64_t>(nTallest, y);
    }
    y = nTallest;

    // Set a little further off than the rows are from each other: they aren't one more line of the list. A
    // modifier is at least a key and a half wide, as it is on a keyboard.
    if (!mModifiers.empty())
    {
        y += nRowGap;

        const int64_t nPlusW = pFont->StringWidth("+") + nTextGap;
        int64_t x = 0;
        for (size_t i = 0; i < mModifiers.size(); i++)
        {
            if (i > 0)
            {
                mrPluses.push_back(ZRect(x, y, x + nPlusW, y + nKeyH));
                x += nPlusW;
            }

            const int64_t nModW = std::max<int64_t>(nKeyH * 3 / 2, KeyW(mModifiers[i]));
            mrModifiers.push_back(ZRect(x, y, x + nModW, y + nKeyH));
            x += nModW;
        }

        nW = std::max<int64_t>(nW, x);
        y += nKeyH;
    }
    else if (y > 0)
    {
        y -= nRowGap;
    }

    const int64_t nH = std::max<int64_t>(1, y + nShadow);
    nW = std::max<int64_t>(1, nW);
    SetArea(ZRect(ptBottomLeft.x, ptBottomLeft.y - nH, ptBottomLeft.x + nW, ptBottomLeft.y));
}

bool ZWinKeyHints::Init()
{
    if (mbInitted)
        return true;

    // A gesture is only a picture, painted by this window. Every key is a ZWinKeyCap: a button when it has
    // a message, otherwise only a key.
    for (size_t i = 0; i < mHints.size() && i < mrKeys.size(); i++)
    {
        if (!mHints[i].sIcon.empty())
            continue;

        ZWinKeyCap* pKey = new ZWinKeyCap(mHints[i].sKey, false);
        pKey->mLegendStyle = mKeyStyle;
        pKey->msButtonMessage = mHints[i].sMessage;
        pKey->SetArea(mrKeys[i]);
        ChildAdd(pKey);
    }

    for (size_t i = 0; i < mModifiers.size() && i < mrModifiers.size(); i++)
    {
        ZWinKeyCap* pKey = new ZWinKeyCap(mModifiers[i], true);
        pKey->mLegendStyle = mKeyStyle;
        pKey->SetArea(mrModifiers[i]);
        ChildAdd(pKey);
    }

    return ZWin::Init();
}

bool ZWinKeyHints::Paint()
{
    if (!mpParentWin || !mpParentWin->mbVisible)
        return false;
    if (!PrePaintCheck())
        return false;

    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());

    // No ground of its own: whatever the window under it shows now. When that repaints this is
    // invalidated to take the new picture, and its keys after it (ZWin::InvalidateDependents).
    if (!PaintFromParent())
        return true;

    for (ZGUI::ImageBox& icon : mIcons)
    {
        if (!icon.imageFilename.empty())
            icon.Paint(mpSurface.get());
    }

    tZFontPtr pFont = mCaptionStyle.Font();
    for (size_t i = 0; i < mHints.size() && i < mrCaptions.size(); i++)
    {
        const ZRect rText = pFont->Arrange(mrCaptions[i], mHints[i].sCaption, ZGUI::LC);
        pFont->DrawText(mpSurface.get(), mHints[i].sCaption, rText, &mCaptionStyle.look);
    }

    // Shadowed like the captions and framed in their white, so it stands off whatever picture is under it.
    const int64_t nShadow = std::max<int64_t>(2, pFont->Height() / 10);
    for (size_t i = 0; i < mPictures.size() && i < mrPictures.size(); i++)
    {
        if (!mPictures[i])
            continue;

        const ZRect& rPicture = mrPictures[i];
        ZRect rShadow(rPicture);
        rShadow.Offset(nShadow, nShadow);
        mpSurface->FillAlpha(0x66000000, &rShadow);
        mpSurface->Blt(mPictures[i].get(), mPictures[i]->GetArea(), rPicture);

        ZRect rFrame(rPicture);
        rFrame.Inflate(1, 1);
        mpSurface->DrawRectAlpha(0xc0ffffff, rFrame);
    }

    for (const ZRect& rPlus : mrPluses)
    {
        const ZRect rText = pFont->Arrange(rPlus, "+", ZGUI::C);
        pFont->DrawText(mpSurface.get(), "+", rText, &mCaptionStyle.look);
    }

    return ZWin::Paint();
}

// Anything that misses the keys goes to the window underneath, in its own coordinates, as if this
// weren't here.
bool ZWinKeyHints::OnMouseDownL(int64_t x, int64_t y)
{
    return mpParentWin ? mpParentWin->OnMouseDownL(x + mAreaInParent.left, y + mAreaInParent.top) : false;
}

bool ZWinKeyHints::OnMouseUpL(int64_t x, int64_t y)
{
    return mpParentWin ? mpParentWin->OnMouseUpL(x + mAreaInParent.left, y + mAreaInParent.top) : false;
}

bool ZWinKeyHints::OnMouseDownR(int64_t x, int64_t y)
{
    return mpParentWin ? mpParentWin->OnMouseDownR(x + mAreaInParent.left, y + mAreaInParent.top) : false;
}

bool ZWinKeyHints::OnMouseUpR(int64_t x, int64_t y)
{
    return mpParentWin ? mpParentWin->OnMouseUpR(x + mAreaInParent.left, y + mAreaInParent.top) : false;
}

bool ZWinKeyHints::OnMouseMove(int64_t x, int64_t y)
{
    return mpParentWin ? mpParentWin->OnMouseMove(x + mAreaInParent.left, y + mAreaInParent.top) : false;
}

bool ZWinKeyHints::OnMouseWheel(int64_t x, int64_t y, int64_t nDelta)
{
    return mpParentWin ? mpParentWin->OnMouseWheel(x + mAreaInParent.left, y + mAreaInParent.top, nDelta) : false;
}


// ZWinKeyCap

namespace
{
    // A key's parts, from the height of its window. The shadow is cast below the key, inside the
    // window; the cap sits in from the body's sides and top, and the lip is the body showing below it.
    int64_t KeyShadow(int64_t h)    { return std::max<int64_t>(1, h / 24); }
    int64_t CapInsetH(int64_t h)    { return std::max<int64_t>(2, h / 10); }
    int64_t CapInsetTop(int64_t h)  { return std::max<int64_t>(1, h / 18); }
    int64_t CapLip(int64_t h)       { return std::max<int64_t>(2, h / 6); }
    int64_t LegendPad(int64_t h)    { return std::max<int64_t>(1, h / 12); }

    // Dark keys with light legends: the captions beside them are white too, and a dark key keeps its edge
    // on a bright sky. Fixed, not themed: like the captions, they sit on a photo, not on the app.
    //
    // The cap is dished, as a keyboard key's top is. Lit from the upper left, it runs darker to lighter
    // from there to the lower right. The legend is embossed the same way around.
    const uint32_t kShadowCol       = 0x66000000;
    const uint32_t kBodyCol         = 0xff141417;
    const uint32_t kCapULCol        = 0xff3b3b41;
    const uint32_t kCapLRCol        = 0xff4c4c53;
    const uint32_t kDownULCol       = 0xff27272b;
    const uint32_t kDownLRCol       = 0xff323237;
    const uint32_t kCapHighlight    = 0x38ffffff;
    const uint32_t kLegendCol       = 0xffdcdce0;
    const int64_t  kLegendLight     = 0x60;         // the emboss: the legend's light edge, below and right, this much of the way from the cap to white
    const int64_t  kLegendDark      = 0xc0;         //   and its dark one, above and left, this much of the way to black
    int64_t EmbossOffset(int64_t h) { return std::max<int64_t>(1, h / 30); }
}

ZWinKeyCap::ZWinKeyCap(const string& sLegend, bool bHeld) : msLegend(sLegend), mbHeld(bHeld)
{
    msButtonMessage.clear();
}

bool ZWinKeyCap::Init()
{
    const bool bInitted = ZWinBtn::Init();

    // ZWinBtn::Init turns it on. Only a key that does something takes the mouse; any other leaves it to the
    // window under it.
    mbAcceptsCursorMessages = !mbHeld && !msButtonMessage.empty();
    return bInitted;
}

bool ZWinKeyCap::IsArrow(const string& sLegend)
{
    return sLegend == "LEFT" || sLegend == "RIGHT" || sLegend == "UP" || sLegend == "DOWN";
}

int64_t ZWinKeyCap::WidthFor(int64_t nKeyH, int64_t nLegendW)
{
    return std::max<int64_t>(nKeyH, nLegendW + (CapInsetH(nKeyH) + LegendPad(nKeyH)) * 2 + 2);
}

bool ZWinKeyCap::Paint()
{
    if (!mpParentWin || !mpParentWin->mbVisible)
        return false;
    if (!PrePaintCheck())
        return false;

    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());

    // Rounded, with a shadow, so what is under it shows round it.
    if (!PaintFromParent())
        return true;

    const int64_t h = mAreaLocal.Height();
    const ZRect rKey(0, 0, mAreaLocal.Width(), h - KeyShadow(h));
    const int64_t nRadius = std::max<int64_t>(2, h / 6);

    ZRect rShadow(rKey);
    rShadow.Offset(0, KeyShadow(h));
    mpSurface->FillRounded(rShadow, kShadowCol, nRadius);
    mpSurface->FillRounded(rKey, kBodyCol, nRadius);

    // Pressed, the cap sinks into the body: the lip below it mostly goes, and the body shows above it.
    const bool bDown = mbHeld || mDrawState == kDown;
    ZRect rCap(rKey.left + CapInsetH(h), rKey.top + CapInsetTop(h), rKey.right - CapInsetH(h), rKey.bottom - CapLip(h));
    if (bDown)
        rCap.Offset(0, (CapLip(h) - CapInsetTop(h)) * 2 / 3);

    // The dish: corner to corner, upper left to lower right.
    const uint32_t nUL = bDown ? kDownULCol : kCapULCol;
    const uint32_t nLR = bDown ? kDownLRCol : kCapLRCol;
    const int64_t nCapW = rCap.Width();
    const int64_t nCapH = rCap.Height();
    const int64_t nCapRadius = std::max<int64_t>(2, h / 8);
    mpSurface->FillRounded(rCap, nCapRadius, [=](int64_t x, int64_t y) { return ZGUI::LerpCol(nUL, nLR, x * nCapH + y * nCapW, nCapW * nCapH * 2); });

    // Light catching the top edge of a key that is up.
    if (!bDown && rCap.Width() > nCapRadius * 2)
    {
        ZRect rHighlight(rCap.left + nCapRadius, rCap.top, rCap.right - nCapRadius, rCap.top + 1);
        mpSurface->FillAlpha(kCapHighlight, &rHighlight);
    }

    // Embossed as ZTextLook::kEmbossed does it: a dark copy up and left, a light copy down and right, then
    // the legend over both. Drawn here for the strength: kEmbossed's highlight is meant for a pale button.
    // The edges are opaque, mixed from the cap's own middle shade, as a font draws a translucent color at
    // full strength.
    const uint32_t nCapMid = ZGUI::LerpCol(nUL, nLR, 1, 2);
    const int64_t nEmboss = EmbossOffset(h);
    const struct { int64_t nOffset; uint32_t nCol; } passes[] =
    {
        { -nEmboss, ZGUI::LerpCol(nCapMid, 0xff000000, kLegendDark, 0xff) },
        { nEmboss,  ZGUI::LerpCol(nCapMid, 0xffffffff, kLegendLight, 0xff) },
        { 0,        kLegendCol },
    };

    if (IsArrow(msLegend))
    {
        for (const auto& pass : passes)
            PaintArrow(rCap, msLegend, pass.nCol, pass.nOffset);
    }
    else if (!msLegend.empty())
    {
        // Shrunk to fit a cap too narrow for it, down to 70%; Arrange widened any key that needed more.
        ZGUI::Style legend(mLegendStyle);
        const int64_t nAvail = rCap.Width() - LegendPad(h) * 2;
        const int64_t nTextW = legend.Font()->StringWidth(msLegend);
        if (nTextW > nAvail && nTextW > 0 && nAvail > 0)
            legend.fp.nScalePoints = std::max<int64_t>(mLegendStyle.fp.nScalePoints * 7 / 10, mLegendStyle.fp.nScalePoints * nAvail / nTextW);

        tZFontPtr pFont = legend.Font();
        const ZRect rText = pFont->Arrange(rCap, msLegend, ZGUI::C);
        for (const auto& pass : passes)
        {
            ZRect rPass(rText);
            rPass.Offset(pass.nOffset, pass.nOffset);
            ZGUI::ZTextLook look(ZGUI::ZTextLook::kNormal, pass.nCol, pass.nCol);
            pFont->DrawText(mpSurface.get(), msLegend, rPass, &look);
        }
    }

    return ZWin::Paint();
}

// An arrow for the arrow keys, which a font may not have: a head and a shaft, centered on the cap
// (moved nOffset down and right, for the emboss) and pointing sDir. Worked out pointing left, in
// (u along the arrow, v across it), and turned by mapping each pixel into that frame.
void ZWinKeyCap::PaintArrow(const ZRect& rCap, const string& sDir, uint32_t nCol, int64_t nOffset)
{
    const double s = (double)std::min(rCap.Width(), rCap.Height()) * 0.6;
    const double cx = (rCap.left + rCap.right) / 2.0 + nOffset;
    const double cy = (rCap.top + rCap.bottom) / 2.0 + nOffset;

    const double fHeadL = s * 0.45;     // tip to the back of the head
    const double fHeadW = s * 0.42;     // half the head's width at its back
    const double fShaftW = s * 0.1;     // half the shaft's thickness

    const bool bVertical = (sDir == "UP" || sDir == "DOWN");
    const bool bFlip = (sDir == "RIGHT" || sDir == "DOWN");

    mpSurface->FillShape(rCap, nCol, [=](double x, double y)
    {
        double u = bVertical ? y - cy : x - cx;
        const double v = bVertical ? x - cx : y - cy;
        if (bFlip)
            u = -u;

        const double fFromTip = u + s / 2.0;
        if (fFromTip < 0.0 || u > s / 2.0)
            return false;

        if (fFromTip <= fHeadL && fabs(v) <= fFromTip / fHeadL * fHeadW)
            return true;    // the head, widening from the tip

        return fFromTip >= fHeadL * 0.9 && fabs(v) <= fShaftW;   // the shaft, from just inside the head
    });
}
