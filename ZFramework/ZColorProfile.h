#pragma once

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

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


// The other way: sRGB pixels to what a monitor with this profile has to be sent to show them right. Same
// kind of profile; one made of lookup tables only fails Init, and the monitor is sent the picture as it is.
// The calibration curves a profile may carry (vcgt) are the graphics card's business, not this.
class ZMonitorProfile
{
public:
    bool            Init(const uint8_t* pData, size_t nSize);

    // True if converting would change nothing: the monitor's profile is sRGB.
    bool            IsSRGB() const { return mbSRGB; }

    // A rectangle of ARGB or XRGB pixels in place; the top byte is untouched. nStride is in bytes. A
    // large one is shared out over a few threads.
    void            Convert(uint32_t* pPixels, int64_t nWidth, int64_t nHeight, int64_t nStride) const;

    std::string     msDescription;

private:
    void            ConvertRow(uint32_t* pPixels, int64_t nCount) const;

    float                   mFromChannel[3][256][4];    // as ZColorProfile's, to the monitor's linear light
    std::vector<uint8_t>    mEncode;                    // linear light to its values: B, G, R, one after the other
    bool                    mbSRGB = false;
};
