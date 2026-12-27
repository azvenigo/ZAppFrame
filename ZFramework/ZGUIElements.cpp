#include "ZGUIElements.h"
#include "zhelpers/StringHelpers.h"
#include "ZScreenBuffer.h"
#include "ZTimer.h"
#include "ZGUIStyle.h"
#include "ZEmbedded.h"
#include <filesystem>
#include <algorithm>

using namespace std;

namespace ZGUI
{
    // Has to compute exactly what Paint below does as rDstBounds, or a caller restores the wrong region.
    ZRect TextBox::PaintBounds()
    {
        const std::lock_guard<std::mutex> lock(clearMutex);

        if (sText.empty() || !visible || style.Uninitialized())
            return ZRect();

        ZRect rDst(area);
        if (rDst.Width() == 0 || rDst.Height() == 0)
            return ZRect();     // Paint uses the whole target here, whose bounds the caller knows

        // On a copy: Paint changes the live style in this case, and asking where it would draw must not.
        Style s(style);
        if (s.pos == ZGUI::Fit)
            s.fp.nScalePoints = ZFontParams::ScalePoints(rDst.Height() / 2);

        ZRect rText, rFootnote;
        ZRect rDstLabel(LabelRect(s, rDst, rText, rFootnote));
        return rDstLabel.UnionRect(shadow.Bounds(rDstLabel));
    }

    // Both blocks' sizes at a given inner width: wrapped where their style wraps, one line where not.
    static ZRect BlockRect(Style& s, const string& sText, int64_t nWidth)
    {
        return s.wrap ? s.Font()->StringRect(sText, nWidth) : s.Font()->StringRect(sText);
    }

    int64_t TextBox::FootnoteGap()
    {
        return footnoteStyle.wrap ? footnoteStyle.Font()->Height() / 2 : 0;
    }

    ZRect TextBox::FootnotedArea(int64_t nMaxWidth)
    {
        const int64_t nInner = nMaxWidth - style.pad.h * 2;
        const int64_t w = std::min<int64_t>(nInner, std::max<int64_t>(BlockRect(style, sText, nInner).Width(), BlockRect(footnoteStyle, sFootnote, nInner).Width()));
        const int64_t h = BlockRect(style, sText, w).Height() + FootnoteGap() + BlockRect(footnoteStyle, sFootnote, w).Height();
        return ZRect(0, 0, w + style.pad.h * 2, h + style.pad.v * 2);
    }

    ZRect TextBox::LabelRect(Style& textStyle, const ZRect& rArea, ZRect& rText, ZRect& rFootnote)
    {
        rFootnote.Set(0, 0, 0, 0);
        if (sFootnote.empty())
        {
            rText = textStyle.Font()->Arrange(rArea, sText, textStyle.pos, textStyle.pad.h, textStyle.pad.v);
            return rText;
        }

        // With a footnote the box is `area` exactly (FootnotedArea sizes it): the text in its padded
        // band at the top, placed by its pos, and the footnote under it.
        const int64_t nInner = rArea.Width() - textStyle.pad.h * 2;
        const int64_t nTextH = BlockRect(textStyle, sText, nInner).Height();
        rText.Set(rArea.left, rArea.top, rArea.right, rArea.top + nTextH + textStyle.pad.v * 2);
        rFootnote.Set(rArea.left + textStyle.pad.h, rText.bottom - textStyle.pad.v + FootnoteGap(), rArea.right - textStyle.pad.h, rArea.bottom - textStyle.pad.v);
        return rArea;
    }

