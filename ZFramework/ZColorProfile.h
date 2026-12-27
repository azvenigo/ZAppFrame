#pragma once

#include <cstdint>
#include <cstddef>
#include <string>

// An ICC profile of the matrix/TRC kind: three primaries plus a tone curve per channel, which is what every
// RGB working space is (sRGB, Display P3, Adobe RGB, ProPhoto). LUT-only profiles (printers, some scanners)
// and anything that isn't RGB fail Parse, and the image is shown as decoded.
class ZColorProfile
{
public:
    ZColorProfile();

    bool            Parse(const uint8_t* pData, size_t nSize);

    // True if converting would change nothing: the profile is sRGB, whatever its name.
    bool            IsSRGB() const { return mbSRGB; }

    // nCount ARGB pixels, in place, from this profile's space to sRGB. Alpha is untouched and colors
    // outside sRGB clip. Single-threaded.
    void            ConvertToSRGB(uint32_t* pPixels, int64_t nCount) const;

    std::string     msDescription;      // the profile's own name for itself, e.g. "Display P3"

private:
    // What each 8-bit channel value adds to the linear sRGB result, already scaled to index the
    // sRGB encode table: [source channel R,G,B][value][B,G,R,unused]. Folding the tone curve and
    // the matrix into one table leaves three adds per pixel and no multiplies.
    float           mFromChannel[3][256][4];
    bool            mbSRGB;
};
