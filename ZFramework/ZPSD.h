#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

// Photoshop files hold their layers, and after them the flattened picture, which is what is normally shown. One
// saved without "Maximize compatibility" has a blank page there: its picture is put together from the layers.
// That takes pixel layers and their masks, groups, clipping, blend modes and Levels; the other adjustment layers and
// layer effects are left out. RGB and grayscale, 8 and 16 bits.
namespace ZPSD
{
    struct Image
    {
        std::vector<uint32_t>   pixels;     // ARGB, in the file's own color profile
        int64_t                 nWidth = 0;
        int64_t                 nHeight = 0;
    };

    // Whether the file holds the flattened picture. One saved without it says so.
    bool HasComposite(const std::filesystem::path& filename);

    // Whether there is a picture to show: the flattened one, or layers Compose can draw. Reads no pixels.
    bool CanShow(const std::filesystem::path& filename);

    bool Compose(const std::filesystem::path& filename, Image& image);

    // The color profile an RGB file carries; empty if none.
    std::vector<uint8_t> Profile(const std::filesystem::path& filename);
}