    bool TextBox::Paint(ZBuffer* pDst)
    {
        const std::lock_guard<std::mutex> lock(clearMutex);

        if (sText.empty() || !visible || style.Uninitialized())
        {
            mrLastPainted.Set(0, 0, 0, 0);
            return true;
        }

        assert(pDst);
        ZRect rDst(area);

        if (rDst.Width() == 0 || rDst.Height() == 0)
        {
            rDst = pDst->GetArea();
        }

        if (style.pos == ZGUI::Fit)
            style.fp.nScalePoints = ZFontParams::ScalePoints(rDst.Height()/2);

        assert(!sText.empty());
        assert(style.fp.nScalePoints > 0);



        ZRect rRenText, rRenFootnote;
        ZRect rDstLabel(LabelRect(style, rDst, rRenText, rRenFootnote));
        ZRect rDstShadow(shadow.Bounds(rDstLabel));
        ZRect rDstBounds(rDstLabel.UnionRect(rDstShadow));


        ZRect rRendered(rDstBounds.Size());
        ZRect rRenLabel(rDstLabel);
        rRenLabel.Offset(-rDstBounds.TL());

        tRect rRenShadow(rDstShadow);
        rRenShadow.Offset(-rDstBounds.TL());

        rRenText.Offset(-rDstBounds.TL());
        rRenFootnote.Offset(-rDstBounds.TL());

        bool bDrawShadow = ARGB_A(shadow.col) > 0;

        // the offset into the rendered buffer
        if (IsInvalid())
        {
            bool bForceShadowRender = (renderedText != sText) || (renderedFootnote != sFootnote) || (renderedFootnoteStyle != footnoteStyle) || (renderedStyle != style) || (renderedBuf.GetArea().Size() != rDstBounds.Size());

            renderedText = sText;
            renderedFootnote = sFootnote;
            renderedFootnoteStyle = footnoteStyle;
            renderedStyle = style;

            renderedBuf.Init(rRendered.Width(), rRendered.Height());
            renderedBuf.mbHasAlphaPixels = true;

            if (ARGB_A(style.bgCol) > 0xf0)
            {
                renderedBuf.Fill(style.bgCol, &rRendered);
            }
            else if (ARGB_A(style.bgCol) > 0x0f)
            {
                if (blurBackground > 0.0)
                {
                    renderedBuf.CopyPixels(pDst, rDstBounds, renderedBuf.GetArea());
                    uint32_t* pStart = renderedBuf.mpPixels;
                    uint32_t* pEnd = pStart + renderedBuf.GetArea().Width() * renderedBuf.GetArea().Height();
                    while (pStart < pEnd)
                    {
                        *pStart = (*pStart | 0xff000000); // opaque
                        pStart++;
                    }

                    renderedBuf.FillAlpha(style.bgCol, &rRenLabel);
                    renderedBuf.Blur(blurBackground, 3.0f, &rRenLabel);
                }
                else
                    renderedBuf.Fill(style.bgCol, &rRenLabel);
            }
            else
                renderedBuf.Fill(0);

            if (ARGB_A(style.pad.col) > 0x00)
                renderedBuf.DrawRectAlpha(style.pad.col, rRenLabel);

            auto drawText = [&]()
            {
                style.Font()->DrawTextParagraph(&renderedBuf, sText, rRenText, &renderedStyle);
                if (!sFootnote.empty())
                {
                    if (footnoteStyle.wrap)
                    {
                        Style s(footnoteStyle);
                        s.pos = ZGUI::LT;
                        s.pad = {};
                        footnoteStyle.Font()->DrawTextParagraph(&renderedBuf, sFootnote, rRenFootnote, &s);
                    }
                    else
                    {
                        footnoteStyle.Font()->DrawText(&renderedBuf, sFootnote, ZGUI::Arrange(footnoteStyle.Font()->StringRect(sFootnote), rRenFootnote, ZGUI::CT, 0, 0), &footnoteStyle.look);
                    }
                }
            };
            drawText();

            if (bDrawShadow)
            {
                // The shadow falls behind the box, not across it: keep the finished box and put it back
                // over the shadow.
                ZBuffer label;
                label.Init(rRenLabel.Width(), rRenLabel.Height());
                label.CopyPixels(&renderedBuf, rRenLabel, label.GetArea());

                shadow.Render(&renderedBuf, rRenLabel, bForceShadowRender);
                shadow.Paint(&renderedBuf, rRenShadow.TL());

                renderedBuf.CopyPixels(&label, label.GetArea(), rRenLabel);
            }
        }

        mrLastPainted = rDstBounds;

        return pDst->Blt(&renderedBuf, renderedBuf.GetArea(), rDstBounds, nullptr, ZBuffer::kAlphaDest);
    }

