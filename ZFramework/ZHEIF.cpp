#include "ZHEIF.h"
#include "ZByteReader.h"
#include "zhelpers/StringHelpers.h"

#ifdef _WIN32
#include <windows.h>
#include <wincodec.h>
#include <winrt/base.h>
#endif

using namespace std;

bool ZHEIF::IsHEIF(const std::string& sFilename)
{
    string sExt(filesystem::path(sFilename).extension().string());
    SH::make_lower(sExt);
    return sExt == ".heic" || sExt == ".heif";
}

#ifdef _WIN32
bool ZHEIF::Decode(const uint8_t* pData, size_t nSize, Image& image)
{
    if (nSize == 0 || nSize > MAXDWORD)
        return false;

    // Fails where the thread already has the other kind, which does as well.
    const HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto Run = [&]() -> bool
    {
        winrt::com_ptr<IWICImagingFactory> pFactory;
        winrt::com_ptr<IWICStream> pStream;
        winrt::com_ptr<IWICBitmapDecoder> pDecoder;
        winrt::com_ptr<IWICBitmapFrameDecode> pFrame;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(pFactory.put()))) ||
            FAILED(pFactory->CreateStream(pStream.put())) ||
            FAILED(pStream->InitializeFromMemory(const_cast<BYTE*>(pData), (DWORD)nSize)) ||
            FAILED(pFactory->CreateDecoderFromStream(pStream.get(), nullptr, WICDecodeMetadataCacheOnDemand, pDecoder.put())) ||
            FAILED(pDecoder->GetFrame(0, pFrame.put())))
            return false;

        winrt::com_ptr<IWICFormatConverter> pConverter;
        UINT nWidth = 0;
        UINT nHeight = 0;
        if (FAILED(pFactory->CreateFormatConverter(pConverter.put())) ||
            FAILED(pConverter->Initialize(pFrame.get(), GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)) ||
            FAILED(pConverter->GetSize(&nWidth, &nHeight)) || nWidth == 0 || nHeight == 0 || (uint64_t)nWidth * nHeight > INT_MAX / 4)
            return false;

        image.pixels.resize((size_t)nWidth * nHeight);
        if (FAILED(pConverter->CopyPixels(nullptr, nWidth * 4, (UINT)(image.pixels.size() * 4), (BYTE*)image.pixels.data())))
            return false;
        image.nWidth = nWidth;
        image.nHeight = nHeight;

        winrt::com_ptr<IWICColorContext> pColor;
        UINT nContexts = 0;
        WICColorContextType type = WICColorContextUninitialized;
        UINT nBytes = 0;
        IWICColorContext* pContext = nullptr;
        if (SUCCEEDED(pFactory->CreateColorContext(pColor.put())) && (pContext = pColor.get()) != nullptr &&
            SUCCEEDED(pFrame->GetColorContexts(1, &pContext, &nContexts)) && nContexts > 0 &&
            SUCCEEDED(pColor->GetType(&type)) && type == WICColorContextProfile &&
            SUCCEEDED(pColor->GetProfileBytes(0, nullptr, &nBytes)) && nBytes > 0)
        {
            image.icc.resize(nBytes);
            if (FAILED(pColor->GetProfileBytes(nBytes, image.icc.data(), &nBytes)))
                image.icc.clear();
        }
        return true;
    };

    const bool bDone = Run();       // everything it holds is let go before COM is
    if (SUCCEEDED(hrInit))
        CoUninitialize();
    return bDone;
}
#else
bool ZHEIF::Decode(const uint8_t*, size_t, Image&)
{
    return false;
}
#endif

