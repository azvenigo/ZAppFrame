#pragma once

#include <cstdint>
#include <string>
#include <vector>

// Develops a DNG that has no JPEG to show in it, as some phone camera apps write them. Only what those files
// are is supported: a sensor's 2 x 2 color pattern in lossless JPEG tiles. The colors and the tones are made
// by what the file itself says about them; its masks are not used, so the sky gets the tones of the rest.
namespace ZDNG
{
    struct Image
    {
        std::vector<uint32_t>   pixels;             // ARGB, sRGB, as the sensor lay: not turned
        int64_t                 nWidth = 0;
        int64_t                 nHeight = 0;
        int64_t                 nSourceWidth = 0;   // at full size
        int64_t                 nSourceHeight = 0;
    };

    // With a fit box (as the sensor lay) that half the size still fills, it is developed at half: three times as fast.
    bool Develop(const std::string& sFilename, Image& image, int64_t nFitWidth = 0, int64_t nFitHeight = 0);
}