    void TextBox::Paint(ZBuffer* pDst, tTextboxMap& textBoxMap)
    {
        for (auto& t : textBoxMap)
            t.second.Paint(pDst);
    }


    ToolTip::ToolTip()
    {
    }

    void ToolTip::GetOverlayRects(tRectList& outList)
    {
        // Where it is about to draw, and where it drew last, as the text box measures them, shadow
        // included. Empty rects are ignored by the caller.
        outList.push_back(mTextbox.PaintBounds());
        outList.push_back(mTextbox.mrLastPainted);
    }

    bool ToolTip::Paint(ZBuffer* pDst)
    {
        if (!mTextbox.visible || mTextbox.sText.empty())
        {
            mTextbox.mrLastPainted.Set(0, 0, 0, 0);
            return true;
        }

        if (mTextbox.area != renderedArea || mTextbox.sText != renderedText)
        {
            renderedArea = mTextbox.area;
            renderedText = mTextbox.sText;
            mTextbox.renderedText.clear();  // forces a re-render
        }

        mTextbox.Paint(pDst);

        return true;
    }




    Shadow::Shadow(uint32_t _col, float _radius)
    {
        col = _col;
        radius = _radius;
    }

    ZRect Shadow::Bounds(ZRect r)
    {
        int64_t spreadPixels = (int64_t)radius * 2; 
        r.Inflate(spreadPixels, spreadPixels);
        r.Offset(offset.x, offset.y);
        return r;
    }


    bool Shadow::Render(ZBuffer* pSrc, ZRect rCastSrc, bool bForceInvalid)
    {
        if (!pSrc)
            return false;

        if (bForceInvalid || IsInvalid())
        {
            ZRect rBounds(Bounds(rCastSrc));
            ZRect rRendered(rBounds.Width(), rBounds.Height());

            renderedShadow.reset(new ZBuffer());
            renderedShadow->Init(rRendered.Width(), rRendered.Height());
            renderedShadow->mbHasAlphaPixels = true;

            ZRect rDst(ZGUI::Arrange(rCastSrc, rRendered, ZGUI::C));
            renderedShadow->Blt(pSrc, rCastSrc, rDst, nullptr, ZBuffer::kAlphaSource);

            uint32_t* pStart = renderedShadow->mpPixels;
            uint32_t* pEnd = pStart + rDst.Area();
            while (pStart < pEnd)
            {
                *pStart = (*pStart & 0xff000000); // every color to black, keeping alpha
                pStart++;
            }

            if (radius > 1.0)
                renderedShadow->Blur(radius, 1.0f);     // fades out over the full radius

            renderedRadius = radius;
        }
        renderedColor = 0;  // forces an update on the next paint

        return true;
    }

    bool Shadow::Paint(ZBuffer* pDst, ZPoint tl)
    {
        if (!pDst || !renderedShadow)
            return false;

        if (renderedColor != col)
        {
            renderedColor = col;

            uint32_t* pStart = renderedShadow->mpPixels;
            uint32_t* pEnd = pStart + renderedShadow->GetArea().Area();
            while (pStart < pEnd)
            {
                *pStart = (*pStart & 0xff000000) | (col &0x00ffffff);
                pStart++;
            }
        }

        ZRect rSrc(renderedShadow->GetArea());
        ZRect rDst(rSrc.OffsetRect(tl));

        uint32_t shadowA = ARGB_A(col);

        pDst->BltAlpha(renderedShadow.get(), rSrc, rDst, shadowA, nullptr, ZBuffer::eAlphaBlendType::kAlphaBlend);
        return true;
    }




    namespace
    {
        std::mutex                          gNamedMutex;
        std::map<std::string, tZBufferPtr>  gNamedImages;
    }

    void SetNamedImage(const std::string& sName, tZBufferPtr pImage)
    {
        const std::lock_guard<std::mutex> lock(gNamedMutex);
        gNamedImages[sName] = pImage;
    }

