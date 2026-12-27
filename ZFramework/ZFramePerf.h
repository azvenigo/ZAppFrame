#pragma once

#include <cstdint>

class ZScreenBuffer;

// Frame timing, and a benchmark that drives the real composite and present path with no input,
// so the GDI and SDL platform layers can be compared on the same machine.
//
//   ZPERF=<file>    every 5 s that frames were sent, append composite/present averages to <file>
//   ZBENCH=<file>   once the app has settled, run the benchmark, write the results to <file>, quit
namespace ZFramePerf
{
    void Composited(int64_t nUS, int64_t nPixels);  // from ZScreenBuffer::RenderVisibleRects
    void Presented(int64_t nUS, int64_t nPixels);   // from ZScreenBuffer::EndPresent
    void Tick(ZScreenBuffer* pScreen);              // once per main-loop pass, after the frame
}
