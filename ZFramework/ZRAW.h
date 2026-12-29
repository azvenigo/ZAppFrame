#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "easyexif/exif.h"

// A camera's RAW file by the JPEG the camera put in it. The RAW data itself is not decoded: the JPEG is
// the camera's own rendering, there in every format, and opens as fast as any other JPEG (ZDNG is for the
// phone apps that leave it out). Canon, Nikon and newer Sony bodies store it at full size; Fuji, Panasonic
// and older Sony ones at 1600 to 1900 pixels.
//
// Reads CR3, CR2, CRW, DNG, NEF, ARW, ORF, RW2, PEF, SRW (TIFF inside, all but the first and third) and RAF.
namespace ZRAW
{
    bool IsRAW(const std::string& sFilename);      // by its extension

    struct Preview
    {
        std::vector<uint8_t>    jpeg;
        int64_t                 nWidth = 0;         // of the largest one in the file, as encoded: with a
        int64_t                 nHeight = 0;        // fit box a smaller one may be what was read
    };

    // The largest JPEG in the file, or with a fit box (as displayed) the smallest that still fills it. info
    // gets the RAW's EXIF, its orientation being the one to show the JPEG by, also when there is no JPEG.
    bool ReadPreview(const std::string& sFilename, Preview& preview, easyexif::EXIFInfo& info, int64_t nFitWidth = 0, int64_t nFitHeight = 0);

    bool ReadEXIF(const std::string& sFilename, easyexif::EXIFInfo& info);
}
