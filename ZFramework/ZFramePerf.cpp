#include "ZFramePerf.h"
#include "ZScreenBuffer.h"
#include "ZMessageSystem.h"
#include "ZTimer.h"
#include "ZMainWin.h"
#include <algorithm>
#include <cstdlib>
#include <format>
#include <fstream>
#include <string>
#include <vector>

extern ZTimer   gTimer;
extern bool     gbApplicationExiting;

using namespace std;

namespace
{
#ifdef ZPLATFORM_SDL
    const char* const kPlatform = "SDL3";
#else
    const char* const kPlatform = "Win32 GDI";
#endif

    struct Accum
    {
        int64_t nCount = 0;
        int64_t nUS = 0;
        int64_t nMaxUS = 0;
        int64_t nPixels = 0;

        void Add(int64_t us, int64_t pixels) { nCount++; nUS += us; nMaxUS = std::max(nMaxUS, us); nPixels += pixels; }
        string Describe() const
        {
            if (nCount == 0)
                return "none";
            return format("{} calls, avg {} us, max {} us, avg {:.2f} Mpix", nCount, nUS / nCount, nMaxUS, (double)nPixels / nCount / 1e6);
        }
    };

    Accum       gComposite;
    Accum       gPresent;
    int64_t     gnPresentCount = 0;
    int64_t     gnLastPresentUS = 0;

    const char* gpPerfFile = getenv("ZPERF");
    const char* gpBenchFile = getenv("ZBENCH");
    int64_t     gnPerfWindowStart = 0;

    string Percentiles(vector<int64_t> v, int64_t nPixelsEach)
    {
        sort(v.begin(), v.end());
        const int64_t nMedian = v[v.size() / 2];
        const int64_t nP95 = v[v.size() * 95 / 100];
        const double fGBs = nMedian > 0 ? (double)nPixelsEach * 4 / nMedian / 1000.0 : 0;     // bytes/us = MB/s; /1000 = GB/s
        return format("median {:>6} us   p95 {:>6} us   {:>5.2f} GB/s", nMedian, nP95, fGBs);
    }

    // One full frame's worth of the real path, onto rDirty.
    void Frame(ZScreenBuffer* p, const ZRect& rDirty, bool bComposite, bool bPresent)
    {
        p->BeginRender();
        p->ResetChanged();
        if (bComposite)
        {
            p->AddRestoreRect(rDirty);      // recomposited even though no window changed
            p->RenderVisibleRects();
        }
        if (bPresent)
        {
            p->MarkChanged(rDirty);
            if (p->BeginPresent())
                p->EndPresent();
        }
        p->EndRender();
    }

    string TimeFrames(ZScreenBuffer* p, const char* pName, int64_t w, int64_t h, int nIter, bool bComposite, bool bPresent)
    {
        const ZRect rArea(p->GetArea());
        w = std::min(w, rArea.Width());
        h = std::min(h, rArea.Height());

        vector<int64_t> times;
        times.reserve(nIter);
        for (int i = 0; i < nIter; i++)
        {
            // Walk the rect around the screen, so no two consecutive frames are the same pixels.
            const int64_t x = (i * 997) % (rArea.Width() - w + 1);
            const int64_t y = (i * 613) % (rArea.Height() - h + 1);
            const ZRect r(x, y, x + w, y + h);

            const int64_t nStart = gTimer.GetUSSinceEpoch();
            Frame(p, r, bComposite, bPresent);
            times.push_back(gTimer.GetUSSinceEpoch() - nStart);
        }
        return format("{:<28} {:>4}x{:<4} x{:<5} {}\n", pName, w, h, nIter, Percentiles(times, w * h));
    }

    // The whole UI repaints: every window invalidated, repainted on its own thread, composited and
    // sent. Timed from the invalidate to the last frame sent before the screen goes quiet again.
    enum eBenchState { kWaitForSettle, kRepaintStart, kRepaintWait, kDone };
    eBenchState         gBenchState = kWaitForSettle;
    int64_t             gnBenchStartUS = 0;
    int64_t             gnRepaintStartUS = 0;
    int64_t             gnRepaintStartPresents = 0;
    int64_t             gnFirstPresentUS = 0;
    vector<int64_t>     gRepaintFirst;
    vector<int64_t>     gRepaintLast;
    string              gsReport;
    const int           kRepaintIterations = 30;
    const int64_t       kQuietUS = 250000;

