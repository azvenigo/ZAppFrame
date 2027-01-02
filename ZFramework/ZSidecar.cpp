#include "ZSidecar.h"
#include "ZColor.h"
#include <algorithm>
#include <cmath>

using namespace std;

namespace
{
    // Distance outside a box with round corners.
    double Box(double x, double y, double l, double t, double r, double b, double fRadius)
    {
        const double dx = fabs(x - (l + r) / 2) - (r - l) / 2 + fRadius, dy = fabs(y - (t + b) / 2) - (b - t) / 2 + fRadius;
        return min(max(dx, dy), 0.0) + hypot(max(dx, 0.0), max(dy, 0.0)) - fRadius;
    }

    // Two shapes as one, with an arc of that radius in the corner between them.
    double Join(double a, double b, double fCove)
    {
        return max(fCove, min(a, b)) - hypot(max(fCove - a, 0.0), max(fCove - b, 0.0));
    }
}

namespace ZGUI
{
    void Sidecar::Place(const ZRect& rFrom, const ZRect& rTab, int64_t nW, int64_t nH, const ZRect& rWithin, eSide side, int64_t nGap, int64_t nRadius)
    {
        mrFrom = rFrom;
        mrTab = rTab;
        mSide = side;
        mnGap = max<int64_t>(0, nGap);
        mnRadius = max<int64_t>(0, nRadius);

        const int64_t h = min(nH, rWithin.Height());
        const int64_t y = max(min(rTab.top, rWithin.bottom - h), rWithin.top);
        const int64_t x = side == kRight ? rFrom.right + mnGap : rFrom.left - mnGap - nW;
        mrBody.Set(x, y, x + nW, y + h);

        mnStart = mnEnd = 0;
        const int64_t nCove = mnGap ? min(mnRadius / 2, mnGap / 2) : mnRadius * 2, nKeep = mnRadius + nCove;
        mnStart = (mnGap ? rTab.top - mrBody.top : mrBody.top - rFrom.top) >= nKeep ? nCove : 0;
        mnEnd = (mnGap ? mrBody.bottom - rTab.bottom : rFrom.bottom - mrBody.bottom) >= nKeep ? nCove : 0;

        // One pixel over the line of what it comes out of, which the opening takes away.
        mrWindow = mrBody;
        mrWindow.top = mnGap ? min(mrBody.top, rTab.top) : mrBody.top - mnStart;
        mrWindow.bottom = mnGap ? max(mrBody.bottom, rTab.bottom) : mrBody.bottom + mnEnd;
        if (side == kRight)
            mrWindow.left = rFrom.right - 1;
        else
            mrWindow.right = rFrom.left + 1;
    }

    vector<ZRect> Sidecar::SeeThrough() const
    {
        const int64_t w = mrWindow.Width(), h = mrWindow.Height(), n = mnRadius;
        ZRect rBody(mrBody);
        rBody.Offset(-mrWindow.left, -mrWindow.top);

        vector<ZRect> areas = { ZRect(0, 0, w, rBody.top), ZRect(0, rBody.bottom, w, h) };
        for (const int64_t x : { rBody.left, rBody.right - n })
        {
            if (mnGap == 0 && (x == rBody.left) == (mSide == kRight))
                continue;       // joined to the panel all along
            areas.push_back(ZRect(x, rBody.top, x + n, rBody.top + n));
            areas.push_back(ZRect(x, rBody.bottom - n, x + n, rBody.bottom));
        }
        // Beside the neck. Flush, it is only the line, and only where the body is past the panel's end.
        areas.push_back(mSide == kRight ? ZRect(0, rBody.top, rBody.left, rBody.bottom) : ZRect(rBody.right, rBody.top, w, rBody.bottom));

        areas.erase(remove_if(areas.begin(), areas.end(), [](const ZRect& r) { return r.Width() <= 0 || r.Height() <= 0; }), areas.end());
        return areas;
    }

