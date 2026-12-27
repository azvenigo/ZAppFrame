#include "ZPDF.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <future>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Data.Pdf.h>

using namespace winrt::Windows::Data::Pdf;
using namespace winrt::Windows::Storage;
using namespace winrt::Windows::Storage::Streams;

namespace
{
    // What most scanners scan documents at, so a scanned page comes out at about its own resolution:
    // more makes pixels the scan doesn't have. 1700 x 2200 for a letter page.
    const double kDPI = 200.0;
    const double kMaxSide = 8192.0;

    PdfDocument Open(const std::wstring& sPath)
    {
        StorageFile file = StorageFile::GetFileFromPathAsync(sPath).get();
        return PdfDocument::LoadFromFileAsync(file).get();
    }

    // From its header chunk, which always comes first.
    uint32_t PNGWidth(const std::vector<uint8_t>& png)
    {
        return png.size() < 24 ? 0 : (uint32_t)png[16] << 24 | (uint32_t)png[17] << 16 | (uint32_t)png[18] << 8 | png[19];
    }

    // Windows makes a page larger than asked by the display's scale. Learned from the first page
    // that comes out so, and again if the scale changes.
    std::atomic<double> gOversize{ 1.0 };

    bool RenderAtSize(const PdfPage& page, std::vector<uint8_t>& png, uint32_t nWidth, uint32_t nHeight)
    {
        PdfPageRenderOptions options;
        options.DestinationWidth(std::max(1u, nWidth));
        options.DestinationHeight(std::max(1u, nHeight));

        InMemoryRandomAccessStream stream;
        page.RenderToStreamAsync(stream, options).get();    // PNG unless options say otherwise

        const uint32_t nSize = (uint32_t)stream.Size();
        DataReader reader(stream.GetInputStreamAt(0));
        reader.LoadAsync(nSize).get();
        png.resize(nSize);
        reader.ReadBytes(png);
        return nSize > 0;
    }

    bool RenderOne(const PdfPage& page, std::vector<uint8_t>& png, int64_t nFitWidth, int64_t nFitHeight)
    {
        const auto size = page.Size();      // in DIPs, with the page's rotation applied
        if (size.Width <= 0 || size.Height <= 0)
            return false;

        double fScale;
        if (nFitWidth > 0 && nFitHeight > 0)
            fScale = std::min((double)nFitWidth / size.Width, (double)nFitHeight / size.Height);
        else
            fScale = kDPI / 96.0;               // DIPs are 1/96 inch
        fScale = std::min(fScale, kMaxSide / std::max(size.Width, size.Height));

        const double fWidth = std::max(1.0, size.Width * fScale);
        const double fHeight = std::max(1.0, size.Height * fScale);
        for (int nTry = 0; nTry < 2; nTry++)
        {
            const double fOversize = gOversize;
            if (!RenderAtSize(page, png, (uint32_t)(fWidth / fOversize + 0.5), (uint32_t)(fHeight / fOversize + 0.5)))
                return false;
            const double fGot = PNGWidth(png) / fWidth;
            if (fGot <= 0.0 || std::abs(fGot - 1.0) < 0.02 || fWidth < 100.0)
                break;
            gOversize = fOversize * fGot;
        }
        return true;
    }

    bool Render(const std::wstring& sPath, std::vector<uint8_t>& png, int64_t nFitWidth, int64_t nFitHeight, uint32_t nPage, uint32_t* pPageCount)
    {
        try
        {
            PdfDocument doc = Open(sPath);
            if (pPageCount)
                *pPageCount = doc.PageCount();
            if (nPage >= doc.PageCount())
                return false;
            return RenderOne(doc.GetPage(nPage), png, nFitWidth, nFitHeight);
        }
        catch (const winrt::hresult_error&)
        {
            return false;
        }
    }

    bool RenderAll(const std::wstring& sPath, const ZPDF::tPageFunc& onPage)
    {
        try
        {
            PdfDocument doc = Open(sPath);
            const uint32_t nPages = doc.PageCount();
            for (uint32_t i = 0; i < nPages; i++)
            {
                std::vector<uint8_t> png;
                if (!RenderOne(doc.GetPage(i), png, 0, 0) || !onPage(i, nPages, png))
                    return false;
            }
            return nPages > 0;
        }
        catch (const winrt::hresult_error&)
        {
            return false;
        }
    }

    // StorageFile wants a full path.
    bool FullPath(const std::string& sFilename, std::wstring& sPath)
    {
        std::error_code ec;
        sPath = std::filesystem::absolute(std::filesystem::path(sFilename), ec).wstring();
        return !ec;
    }
}

// Blocking on WinRT async calls isn't allowed on an STA thread, and the caller's thread may be one;
// a fresh thread joins the MTA.

bool ZPDF::RenderPage(const std::string& sFilename, std::vector<uint8_t>& png, int64_t nFitWidth, int64_t nFitHeight, uint32_t nPage, uint32_t* pPageCount)
{
    std::wstring sPath;
    if (!FullPath(sFilename, sPath))
        return false;
    return std::async(std::launch::async, Render, sPath, std::ref(png), nFitWidth, nFitHeight, nPage, pPageCount).get();
}

bool ZPDF::RenderPages(const std::string& sFilename, const tPageFunc& onPage)
{
    std::wstring sPath;
    if (!FullPath(sFilename, sPath))
        return false;
    return std::async(std::launch::async, RenderAll, sPath, std::cref(onPage)).get();
}