    // Every pixel counts by its alpha as well as its area, or the colors under the transparent ones
    // (black, in most icons) come through as a dark fringe.
    tZBufferPtr NamedImage(const std::string& sName, int64_t nW, int64_t nH)
    {
        if (!sName.starts_with(kNamedImage) || nW <= 0 || nH <= 0)
            return nullptr;

        tZBufferPtr pSrc;
        {
            const std::lock_guard<std::mutex> lock(gNamedMutex);
            auto it = gNamedImages.find(sName);
            if (it != gNamedImages.end())
                pSrc = it->second;
        }
        if (!pSrc)
            return nullptr;

        const int64_t nSrcW = pSrc->GetArea().Width();
        const int64_t nSrcH = pSrc->GetArea().Height();
        tZBufferPtr pDst(new ZBuffer());
        if (nSrcW <= 0 || nSrcH <= 0 || !pDst->Init(nW, nH))
            return nullptr;

        const uint32_t* pFrom = pSrc->GetPixels();
        uint32_t* pTo = pDst->GetPixels();
        for (int64_t y = 0; y < nH; y++)
        {
            const double y0 = (double)y * nSrcH / nH;
            const double y1 = (double)(y + 1) * nSrcH / nH;
            for (int64_t x = 0; x < nW; x++)
            {
                const double x0 = (double)x * nSrcW / nW;
                const double x1 = (double)(x + 1) * nSrcW / nW;
                double fA = 0, fR = 0, fG = 0, fB = 0, fArea = 0;
                for (int64_t sy = (int64_t)y0; sy < nSrcH && sy < y1; sy++)
                {
                    const double fH = std::min(y1, sy + 1.0) - std::max(y0, (double)sy);
                    for (int64_t sx = (int64_t)x0; sx < nSrcW && sx < x1; sx++)
                    {
                        const double fCover = fH * (std::min(x1, sx + 1.0) - std::max(x0, (double)sx));
                        const uint32_t c = pFrom[sy * nSrcW + sx];
                        const double fWeight = fCover * ARGB_A(c);
                        fArea += fCover;
                        fA += fWeight;
                        fR += fWeight * ARGB_R(c);
                        fG += fWeight * ARGB_G(c);
                        fB += fWeight * ARGB_B(c);
                    }
                }
                pTo[y * nW + x] = fA <= 0 || fArea <= 0 ? 0 :
                    ARGB((uint32_t)(fA / fArea + 0.5), (uint32_t)(fR / fA + 0.5), (uint32_t)(fG / fA + 0.5), (uint32_t)(fB / fA + 0.5));
            }
        }
        pDst->mbHasAlphaPixels = true;
        return pDst;
    }


    bool ImageBox::Load()
    {
        ZDEBUG_OUT("ImageBox::Loading image:", imageFilename, "\n");

        tZBufferPtr buf(new ZBuffer());

        ZRect rDest(RenderRect());

        if (tZBufferPtr pNamed = NamedImage(imageFilename, rDest.Width(), rDest.Height()))
        {
            mRendered = pNamed;
            loadedFilename = imageFilename;
            loadedLookGeneration = gnLookGeneration;
            return true;
        }

        // the size an SVG is rendered at
        buf->Init(rDest.Width(), rDest.Height());

        // A themable SVG (see ZGUI::ThemeSVG) is recolored from the active palette on the way in.
        bool bLoaded = false;
        std::string sExt = std::filesystem::path(imageFilename).extension().string();
        SH::make_lower(sExt);
        if (sExt == ".svg")
        {
            std::string sSVG;
            if (ZEmbedded::Read(imageFilename, sSVG) && !sSVG.empty() && ZGUI::ThemeSVG(sSVG))
                bLoaded = buf->LoadFromSVGData(sSVG);
        }

        if (!bLoaded && !buf->LoadBuffer(imageFilename))
        {
            cerr << "Failed to load image:" << imageFilename << "\n";
            return false;
        }

        // Anything but an SVG loads at its own size.
        if (buf->GetArea().Width() == rDest.Width() && buf->GetArea().Height() == rDest.Height())
        {
            mRendered = buf;
        }
        else
        {
            mRendered.reset(new ZBuffer());
            mRendered->Init(rDest.Width(), rDest.Height());
            mRendered->BltScaled(buf.get());
        }

        loadedFilename = imageFilename;
        loadedLookGeneration = gnLookGeneration;
        return true;
    }