    void RunSynthetic(ZScreenBuffer* p)
    {
        const ZRect rArea(p->GetArea());
        const int64_t W = rArea.Width();
        const int64_t H = rArea.Height();

        gsReport += format("{}  surface {}x{}\n\n", kPlatform, W, H);
        gsReport += "-- present only (the platform-specific part)\n";
        gsReport += TimeFrames(p, "present full screen",    W,   H,   200,  false, true);
        gsReport += TimeFrames(p, "present 1024x768",       1024, 768, 300, false, true);
        gsReport += TimeFrames(p, "present 256x256",        256, 256, 1000, false, true);
        gsReport += TimeFrames(p, "present 32x32",          32,  32,  2000, false, true);
        gsReport += "-- composite only (shared code, for scale)\n";
        gsReport += TimeFrames(p, "composite full screen",  W,   H,   200,  true,  false);
        gsReport += TimeFrames(p, "composite 256x256",      256, 256, 1000, true,  false);
        gsReport += "-- composite + present\n";
        gsReport += TimeFrames(p, "frame full screen",      W,   H,   200,  true,  true);
        gsReport += TimeFrames(p, "frame 256x256",          256, 256, 1000, true,  true);
    }

    void RunBench(ZScreenBuffer* p, int64_t nNow)
    {
        switch (gBenchState)
        {
        case kWaitForSettle:
            if (gnBenchStartUS == 0)
                gnBenchStartUS = nNow;
            if (nNow - gnBenchStartUS > 5000000)    // first image loaded and drawn
            {
                RunSynthetic(p);
                gComposite = Accum();
                gPresent = Accum();
                gBenchState = kRepaintStart;
            }
            break;

        case kRepaintStart:
            gnRepaintStartUS = nNow;
            gnRepaintStartPresents = gnPresentCount;
            gnFirstPresentUS = 0;
            gMessageSystem.Post(ZMessage("invalidate", "children", "1", "target", gpMainWin->GetTargetName().c_str()));
            gBenchState = kRepaintWait;
            break;

        case kRepaintWait:
            if (gnPresentCount > gnRepaintStartPresents && gnFirstPresentUS == 0)
                gnFirstPresentUS = gnLastPresentUS;

            if ((gnFirstPresentUS && nNow - gnLastPresentUS > kQuietUS) || nNow - gnRepaintStartUS > 5000000)
            {
                if (gnFirstPresentUS)
                {
                    gRepaintFirst.push_back(gnFirstPresentUS - gnRepaintStartUS);
                    gRepaintLast.push_back(gnLastPresentUS - gnRepaintStartUS);
                }
                gBenchState = ((int)gRepaintLast.size() < kRepaintIterations && nNow - gnRepaintStartUS <= 5000000) ? kRepaintStart : kDone;
            }
            break;

        case kDone:
            if (gRepaintLast.empty())
            {
                gsReport += "-- full UI repaint: never presented\n";
            }
            else
            {
                gsReport += format("-- full UI repaint, invalidate to screen, through the real loop (x{})\n", gRepaintLast.size());
                gsReport += format("{:<28} {}\n", "first frame sent", Percentiles(gRepaintFirst, 0));
                gsReport += format("{:<28} {}\n", "last frame sent", Percentiles(gRepaintLast, 0));
                gsReport += format("{:<28} {}\n", "  composite during it", gComposite.Describe());
                gsReport += format("{:<28} {}\n", "  present during it", gPresent.Describe());
            }

            ofstream(gpBenchFile) << gsReport;
            gpBenchFile = nullptr;
            gbApplicationExiting = true;
            break;
        }
    }
}

namespace ZFramePerf
{
    void Composited(int64_t nUS, int64_t nPixels)
    {
        if (nPixels > 0)
            gComposite.Add(nUS, nPixels);
    }

    void Presented(int64_t nUS, int64_t nPixels)
    {
        gPresent.Add(nUS, nPixels);
        gnPresentCount++;
        gnLastPresentUS = gTimer.GetUSSinceEpoch();
    }

    void Tick(ZScreenBuffer* pScreen)
    {
        if (!pScreen)
            return;

        const int64_t nNow = gTimer.GetUSSinceEpoch();

        if (gpBenchFile)
        {
            RunBench(pScreen, nNow);
            return;
        }

        if (gpPerfFile)
        {
            if (gnPerfWindowStart == 0)
                gnPerfWindowStart = nNow;

            if (nNow - gnPerfWindowStart >= 5000000)
            {
                if (gPresent.nCount > 0)
                    ofstream(gpPerfFile, ios::app) << format("{}  composite: {}   present: {}\n", kPlatform, gComposite.Describe(), gPresent.Describe());
                gComposite = Accum();
                gPresent = Accum();
                gnPerfWindowStart = nNow;
            }
        }
    }
}
