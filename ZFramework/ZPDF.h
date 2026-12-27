#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// PDF pages rendered by Windows.Data.Pdf, which is part of Windows, so it adds nothing to the exe. Not
// supported elsewhere (kSupported): there is no OS renderer.
//
// Pages come out at 200 dpi, unless a fit box is given.
namespace ZPDF
{
#ifdef _WIN32
    constexpr bool kSupported = true;
#else
    constexpr bool kSupported = false;
#endif

    // One page (from 0) as an encoded PNG. pPageCount, if given, gets the document's page count
    // whenever the document opens, even if the page doesn't.
    bool RenderPage(const std::string& sFilename, std::vector<uint8_t>& png, int64_t nFitWidth = 0, int64_t nFitHeight = 0, uint32_t nPage = 0, uint32_t* pPageCount = nullptr);

    // Every page, in order, each handed to onPage as an encoded PNG as soon as it is rendered (on
    // another thread), with its index from 0 and the page count. onPage returns false to stop there;
    // then, or if a page fails, this returns false.
    typedef std::function<bool(uint32_t nPage, uint32_t nPages, std::vector<uint8_t>& png)> tPageFunc;
    bool RenderPages(const std::string& sFilename, const tPageFunc& onPage);
}