    double Sidecar::Outside(double x, double y) const
    {
        const double fRadius = (double)mnRadius;
        const double fFrom = Box(x, y, (double)mrFrom.left, (double)mrFrom.top, (double)mrFrom.right, (double)mrFrom.bottom, min(fRadius, mrFrom.Height() / 2.0));
        if (mnGap == 0)
        {
            // The body runs on into the panel, but for a part of it that is past the panel's end.
            const double fInto = y > mrFrom.top + fRadius && y < mrFrom.bottom - fRadius ? 100.0 : 1.0;
            const double fBody = Box(x, y, mrBody.left - (mSide == kRight ? fInto : 0), (double)mrBody.top, mrBody.right + (mSide == kLeft ? fInto : 0), (double)mrBody.bottom, fRadius);
            return Join(fBody, fFrom, (double)(y < (mrBody.top + mrBody.bottom) / 2.0 ? mnStart : mnEnd));
        }

        // The tab runs straight on into the body, past its round corners. Where one's side is level with the
        // other's the line goes on, and where it isn't a small cove takes it round.
        const double fBody = Box(x, y, (double)mrBody.left, (double)mrBody.top, (double)mrBody.right, (double)mrBody.bottom, fRadius);
        const double fOver = fRadius * 2 + 4.0;
        const double l = mSide == kRight ? (double)mrTab.left : mrBody.right - fOver, r = mSide == kRight ? mrBody.left + fOver : (double)mrTab.right;
        const double fTab = Box(x, y, l, (double)mrTab.top, r, (double)mrTab.bottom, min(fRadius, mrTab.Height() / 2.0));
        const int64_t nCove = y < (mrTab.top + mrTab.bottom) / 2.0 ? mnStart : mnEnd;
        return min(fFrom, nCove > 0 ? Join(fBody, fTab, (double)nCove) : min(fBody, fTab));
    }

    void Sidecar::PaintFrom(ZBuffer* pDst, int64_t x, int64_t y, uint32_t nFill, uint32_t nLine) const
    {
        if (!pDst)
            return;
        const ZRect rArea(pDst->GetArea());
        for (int64_t j = 0; j < mrFrom.Height(); j++)
        {
            for (int64_t i = 0; i < mrFrom.Width(); i++)
            {
                if (!rArea.PtInRect(x + i, y + j))
                    continue;
                const double fOut = Outside(mrFrom.left + i + 0.5, mrFrom.top + j + 0.5);
                const double fShape = clamp(0.5 - fOut, 0.0, 1.0), fInside = clamp(-0.5 - fOut, 0.0, 1.0);
                if (fShape <= 0.0)
                    continue;
                const uint32_t nCol = fInside >= 1.0 ? nFill : COL::AlphaBlend_Col2Alpha(nFill, nLine, (uint32_t)(fInside * 255.0 + 0.5));
                pDst->SetPixel(x + i, y + j, 0xff000000 | (fShape >= 1.0 ? nCol : COL::AlphaBlend_Col2Alpha(nCol, pDst->GetPixel(x + i, y + j), (uint32_t)(fShape * 255.0 + 0.5))));
            }
        }
    }

    void Sidecar::Paint(ZBuffer* pDst, uint32_t nFill, uint32_t nLine) const
    {
        if (!pDst)
            return;
        ZRect rInside(mrBody);
        rInside.Deflate(mnRadius + 1, mnRadius + 1);
        for (int64_t j = 0; j < mrWindow.Height(); j++)
        {
            for (int64_t i = 0; i < mrWindow.Width(); i++)
            {
                const int64_t x = mrWindow.left + i, y = mrWindow.top + j;
                if (rInside.PtInRect(x, y))
                {
                    pDst->SetPixel(i, j, nFill | 0xff000000);
                    continue;
                }
                const double fOut = Outside(x + 0.5, y + 0.5);
                const double fShape = clamp(0.5 - fOut, 0.0, 1.0), fInside = clamp(-0.5 - fOut, 0.0, 1.0);
                const uint32_t nCol = fInside >= 1.0 ? nFill : COL::AlphaBlend_Col2Alpha(nFill, nLine, (uint32_t)(fInside * 255.0 + 0.5));
                pDst->SetPixel(i, j, (nCol & 0x00ffffff) | ((uint32_t)(fShape * 255.0 + 0.5) << 24));
            }
        }
    }
}