    ZRect ImageBox::RenderRect()
    {
        ZRect rDest(area);
        rDest.Deflate(style.pad.h, style.pad.v);
        return  ZGUI::Arrange(rDest, area, style.pos);
    }


    bool ImageBox::Paint(ZBuffer* pDest)
    {
        if (!visible)
            return true;

        ZRect rDest(RenderRect());

        // A changed file name needs a reload even at the same size: set_image swaps the file on a button
        // that is already rendered. So does a new look generation: a themed SVG is recolored at load time
        // and still shows the previous theme's ink.
        if (mRendered == nullptr || rDest.Width() != mRendered->GetArea().Width() || rDest.Height() != mRendered->GetArea().Height() || loadedFilename != imageFilename || loadedLookGeneration != gnLookGeneration)
        {
            if (!imageFilename.empty() && rDest.Width() > 0 && rDest.Height() > 0)
            {
                if (!Load())
                {
                    cerr << "Can't load then paint imagebox\n";
                    return false;
                }
            }
        }

        if (mRendered)
        {
            ZBuffer* pSrc = mRendered.get();
            if (faded)
            {
                if (mFadedFrom != mRendered)
                    BuildFaded();
                pSrc = mFaded.get();
            }

            pDest->Blt(pSrc, pSrc->GetArea(), rDest);
        }

        return true;
    }

    // Luminance for the gray, and half of each pixel's own alpha. BltAlpha at half strength blends every
    // non-transparent pixel at one flat strength, which turns the antialiased edge into a fringe.
    void ImageBox::BuildFaded()
    {
        const ZRect& rArea = mRendered->GetArea();
        mFaded.reset(new ZBuffer());
        mFaded->Init(rArea.Width(), rArea.Height());

        const uint32_t* pSrc = mRendered->GetPixels();
        uint32_t* pDst = mFaded->GetPixels();
        const int64_t nCount = rArea.Width() * rArea.Height();
        for (int64_t i = 0; i < nCount; i++)
        {
            const uint32_t c = pSrc[i];
            const uint32_t nLum = (ARGB_R(c) * 77 + ARGB_G(c) * 150 + ARGB_B(c) * 29) >> 8;
            pDst[i] = ARGB(ARGB_A(c) / 2, nLum, nLum, nLum);
        }

        mFaded->mbHasAlphaPixels = true;
        mFadedFrom = mRendered;
    }

    void ImageBox::Paint(ZBuffer* pDst, tSVGImageMap& svgImageBoxMap)
    {
        for (auto& i : svgImageBoxMap)
            i.second.Paint(pDst);
    }



    void ZTable::SetRowStyle(int32_t row, const ZGUI::Style& style)
    {
        if (row > mRows.size())
            return;

        auto&& rowIterator = mRows.begin();
        int32_t r = 0;
        for (r = 0; r < row; r++)
        {
            rowIterator++;
        }

        tCellArray& rowArray = *rowIterator;
        for (auto&& cell : rowArray)
        {
            cell.style = style;
        }
        mbAreaNeedsComputing = true;
    }

    void ZTable::SetColStyle(int32_t col, const ZGUI::Style& style)
    {
        for (auto& row : mRows)
        {
            if (col < row.size())
                row[col].style = style;
        }
        mbAreaNeedsComputing = true;
    }

