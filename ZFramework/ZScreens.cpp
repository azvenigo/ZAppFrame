#include "ZScreens.h"
#include <algorithm>
#include <map>
#include <mutex>

extern ZRect grFullArea;

namespace ZScreens
{
    namespace
    {
        // Between regions, so a shadow or a tooltip at the edge of one does not show on the next.
        const int64_t   kGap = 128;

        std::mutex      gMutex;
        int64_t         gnCount = 1;
        int64_t         gnMain = 1;
        bool            gbMainFull = false;     // the main window covers all of its monitor
        uint32_t        gnWant = 0;
        ZPoint          gSizes[kMaxScreens + 1];
        std::string     gsTitles[kMaxScreens + 1];
        std::map<const void*, int64_t> gHolds;
        bool            gbDragging = false;
        uint32_t        gnDragged = 0;          // the monitors this drag has been over

        ZRect AreaLocked(int64_t nScreen)
        {
            if (nScreen < 1 || nScreen > kMaxScreens || gSizes[nScreen].x <= 0 || gSizes[nScreen].y <= 0)
                return ZRect();
            int64_t x = grFullArea.right + kGap;
            for (int64_t i = 1; i < nScreen; i++)
            {
                if (gSizes[i].x > 0)
                    x += gSizes[i].x + kGap;
            }
            return ZRect(x, 0, x + gSizes[nScreen].x, gSizes[nScreen].y);
        }

        bool AvailableLocked(int64_t nScreen)
        {
            return nScreen >= 1 && nScreen <= gnCount && gnCount > 1 && (nScreen != gnMain || !gbMainFull);
        }
    }

    int64_t Count()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return gnCount;
    }

    int64_t MainScreen()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return gnMain;
    }

    bool Exists(int64_t nScreen)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return nScreen >= 1 && nScreen <= gnCount;
    }

    bool Available(int64_t nScreen)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return AvailableLocked(nScreen);
    }

    void Want(uint32_t nMask)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        gnWant = nMask;
    }

    uint32_t Wanted()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        uint32_t nWant = gnWant | gnDragged;
        for (const auto& hold : gHolds)
            nWant |= 1u << hold.second;
        uint32_t nMask = 0;
        for (int64_t i = 1; i <= gnCount; i++)
        {
            if (AvailableLocked(i))
                nMask |= nWant & (1u << i);
        }
        return nMask;
    }

    void Hold(const void* pHolder, int64_t nScreen)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        if (nScreen >= 1 && nScreen <= kMaxScreens)
            gHolds[pHolder] = nScreen;
        else
            gHolds.erase(pHolder);
    }

    bool Holding()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return !gHolds.empty();
    }

    bool BeginDrag()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        gbDragging = gnCount > 1;
        gnDragged = 0;
        for (int64_t i = 1; gbDragging && i <= kMaxScreens; i++)
        {
            if (AreaLocked(i).Width() > 0)
                gnDragged |= 1u << i;       // open until it ends: the button went down in one, and SDL's events are that one's
        }
        return gbDragging;
    }

    void EndDrag()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        gbDragging = false;
        gnDragged = 0;
    }

    bool Dragging()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return gbDragging;
    }

    void DragOver(int64_t nScreen)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        if (gbDragging && nScreen != gnMain && nScreen >= 1 && nScreen <= kMaxScreens)
            gnDragged |= 1u << nScreen;
    }

    void SetTitle(int64_t nScreen, const std::string& sTitle)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        if (nScreen >= 1 && nScreen <= kMaxScreens)
            gsTitles[nScreen] = sTitle;
    }

    std::string Title(int64_t nScreen)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return nScreen >= 1 && nScreen <= kMaxScreens ? gsTitles[nScreen] : std::string();
    }

    ZRect Area(int64_t nScreen)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        return AreaLocked(nScreen);
    }

    ZRect AreaAt(int64_t x, int64_t y)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        for (int64_t i = 1; i <= kMaxScreens; i++)
        {
            const ZRect r(AreaLocked(i));
            if (r.Width() > 0 && r.PtInRect(x, y))
                return r;
        }
        return grFullArea;
    }

    int64_t ScreenAt(int64_t x, int64_t y)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        for (int64_t i = 1; i <= kMaxScreens; i++)
        {
            const ZRect r(AreaLocked(i));
            if (r.Width() > 0 && r.PtInRect(x, y))
                return i;
        }
        return 0;
    }

    ZRect Canvas()
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        ZRect rAll(grFullArea);
        for (int64_t i = 1; i <= kMaxScreens; i++)
        {
            const ZRect r(AreaLocked(i));
            if (r.Width() <= 0)
                continue;
            rAll.right = std::max(rAll.right, r.right);
            rAll.bottom = std::max(rAll.bottom, r.bottom);
        }
        return rAll;
    }

    ZRect CarriedTo(const ZRect& r, const ZRect& rFrom, const ZRect& rTo)
    {
        const int64_t w = std::min(r.Width(), rTo.Width());
        const int64_t h = std::min(r.Height(), rTo.Height());
        const int64_t x = std::clamp(rTo.left + r.left - rFrom.left, rTo.left, rTo.right - w);
        const int64_t y = std::clamp(rTo.top + r.top - rFrom.top, rTo.top, rTo.bottom - h);
        return ZRect(x, y, x + w, y + h);
    }

    bool SetScreens(int64_t nCount, int64_t nMain, bool bMainFull)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        nCount = std::clamp<int64_t>(nCount, 1, kMaxScreens);
        nMain = std::clamp<int64_t>(nMain, 1, nCount);
        if (nCount == gnCount && nMain == gnMain && bMainFull == gbMainFull)
            return false;
        gnCount = nCount;
        gnMain = nMain;
        gbMainFull = bMainFull;
        return true;
    }

    bool SetAreaSize(int64_t nScreen, int64_t w, int64_t h)
    {
        const std::lock_guard<std::mutex> lock(gMutex);
        if (nScreen < 1 || nScreen > kMaxScreens || (gSizes[nScreen].x == w && gSizes[nScreen].y == h))
            return false;
        gSizes[nScreen].Set(w, h);
        return true;
    }
}
