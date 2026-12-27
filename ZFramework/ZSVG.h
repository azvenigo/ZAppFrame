#pragma once

#include <cstddef>

namespace ZSVG
{
    // Whether a drawing of unknown origin is a sane size once its references are followed. lunasvg
    // recurses per level of nesting and copies out everything a <use>, mask or pattern points at, so a
    // few lines of SVG can overflow the stack or keep a thread busy for good. Doesn't check that the
    // SVG is well formed; lunasvg does.
    bool IsReasonable(const char* pData, size_t nSize);
}