    void ZTable::ComputeAreas(const ZRect& rTarget)
    {
        // widest cell of each column
        mColumnWidths.clear();
        mColumnWidths.resize(mColumns);

        mRowHeights.clear();
        mRowHeights.resize(mRows.size());

        size_t nRow = 0;
        for (auto& row : mRows)
        {
            int32_t nCol = 0;
            int32_t nTallestCell = 0;
            for (auto& s : row)
            {
                int32_t nWidth = (int32_t)s.style.Font()->StringWidth(s.val);
                if (s.style.fp.Height() > nTallestCell)
                    nTallestCell = (int32_t)s.style.fp.Height();

                if (mColumnWidths[nCol] < nWidth)
                    mColumnWidths[nCol] = nWidth;
                nCol++;
            }

            mRowHeights[nRow] = nTallestCell;
            nRow++;
        }

        mrAreaToDrawTo.Set(0, 0, 0, 0);

        int32_t nTotalColumnWidths = mCellStyle.pad.h * 4;  // left and right margins
        for (auto& c : mColumnWidths)
            mrAreaToDrawTo.right += (c + mCellStyle.pad.h);

        int32_t nTotalRowHeights = mCellStyle.pad.v;    // top and bottom margins
        for (auto& r : mRowHeights)
            mrAreaToDrawTo.bottom += (r + mCellStyle.pad.v);

        mrAreaToDrawTo = ZGUI::Arrange(mrAreaToDrawTo, rTarget, mTableStyle.pos, mTableStyle.pad.h, mTableStyle.pad.v);

        mbAreaNeedsComputing = false;
    }

    bool ZTable::Paint(ZBuffer* pDest)
    {
        const std::lock_guard<std::recursive_mutex> lock(mTableMutex);

        if (mbAreaNeedsComputing)
            ComputeAreas(pDest->GetArea());

        if (mTableStyle.bgCol != 0)
            pDest->FillAlpha(mTableStyle.bgCol, &mrAreaToDrawTo);


        int64_t nY = mCellStyle.pad.v;

        // top border

        int64_t nRow = 0;
        for (auto& row : mRows)
        {
            // left border

            size_t nRowHeight = mRowHeights[nRow];

            int32_t nX = mCellStyle.pad.h;
            for (int32_t nCol = 0; nCol < mColumns; nCol++)
            {
                int32_t nColWidth = mColumnWidths[nCol];
                ZCell& cell = row[nCol];
                ZRect rCellArea(0, 0, nColWidth, nRowHeight);
                rCellArea.Offset(nX + mrAreaToDrawTo.left, nY + mrAreaToDrawTo.top);

                ZRect rString = cell.style.Font()->Arrange(rCellArea, cell.val, mCellStyle.pos, mCellStyle.pad.h, mCellStyle.pad.v);
                cell.style.Font()->DrawText(pDest, cell.val, rString, &mCellStyle.look);

                nX += nColWidth + mCellStyle.pad.h;
            }

            // right border
            nY += nRowHeight + mCellStyle.pad.v;
            nRow++;
        }

        // bottom border

        return true;
    }

    void ZTable::AddMultilineRow(std::string& sMultiLine)
    {
        std::stringstream ss;
        ss << sMultiLine;
        std::string s;
        while (std::getline(ss, s, '\n'))
            AddRow(s);
    }


    ZCell* ZTable::ElementAt(int32_t row, int32_t col)
    {
        if (row > mRows.size() || col > mColumns)
            return nullptr;

        auto&& rowIterator = mRows.begin();
        int32_t r = 0;
        for (r = 0; r < row; r++)
        {
            rowIterator++;
        }

        tCellArray& rowArray = *rowIterator;
        if (col > rowArray.size())
            return nullptr;

        return &rowArray[col];
    }
};

namespace ZGUI
{
    void Scrollbar::Set(const ZRect& rTrack, int64_t nContent, int64_t nView, int64_t nPos)
    {
        mrTrack = rTrack;
        mnContent = std::max<int64_t>(0, nContent);
        mnView = std::max<int64_t>(1, nView);
        mnMax = std::max<int64_t>(0, mnContent - mnView);
        mnPos = std::clamp<int64_t>(nPos, 0, mnMax);
    }

    int64_t Scrollbar::ThumbLength(int64_t nLength, int64_t nThickness, double fView)
    {
        const int64_t nMin = std::min<int64_t>(nLength, std::max<int64_t>(nThickness * 2, 12));
        return std::clamp<int64_t>((int64_t)(nLength * std::clamp(fView, 0.0, 1.0)), nMin, std::max<int64_t>(nMin, nLength));
    }

    int64_t Scrollbar::ThumbLen() const
    {
        const int64_t nThick = Vertical() ? mrTrack.Width() : mrTrack.Height();
        return ThumbLength(Length(), nThick, mnContent > 0 ? (double)mnView / (double)mnContent : 1.0);
    }