bool ZHEIF::ReadEXIF(const std::string& sFilename, easyexif::EXIFInfo& info)
{
    ZByteReader file{ filesystem::path(sFilename) };

    ZMediaBox meta = {};
    ZForEachBox(file, 0, file.Size(), [&](const ZMediaBox& box)
    {
        if (box.nType == ZBoxType("meta"))
            meta = box;
        return meta.nTo == 0;
    });
    if (meta.nTo == 0)
        return false;

    ZMediaBox iinf = {};
    ZMediaBox iloc = {};
    ZMediaBox idat = {};
    ZForEachBox(file, meta.nFrom + 4, meta.nTo, [&](const ZMediaBox& box)
    {
        if (box.nType == ZBoxType("iinf"))
            iinf = box;
        else if (box.nType == ZBoxType("iloc"))
            iloc = box;
        else if (box.nType == ZBoxType("idat"))
            idat = box;
        return true;
    });
    if (iinf.nTo == 0 || iloc.nTo == 0)
        return false;

    // which item is the EXIF
    uint32_t nItem = 0;
    const uint32_t nInfoVersion = file.U32(iinf.nFrom, false) >> 24;
    ZForEachBox(file, iinf.nFrom + (nInfoVersion == 0 ? 6 : 8), iinf.nTo, [&](const ZMediaBox& box)
    {
        const uint32_t nVersion = file.U32(box.nFrom, false) >> 24;
        if (box.nType != ZBoxType("infe") || nVersion < 2)
            return true;
        const uint64_t nType = box.nFrom + 4 + (nVersion == 2 ? 2 : 4) + 2;
        if (file.U32(nType, false) == ZBoxType("Exif"))
            nItem = nVersion == 2 ? file.U16(box.nFrom + 4, false) : file.U32(box.nFrom + 4, false);
        return nItem == 0;
    });
    if (nItem == 0)
        return false;

    // and where it is
    const uint32_t nVersion = file.U32(iloc.nFrom, false) >> 24;
    const uint32_t nSizes = file.U16(iloc.nFrom + 4, false);
    const uint32_t nOffsetSize = nSizes >> 12;
    const uint32_t nLengthSize = (nSizes >> 8) & 15;
    const uint32_t nBaseSize = (nSizes >> 4) & 15;
    const uint32_t nIndexSize = nVersion == 0 ? 0 : nSizes & 15;
    uint64_t nAt = iloc.nFrom + 6;
    auto Take = [&](uint32_t nBytes) -> uint64_t
    {
        const uint64_t n = nBytes == 2 ? file.U16(nAt, false) : nBytes == 4 ? file.U32(nAt, false) : nBytes == 8 ? file.BE64(nAt) : 0;
        nAt += nBytes;
        return n;
    };

    const uint32_t nItems = (uint32_t)Take(nVersion < 2 ? 2 : 4);
    for (uint32_t i = 0; i < nItems && nAt < iloc.nTo; i++)
    {
        const uint32_t nID = (uint32_t)Take(nVersion < 2 ? 2 : 4);
        const uint32_t nMethod = nVersion == 0 ? 0 : (uint32_t)Take(2) & 15;
        Take(2);
        const uint64_t nBase = Take(nBaseSize);
        const uint32_t nExtents = (uint32_t)Take(2);
        for (uint32_t e = 0; e < nExtents && nAt < iloc.nTo; e++)
        {
            Take(nIndexSize);
            const uint64_t nOffset = nBase + Take(nOffsetSize) + (nMethod == 1 ? idat.nFrom : 0);
            const uint64_t nLength = Take(nLengthSize);
            if (nID != nItem || nMethod > 1)
                continue;

            // the TIFF starts this far past these four bytes, usually after an "Exif\0\0"
            const uint64_t nSkip = 4 + (uint64_t)file.U32(nOffset, false);
            if (nLength > 1024 * 1024 || nSkip >= nLength)
                return false;
            vector<uint8_t> tiff;
            if (!file.Read(nOffset + nSkip, tiff, (size_t)(nLength - nSkip)))
                return false;
            static const uint8_t kExif[6] = { 'E', 'x', 'i', 'f', 0, 0 };
            tiff.insert(tiff.begin(), kExif, kExif + 6);
            if (info.parseFromEXIFSegment(tiff.data(), (unsigned)tiff.size()) != PARSE_EXIF_SUCCESS)
                return false;
            info.Orientation = 1;
            return true;
        }
    }
    return false;
}
