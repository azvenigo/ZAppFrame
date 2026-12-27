// What the Windows build gets from WinRT and has no counterpart elsewhere. PDF: unsupported off Windows
// (ZPDF::kSupported); these only satisfy the linker.

#ifndef _WIN32

#include "ZPDF.h"

namespace ZPDF
{
    bool RenderPage(const std::string&, std::vector<uint8_t>&, int64_t, int64_t, uint32_t, uint32_t*) { return false; }
    bool RenderPages(const std::string&, const tPageFunc&)                                          { return false; }
}

#endif