    int64_t Scrollbar::ThumbStart() const
    {
        const int64_t nRange = Length() - ThumbLen();
        return mnMax > 0 ? nRange * mnPos / mnMax : 0;
    }

    ZRect Scrollbar::ThumbRect() const
    {
        if (!Needed())
            return ZRect();
        const int64_t nStart = ThumbStart();
        const int64_t nLen = ThumbLen();
        if (Vertical())
            return ZRect(mrTrack.left, mrTrack.top + nStart, mrTrack.right, mrTrack.top + nStart + nLen);
        return ZRect(mrTrack.left + nStart, mrTrack.top, mrTrack.left + nStart + nLen, mrTrack.bottom);
    }

    Scrollbar::eHit Scrollbar::HitTest(int64_t x, int64_t y) const
    {
        if (!Needed() || !mrTrack.PtInRect(x, y))
            return kHitNone;
        const int64_t nAt = Along(x, y);
        const int64_t nStart = ThumbStart();
        if (nAt < nStart)
            return kHitPageBack;
        if (nAt >= nStart + ThumbLen())
            return kHitPageForward;
        return kHitThumb;
    }

    int64_t Scrollbar::Press(int64_t x, int64_t y)
    {
        const eHit hit = HitTest(x, y);
        if (mbPressJumps && (hit == kHitPageBack || hit == kHitPageForward))
        {
            mbHolding = true;
            mnGrab = ThumbLen() / 2;
            return DragTo(x, y);
        }

        switch (hit)
        {
        case kHitThumb:
            mbHolding = true;
            mnGrab = Along(x, y) - ThumbStart();
            return mnPos;
        case kHitPageBack:      return std::max<int64_t>(0, mnPos - mnView);
        case kHitPageForward:   return std::min<int64_t>(mnMax, mnPos + mnView);
        default:                return mnPos;
        }
    }

    int64_t Scrollbar::DragTo(int64_t x, int64_t y) const
    {
        const int64_t nRange = Length() - ThumbLen();
        if (!mbHolding || nRange <= 0)
            return mnPos;
        const int64_t nStart = std::clamp<int64_t>(Along(x, y) - mnGrab, 0, nRange);
        return (nStart * mnMax + nRange / 2) / nRange;
    }

    void Scrollbar::Paint(ZBuffer* pDst, bool bHot) const
    {
        if (Needed())
            PaintBar(pDst, mrTrack, ThumbRect(), mbSlim, bHot || mbHolding);
    }

    void Scrollbar::PaintBar(ZBuffer* pDst, const ZRect& rTrack, const ZRect& rThumb, bool bSlim, bool bActive)
    {
        if (!pDst || rTrack.Width() <= 0 || rTrack.Height() <= 0)
            return;

        const bool bVertical = rTrack.Height() >= rTrack.Width();
        const int64_t nThick = bVertical ? rTrack.Width() : rTrack.Height();

        // Slim and at rest: only a hairline thumb along the far edge, out of the list's way.
        if (bSlim && !bActive)
        {
            const int64_t nW = std::min<int64_t>(nThick, std::max<int64_t>(3, nThick / 3));
            ZRect r(rThumb);
            if (bVertical)
                r.left = r.right - nW;
            else
                r.top = r.bottom - nW;
            pDst->FillRounded(r, gAppPalette.Get(kRoleBorder), nW / 2);
            return;
        }

        const int64_t nRadius = nThick / 2;
        ZRect rKey(rThumb);
        rKey.Deflate(1, 1);     // clear of the well's own hairline
        if (DrawnFinish())
        {
            PaintSurface(pDst, rTrack, kSurfaceWell, nRadius);
            PaintSurface(pDst, rKey, kSurfaceThumb, std::max<int64_t>(1, nRadius - 1));
        }
        else
        {
            pDst->FillRounded(rTrack, gAppPalette.Get(kRoleSurfaceSunken), nRadius);
            pDst->FillRounded(rKey, gAppPalette.Get(bActive ? kRoleTextSubtle : kRoleBorder), std::max<int64_t>(1, nRadius - 1));
        }
    }
};
