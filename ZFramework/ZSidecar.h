#pragma once

#include "ZTypes.h"
#include "ZBuffer.h"
#include <vector>

// The outline of a panel that comes out of another's side, for a while: a card that is kept collapsed, or
// a dock put away to an edge, opens as one over what is beside it. Where the two meet the line goes round
// in small coves, so it reads as one shape with what it came from, and not as another window on top.
//
// It is the geometry and the ground. The window it is for paints its own content on the body.
namespace ZGUI
{
    struct Sidecar
    {
        enum eSide : int32_t { kRight = 0, kLeft = 1 };     // of what it comes out of

        // All in the coordinates of rFrom. rFrom: the whole of what it comes out of. rTab: the part of that
        // which is its own, a row or a key, that it is level with as far as rWithin allows. With a gap it
        // stands that far off, on a neck as high as the tab; without one it is flush, and takes the line
        // between the two away.
        void    Place(const ZRect& rFrom, const ZRect& rTab, int64_t nW, int64_t nH, const ZRect& rWithin, eSide side, int64_t nGap, int64_t nRadius);

        const ZRect& Body() const { return mrBody; }        // for the content
        const ZRect& Window() const { return mrWindow; }    // that, the neck or coves, and the edge it comes out of
        std::vector<ZRect> SeeThrough() const;              // for ZWin::SetSeeThrough: in the window's own space
        void    Paint(ZBuffer* pDst, uint32_t nFill, uint32_t nLine) const;    // the whole of a surface the size of the window, with its alpha

    private:
        double  Outside(double x, double y) const;          // the distance outside the line, or inside if negative

        ZRect   mrFrom, mrTab, mrBody, mrWindow;
        eSide   mSide = kRight;
        int64_t mnGap = 0;
        int64_t mnRadius = 0;
        int64_t mnStart = 0;        // the cove above it, and the one under it: 0 where there is no room for one
        int64_t mnEnd = 0;
    };
}
