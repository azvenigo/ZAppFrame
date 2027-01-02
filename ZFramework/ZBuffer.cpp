#include "ZBuffer.h"
#include <algorithm>
#include <filesystem>
#include "ZMemBuffer.h"
#include "ZColor.h"
#include "ZColorProfile.h"
#include "ZEmbedded.h"
#include "ZPNG.h"
#include "ZGuard.h"
#include "ZBMP.h"
#include "ZPDF.h"
#include "ZHEIF.h"
#include "ZRAW.h"
#include "ZDNG.h"
#include "ZPSD.h"
#include "ZSVG.h"
#include "zhelpers/StringHelpers.h"
#include "zhelpers/FileHelpers.h"
#include "ZRasterizer.h"
#include <math.h>
#include <fstream>
#include "easyexif/exif.h"
#include "lunasvg.h"
#ifdef _MSC_VER
#include <intrin.h>
#endif
#include "zhelpers/SIMD.h"
#include <thread>
#include <vector>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <csetjmp>
#include "ZJPEGError.h"

using namespace std;

#include "ZGraphicSystem.h"

// One row of a solid fill.
static inline void FillRow(uint32_t* pDst, uint32_t nCol, int64_t nCount)
{
#ifdef _MSC_VER
    __stosd((unsigned long*)pDst, nCol, (size_t)nCount);
#else
    std::fill_n(pDst, nCount, nCol);
#endif
}

// Above the debug new below, which has no nothrow form.
static uint32_t* NewPixels(size_t nCount)
{
    return new (std::nothrow) uint32_t[nCount];
}

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif


bool ZBuffer::sbUseJPEGTurbo = true;

ZBuffer::ZBuffer()
{
    mpPixels                = NULL;
    mRenderState            = kFreeToModify;
    mbHasAlphaPixels = false;
    mSurfaceArea.Set(0,0,0,0);
    mSourceSize.Set(0,0);
    mnScaledVersion = 0;
    mnContentVersion = 0;
}

ZBuffer::ZBuffer(ZBuffer* pSrc) : ZBuffer()
{
    ZRect rArea(pSrc->mSurfaceArea);
    Init(rArea.Width(), rArea.Height());
    CopyPixels(pSrc);
}


ZBuffer::~ZBuffer()
{
    Shutdown();
}

// Pixels for nWidth x nHeight, whatever is in them. False, leaving an empty buffer, for a size no
// picture has (damaged files claim them) or that there is no memory for.
bool ZBuffer::AllocatePixels(int64_t nWidth, int64_t nHeight)
{
    const int64_t kMaxPixels = 1LL << 30;       // 4 GB
    const bool bUsable = nWidth > 0 && nHeight > 0 && nWidth <= kMaxPixels / nHeight;

    if (!bUsable || !mpPixels || nWidth * nHeight != mSurfaceArea.Width() * mSurfaceArea.Height())   // same number of pixels: no need to reallocate
    {
        delete[] mpPixels;
        mpPixels = bUsable ? NewPixels((size_t)(nWidth * nHeight)) : nullptr;
    }

    if (mpPixels)
        mSurfaceArea.Set(0, 0, nWidth, nHeight);
    else
        mSurfaceArea.Set(0, 0, 0, 0);
    mSourceSize.Set(mSurfaceArea.Width(), mSurfaceArea.Height());
    mnContentVersion++;
    return mpPixels != nullptr;
}

bool ZBuffer::Init(int64_t nWidth, int64_t nHeight)
{
    const std::lock_guard<std::recursive_mutex> lock(mMutex);


    ZASSERT(nWidth > 0 && nHeight > 0);
    if (AllocatePixels(nWidth, nHeight))
    {
        Fill(0);
        mbHasAlphaPixels = false;

        return true;
    }

    return false;
}

bool ZBuffer::Shutdown()
{
    const std::lock_guard<std::recursive_mutex> lock(mMutex);
    if (mpPixels)
    {
        delete[] mpPixels;
        mpPixels = NULL;
    }

    return true;
};


namespace
{
    // The ICC profile out of a PNG's iCCP chunk, which has to come before the pixel data.
    bool PNGProfile(const uint8_t* pData, size_t nSize, std::vector<uint8_t>& icc)
    {
        static const uint8_t kSignature[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
        if (nSize < 8 || memcmp(pData, kSignature, 8) != 0)
            return false;

        // chunks: 4-byte big-endian length, 4-byte type, the data, 4-byte CRC
        size_t nOffset = 8;
        while (nOffset + 12 <= nSize)
        {
            const uint8_t* pChunk = pData + nOffset;
            const size_t nLength = ((size_t)pChunk[0] << 24) | ((size_t)pChunk[1] << 16) | ((size_t)pChunk[2] << 8) | (size_t)pChunk[3];
            if (nLength > nSize - nOffset - 12)
                return false;

            if (memcmp(pChunk + 4, "IDAT", 4) == 0)
                return false;

            if (memcmp(pChunk + 4, "iCCP", 4) == 0)
            {
                // profile name, its null, a compression method byte, then the profile as a zlib stream
                const uint8_t* pBody = pChunk + 8;
                const uint8_t* pNameEnd = (const uint8_t*)memchr(pBody, 0, nLength);
                if (!pNameEnd || pNameEnd + 2 >= pBody + nLength)
                    return false;

                const uint8_t* pCompressed = pNameEnd + 2;
                int nProfileSize = 0;
                char* pProfile = stbi_zlib_decode_malloc((const char*)pCompressed, (int)(pBody + nLength - pCompressed), &nProfileSize);
                if (!pProfile)
                    return false;

                icc.assign(pProfile, pProfile + nProfileSize);
                stbi_image_free(pProfile);
                return true;
            }

            nOffset += 12 + nLength;
        }
        return false;
    }

    using tFilePtr = std::unique_ptr<FILE, int(*)(FILE*)>;

    // For fread, which asks the system for all that is wanted at once. Visual C++'s ifstream asks for 4 KB
    // at a time and relies on Windows reading ahead: with a dozen pictures coming from a network share
    // that fell behind, and each took ten times as long.
    tFilePtr OpenToRead(const std::filesystem::path& filename)
    {
#ifdef _WIN32
        return tFilePtr(_wfopen(filename.c_str(), L"rb"), fclose);
#else
        return tFilePtr(fopen(filename.c_str(), "rb"), fclose);
#endif
    }

    bool ReadPictureFile(const std::filesystem::path& filename, std::vector<uint8_t>& data)
    {
        std::error_code ec;
        const uint64_t nSize = std::filesystem::file_size(filename, ec);
        const tFilePtr pFile(OpenToRead(filename));
        if (ec || !pFile)
            return false;

        data.resize((size_t)nSize);
        return nSize == 0 || fread(data.data(), 1, data.size(), pFile.get()) == data.size();
    }

    // A Photoshop file without its layers. They can be a gigabyte, and only the flattened picture after
    // them is ever drawn. False if it isn't laid out as it should be.
    bool ReadPSDWithoutLayers(const std::filesystem::path& filename, std::vector<uint8_t>& data)
    {
        std::error_code ec;
        uint64_t nLeft = std::filesystem::file_size(filename, ec);
        const tFilePtr pFile(OpenToRead(filename));
        if (ec || !pFile)
            return false;

        data.clear();
        auto Read = [&](uint64_t nBytes)
        {
            if (nBytes > nLeft)
                return false;
            nLeft -= nBytes;
            data.resize(data.size() + (size_t)nBytes);
            return nBytes == 0 || fread(data.data() + data.size() - nBytes, 1, (size_t)nBytes, pFile.get()) == (size_t)nBytes;
        };
        auto LastLength = [&]()     // big-endian
        {
            const uint8_t* p = data.data() + data.size() - 4;
            return ((uint64_t)p[0] << 24) | ((uint64_t)p[1] << 16) | ((uint64_t)p[2] << 8) | (uint64_t)p[3];
        };

        // The header, then the color table, the image resources and the layers, each after its length.
        if (!Read(26) || memcmp(data.data(), "8BPS\0\1", 6) != 0)
            return false;
        for (int i = 0; i < 2; i++)
        {
            if (!Read(4) || !Read(LastLength()))
                return false;
        }
        if (!Read(4))
            return false;

        const uint64_t nLayers = LastLength();
        if (nLayers > nLeft)
            return false;
#ifdef _WIN32
        if (_fseeki64(pFile.get(), (int64_t)nLayers, SEEK_CUR) != 0)
#else
        if (fseeko(pFile.get(), (off_t)nLayers, SEEK_CUR) != 0)
#endif
            return false;
        nLeft -= nLayers;
        memset(data.data() + data.size() - 4, 0, 4);
        return Read(nLeft);
    }
}

// Any exception (out of memory, say) is a picture that didn't load: this runs on worker threads,
// where one that got out would end the app.
bool ZBuffer::LoadBuffer(const string& sFilename, int64_t nFitWidth, int64_t nFitHeight)
try
{
    std::filesystem::path filename(sFilename);

    // An asset compiled into the exe is decoded from where it sits; anything else is a file.
    const uint8_t* pScanFileData = nullptr;
    size_t nFileSize = 0;
    const bool bEmbedded = ZEmbedded::Find(sFilename, pScanFileData, nFileSize);

    if (!bEmbedded && !std::filesystem::exists(filename))
    {
        ZDEBUG_OUT("ZBuffer::LoadBuffer failed to load ", sFilename, "..does not exist\n");
        return false;
    }

    string sExt = filename.extension().string();
    SH::make_lower(sExt);
    if (sExt == ".svg")
        return bEmbedded ? RenderSVG((const char*)pScanFileData, nFileSize, 0, 0) : LoadFromSVG(sFilename, nFitWidth, nFitHeight);
    if (sExt == ".pdf" && !bEmbedded)
        return LoadFromPDF(sFilename, nFitWidth, nFitHeight);


#ifdef STB_IMAGE_IMPLEMENTATION
    mEXIF.clear();
    const bool bRAW = !bEmbedded && ZRAW::IsRAW(sFilename);
    const bool bPSD = !bEmbedded && sExt == ".psd";
    bool bHEIF = !bEmbedded && ZHEIF::kSupported && ZHEIF::IsHEIF(sFilename);

    // Read, not mapped: when a card is pulled or a server goes away, touching a mapped file ends the app.
    std::vector<uint8_t> fileData;
    ZRAW::Preview preview;
    ZDNG::Image developed;
    if (bRAW)
    {
        if (ZRAW::ReadPreview(sFilename, preview, mEXIF, nFitWidth, nFitHeight))
        {
            pScanFileData = preview.jpeg.data();
            nFileSize = preview.jpeg.size();
        }
        else
        {
            const bool bTurned = mEXIF.Orientation >= kLeftAndVFlip && mEXIF.Orientation <= kRight;
            if (sExt != ".dng" || !ZDNG::Develop(sFilename, developed, bTurned ? nFitHeight : nFitWidth, bTurned ? nFitWidth : nFitHeight))
            {
                ZDEBUG_OUT("ERROR: No preview in ", sFilename, "\n");
                return false;
            }
        }
    }
    else if (bPSD && !ZPSD::HasComposite(filename))
    {
        ZPSD::Image composed;
        if (!ZPSD::Compose(filename, composed))
        {
            ZDEBUG_OUT("ERROR: No picture in ", sFilename, "\n");
            return false;
        }
        developed.pixels = std::move(composed.pixels);
        developed.nWidth = developed.nSourceWidth = composed.nWidth;
        developed.nHeight = developed.nSourceHeight = composed.nHeight;
    }
    else if (!bEmbedded)
    {
        const bool bWithoutLayers = bPSD && ReadPSDWithoutLayers(filename, fileData);
        if (!bWithoutLayers && !ReadPictureFile(filename, fileData))
        {
            ZDEBUG_OUT("ERROR: Could not read ", sFilename, "\n");
            return false;
        }

        pScanFileData = fileData.data();
        nFileSize = fileData.size();
    }

    const bool bDeveloped = !developed.pixels.empty();
    if (!bDeveloped && (nFileSize == 0 || nFileSize > (size_t)INT_MAX))      // the decoders take an int
        return false;

    // Some phones and sites hand out a JPEG under the name of a HEIC.
    const bool bNamedWrong = bHEIF && nFileSize > 2 && pScanFileData[0] == 0xff && pScanFileData[1] == 0xd8;
    bHEIF = bHEIF && !bNamedWrong;
    const bool bJPEG = !bDeveloped && (bRAW || bNamedWrong || sExt == ".jpg" || sExt == ".jpeg");

    if (bHEIF)
        ZHEIF::ReadEXIF(sFilename, mEXIF);
    else if (bJPEG && !bRAW)
        mEXIF.parseFrom(pScanFileData, (unsigned)nFileSize);

    // The fit box is in display orientation; a 90-degree EXIF orientation means the pixels as
    // encoded are the other way round.
    const bool bQuarterTurn = (mEXIF.Orientation >= kLeftAndVFlip && mEXIF.Orientation <= kRight);
    if (bQuarterTurn)
        std::swap(nFitWidth, nFitHeight);

    // stb stays as the fallback for anything libjpeg-turbo rejects (CMYK/YCCK JPEGs, or a file that
    // is named .jpg but isn't one) and for every other format.
    std::vector<uint8_t> icc;
    bool bLoaded = false;
    if (bJPEG && sbUseJPEGTurbo)
        bLoaded = LoadFromJPEG(pScanFileData, nFileSize, nFitWidth, nFitHeight, icc);

    int64_t nSourceWidth = 0;
    int64_t nSourceHeight = 0;
    if (bLoaded)
    {
        nSourceWidth = bRAW ? preview.nWidth : mSourceSize.x;       // LoadFromJPEG leaves the as-encoded size here
        nSourceHeight = bRAW ? preview.nHeight : mSourceSize.y;
    }
    else if (bHEIF)
    {
        ZHEIF::Image image;
        if (!ZHEIF::Decode(pScanFileData, nFileSize, image) || !AllocateUncleared(image.nWidth, image.nHeight))
        {
            ZDEBUG_OUT("ZBuffer::LoadBuffer failed to load ", sFilename, "\n");
            return false;
        }
        memcpy(mpPixels, image.pixels.data(), image.pixels.size() * sizeof(uint32_t));
        nSourceWidth = image.nWidth;
        nSourceHeight = image.nHeight;
        icc = std::move(image.icc);
    }
    else if (bDeveloped)
    {
        if (!AllocateUncleared(developed.nWidth, developed.nHeight))
            return false;
        memcpy(mpPixels, developed.pixels.data(), developed.pixels.size() * sizeof(uint32_t));
        nSourceWidth = developed.nSourceWidth;
        nSourceHeight = developed.nSourceHeight;
    }
    else
    {
        if (!LoadFromSTB(pScanFileData, nFileSize))
        {
            ZDEBUG_OUT("ZBuffer::LoadBuffer failed to load ", sFilename, "\n");
            return false;
        }
        nSourceWidth = mSurfaceArea.Width();
        nSourceHeight = mSurfaceArea.Height();
        PNGProfile(pScanFileData, nFileSize, icc);
    }

    if (bPSD)
        icc = ZPSD::Profile(filename);
    ConvertFromProfile(icc);

    if (mEXIF.Orientation > kNone && mEXIF.Orientation <= kRight)       // a damaged file can hold any number
    {
        eOrientation reverse;
        
        // Undoing a left or right turn takes the opposite one; every other orientation is its own inverse.
        if ((eOrientation)mEXIF.Orientation == kLeft)
            reverse = kRight;
        else if ((eOrientation)mEXIF.Orientation == kRight)
            reverse = kLeft;
        else
            reverse = (eOrientation)mEXIF.Orientation;


        Rotate(reverse);
    }

    if (bQuarterTurn)
        mSourceSize.Set(nSourceHeight, nSourceWidth);
    else
        mSourceSize.Set(nSourceWidth, nSourceHeight);

    return true;




#else
    Bitmap bitmap(SH::s2w(sFilename).c_str());
    if (bitmap.GetLastStatus() != Status::Ok)
    {
        ZDEBUG_OUT("ZBuffer::LoadBuffer failed to load ", sFilename, " status:", bitmap.GetLastStatus());
        return false;
    }


    uint32_t nPropertySize = 0;
    uint32_t nPropertyCount = 0;

    bitmap.GetPropertySize(&nPropertySize, &nPropertyCount);


    uint32_t nHeight = bitmap.GetHeight();

    std::vector<uint8_t> propBuf(nPropertySize);
    PropertyItem* pPropBuffer = (PropertyItem*)propBuf.data();
    bitmap.GetAllPropertyItems(nPropertySize, nPropertyCount, pPropBuffer);

    ZDEBUG_OUT("Properties for image:", sFilename);
    for (size_t i = 0; i < nPropertyCount; i++)
    {
        PropertyItem* pi = &pPropBuffer[i];
        if (pi->id == PropertyTagOrientation)
        {
            auto orientation = *((uint16_t*)pi->value);
            if (orientation != 1)
            {
                ZDEBUG_OUT("Rotating image. Orientation property:", orientation);

                switch (orientation)
                {
                case 2:
                    bitmap.RotateFlip(RotateNoneFlipX);
                    break;
                case 3:
                    bitmap.RotateFlip(Rotate180FlipNone);
                    break;
                case 4:
                    bitmap.RotateFlip(Rotate180FlipX);
                    break;
                case 5:
                    bitmap.RotateFlip(Rotate90FlipX);
                    break;
                case 6:
                    bitmap.RotateFlip(Rotate90FlipNone);
                    break;
                case 7:
                    bitmap.RotateFlip(Rotate270FlipX);
                    break;
                case 8:
                    bitmap.RotateFlip(Rotate270FlipNone);
                    break;
                }
            }
        }

        BufferProp prop;
        prop.sName = GDIHelpers::TagFromID(pi->id);
        prop.sType = GDIHelpers::TypeString(pi->type);
        int32_t nLength = pi->length;
        if (nLength > 128)
            nLength = 128;
        prop.sValue = GDIHelpers::ValueStringByType(pi->type, pi->value, nLength);
        mBufferProps.push_back(prop);

        ZDEBUG_OUT_LOCKLESS(i, ":", GDIHelpers::PropertyItemToString(&pPropBuffer[i]));
    }


    Shutdown();

    if (!Init(bitmap.GetWidth(), bitmap.GetHeight()))
        return false;

    for (int64_t y = 0; y < (int64_t) bitmap.GetHeight(); y++)
    {
        for (int64_t x = 0; x < (int64_t) bitmap.GetWidth(); x++)
        {
            Color col = 0;
            bitmap.GetPixel((INT)x, (INT)y, &col);
            SetPixel(x, y, col.GetValue());
        }
    }

    return true;
#endif
}
catch (const std::exception& e)
{
    ZERROR("ERROR: Loading ", sFilename, ": ", e.what(), "\n");
    return false;
}

// Init() without the Fill(0): a decode overwrites every pixel, and clearing a large buffer first is a
// measurable part of a load.
bool ZBuffer::AllocateUncleared(int64_t nWidth, int64_t nHeight)
{
    const std::lock_guard<std::recursive_mutex> lock(mMutex);

    if (!AllocatePixels(nWidth, nHeight))
        return false;

    mbHasAlphaPixels = false;
    return true;
}

namespace
{
    // The flattened picture of a 16-bit RGB Photoshop file with run-length packed pixels, which is how
    // Photoshop saves them. stb unpacks those rows as though they were 8-bit and gets noise; it reads
    // every other PSD right, so anything else is left to it (null). Four bytes a pixel, R first, from
    // malloc as stb's are.
    uint8_t* LoadPackedPSD16(const uint8_t* pData, size_t nSize, int& width, int& height)
    {
        auto U16 = [pData](size_t n) { return (size_t)((pData[n] << 8) | pData[n + 1]); };
        auto U32 = [pData](size_t n) { return ((size_t)pData[n] << 24) | ((size_t)pData[n + 1] << 16) | ((size_t)pData[n + 2] << 8) | (size_t)pData[n + 3]; };

        // signature, version 1 (2 is the large format, PSB), then channels, height, width, depth and mode
        if (nSize < 26 || memcmp(pData, "8BPS", 4) != 0 || U16(4) != 1)
            return nullptr;
        const size_t nChannels = U16(12);
        const size_t nHeight = U32(14);
        const size_t nWidth = U32(18);
        if (U16(22) != 16 || U16(24) != 3 || nChannels < 3 || nChannels > 16)
            return nullptr;
        if (nWidth == 0 || nHeight == 0 || nWidth > 30000 || nHeight > 30000)       // the format's own limit
            return nullptr;

        // color table, image resources, layers: each its length, then that much
        size_t nAt = 26;
        for (int i = 0; i < 3; i++)
        {
            if (nSize - nAt < 4)
                return nullptr;
            const size_t nLength = U32(nAt);
            nAt += 4;
            if (nLength > nSize - nAt)
                return nullptr;
            nAt += nLength;
        }
        if (nSize - nAt < 2 || U16(nAt) != 1)
            return nullptr;
        nAt += 2;

        // How long each packed row is, channel by channel, then the rows.
        const size_t nRows = nChannels * nHeight;
        if ((nSize - nAt) / 2 < nRows)
            return nullptr;
        const size_t nLengths = nAt;
        nAt += nRows * 2;

        uint8_t* pImage = (uint8_t*)malloc(nWidth * nHeight * 4);
        if (!pImage)
            return nullptr;
        memset(pImage, 0xff, nWidth * nHeight * 4);

        std::vector<uint8_t> row(nWidth * 2);
        const size_t nUsed = std::min<size_t>(nChannels, 4);
        for (size_t nRow = 0; nRow < nUsed * nHeight; nRow++)
        {
            const size_t nLength = U16(nLengths + nRow * 2);
            if (nLength > nSize - nAt)
            {
                free(pImage);
                return nullptr;     // cut short
            }

            const uint8_t* pSrc = pData + nAt;
            const uint8_t* pEnd = pSrc + nLength;
            nAt += nLength;
            size_t nOut = 0;
            while (pSrc < pEnd && nOut < row.size())
            {
                const int n = (int8_t)*pSrc++;
                if (n == -128)
                    continue;
                if (n >= 0)
                {
                    const size_t nCopy = std::min<size_t>({ (size_t)n + 1, (size_t)(pEnd - pSrc), row.size() - nOut });
                    memcpy(row.data() + nOut, pSrc, nCopy);
                    pSrc += nCopy;
                    nOut += nCopy;
                }
                else if (pSrc < pEnd)
                {
                    const size_t nFill = std::min<size_t>((size_t)(1 - n), row.size() - nOut);
                    memset(row.data() + nOut, *pSrc++, nFill);
                    nOut += nFill;
                }
            }
            std::fill(row.begin() + nOut, row.end(), (uint8_t)0);

            // Big-endian: the first of each pair is the 8 bits that are kept.
            uint8_t* pDst = pImage + (nRow % nHeight) * nWidth * 4 + nRow / nHeight;
            for (size_t x = 0; x < nWidth; x++)
                pDst[x * 4] = row[x * 2];
        }

        // A see-through picture is saved blended onto white; taken back out, as stb does.
        if (nUsed == 4)
        {
            for (size_t i = 0; i < nWidth * nHeight; i++)
            {
                uint8_t* p = pImage + i * 4;
                if (p[3] == 0 || p[3] == 255)
                    continue;
                for (int c = 0; c < 3; c++)
                    p[c] = (uint8_t)std::clamp(255 - (255 - (int)p[c]) * 255 / (int)p[3], 0, 255);
            }
        }

        width = (int)nWidth;
        height = (int)nHeight;
        return pImage;
    }
}

bool ZBuffer::LoadFromSTB(const uint8_t* pData, size_t nSize)
{
    int width;
    int height;
    int channels;

    uint8_t* pImage = LoadPackedPSD16(pData, nSize, width, height);
    if (!pImage)
        pImage = stbi_load_from_memory(pData, (int)nSize, &width, &height, &channels, 4);
    if (!pImage)
        return false;

    if (!AllocateUncleared(width, height))
    {
        stbi_image_free(pImage);
        return false;
    }

    uint32_t* pDest = mpPixels;
    for (uint32_t* pSrc = (uint32_t*)pImage; pSrc < (uint32_t*)(pImage + (size_t)width * height * 4); pSrc++)
    {
        uint32_t col = *pSrc;
        uint32_t a = (col & 0xff000000);
        uint32_t b = (col & 0x00ff0000) >> 16;
        uint32_t r = (col & 0x000000ff) << 16;
        uint32_t g = (col & 0x0000ff00);

        uint32_t newCol = a | r | g | b;

        *pDest = newCol;
        pDest++;
        if (a != 0xff000000)
        {
            mbHasAlphaPixels = true;    // found a non fully opaque alpha
        }
    }

    stbi_image_free(pImage);
    return true;
}

// Everything downstream (blending, the screen, a saved copy) treats pixels as sRGB, so a wide-gamut image
// (Display P3, Adobe RGB) is converted on loading, once. Unconverted it shows desaturated.
void ZBuffer::ConvertFromProfile(const std::vector<uint8_t>& icc)
{
    msColorProfile.clear();
    if (icc.empty())
        return;

    ZColorProfile profile;
    if (profile.Parse(icc.data(), icc.size()))
    {
        msColorProfile = profile.msDescription;
        if (!profile.IsSRGB())
            profile.ConvertToSRGB(mpPixels, mSurfaceArea.Width() * mSurfaceArea.Height());
    }
}

bool ZBuffer::LoadFromData(const uint8_t* pData, size_t nSize)
{
    if (nSize == 0 || nSize > (size_t)INT_MAX || !LoadFromSTB(pData, nSize))
        return false;

    mEXIF.clear();
    std::vector<uint8_t> icc;
    PNGProfile(pData, nSize, icc);
    ConvertFromProfile(icc);
    mSourceSize.Set(mSurfaceArea.Width(), mSurfaceArea.Height());
    return true;
}

namespace
{
    // Smallest SIMD-accelerated DCT scale (1/8, 1/4, 1/2) that still has at least as many pixels as fitting
    // the image into nFitWidth x nFitHeight shows, so a reduced decode is never stretched. 1 = full size.
    int JPEGScaleDenom(int64_t nWidth, int64_t nHeight, int64_t nFitWidth, int64_t nFitHeight)
    {
        if (nFitWidth <= 0 || nFitHeight <= 0 || nWidth <= 0 || nHeight <= 0)
            return 1;

        const double fFit = std::min((double)nFitWidth / (double)nWidth, (double)nFitHeight / (double)nHeight);
        for (int nDenom = 8; nDenom > 1; nDenom /= 2)
        {
            if (1.0 / (double)nDenom >= fFit)
                return nDenom;
        }
        return 1;
    }
}

// Decodes straight into mpPixels: JCS_EXT_BGRA is byte for byte the little-endian ARGB layout ZBuffer uses.
// Returns false with nothing worth keeping on any error, and the caller falls back to stb.
//
// Only trivially destructible locals past the setjmp: longjmp out of libjpeg skips destructors everywhere
// but MSVC.
bool ZBuffer::LoadFromJPEG(const uint8_t* pData, size_t nSize, int64_t nFitWidth, int64_t nFitHeight, std::vector<uint8_t>& icc)
{
    jpeg_decompress_struct cinfo;
    ZJPEGErrorMgr jerr;

    cinfo.err = jerr.Init();

    if (setjmp(jerr.jump))
    {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, pData, (unsigned long)nSize);
    jpeg_save_markers(&cinfo, JPEG_APP0 + 2, 0xFFFF);       // APP2 is where an ICC profile lives
    jpeg_read_header(&cinfo, TRUE);

    // No BGRA conversion from CMYK/YCCK; stb handles those.
    if (cinfo.jpeg_color_space == JCS_CMYK || cinfo.jpeg_color_space == JCS_YCCK)
    {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    JOCTET* pICC = nullptr;
    unsigned int nICCSize = 0;
    if (jpeg_read_icc_profile(&cinfo, &pICC, &nICCSize))
    {
        icc.assign(pICC, pICC + nICCSize);
        free(pICC);
    }

    const int64_t nSourceWidth = cinfo.image_width;
    const int64_t nSourceHeight = cinfo.image_height;

    cinfo.out_color_space = JCS_EXT_BGRA;
    cinfo.scale_num = 1;
    cinfo.scale_denom = JPEGScaleDenom(nSourceWidth, nSourceHeight, nFitWidth, nFitHeight);
    jpeg_calc_output_dimensions(&cinfo);

    if (!AllocateUncleared(cinfo.output_width, cinfo.output_height))
    {
        jpeg_destroy_decompress(&cinfo);
        return false;
    }

    jpeg_start_decompress(&cinfo);

    const int64_t nStride = mSurfaceArea.Width();
    JSAMPROW rows[16];
    while (cinfo.output_scanline < cinfo.output_height)
    {
        int nRows = 0;
        for (; nRows < 16 && cinfo.output_scanline + nRows < cinfo.output_height; nRows++)
            rows[nRows] = (JSAMPROW)(mpPixels + (cinfo.output_scanline + nRows) * nStride);

        jpeg_read_scanlines(&cinfo, rows, nRows);
    }

    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);

    mSourceSize.Set(nSourceWidth, nSourceHeight);   // as encoded; LoadBuffer applies the orientation
    return true;
}

bool ZBuffer::LoadFromPDF(const std::string& sName, int64_t nFitWidth, int64_t nFitHeight, uint32_t nPage, uint32_t* pPageCount)
{
    std::vector<uint8_t> png;
    if (!ZPDF::RenderPage(sName, png, nFitWidth, nFitHeight, nPage, pPageCount))
    {
        ZDEBUG_OUT("ZBuffer::LoadFromPDF failed to render ", sName, "\n");
        return false;
    }

    mEXIF.clear();
    msColorProfile.clear();
    return LoadFromSTB(png.data(), png.size());
}

bool ZBuffer::LoadFromSVG(const std::string& sName, int64_t nFitWidth, int64_t nFitHeight)
{
    const uintmax_t kMaxFileSize = 32 * 1024 * 1024;
    const std::filesystem::path path(sName);
    std::error_code ec;
    if (std::filesystem::file_size(path, ec) > kMaxFileSize || ec)
        return false;

    std::vector<uint8_t> data;
    if (!FH::ReadWholeFile(path, data) || !ZSVG::IsReasonable((const char*)data.data(), data.size()))
        return false;

    // The size written in a drawing says little (often 24, or 100%), so a file nobody gave a size for
    // gets one worth looking at.
    if (nFitWidth <= 0 || nFitHeight <= 0)
        nFitWidth = nFitHeight = 2048;

    return RenderSVG((const char*)data.data(), data.size(), nFitWidth, nFitHeight);
}

bool ZBuffer::LoadFromSVGData(const std::string& sData)
{
    return RenderSVG(sData.data(), sData.size(), 0, 0);
}

// At the buffer's size if it has one, else in proportion, filling the fit box or as big as the drawing says
// it is.
bool ZBuffer::RenderSVG(const char* pData, size_t nSize, int64_t nFitWidth, int64_t nFitHeight)
{
    const int64_t kMaxSide = 8192;

    const std::unique_ptr<lunasvg::Document> doc(lunasvg::Document::loadFromData(pData, nSize));
    if (!doc)
        return false;   // unparseable SVG

    int64_t nWidth = mpPixels ? mSurfaceArea.Width() : 0;
    int64_t nHeight = mpPixels ? mSurfaceArea.Height() : 0;
    if (nWidth <= 0 || nHeight <= 0)
    {
        const double fW = doc->width();
        const double fH = doc->height();
        if (!(fW > 0 && fH > 0 && std::isfinite(fW) && std::isfinite(fH)))
            return false;

        double fScale = 1.0;
        if (nFitWidth > 0 && nFitHeight > 0)
            fScale = std::min((double)nFitWidth / fW, (double)nFitHeight / fH);
        fScale = std::min(fScale, (double)kMaxSide / std::max(fW, fH));

        nWidth = std::clamp<int64_t>((int64_t)std::ceil(fW * fScale - 0.001), 1, kMaxSide);
        nHeight = std::clamp<int64_t>((int64_t)std::ceil(fH * fScale - 0.001), 1, kMaxSide);
    }

    auto svgbitmap = doc->renderToBitmap((int)nWidth, (int)nHeight);
    if (svgbitmap.isNull())
        return false;

    int64_t w = (int64_t)svgbitmap.width();
    int64_t h = (int64_t)svgbitmap.height();
    int64_t s = svgbitmap.stride();

    if (!Init(w, h))
        return false;

    // lunasvg renders premultiplied ARGB and every blend here takes straight alpha. Unconverted, each
    // anti-aliased edge pixel is dimmed by its coverage twice, and small icons come out thin and jagged.
    for (int64_t y = 0; y < h; y++)
    {
        const uint32_t* pSrc = (const uint32_t*)(svgbitmap.data() + y * s);
        uint32_t* pDst = mpPixels + y * w;
        for (int64_t x = 0; x < w; x++)
        {
            const uint32_t p = pSrc[x];
            const uint32_t a = p >> 24;
            if (a == 0 || a == 0xff)
            {
                pDst[x] = p;
                continue;
            }
            const auto Un = [a](uint32_t c) { return std::min<uint32_t>(255, (c * 255 + a / 2) / a); };
            pDst[x] = (a << 24) | (Un((p >> 16) & 0xff) << 16) | (Un((p >> 8) & 0xff) << 8) | Un(p & 0xff);
        }
    }

    mbHasAlphaPixels = true;

    return true;
}



bool ZBuffer::SaveBuffer(const std::string& sName, int32_t nJpegQuality)
{
    std::filesystem::path filename(sName);
    string sExt = filename.extension().string();
    SH::make_lower(sExt);

    int64_t w = (int64_t)mSurfaceArea.Width();
    int64_t h = (int64_t)mSurfaceArea.Height();

    std::vector<uint32_t> swizzled((size_t)(w * h));
    uint32_t* pSwizzled = swizzled.data();

    uint32_t* pDest = pSwizzled;
    for (uint32_t* pSrc = mpPixels; pSrc < (uint32_t*)(mpPixels + (w * h)); pSrc++)
    {
        uint32_t col = *pSrc;
        uint32_t a = (col & 0xff000000);
        uint32_t b = (col & 0x00ff0000) >> 16;
        uint32_t r = (col & 0x000000ff) << 16;
        uint32_t g = (col & 0x0000ff00);

        uint32_t newCol = a | r | g | b;

        *pDest = newCol;
        pDest++;
    }


    // Encoded in memory and written whole, so a full disk can't leave part of a picture or destroy the one
    // being replaced.
    std::vector<uint8_t> out;
    const auto Append = [](void* pContext, void* pData, int nSize)
    {
        std::vector<uint8_t>& to = *(std::vector<uint8_t>*)pContext;
        to.insert(to.end(), (const uint8_t*)pData, (const uint8_t*)pData + nSize);
    };

    int ret = 0;
    if (sExt == ".png")
        ret = stbi_write_png_to_func(Append, &out, (int)w, (int)h, 4, pSwizzled, (int)(w * 4));
    else if (sExt == ".bmp")
        ret = stbi_write_bmp_to_func(Append, &out, (int)w, (int)h, 4, pSwizzled);
    else if (sExt == ".tga")
        ret = stbi_write_tga_to_func(Append, &out, (int)w, (int)h, 4, pSwizzled);
    else if (sExt == ".jpg" || sExt == ".jpeg")
        ret = stbi_write_jpg_to_func(Append, &out, (int)w, (int)h, 4, pSwizzled, (int)nJpegQuality);
    else
    {
        ZERROR("ERROR: Unsupported image extension:", sName);
        return false;
    }

    // stb_image_write returns 0 on failure, the opposite of this function.
    if (ret == 0)
    {
        ZERROR("ERROR: stb_image_write_xxx returned:", ret);
        return false;
    }

    if (const std::error_code ec = FH::WriteFileAtomic(filename, out))
    {
        ZERROR("Failed to write ", sName, ": ", ec.message(), "\n");
        return false;
    }

    return true;
}



bool ZBuffer::ReadEXIFFromFile(const std::string& sName, easyexif::EXIFInfo& info)
{
    if (ZRAW::IsRAW(sName))
        return ZRAW::ReadEXIF(sName, info);
    if (ZHEIF::IsHEIF(sName))
        return ZHEIF::ReadEXIF(sName, info);

    std::filesystem::path filename(sName);
    std::ifstream file(filename, std::ios::binary);
    if (!file)
    {
        ZERROR("ERROR: Failed to open file:", sName);
        return false;
    }

    uint8_t marker[2];
    if (!file.read((char*)marker, 2))
    {
        ZERROR("ERROR: Failed to read initial 2 byte header from file:", sName);
        return false;
    }

    if (marker[0] != 0xff || marker[1] != 0xd8)
    {
        ZERROR("ERROR: Not a jpeg. Image header does not start with 0xffd8:", sName);
        return false;
    }  




    info.clear();
    while (file.read((char*)marker, 2) && marker[0] == 0xff && marker[1] != 0xda && marker[1] != 0xd9)
    {
        uint8_t size[2];
        if (!file.read((char*)size, 2))
            return false;

        const size_t nSegBytes = (size_t)size[0] << 8 | size[1];    // these two included
        if (nSegBytes < 2)
            return false;

        if (marker[1] == 0xe1)
        {
            std::vector<uint8_t> seg(nSegBytes - 2);
            if (!file.read((char*)seg.data(), (std::streamsize)seg.size()))
                return false;

            // XMP travels in an APP1 of its own, which may come first
            if (seg.size() >= 6 && memcmp(seg.data(), "Exif\0\0", 6) == 0)
                return info.parseFromEXIFSegment(seg.data(), (unsigned)seg.size()) == 0;
            continue;
        }

        file.seekg((std::streamoff)nSegBytes - 2, std::ios::cur);
    }

    return false;
}


// Orientation composition. The eight EXIF orientations are the symmetries of a square (dihedral group D4):
// each is a rotation r (0-3 units of 90 CW) combined with a mirror m, mirror first, then rotate:
//   1=(0,0) 2=(0,1) 3=(2,0) 4=(2,1) 5=(3,1) 6=(1,0) 7=(1,1) 8=(3,0)
// A rotation composes by addition (r += k). A mirror does not commute with it: Mirror . Rot(r) = Rot(-r) .
// Mirror. So "existing tag, then flip" is not just the flip's own tag. The tables below hold the result for
// each of the 8 values.
static const uint16_t kOrientRotateLeftTable[8]  = { 8, 5, 6, 7, 4, 1, 2, 3 };  // 90 CCW
static const uint16_t kOrientRotateRightTable[8] = { 6, 7, 8, 5, 2, 3, 4, 1 };  // 90 CW
static const uint16_t kOrientFlipHTable[8]       = { 2, 1, 4, 3, 6, 5, 8, 7 };
static const uint16_t kOrientFlipVTable[8]       = { 4, 3, 2, 1, 8, 7, 6, 5 };
static const uint16_t kOrient180Table[8]         = { 3, 4, 1, 2, 7, 8, 5, 6 };

ZBuffer::eOrientation ZBuffer::ComposeOrientation(uint16_t existingOrientation, eOrientation action)
{
    if (existingOrientation < 1 || existingOrientation > 8)
        existingOrientation = kNone;   // untagged reads as "normal" for composition purposes

    const uint16_t* pTable = nullptr;
    switch (action)
    {
    case kLeft:  pTable = kOrientRotateLeftTable;  break;
    case kRight: pTable = kOrientRotateRightTable; break;
    case kHFlip: pTable = kOrientFlipHTable;       break;
    case kVFlip: pTable = kOrientFlipVTable;       break;
    case k180:   pTable = kOrient180Table;         break;
    default:     return (eOrientation)existingOrientation;    // unrecognized action, no-op
    }

    return (eOrientation)pTable[existingOrientation - 1];
}

namespace
{
    uint16_t ParseExifU16(const uint8_t* p, bool bIntel)
    {
        return bIntel ? (uint16_t)(p[0] | (p[1] << 8)) : (uint16_t)((p[0] << 8) | p[1]);
    }
    uint32_t ParseExifU32(const uint8_t* p, bool bIntel)
    {
        return bIntel ? (uint32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24))
                       : (uint32_t)(((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3]);
    }
    void WriteExifU16(uint8_t* p, uint16_t v, bool bIntel)
    {
        if (bIntel) { p[0] = (uint8_t)(v & 0xff); p[1] = (uint8_t)(v >> 8); }
        else        { p[0] = (uint8_t)(v >> 8);   p[1] = (uint8_t)(v & 0xff); }
    }
    void WriteExifU32(uint8_t* p, uint32_t v, bool bIntel)
    {
        if (bIntel) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
        else        { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
    }

    // A 12-byte IFD entry: Orientation, type SHORT, count 1. A value that fits in 4 bytes is stored
    // inline, left-justified, so in either byte order it occupies the entry's bytes 8-9.
    void WriteOrientationEntry(uint8_t* p, uint16_t orientation, bool bIntel)
    {
        WriteExifU16(p, 0x0112, bIntel);
        WriteExifU16(p + 2, 3, bIntel);
        WriteExifU32(p + 4, 1, bIntel);
        WriteExifU16(p + 8, orientation, bIntel);
        p[10] = 0;
        p[11] = 0;
    }
}

bool ZBuffer::LoadEXIFThumbnail(const std::string& sName)
{
    // APP1 is at most 64KB and comes first or after a small APP0, so this always holds the thumbnail.
    const size_t kHeadBytes = 160 * 1024;

    std::ifstream file(std::filesystem::path(sName), std::ios::binary);
    if (!file)
        return false;

    std::vector<uint8_t> head(kHeadBytes);
    file.read((char*)head.data(), (std::streamsize)head.size());
    const size_t nRead = (size_t)file.gcount();
    if (nRead < 4 || head[0] != 0xFF || head[1] != 0xD8)
        return false;

    // Find the Exif APP1 segment among the markers before the image data.
    size_t nTiff = 0;
    size_t nTiffEnd = 0;
    for (size_t i = 2; i + 4 <= nRead && head[i] == 0xFF; )
    {
        const uint8_t nMarker = head[i + 1];
        const size_t nSegLen = ((size_t)head[i + 2] << 8) | head[i + 3];
        if (nMarker == 0xDA || nSegLen < 2)
            break;
        if (nMarker == 0xE1 && i + 10 <= nRead && memcmp(&head[i + 4], "Exif\0\0", 6) == 0)
        {
            nTiff = i + 10;
            nTiffEnd = std::min(nRead, i + 2 + nSegLen);
            break;
        }
        i += 2 + nSegLen;
    }
    if (nTiff == 0 || nTiffEnd < nTiff + 8)
        return false;

    const uint8_t* pTiff = &head[nTiff];
    const size_t nTiffSize = nTiffEnd - nTiff;
    const bool bIntel = pTiff[0] == 'I';
    auto Read16 = [&](size_t n) -> uint32_t { return n + 2 <= nTiffSize ? ParseExifU16(pTiff + n, bIntel) : 0; };
    auto Read32 = [&](size_t n) -> uint32_t { return n + 4 <= nTiffSize ? ParseExifU32(pTiff + n, bIntel) : 0; };

    // IFD0 holds the orientation; the IFD after it (IFD1) describes the thumbnail.
    const size_t nIFD0 = Read32(4);
    const size_t nCount0 = Read16(nIFD0);
    uint32_t nOrientation = kNone;
    for (size_t e = 0; e < nCount0; e++)
    {
        if (Read16(nIFD0 + 2 + e * 12) == 0x0112)
            nOrientation = Read16(nIFD0 + 2 + e * 12 + 8);
    }

    const size_t nIFD1 = Read32(nIFD0 + 2 + nCount0 * 12);
    if (nIFD1 == 0)
        return false;

    size_t nOffset = 0;
    size_t nLength = 0;
    const size_t nCount1 = Read16(nIFD1);
    for (size_t e = 0; e < nCount1; e++)
    {
        const size_t nEntry = nIFD1 + 2 + e * 12;
        const uint32_t nTag = Read16(nEntry);
        if (nTag == 0x0201)
            nOffset = Read32(nEntry + 8);
        else if (nTag == 0x0202)
            nLength = Read32(nEntry + 8);
    }
    if (nOffset == 0 || nLength == 0 || nOffset + nLength > nTiffSize)
        return false;

    std::vector<uint8_t> icc;
    if (!LoadFromJPEG(pTiff + nOffset, nLength, 0, 0, icc))
        return false;

    // Trim the bars: rows and columns at the edges that are all near black.
    const int64_t w = mSurfaceArea.Width();
    const int64_t h = mSurfaceArea.Height();
    auto Dark = [&](int64_t x, int64_t y) { const uint32_t c = GetPixel(x, y); return ARGB_R(c) < 24 && ARGB_G(c) < 24 && ARGB_B(c) < 24; };
    auto RowDark = [&](int64_t y) { for (int64_t x = 0; x < w; x++) { if (!Dark(x, y)) return false; } return true; };
    auto ColDark = [&](int64_t x) { for (int64_t y = 0; y < h; y++) { if (!Dark(x, y)) return false; } return true; };

    ZRect rKeep(0, 0, w, h);
    while (rKeep.Height() > 1 && RowDark(rKeep.top))
        rKeep.top++;
    while (rKeep.Height() > 1 && RowDark(rKeep.bottom - 1))
        rKeep.bottom--;
    while (rKeep.Width() > 1 && ColDark(rKeep.left))
        rKeep.left++;
    while (rKeep.Width() > 1 && ColDark(rKeep.right - 1))
        rKeep.right--;

    // Only bars: an image that is dark all over keeps its frame.
    if (rKeep != ZRect(0, 0, w, h) && rKeep.Width() > w / 2 && rKeep.Height() > h / 2)
    {
        ZBuffer trimmed;
        trimmed.Init(rKeep.Width(), rKeep.Height());
        trimmed.CopyPixels(this, rKeep, trimmed.GetArea());
        Init(rKeep.Width(), rKeep.Height());
        CopyPixels(&trimmed);
    }

    // As LoadBuffer does it: a quarter turn is undone by the opposite one.
    if (nOrientation > kNone && nOrientation <= kRight)
    {
        eOrientation reverse = (eOrientation)nOrientation;
        if (reverse == kLeft)
            reverse = kRight;
        else if (reverse == kRight)
            reverse = kLeft;
        Rotate(reverse);
    }

    return true;
}

// Walks the JPEG markers up to the start of scan looking for the APP1/Exif segment, then walks IFD0 by
// hand: easyexif parses values but not their byte offsets.
//
// Tag present: its 2 value bytes are overwritten in place.
//
// Tag missing: inserting an entry into IFD0 would shift everything after it and break every offset pointing
// past it (ExifIFD, GPS, IFD1/thumbnail, MakerNote internals). Instead a copy of IFD0 with the extra entry
// is appended to the end of the TIFF data and the header is pointed at it. Every existing offset is
// relative to the TIFF header and stays valid; the old IFD0 is left behind as unreferenced bytes. No EXIF
// at all: a minimal one is inserted, after a JFIF APP0, which has to stay first.
bool ZBuffer::WriteEXIFOrientation(const std::string& sName, uint16_t orientation, int64_t* pnNewFileSize)
{
    std::filesystem::path filename(sName);
    std::vector<uint8_t> data;
    if (!FH::ReadWholeFile(filename, data))
    {
        ZERROR("ERROR: Failed to read file for writing EXIF orientation:", sName);
        return false;
    }
    if (data.size() < 4)
        return false;
    const int64_t nFileSize = (int64_t)data.size();

    if (data[0] != 0xff || data[1] != 0xd8)
        return false;   // not a jpeg

    size_t nExifSeg = 0;        // offset of the APP1/Exif marker, 0 if none
    size_t nInsertAt = 2;       // where a new APP1 goes if there's none
    size_t pos = 2;
    while (pos + 4 <= data.size())
    {
        if (data[pos] != 0xff)
            return false;   // not a marker -- malformed, don't guess

        const uint8_t m = data[pos + 1];
        if (m == 0xff)
        {
            pos++;          // fill byte
            continue;
        }
        if (m == 0xda || m == 0xd9)
            break;          // start of scan / end of image: no more metadata segments

        const size_t nLen = (size_t)data[pos + 2] << 8 | data[pos + 3];
        if (nLen < 2 || pos + 2 + nLen > data.size())
            return false;

        if (m == 0xe1 && nLen >= 2 + 6 + 8 && memcmp(&data[pos + 4], "Exif\0\0", 6) == 0)
        {
            nExifSeg = pos;
            break;
        }
        if (m == 0xe0 && pos == 2)
            nInsertAt = pos + 2 + nLen;

        pos += 2 + nLen;
    }

    std::vector<uint8_t> tiff;      // new TIFF data, when the file needs rewriting
    size_t nReplaceFrom = nInsertAt;
    size_t nReplaceTo = nInsertAt;

    if (nExifSeg)
    {
        const size_t nSegLen = (size_t)data[nExifSeg + 2] << 8 | data[nExifSeg + 3];
        const size_t nTiffPos = nExifSeg + 4 + 6;       // file offset of the TIFF header
        const size_t nTiffLen = nSegLen - 2 - 6;
        const uint8_t* pTiff = &data[nTiffPos];

        bool bIntel;
        if (pTiff[0] == 'I' && pTiff[1] == 'I')
            bIntel = true;
        else if (pTiff[0] == 'M' && pTiff[1] == 'M')
            bIntel = false;
        else
            return false;

        if (ParseExifU16(pTiff + 2, bIntel) != 0x2a)
            return false;

        const uint64_t ifd0 = ParseExifU32(pTiff + 4, bIntel);
        if (ifd0 + 2 > nTiffLen)
            return false;

        const uint16_t nEntries = ParseExifU16(pTiff + ifd0, bIntel);
        if (ifd0 + 2 + (uint64_t)nEntries * 12 + 4 > nTiffLen)
            return false;

        for (uint16_t i = 0; i < nEntries; i++)
        {
            const uint64_t entry = ifd0 + 2 + (uint64_t)i * 12;
            if (ParseExifU16(pTiff + entry, bIntel) != 0x0112)
                continue;

            uint8_t value[2];
            WriteExifU16(value, orientation, bIntel);

            std::fstream file(filename, std::ios::in | std::ios::out | std::ios::binary);
            if (!file)
            {
                ZERROR("ERROR: Failed to open file for writing EXIF orientation:", sName);
                return false;
            }
            file.seekp((std::streamoff)(nTiffPos + entry + 8));
            file.write((const char*)value, 2);
            file.close();       // sets the fail bit if what it still held couldn't be written
            if (!file)
            {
                ZERROR("ERROR: Failed to write EXIF orientation:", sName);
                return false;
            }
            if (pnNewFileSize)
                *pnNewFileSize = nFileSize;
            return true;
        }

        tiff.assign(pTiff, pTiff + nTiffLen);
        if (tiff.size() & 1)
            tiff.push_back(0);      // IFDs start on a word boundary

        const size_t nNewIFD = tiff.size();
        tiff.resize(nNewIFD + 2 + ((size_t)nEntries + 1) * 12 + 4);
        uint8_t* pOut = &tiff[nNewIFD];
        WriteExifU16(pOut, nEntries + 1, bIntel);
        pOut += 2;

        // Entries must stay sorted by tag.
        bool bInserted = false;
        for (uint16_t i = 0; i < nEntries; i++)
        {
            const uint8_t* pEntry = pTiff + ifd0 + 2 + (size_t)i * 12;
            if (!bInserted && ParseExifU16(pEntry, bIntel) > 0x0112)
            {
                WriteOrientationEntry(pOut, orientation, bIntel);
                pOut += 12;
                bInserted = true;
            }
            memcpy(pOut, pEntry, 12);
            pOut += 12;
        }
        if (!bInserted)
        {
            WriteOrientationEntry(pOut, orientation, bIntel);
            pOut += 12;
        }
        memcpy(pOut, pTiff + ifd0 + 2 + (size_t)nEntries * 12, 4);     // next-IFD (IFD1) link

        WriteExifU32(&tiff[4], (uint32_t)nNewIFD, bIntel);

        nReplaceFrom = nExifSeg;
        nReplaceTo = nExifSeg + 2 + nSegLen;
    }
    else
    {
        tiff = { 'I', 'I', 0x2a, 0, 8, 0, 0, 0,     // little-endian TIFF header, IFD0 at 8
                 1, 0 };                            // one entry
        tiff.resize(10 + 12 + 4, 0);                // the entry, then a zero next-IFD link
        WriteOrientationEntry(&tiff[10], orientation, true);
    }

    const size_t nNewSegLen = 2 + 6 + tiff.size();
    if (nNewSegLen > 0xffff)
    {
        ZERROR("EXIF segment would exceed 64KB adding Orientation to ", sName, "\n");
        return false;
    }

    std::vector<uint8_t> out;
    out.reserve(data.size() + nNewSegLen + 2 - (nReplaceTo - nReplaceFrom));
    out.insert(out.end(), data.begin(), data.begin() + nReplaceFrom);
    out.push_back(0xff);
    out.push_back(0xe1);
    out.push_back((uint8_t)(nNewSegLen >> 8));
    out.push_back((uint8_t)(nNewSegLen & 0xff));
    out.insert(out.end(), { 'E', 'x', 'i', 'f', 0, 0 });
    out.insert(out.end(), tiff.begin(), tiff.end());
    out.insert(out.end(), data.begin() + nReplaceTo, data.end());

    if (const std::error_code ecWrite = FH::WriteFileAtomic(filename, out))
    {
        ZERROR("Failed to replace ", filename.string(), ": ", ecWrite.message(), "\n");
        return false;
    }

    if (pnNewFileSize)
        *pnNewFileSize = (int64_t)out.size();
    return true;
}

bool ZBuffer::WritePixelOrientation(const std::string& sName, uint16_t orientation, int64_t* pnNewFileSize)
{
    std::filesystem::path filename(sName);
    std::vector<uint8_t> data;
    if (!FH::ReadWholeFile(filename, data))
    {
        ZERROR("ERROR: Failed to read file for turning its pixels:", sName);
        return false;
    }

    std::vector<uint8_t> out;
    std::string sError;
    const bool bBMP = data.size() > 2 && data[0] == 'B' && data[1] == 'M';
    if (!(bBMP ? ZBMP::ApplyOrientation(data.data(), data.size(), orientation, out, sError)
               : ZPNG::ApplyOrientation(data.data(), data.size(), orientation, out, sError)))
    {
        ZERROR("Could not turn ", sName, ": ", sError, "\n");
        return false;
    }

    if (const std::error_code ecWrite = FH::WriteFileAtomic(filename, out))
    {
        ZERROR("Failed to replace ", filename.string(), ": ", ecWrite.message(), "\n");
        return false;
    }

    if (pnNewFileSize)
        *pnNewFileSize = (int64_t)out.size();
    return true;
}


bool ZBuffer::Rotate(eOrientation rotation)
{
    const std::lock_guard<std::recursive_mutex> lock(mMutex);

    uint32_t nPixels = (uint32_t) (mSurfaceArea.Width() * mSurfaceArea.Height());

    if (nPixels < 1)
        return false;

    mnContentVersion++;     // GetScaledDown's memo is stale

    if (rotation == kLeft || rotation == kLeftAndVFlip)
    {
        ZRect rOldArea(mSurfaceArea);
        uint32_t oldW = (uint32_t)rOldArea.Width();
        uint32_t oldH = (uint32_t)rOldArea.Height();
        uint32_t newW = oldH;
        uint32_t newH = oldW;
        ZRect rNewArea(0, 0, newW, newH);

        ZBuffer newBuf;
        newBuf.Init(newW, newH);

        for (uint32_t y = 0; y < oldH; y++)
        {
            for (uint32_t x = 0; x < oldW; x++)
            {
                newBuf.SetPixel(y, newH - x - 1, GetPixel(x, y));
            }
        }

        mSurfaceArea = rNewArea;
        memcpy(mpPixels, newBuf.GetPixels(), nPixels * sizeof(uint32_t));
    }
    if (rotation == kRight || rotation == kRightAndVFlip)
    {
        ZRect rOldArea(mSurfaceArea);
        uint32_t oldW = (uint32_t)rOldArea.Width();
        uint32_t oldH = (uint32_t)rOldArea.Height();
        uint32_t newW = oldH;
        uint32_t newH = oldW;
        ZRect rNewArea(0, 0, newW, newH);

        ZBuffer newBuf;
        newBuf.Init(newW, newH);

        for (uint32_t y = 0; y < oldH; y++)
        {
            for (uint32_t x = 0; x < oldW; x++)
            {
                newBuf.SetPixel(newW - y - 1, x, GetPixel(x, y));
            }
        }

        mSurfaceArea = rNewArea;
        memcpy(mpPixels, newBuf.GetPixels(), nPixels * sizeof(uint32_t));
    }
    if (rotation == k180)
    {
        ZBuffer newBuf;
        uint32_t newW = (uint32_t)mSurfaceArea.Width();
        uint32_t newH = (uint32_t)mSurfaceArea.Height();
        newBuf.Init(newW, newH);

        for (uint32_t y = 0; y < newH; y++)
        {
            for (uint32_t x = 0; x < newW; x++)
            {
                newBuf.SetPixel(newW - x - 1, newH - y - 1, GetPixel(x, y));
            }
        }

        memcpy(mpPixels, newBuf.GetPixels(), nPixels * sizeof(uint32_t));
    }
    if (rotation == kVFlip || rotation == kLeftAndVFlip || rotation == kRightAndVFlip)
    {
        ZBuffer newBuf;
        uint32_t newW = (uint32_t)mSurfaceArea.Width();
        uint32_t newH = (uint32_t)mSurfaceArea.Height();
        newBuf.Init(newW, newH);

        for (uint32_t y = 0; y < newH; y++)
        {
            for (uint32_t x = 0; x < newW; x++)
            {
                newBuf.SetPixel(x, newH - y - 1, GetPixel(x, y));
            }
        }

        memcpy(mpPixels, newBuf.GetPixels(), nPixels * sizeof(uint32_t));
    }
    if (rotation == kHFlip)
    {
        ZBuffer newBuf;
        uint32_t newW = (uint32_t) mSurfaceArea.Width();
        uint32_t newH = (uint32_t) mSurfaceArea.Height();
        newBuf.Init(newW, newH);

        for (uint32_t y = 0; y < newH; y++)
        {
            for (uint32_t x = 0; x < newW; x++)
            {
                newBuf.SetPixel(newW-x-1, y, GetPixel(x, y));
            }
        }

        memcpy(mpPixels, newBuf.GetPixels(), nPixels * sizeof(uint32_t));
    }

    return true;
}





bool ZBuffer::BltNoClip(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, eAlphaBlendType type)
{
    int64_t nSW = pSrc->GetArea().Width();
    int64_t nDW = mSurfaceArea.Width();

    int64_t nBltWidth = rDst.Width();
    int64_t nBltHeight = rDst.Height();

    assert(rSrc.Width() == rDst.Width() && rSrc.Height() == rDst.Height());

    if (pSrc->mbHasAlphaPixels)
    {
        uint32_t* pSrcBits = pSrc->GetPixels() + (rSrc.top * pSrc->GetArea().Width()) + rSrc.left;
        uint32_t* pDstBits = mpPixels + (rDst.top * mSurfaceArea.Width()) + rDst.left;
    

        auto alphaBlendFunction = (type == kAlphaDest)
            ? &COL::AlphaBlend_Col2Alpha
            : (type == kAlphaBlend)
            ? &COL::AlphaBlend_BlendAlpha
            : &COL::AlphaBlend_Col1Alpha;

        for (int64_t y = 0; y < nBltHeight; y++)
        {
            for (int64_t x = 0; x < nBltWidth; x++)
            {
#ifdef _DEBUG
#endif

                uint8_t nAlpha = ARGB_A(*pSrcBits);
                if (nAlpha > 250)
                    *pDstBits = *pSrcBits;
                else if (nAlpha > 8)
                {
                    *pDstBits = alphaBlendFunction(*pSrcBits, *pDstBits, nAlpha);
                }

                pSrcBits++;
                pDstBits++;
            }

            pSrcBits += (pSrc->GetArea().Width() - nBltWidth);  // next line in the source buffer
            pDstBits += (mSurfaceArea.Width() - nBltWidth);        // next line in the destination buffer
        }
    }
    else
    {
        // No alpha: copy whole rows.
        for (int64_t y = 0; y < nBltHeight; y++)
        {
            uint32_t* pSrcBits = pSrc->mpPixels + ((y + rSrc.top) * nSW) + rSrc.left;
            uint32_t* pDstBits = mpPixels + ((y + rDst.top) * mSurfaceArea.Width()) + rDst.left;
            memcpy(pDstBits, pSrcBits, nBltWidth * 4);
        }
    }

    return true;
}


bool ZBuffer::BltAlphaNoClip(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, uint32_t nAlpha, eAlphaBlendType type)
{
    if (nAlpha < 8)     // too faint to see
        return true;

    int64_t nBltWidth = rDst.Width();
    int64_t nBltHeight = rDst.Height();

    uint32_t* pSrcBits = pSrc->GetPixels() + (rSrc.top * pSrc->GetArea().Width()) + rSrc.left;
    uint32_t* pDstBits = mpPixels + (rDst.top * mSurfaceArea.Width()) + rDst.left;

    auto alphaBlendFunction = (type == kAlphaDest)
        ? &COL::AlphaBlend_Col2Alpha
        : (type == kAlphaBlend)
        ? &COL::AlphaBlend_BlendAlpha
        : &COL::AlphaBlend_Col1Alpha;

    for (int64_t y = 0; y < nBltHeight; y++)
    {
        for (int64_t x = 0; x < nBltWidth; x++)
        {
            uint32_t nColSrc = *pSrcBits;
            uint32_t alpha = ARGB_A(nColSrc);

            *pDstBits = (alpha != 0)
                ? alphaBlendFunction(nColSrc, *pDstBits, nAlpha)
                : *pDstBits;

            ++pSrcBits;
            ++pDstBits;
        }

        pSrcBits += (pSrc->GetArea().Width() - nBltWidth);
        pDstBits += (mSurfaceArea.Width() - nBltWidth);
    }

    return true;
}

bool ZBuffer::CopyPixels(ZBuffer* pSrc)
{
    if (pSrc->GetArea() != mSurfaceArea)
        return false;

    memcpy(mpPixels, pSrc->GetPixels(), mSurfaceArea.Width() * mSurfaceArea.Height() * 4);
    return true;
}

bool ZBuffer::CopyPixels(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, ZRect* pClip)
{
    if (pSrc->GetArea() == mSurfaceArea && rSrc == mSurfaceArea && rDst == mSurfaceArea)
    {
        memcpy(mpPixels, pSrc->GetPixels(), mSurfaceArea.Width() * mSurfaceArea.Height() * 4);
        return true;
    }

    ZRect rSrcClipped(rSrc);
    ZRect rDstClipped(rDst);

    ZRect rClip;
    if (pClip)
    {
        rClip.Set(*pClip);
        rClip.Intersect(&mSurfaceArea);
    }
    else
        rClip.Set(mSurfaceArea);

    if (Clip(pSrc->GetArea(), rClip, rSrcClipped, rDstClipped))
    {
        int64_t nBltWidth = rDstClipped.Width();
        int64_t nBltHeight = rDstClipped.Height();

        uint32_t* pSrcBits = pSrc->GetPixels() + (rSrcClipped.top * pSrc->GetArea().Width()) + rSrcClipped.left;
        uint32_t* pDstBits = mpPixels + (rDstClipped.top * mSurfaceArea.Width()) + rDstClipped.left;

        for (int64_t y = 0; y < nBltHeight; y++)
        {
            memcpy(pDstBits, pSrcBits, nBltWidth * sizeof(uint32_t));

            pSrcBits += (pSrc->GetArea().Width());
            pDstBits += (mSurfaceArea.Width());
        }

        return true;
    }
    return false;
}


bool ZBuffer::Blt(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, ZRect* pClip, eAlphaBlendType type)
{
    ZRect rSrcClipped(rSrc);
    ZRect rDstClipped(rDst);

    ZRect rClip;
    if (pClip)
    {
        rClip.Set(*pClip);
        rClip.Intersect(&mSurfaceArea);
    }
    else
        rClip.Set(mSurfaceArea);

    if (Clip(pSrc->GetArea(), rClip, rSrcClipped, rDstClipped))
        return BltNoClip(pSrc, rSrcClipped, rDstClipped, type);

    return false;
}

bool ZBuffer::BltAlpha(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, uint32_t nAlpha, ZRect* pClip, eAlphaBlendType type)
{
    ZRect rSrcClipped(rSrc);
    ZRect rDstClipped(rDst);

    ZRect rClip;
    if (pClip)
    {
        rClip.Set(*pClip);
        rClip.Intersect(&mSurfaceArea);
    }
    else
        rClip.Set(mSurfaceArea);

    if (Clip(rClip, rSrcClipped, rDstClipped))
        return BltAlphaNoClip(pSrc, rSrcClipped, rDstClipped, nAlpha, type);
    return false;
}

bool ZBuffer::Fill(uint32_t nCol, ZRect* pRect)
{
    ZRect rDst;
    if (pRect)
    {
        rDst.Set(*pRect);
        if (!Clip(rDst))
            return false;
    }
    else
    {
        rDst.Set(mSurfaceArea);
    }

    int64_t nDstStride = mSurfaceArea.Width();

    int64_t nFillWidth = rDst.Width();
    int64_t nFillHeight = rDst.Height();

    for (int64_t y = 0; y < nFillHeight; y++)
    {
        uint32_t* pDstBits = (uint32_t*) (mpPixels + ((y + rDst.top) * nDstStride) + rDst.left);
        FillRow(pDstBits, nCol, nFillWidth);
    }

    mbHasAlphaPixels = ARGB_A(nCol) < 255;

    return true;
}

bool ZBuffer::FillAlpha(uint32_t nCol, ZRect* pRect)
{
    ZRect rDst;
    if (pRect)
    {
        rDst.Set(*pRect);
        if (!Clip(rDst))
            return false;
    }
    else
        rDst.Set(mSurfaceArea);


    int64_t nDstStride = mSurfaceArea.Width();

    int64_t nFillWidth = rDst.Width();
    int64_t nFillHeight = rDst.Height();


    int64_t nAlpha = ARGB_A(nCol);
    if (nAlpha > 250)
    {
        for (int64_t y = 0; y < nFillHeight; y++)
        {
            uint32_t* pDstBits = (uint32_t*) (mpPixels + ((y + rDst.top) * nDstStride) + rDst.left);
            FillRow(pDstBits, nCol, nFillWidth);

        }
    }
    else if (nAlpha > 8)
    {
        for (int64_t y = 0; y < nFillHeight; y++)
        {
            uint32_t* pDstBits = (uint32_t*) (mpPixels + ((y + rDst.top) * nDstStride) + rDst.left);
            for (int64_t x = 0; x < nFillWidth; x++)
            {
                *pDstBits++ = COL::AlphaBlend_Col2Alpha(nCol, *pDstBits, ARGB_A(nCol));
            }
        }
    }

    return true;
}

bool ZBuffer::FillGradient(uint32_t nCol[4], ZRect* pRect)
{
    ZRect rDst;
    if (pRect)
    {
        rDst.Set(*pRect);
        if (!Clip(rDst))
            return false;
    }
    else
        rDst.Set(mSurfaceArea);

    tColorVertexArray array;
    gRasterizer.RectToVerts(rDst, array);

    array[0].mColor = nCol[0];
    array[1].mColor = nCol[1];
    array[2].mColor = nCol[2];
    array[3].mColor = nCol[3];

    return gRasterizer.Rasterize(this, array);
}


bool ZBuffer::Colorize(uint32_t nH, uint32_t nS, ZRect* pRect)
{
    ZRect rDst;
    if (pRect)
    {
        rDst.Set(*pRect);
        if (!Clip(rDst))
            return false;
    }
    else
        rDst.Set(mSurfaceArea);

    int64_t nDstStride = mSurfaceArea.Width();

    int64_t nFillWidth = rDst.Width();
    int64_t nFillHeight = rDst.Height();


    for (int64_t y = 0; y < nFillHeight; y++)
    {
        uint32_t* pDstBits = (uint32_t*)(mpPixels + ((y + rDst.top) * nDstStride) + rDst.left);
        for (int64_t x = 0; x < nFillWidth; x++)
        {
            uint32_t nCol = *pDstBits;
            uint32_t nHSV = COL::ARGB_To_AHSV(nCol);
            uint8_t  a = ARGB_A(nCol);
            uint32_t h = AHSV_H(nHSV);
            uint32_t s = AHSV_S(nHSV);
            uint32_t v = AHSV_V(nHSV);
            nCol = COL::AHSV_To_ARGB(a, nH, nS, v);

           *pDstBits++ = nCol;
        }
    }

    return true;

}


// Paints colorAt(x, y) for every pixel of r except those outside the nRadius arc in the four corners, which
// are left untouched. Colors may be opaque or have alpha, so it does plain fills and per-pixel patterns (a
// checkerboard, a gradient) alike. See the plain-color overload below for the common case.
void ZBuffer::FillRounded(ZRect r, int64_t nRadius, const std::function<uint32_t(int64_t, int64_t)>& colorAt, uint32_t nCorners)
{
    FillRoundedRows(r, nRadius, colorAt, nCorners, 0, r.Height());
}

void ZBuffer::FillRoundedRows(ZRect r, int64_t nRadius, const std::function<uint32_t(int64_t, int64_t)>& colorAt, uint32_t nCorners, int64_t nRowFrom, int64_t nRowTo)
{
    const int64_t w = r.Width();
    const int64_t h = r.Height();
    if (w <= 0 || h <= 0)
        return;

    nRadius = std::min<int64_t>(nRadius, std::min(w, h) / 2);

    // Only the part on the surface is visited. The shape is still worked out against the whole of r, so a
    // rect hanging off an edge is cut off and not reshaped.
    const int64_t nX0 = std::max<int64_t>(0, mSurfaceArea.left - r.left);
    const int64_t nY0 = std::max<int64_t>(std::max<int64_t>(0, nRowFrom), mSurfaceArea.top - r.top);
    const int64_t nX1 = std::min<int64_t>(w, mSurfaceArea.right - r.left);
    const int64_t nY1 = std::min<int64_t>(std::min<int64_t>(h, nRowTo), mSurfaceArea.bottom - r.top);

    for (int64_t y = nY0; y < nY1; y++)
    {
        for (int64_t x = nX0; x < nX1; x++)
        {
            int64_t nCoverage = 255;    // whole pixel, unless it is in a corner's transition band

            if (nRadius > 0)
            {
                int64_t cx = -1, cy = -1;
                if (x < nRadius && y < nRadius) { if (nCorners & kCornerTL) { cx = nRadius; cy = nRadius; } }
                else if (x >= w - nRadius && y < nRadius) { if (nCorners & kCornerTR) { cx = w - nRadius - 1; cy = nRadius; } }
                else if (x < nRadius && y >= h - nRadius) { if (nCorners & kCornerBL) { cx = nRadius; cy = h - nRadius - 1; } }
                else if (x >= w - nRadius && y >= h - nRadius) { if (nCorners & kCornerBR) { cx = w - nRadius - 1; cy = h - nRadius - 1; } }

                if (cx >= 0)
                {
                    // Antialiased: coverage falls off across the one pixel that straddles the arc. sqrt
                    // only runs in the four corner boxes, not over the whole fill.
                    const double fDX = (double)(x - cx);
                    const double fDY = (double)(y - cy);
                    const double fCoverage = (double)nRadius + 0.5 - sqrt(fDX * fDX + fDY * fDY);

                    if (fCoverage <= 0.0)
                        continue;   // outside the rounded corner

                    if (fCoverage < 1.0)
                        nCoverage = (int64_t)(fCoverage * 255.0 + 0.5);
                }
            }

            uint32_t col = colorAt(x, y);
            const int64_t px = r.left + x, py = r.top + y;

            // Partial coverage is applied to the color's own alpha, so an edge pixel of a half-transparent
            // fill stays half-transparent.
            uint32_t nAlpha = ARGB_A(col);
            if (nCoverage < 255)
                nAlpha = (uint32_t)((nAlpha * nCoverage) / 255);

            if (nAlpha == 0xff)
            {
                SetPixel(px, py, col);
            }
            else if (nAlpha > 0)
            {
                uint32_t nDst = GetPixel(px, py);
                SetPixel(px, py, COL::AlphaBlend_Col2Alpha(col, nDst, nAlpha));
            }
        }
    }
}

void ZBuffer::FillRounded(ZRect r, uint32_t col, int64_t nRadius, uint32_t nCorners)
{
    const auto colorAt = [col](int64_t, int64_t) { return col; };

    // Opaque: only the top and bottom nRadius rows hold corners, so everything between them is a plain
    // Fill, which is far faster than the per-pixel path.
    const int64_t h = r.Height();
    const int64_t nR = std::max<int64_t>(0, std::min<int64_t>(nRadius, std::min(r.Width(), h) / 2));
    if (ARGB_A(col) != 0xff || r.Width() <= 0 || h <= 2 * nR)
    {
        FillRounded(r, nRadius, colorAt, nCorners);
        return;
    }

    ZRect rBody(r.left, r.top + nR, r.right, r.bottom - nR);
    Fill(col, &rBody);
    if (nR > 0)
    {
        FillRoundedRows(r, nR, colorAt, nCorners, 0, nR);
        FillRoundedRows(r, nR, colorAt, nCorners, h - nR, h);
    }
}

// A thin rounded outline around a filled interior: an outer fill in the border color, then an inner one
// inset by the stroke width. nInteriorCol is painted exactly as given.
void ZBuffer::DrawRoundedOutline(ZRect r, uint32_t fg, uint32_t nInteriorCol, int64_t nRadius)
{
    FillRounded(r, fg, nRadius);

    ZRect rInner(r);
    rInner.Deflate(1, 1);

    FillRounded(rInner, nInteriorCol, std::max<int64_t>(0, nRadius - 1));
}


void ZBuffer::FillShape(const ZRect& rBounds, uint32_t nCol, const std::function<bool(double, double)>& inside)
{
    // 4x4 samples per pixel, at sample centers. For small UI glyphs (carets, check marks), where a
    // per-pixel callback is cheap.
    const int kSamples = 4;
    const uint32_t nAlpha = ARGB_A(nCol);
    const uint32_t nRGB = nCol & 0x00ffffff;

    for (int64_t y = rBounds.top; y < rBounds.bottom; y++)
    {
        for (int64_t x = rBounds.left; x < rBounds.right; x++)
        {
            int nHits = 0;
            for (int sy = 0; sy < kSamples; sy++)
                for (int sx = 0; sx < kSamples; sx++)
                    nHits += inside(x + (sx + 0.5) / kSamples, y + (sy + 0.5) / kSamples) ? 1 : 0;

            if (nHits == 0)
                continue;

            ZRect rPixel(x, y, x + 1, y + 1);
            FillAlpha(((nAlpha * nHits / (kSamples * kSamples)) << 24) | nRGB, &rPixel);
        }
    }
}


void  ZBuffer::DrawRectAlpha(uint32_t nCol, ZRect rRect, eAlphaBlendType type)
{
    // Bottom and right are inclusive.
    rRect.right--;
    rRect.bottom--;

    ZRect rClipped(rRect.left, rRect.top, rRect.right, rRect.bottom);  
    if (Clip(rClipped))
    {
        int64_t nDstStride = mSurfaceArea.Width();
        int64_t nFillWidth = rClipped.Width();
        int64_t nFillHeight = rClipped.Height();
        int64_t nAlpha = ARGB_A(nCol);



        auto alphaBlendFunction = (type == kAlphaDest)
            ? &COL::AlphaBlend_Col2Alpha
            : (type == kAlphaBlend)
            ? &COL::AlphaBlend_BlendAlpha
            : &COL::AlphaBlend_Col1Alpha;




        uint32_t* pDstBits;

        if (rRect.top >= mSurfaceArea.top)   // top is not clipped
        {
            pDstBits = (uint32_t*)(mpPixels + (rClipped.top * nDstStride) + rClipped.left);
            for (int64_t x = 0; x < nFillWidth; x++)
            {
                *pDstBits++ = alphaBlendFunction(nCol, *pDstBits, ARGB_A(nCol));
            }
        }

        if (rRect.left >= mSurfaceArea.left) // left is not clipped
        {
            pDstBits = (uint32_t*)(mpPixels + (rClipped.top * nDstStride) + rClipped.left);
            for (int64_t y = 0; y < nFillHeight; y++)
            {
                *pDstBits = alphaBlendFunction(nCol, *pDstBits, ARGB_A(nCol));
                pDstBits += nDstStride;
            }
        }

        if (rRect.right < mSurfaceArea.right)   // right is not clipped
        {
            pDstBits = (uint32_t*)(mpPixels + (rClipped.top * nDstStride) + rClipped.right);
            for (int64_t y = 0; y < nFillHeight; y++)
            {
                *pDstBits = alphaBlendFunction(nCol, *pDstBits, ARGB_A(nCol));
                pDstBits += nDstStride;
            }
        }

        if (rRect.bottom < mSurfaceArea.bottom)     // bottom is not clipped
        {
            pDstBits = (uint32_t*)(mpPixels + (rClipped.bottom * nDstStride) + rClipped.left);
            for (int64_t x = 0; x < nFillWidth; x++)
            {
                *pDstBits++ = alphaBlendFunction(nCol, *pDstBits, ARGB_A(nCol));
            }
        }
    }
}

void ZBuffer::DrawCircle(ZPoint center, int64_t radius, uint32_t col)
{
    int64_t startScanline = center.y - radius;
    limit<int64_t>(startScanline, 0, mSurfaceArea.bottom);

    int64_t endScanline = center.y + radius;
    limit<int64_t>(endScanline, 0, mSurfaceArea.bottom);

    int64_t nDstStride = mSurfaceArea.Width();

    for (int64_t y = startScanline; y < endScanline; y++)
    {
        int64_t dy = abs(y - center.y);
        int64_t dx = (int64_t)sqrt(radius * radius - (dy * dy));
        int64_t dx_start = center.x - dx;
        int64_t dx_end = center.x + dx;
        limit<int64_t>(dx_start, 0, mSurfaceArea.right);
        limit<int64_t>(dx_end, 0, mSurfaceArea.right);


        uint32_t* pDstBits = (uint32_t*)(mpPixels + (y * nDstStride) + dx_start);

        double fA = (double)(col >> 24);
        double fR = (double)((col & 0x00ff0000) >> 16);
        double fG = (double)((col & 0x0000ff00) >> 8);
        double fB = (double)((col & 0x000000ff));

        FillInSpan(pDstBits, dx_end - dx_start, fR, fG, fB, fA);
    }
}

void ZBuffer::DrawSphere(ZPoint center, int64_t radius, const Z3D::Vec3f& lightPos, const Z3D::Vec3f& viewPos, const Z3D::Vec3f& ambient, const Z3D::Vec3f& diffuse, const Z3D::Vec3f& specular, float shininess)
{
    int64_t startScanline = center.y - radius;

    int64_t endScanline = center.y + radius;

    int64_t nDstStride = mSurfaceArea.Width();

    limit<int64_t>(endScanline, 0, mSurfaceArea.bottom);
    limit<int64_t>(startScanline, 0, mSurfaceArea.bottom);


    for (int64_t y = startScanline; y < endScanline; y++)
    {
        int64_t dy = abs(y - center.y);
        int64_t dx = (int64_t)sqrt(radius * radius - (dy * dy));
        int64_t x = center.x - dx;
        int64_t x_end = center.x + dx;
        limit<int64_t>(x, 0, mSurfaceArea.right);
        limit<int64_t>(x_end, 0, mSurfaceArea.right);


        uint32_t* pDest = (uint32_t*)(mpPixels + (y * nDstStride) + x);
        int64_t nNumPixels = x_end - x;
        while (nNumPixels > 0)
        {
            uint8_t nCurA;
            uint8_t nCurR;
            uint8_t nCurG;
            uint8_t nCurB;

            uint32_t col = Z3D::calculateLighting((float)x, (float)y, (float)center.x, (float)center.y, (float)radius, lightPos, viewPos, ambient, diffuse, specular, shininess);

            float fA = (float)(col >> 24);
            float fR = (float)((col & 0x00ff0000) >> 16);
            float fG = (float)((col & 0x0000ff00) >> 8);
            float fB = (float)((col & 0x000000ff));


            TO_ARGB(*pDest, nCurA, nCurR, nCurG, nCurB);


            uint8_t nDestR = static_cast<uint8_t>((uint32_t)((fR * fA + (nCurR * (255.0f - fA)))) >> 8);
            uint8_t nDestG = static_cast<uint8_t>((uint32_t)((fG * fA + (nCurG * (255.0f - fA)))) >> 8);
            uint8_t nDestB = static_cast<uint8_t>((uint32_t)((fB * fA + (nCurB * (255.0f - fA)))) >> 8);

            *pDest = ARGB(255, nDestR, nDestG, nDestB);

            pDest++;
            x++;
            nNumPixels--;
        }

    }
}





bool ZBuffer::Clip(ZRect& dstRect)
{
    int64_t nOverhangDistance;

    if ((nOverhangDistance = dstRect.right - mSurfaceArea.right) > 0)
    {
        dstRect.right -= nOverhangDistance;
        if (dstRect.right <= dstRect.left)
            return false; // entirely outside the clipping area
    }
    if ((nOverhangDistance = mSurfaceArea.left - dstRect.left) > 0)
    {
        dstRect.left += nOverhangDistance;
        if (dstRect.left >= dstRect.right)
            return false;
    }
    if ((nOverhangDistance = dstRect.bottom - mSurfaceArea.bottom) > 0)
    {
        dstRect.bottom -= nOverhangDistance;
        if (dstRect.bottom <= dstRect.top)
            return false;
    }
    if ((nOverhangDistance = mSurfaceArea.top - dstRect.top) > 0)
    {
        dstRect.top += nOverhangDistance;
        if (dstRect.top >= dstRect.bottom)
            return false;
    }

    return true;
}


bool ZBuffer::Clip(const ZRect& fullDstRect, ZRect& srcRect, ZRect& dstRect)
{
    int64_t   nOverhangDistance;  
    ZRect   rBufferArea(fullDstRect);

    //Clip Dst
    if((nOverhangDistance = dstRect.right - rBufferArea.right) > 0)
    {
        dstRect.right -= nOverhangDistance;
        srcRect.right  -= nOverhangDistance;
        if(dstRect.right <= dstRect.left)
            return false;
    }
    if((nOverhangDistance = rBufferArea.left - dstRect.left) > 0)
    {
        dstRect.left += nOverhangDistance;
        srcRect.left  += nOverhangDistance;
        if(dstRect.left >= dstRect.right)
            return false;
    }
    if((nOverhangDistance = dstRect.bottom - rBufferArea.bottom) > 0)
    {
        dstRect.bottom -= nOverhangDistance;
        srcRect.bottom  -= nOverhangDistance;
        if(dstRect.bottom <= dstRect.top)
            return false;
    }
    if((nOverhangDistance = rBufferArea.top - dstRect.top) > 0)
    {
        dstRect.top += nOverhangDistance;
        srcRect.top  += nOverhangDistance;
        if(dstRect.top >= dstRect.bottom)
            return false;
    }

    return true;
}


bool ZBuffer::Clip(const ZRect& rSrcSurface, const ZRect& rDstSurface, ZRect& rSrc, ZRect& rDst)
{
    int64_t   nOverhangDistance;

    // rDst against rDstSurface 
    // RIGHT 
    if ((nOverhangDistance = rDst.right - rDstSurface.right) > 0)
    {
        rDst.right -= nOverhangDistance;
        rSrc.right -= nOverhangDistance;
    }

    // LEFT  
    if ((nOverhangDistance = rDstSurface.left - rDst.left) > 0)
    {
        rDst.left += nOverhangDistance;
        rSrc.left += nOverhangDistance;
    }

    // BOTTOM  
    if ((nOverhangDistance = rDst.bottom - rDstSurface.bottom) > 0)
    {
        rDst.bottom -= nOverhangDistance;
        rSrc.bottom -= nOverhangDistance;
    }

    // TOP  
    if ((nOverhangDistance = rDstSurface.top - rDst.top) > 0)
    {
        rDst.top += nOverhangDistance;
        rSrc.top += nOverhangDistance;
    }

    // rSrc against rSrcSurface
    if ((nOverhangDistance = rSrc.right - rSrcSurface.right) > 0)
    {
        rDst.right -= nOverhangDistance;
        rSrc.right -= nOverhangDistance;
    }

    // LEFT  
    if ((nOverhangDistance = rSrcSurface.left - rSrc.left) > 0)
    {
        rDst.left += nOverhangDistance;
        rSrc.left += nOverhangDistance;
    }

    // BOTTOM  
    if ((nOverhangDistance = rSrc.bottom - rSrcSurface.bottom) > 0)
    {
        rDst.bottom -= nOverhangDistance;
        rSrc.bottom -= nOverhangDistance;
    }

    // TOP  
    if ((nOverhangDistance = rSrcSurface.top - rSrc.top) > 0)
    {
        rDst.top += nOverhangDistance;
        rSrc.top += nOverhangDistance;
    }

    return rSrc.Width() > 0 && rSrc.Height() > 0 && rDst.Width() > 0 && rDst.Height() > 0;
}

inline
bool ZBuffer::Clip(const ZBuffer* pSrc, const ZBuffer* pDst, ZRect& rSrc, ZRect& rDst)
{
    return Clip(pSrc->mSurfaceArea, pDst->mSurfaceArea, rSrc, rDst);
}


inline
uint32_t ZBuffer::GetPixel(int64_t x, int64_t y)
{
    return *(mpPixels + y * mSurfaceArea.right + x);
}

inline
void ZBuffer::SetPixel(int64_t x, int64_t y, uint32_t nCol)
{
    *(mpPixels + y * mSurfaceArea.right + x) = nCol;
}

bool ZBuffer::BltTiled(ZBuffer* pSrc, const ZRect& rSrc, const ZRect& rDst, int64_t nStartX, int64_t nStartY, ZRect* pClip, eAlphaBlendType type)
{
    int64_t nSrcWidth = rSrc.Width();
    int64_t nSrcHeight = rSrc.Height();

    if (nSrcHeight <= 0 || nSrcWidth <= 0)
        return false;

    ZRect rClip(rDst);
    if (pClip)
    {
        if (!rClip.Intersect(pClip))
        {
            return false;
        }
    }

    for (int64_t y = rDst.top-nStartY; y < rDst.bottom; y+= nSrcHeight)
    {
        for (int64_t x = rDst.left-nStartX; x < rDst.right; x+= nSrcWidth)
        {
            ZRect rCurrentDst(x, y, x + nSrcWidth, y + nSrcHeight);
            Blt(pSrc, rSrc, rCurrentDst, &rClip, type);
        }
    }

    return true;
}


// The source bitmap is split into 9 regions by rEdgeRect (l, t, r, b):
//
//              w
//   +------^-----------------+
//   |  TL  |   T   |   TR    |
//   |------+---t---+---------|
//   |  L   l   M   r   R     >h
//   |------+---b---+---------|
//   |  BL  |   B   |   BR    |
//   +------------------------+
//
// The corners are copied to the destination's corners, the edges are tiled along its edges, and the middle
// is tiled if asked for. The destination's regions have the same names with a d in front.
bool ZBuffer::BltEdge(ZBuffer* pSrc, const ZRect& rEdgeRect, const ZRect& rDst, uint32_t flags, ZRect* pClip, eAlphaBlendType type)
{
    ZASSERT(pSrc);

    ZRect rClip(rDst);
    if (pClip)
    {
        if (!rClip.Intersect(pClip))
            return false;
    }

    int64_t w = pSrc->GetArea().Width();
    int64_t h = pSrc->GetArea().Height();

    int64_t l = rEdgeRect.left;
    int64_t t = rEdgeRect.top;
    int64_t r = rEdgeRect.right;
    int64_t b = rEdgeRect.bottom;

    // The destination can be narrower or shorter than the source's edges.
    if (rDst.Height() < t+b)
    {
        t = rDst.Height()/2;
        b = h - t;
    }

    if (rDst.Width() < l+r)
    {
        l = rDst.Width()/2;
        r = w - l;
    }

    ZRect rTL(0, 0, l, t);
    ZRect rTR(r, 0, w, t);
    ZRect rBL(0, b, l, h);
    ZRect rBR(r, b, w, h);

    ZRect rT(l, 0, r, t);
    ZRect rL(0, t, l, b);
    ZRect rR(r, t, w, b);
    ZRect rB(l, b, r, h);

    ZRect rM(l,t,r,b);

    int64_t dl = rDst.left + l;
    int64_t dt = rDst.top + t;
    int64_t dr = rDst.right - (w-r);
    int64_t db = rDst.bottom - (h-b);

    ZRect rdTL(rDst.left, rDst.top, dl, dt);
    ZRect rdTR(dr, rDst.top, rDst.right, dt);
    ZRect rdBL(rDst.left, db, dl, rDst.bottom);
    ZRect rdBR(dr,db, rDst.right, rDst.bottom);
     
    ZRect rdT(dl, rDst.top, dr, dt);
    ZRect rdL(rDst.left, dt, dl, db);
    ZRect rdR(dr, dt, rDst.right, db);
    ZRect rdB(dl, db, dr, rDst.bottom);

    ZRect rdM(dl, dt, dr, db);

    bool bDrawTop       = rdTL.Height()>0;
    bool bDrawLeft      = rdTL.Width()>0;
    bool bDrawBottom    = rdBR.Height()>0;
    bool bDrawRight     = rdBR.Width()>0;

    if (bDrawTop && bDrawLeft)
        Blt(pSrc, rTL, rdTL, &rClip, type);

    if (bDrawTop && bDrawRight)
        Blt(pSrc, rTR, rdTR, &rClip, type);

    if (bDrawBottom && bDrawLeft)
        Blt(pSrc, rBL, rdBL, &rClip, type);

    if (bDrawBottom && bDrawRight)
        Blt(pSrc, rBR, rdBR, &rClip, type);


    if ((flags & kEdgeBltSides_Stretch) != 0)
    {
        if (bDrawTop)
            gRasterizer.RasterizeWithAlphaSimple(this, pSrc, rdT, rT, &rClip);

        if (bDrawLeft)
            gRasterizer.RasterizeWithAlphaSimple(this, pSrc, rdL, rL, &rClip);

        if (bDrawRight)
            gRasterizer.RasterizeWithAlphaSimple(this, pSrc, rdR, rR, &rClip);

        if (bDrawBottom)
            gRasterizer.RasterizeWithAlphaSimple(this, pSrc, rdB, rB, &rClip);
    }
    else
    {
        if (bDrawTop)
            BltTiled(pSrc, rT, rdT, 0, 0, &rClip, type);

        if (bDrawLeft)
            BltTiled(pSrc, rL, rdL, 0, 0, &rClip, type);

        if (bDrawRight)
            BltTiled(pSrc, rR, rdR, 0, 0, &rClip, type);

        if (bDrawBottom)
            BltTiled(pSrc, rB, rdB, 0, 0, &rClip, type);
    }

    if (rdM.Width() > 0 && rdM.Height() > 0)
    {
        if ((flags&kEdgeBltMiddle_Tile) != 0)
        {
            BltTiled(pSrc, rM, rdM, 0, 0, &rClip, type);
        }
        else if ((flags&kEdgeBltMiddle_Stretch) != 0)
        {
            gRasterizer.RasterizeSimple(this, pSrc, rdM, rEdgeRect, &rClip);
        }
    }

    return true;
}

inline
bool ZBuffer::FloatScanLineIntersection(double fScanLine, const ZColorVertex& v1, const ZColorVertex& v2, double& fIntersection, double& fR, double& fG, double& fB, double& fA)
{
    if (v1.y == v2.y || v1.x == v2.x)   
    {
        fIntersection = v1.x;
        fA = (double) (v1.mColor >> 24);
        fR = (double) ((v1.mColor & 0x00ff0000) >> 16);
        fG = (double) ((v1.mColor & 0x0000ff00) >> 8);
        fB = (double) ((v1.mColor & 0x000000ff));
        return false;           
    }

    double fM = (double)((v1.y - v2.y)/(v1.x - v2.x));
    fIntersection = (v2.x + (fScanLine-v2.y)/fM);

    double fT = (fScanLine - v1.y) / (v2.y - v1.y);  // how far along line (0.0 - 1.0)

    int64_t nA1 = (v1.mColor) >> 24;
    int64_t nA2 = (v2.mColor) >> 24;

    int64_t nR1 = (v1.mColor & 0x00ff0000) >> 16;
    int64_t nR2 = (v2.mColor & 0x00ff0000) >> 16;

    int64_t nG1 = (v1.mColor & 0x0000ff00) >> 8;
    int64_t nG2 = (v2.mColor & 0x0000ff00) >> 8;

    int64_t nB1 = (v1.mColor & 0x000000ff);
    int64_t nB2 = (v2.mColor & 0x000000ff);


    fA = (double) (nA1 + (nA2 - nA1) * fT);
    fR = (double) (nR1 + (nR2 - nR1) * fT);
    fG = (double) (nG1 + (nG2 - nG1) * fT);
    fB = (double) (nB1 + (nB2 - nB1) * fT);

    return true;
}

inline 
void ZBuffer::FillInSpan(uint32_t* pDest, int64_t nNumPixels, double fR, double fG, double fB, double fA)
{
    while (nNumPixels > 0)
    {
        uint8_t nCurA;
        uint8_t nCurR;
        uint8_t nCurG;
        uint8_t nCurB;
        TO_ARGB(*pDest, nCurA, nCurR, nCurG, nCurB);


        uint8_t nDestR = static_cast<uint8_t>((uint32_t) ((fR * fA + (nCurR * (255.0f-fA)))) >> 8);
        uint8_t nDestG = static_cast<uint8_t>((uint32_t) ((fG * fA + (nCurG * (255.0f-fA)))) >> 8);
        uint8_t nDestB = static_cast<uint8_t>((uint32_t) ((fB * fA + (nCurB * (255.0f-fA)))) >> 8);

        *pDest = ARGB(255, nDestR, nDestG, nDestB);

        pDest++;
        nNumPixels--;
    } 
}

void ZBuffer::DrawAlphaLine(const ZColorVertex& v1, const ZColorVertex& v2, double thickness, ZRect* pClip)
{
    ZRect rDest;

    if (pClip)
    {
        rDest = *pClip;
        rDest.Intersect(&mSurfaceArea);
    }
    else
        rDest = mSurfaceArea;

    ZRect rLineRect;

    rLineRect.top = (int64_t) min(v1.y, v2.y);
    rLineRect.bottom = (int64_t) max(v1.y, v2.y);
    rLineRect.left = (int64_t) min(v1.x - thickness /2.0f, v2.x - thickness /2.0f);
    rLineRect.right = (int64_t) max(v1.x + thickness /2.0f, v2.x + thickness /2.0f);

    rLineRect.Intersect(&rDest);

    uint32_t* pSurface = GetPixels();
    int64_t nStride = mSurfaceArea.right;

    double fScanLine = (double) rLineRect.top;
    double fIntersection;
    double fR;
    double fG;
    double fB;
    double fA;

    double fPrevScanLineIntersection;
    if (!FloatScanLineIntersection(fScanLine, v1, v2, fPrevScanLineIntersection, fR, fG, fB, fA) && v1.y == v2.y)
    {
        uint32_t* pDest = pSurface + rLineRect.top * nStride + rLineRect.left;
        FillInSpan(pDest, rLineRect.Width(), fR, fG, fB, fA);
    }

    for (int64_t nScanLine = rLineRect.top; nScanLine < rLineRect.bottom; nScanLine++)
    {
        FloatScanLineIntersection(fScanLine, v1, v2, fIntersection, fR, fG, fB, fA);

        if (fA > 10.0f)     // less is not visible
        {
            int64_t nStartPixel = (int64_t) min(fIntersection - thickness /2.0f, fPrevScanLineIntersection - thickness /2.0f);
            nStartPixel = max(nStartPixel, rLineRect.left);     // clip left

            int64_t nEndPixel = (int64_t) max(fIntersection + thickness /2.0f, fPrevScanLineIntersection + thickness /2.0f);
            nEndPixel = min(nEndPixel, rLineRect.right);

            uint32_t* pDest = pSurface + nScanLine * nStride + nStartPixel;

            FillInSpan(pDest, nEndPixel - nStartPixel, fR, fG, fB, fA);
        }

        fPrevScanLineIntersection = fIntersection;
        fScanLine += 1.0f;
    }
}


bool ZBuffer::BltScaled(ZBuffer* pSrc)
{
    uint32_t* srcBuffer = pSrc->mpPixels;
    int64_t srcWidth = pSrc->GetArea().Width();
    int64_t srcHeight = pSrc->GetArea().Height();
    uint32_t* destBuffer = mpPixels;
    int64_t destWidth = mSurfaceArea.right;
    int64_t destHeight = mSurfaceArea.bottom;

    double xScale = static_cast<double>(srcWidth) / destWidth;
    double yScale = static_cast<double>(srcHeight) / destHeight;

    
    double fMaxRadius = sqrt(xScale * xScale + yScale * yScale);

    // Scaling up uses the inverse radius.
    if (fMaxRadius < 1.0)
        fMaxRadius = 1.0 / fMaxRadius;

    for (int y = 0; y < destHeight; ++y) 
    {
        for (int x = 0; x < destWidth; ++x) 
        {
            double srcX = x * xScale;
            double srcY = y * yScale;

            int srcXInt = static_cast<int>(srcX);
            int srcYInt = static_cast<int>(srcY);

            double r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
            double weightSum = 0.0f;

            for (int32_t j = (int32_t)(srcYInt - yScale/2); j <= (int32_t)(srcYInt + yScale/2); j++)
            {
                for (int32_t i = (int32_t)(srcXInt - xScale/2); i <= (int32_t)(srcXInt + xScale/2); i++)
                {

                    double xDiff = std::abs(srcX - i);
                    double yDiff = std::abs(srcY - j);
                    double fDist = (sqrt(xDiff * xDiff + yDiff * yDiff));

                    if (i >= 0 && i < srcWidth && j >= 0 && j < srcHeight && fDist <= fMaxRadius) 
                    {
                        double weight = (fMaxRadius - fDist)/ fMaxRadius;

                        uint32_t pixel = srcBuffer[j * srcWidth + i];
                        double pixelA = static_cast<double>((pixel >> 24) & 0xFF);
                        double pixelR = static_cast<double>((pixel >> 16) & 0xFF);
                        double pixelG = static_cast<double>((pixel >> 8) & 0xFF);
                        double pixelB = static_cast<double>(pixel & 0xFF);

                        a += weight * pixelA;
                        r += weight * pixelR;
                        g += weight * pixelG;
                        b += weight * pixelB;

                        weightSum += weight;
                    }
                }
            }

            if (weightSum > 0.0f) 
            {
                a /= weightSum;
                r /= weightSum;
                g /= weightSum;
                b /= weightSum;
            }

            uint32_t destPixel = ((static_cast<uint32_t>(a) & 0xFF) << 24) |
                ((static_cast<uint32_t>(r) & 0xFF) << 16) |
                ((static_cast<uint32_t>(g) & 0xFF) << 8) |
                (static_cast<uint32_t>(b) & 0xFF);

            destBuffer[y * destWidth + x] = destPixel;
        }
    }

    return true;
}


bool ZBuffer::BltScaledFast(ZBuffer* pSrc)
{
    const ZRect rSrc(pSrc->GetArea());
    const ZRect rDst(mSurfaceArea);

    if (rSrc.Width() <= 0 || rSrc.Height() <= 0 || rDst.Width() <= 0 || rDst.Height() <= 0)
        return false;

    const int64_t nStepX = rSrc.Width() / rDst.Width();     // 0 when upscaling; degrades to nearest
    const int64_t nStepY = rSrc.Height() / rDst.Height();

    const uint32_t* pSrcPixels = pSrc->GetPixels();
    uint32_t* pDstPixels = mpPixels;

    for (int64_t y = 0; y < rDst.Height(); y++)
    {
        const int64_t nSrcY = y * rSrc.Height() / rDst.Height();

        for (int64_t x = 0; x < rDst.Width(); x++)
        {
            const int64_t nSrcX = x * rSrc.Width() / rDst.Width();

            uint32_t nR = 0, nG = 0, nB = 0, nSamples = 0;

            for (int64_t j = 0; j < 3; j++)
            {
                const int64_t py = nSrcY + j * nStepY / 3;
                if (py >= rSrc.Height())
                    break;

                for (int64_t i = 0; i < 3; i++)
                {
                    const int64_t px = nSrcX + i * nStepX / 3;
                    if (px >= rSrc.Width())
                        break;

                    const uint32_t nCol = pSrcPixels[py * rSrc.Width() + px];
                    nR += (uint32_t)ARGB_R(nCol);
                    nG += (uint32_t)ARGB_G(nCol);
                    nB += (uint32_t)ARGB_B(nCol);
                    nSamples++;
                }
            }

            if (nSamples == 0)
                nSamples = 1;

            pDstPixels[y * rDst.Width() + x] = ARGB(0xff, nR / nSamples, nG / nSamples, nB / nSamples);
        }
    }

    return true;
}


bool ZBuffer::BltScaledArea(ZBuffer* pSrc, bool bMultithreaded)
{
    const int64_t nSrcW = pSrc->GetArea().Width();
    const int64_t nSrcH = pSrc->GetArea().Height();
    const int64_t nDstW = mSurfaceArea.Width();
    const int64_t nDstH = mSurfaceArea.Height();

    if (nSrcW <= 0 || nSrcH <= 0 || nDstW <= 0 || nDstH <= 0 || nDstW > nSrcW || nDstH > nSrcH)
        return false;

    const double fRatioX = (double)nSrcW / (double)nDstW;
    const double fRatioY = (double)nSrcH / (double)nDstH;

    // Horizontal taps: destination column x covers source span [x*fRatioX, (x+1)*fRatioX). Each
    // source column overlapping it is weighted by how much of it is covered.
    const int64_t nMaxTaps = (int64_t)ceil(fRatioX) + 1;
    std::vector<int64_t> tapStart(nDstW);
    std::vector<int64_t> tapCount(nDstW);
    std::vector<float> tapWeight(nDstW * nMaxTaps);

    for (int64_t x = 0; x < nDstW; x++)
    {
        const double f0 = x * fRatioX;
        const double f1 = std::min((double)(x + 1) * fRatioX, (double)nSrcW);
        const int64_t i0 = (int64_t)f0;
        const int64_t i1 = std::min((int64_t)ceil(f1), nSrcW);

        double fSum = 0.0;
        int64_t nTaps = 0;
        for (int64_t i = i0; i < i1 && nTaps < nMaxTaps; i++)
        {
            const double w = std::min((double)(i + 1), f1) - std::max((double)i, f0);
            tapWeight[x * nMaxTaps + nTaps] = (float)w;
            fSum += w;
            nTaps++;
        }
        for (int64_t t = 0; t < nTaps; t++)
            tapWeight[x * nMaxTaps + t] = (float)(tapWeight[x * nMaxTaps + t] / fSum);

        tapStart[x] = i0;
        tapCount[x] = nTaps;
    }

    const uint32_t* pSrcPixels = pSrc->GetPixels();
    uint32_t* pDstPixels = mpPixels;

    // One unpacked source pixel: its four channels (B,G,R,A in memory order) as floats.
    auto UnpackOpaque = [](uint32_t nCol) -> __m128
    {
        return _mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)nCol)));
    };

    // With see-through pixels the colors are averaged by how much of each shows, and divided back out
    // at the end. Averaged plainly, the color stored under a clear pixel (usually black) darkens every edge.
    const bool bAlpha = pSrc->mbHasAlphaPixels;
    auto UnpackWeighted = [](uint32_t nCol) -> __m128
    {
        const float fA = (float)(nCol >> 24) * (1.0f / 255.0f);
        return _mm_mul_ps(_mm_cvtepi32_ps(_mm_cvtepu8_epi32(_mm_cvtsi32_si128((int)nCol))), _mm_set_ps(1.0f, fA, fA, fA));
    };

    // Destination rows in contiguous chunks per thread. Each thread keeps the last horizontally filtered
    // source row, as a row straddling two destination rows is the last of one and the first of the next.
    //
    // Captured by value, the tap tables as raw pointers: with references MSVC re-reads each one after every
    // store it cannot prove leaves it alone, and scaling is a third slower. Unpack is a parameter so that
    // each of the two is compiled into its own copy of the loops.
    auto ScaleRows = [=, tapStart = tapStart.data(), tapCount = tapCount.data(), tapWeight = tapWeight.data()](const auto& Unpack, int64_t nFirstRow, int64_t nEndRow)
    {
        std::vector<__m128> hRow(nDstW);
        std::vector<__m128> acc(nDstW);
        int64_t nCachedRow = -1;

        for (int64_t y = nFirstRow; y < nEndRow; y++)
        {
            const double f0 = y * fRatioY;
            const double f1 = std::min((double)(y + 1) * fRatioY, (double)nSrcH);
            const int64_t j0 = (int64_t)f0;
            const int64_t j1 = std::min((int64_t)ceil(f1), nSrcH);

            for (int64_t x = 0; x < nDstW; x++)
                acc[x] = _mm_setzero_ps();

            float fSumY = 0.0f;
            for (int64_t j = j0; j < j1; j++)
            {
                const float wy = (float)(std::min((double)(j + 1), f1) - std::max((double)j, f0));
                if (wy <= 0.0f)
                    continue;
                fSumY += wy;

                if (j != nCachedRow)
                {
                    const uint32_t* pRow = pSrcPixels + j * nSrcW;
                    for (int64_t x = 0; x < nDstW; x++)
                    {
                        const uint32_t* pTap = pRow + tapStart[x];
                        const float* pW = &tapWeight[x * nMaxTaps];
                        __m128 sum = _mm_setzero_ps();
                        for (int64_t t = 0; t < tapCount[x]; t++)
                            sum = _mm_add_ps(sum, _mm_mul_ps(Unpack(pTap[t]), _mm_set1_ps(pW[t])));
                        hRow[x] = sum;
                    }
                    nCachedRow = j;
                }

                const __m128 w = _mm_set1_ps(wy);
                for (int64_t x = 0; x < nDstW; x++)
                    acc[x] = _mm_add_ps(acc[x], _mm_mul_ps(hRow[x], w));
            }

            const __m128 norm = _mm_set1_ps(fSumY > 0.0f ? 1.0f / fSumY : 0.0f);
            uint32_t* pOut = pDstPixels + y * nDstW;
            for (int64_t x = 0; x < nDstW; x++)
            {
                __m128 v = _mm_mul_ps(acc[x], norm);
                if (bAlpha)
                {
                    const float fA = _mm_cvtss_f32(_mm_shuffle_ps(v, v, _MM_SHUFFLE(3, 3, 3, 3)));
                    if (fA > 0.0f)
                    {
                        const float fBack = 255.0f / fA;
                        v = _mm_mul_ps(v, _mm_set_ps(1.0f, fBack, fBack, fBack));
                    }
                }
                __m128i n = _mm_cvtps_epi32(v);     // rounds to nearest
                n = _mm_packus_epi32(n, n);
                n = _mm_packus_epi16(n, n);
                pOut[x] = (uint32_t)_mm_cvtsi128_si32(n);
            }
        }
    };

    // Plain threads: OpenMP needs vcomp140.dll, which can't be linked statically, and an app has to run
    // without the VC++ runtime.
    const int64_t nThreads = bMultithreaded ? std::clamp<int64_t>((int64_t)std::thread::hardware_concurrency(), 1, nDstH) : 1;

    std::atomic<bool> bFailed{ false };
    auto Chunk = [&](int64_t i)
    {
        if (!ZGuarded("scale an image", [&]()
            {
                if (bAlpha)
                    ScaleRows(UnpackWeighted, nDstH * i / nThreads, nDstH * (i + 1) / nThreads);
                else
                    ScaleRows(UnpackOpaque, nDstH * i / nThreads, nDstH * (i + 1) / nThreads);
            }))
            bFailed = true;
    };

    std::vector<std::thread> workers;
    int64_t nStarted = 1;
    ZGuarded("start a scaling thread", [&]()
    {
        workers.reserve((size_t)nThreads);
        for (; nStarted < nThreads; nStarted++)
            workers.emplace_back(Chunk, nStarted);
    });

    Chunk(0);                           // this thread takes the first chunk
    for (int64_t i = nStarted; i < nThreads; i++)
        Chunk(i);                       // and any that got no thread

    for (auto& worker : workers)
        worker.join();
    if (bFailed)
        return false;

    mbHasAlphaPixels = pSrc->mbHasAlphaPixels;
    return true;
}

tZBufferPtr ZBuffer::GetScaledDown(int64_t nWidth, int64_t nHeight, bool bMultithreaded, bool bComputeIfMissing)
{
    if (nWidth <= 0 || nHeight <= 0 || nWidth > mSurfaceArea.Width() || nHeight > mSurfaceArea.Height())
        return nullptr;

    const uint64_t nVersion = mnContentVersion;
    {
        const std::lock_guard<std::mutex> lock(mScaledMutex);
        if (mpScaledDown && mnScaledVersion == nVersion &&
            mpScaledDown->GetArea().Width() == nWidth && mpScaledDown->GetArea().Height() == nHeight)
            return mpScaledDown;
    }

    if (!bComputeIfMissing)
        return nullptr;

    // Computed outside the lock: it can take tens of ms.
    tZBufferPtr pScaled(new ZBuffer());
    if (!pScaled->AllocateUncleared(nWidth, nHeight) || !pScaled->BltScaledArea(this, bMultithreaded))
        return nullptr;

    const std::lock_guard<std::mutex> lock(mScaledMutex);
    mpScaledDown = pScaled;
    mnScaledVersion = nVersion;
    return pScaled;
}

int64_t ZBuffer::ScaledDownBytes()
{
    const std::lock_guard<std::mutex> lock(mScaledMutex);
    if (!mpScaledDown)
        return 0;
    return mpScaledDown->GetArea().Width() * mpScaledDown->GetArea().Height() * 4;
}


ZRect ZBuffer::FindContentBounds(const ZRect& searchArea)
{
    int64_t minX = searchArea.right, maxX = searchArea.left;
    int64_t minY = searchArea.bottom, maxY = searchArea.top;
    int64_t stride = mSurfaceArea.Width();

    for (int64_t y = searchArea.top; y < searchArea.bottom; y++)
    {
        for (int64_t x = searchArea.left; x < searchArea.right; x++)
        {
            uint32_t pixel = mpPixels[y * stride + x];
            if ((pixel >> 24) > 0)
            {
                minX = std::min<int64_t>(minX, x);
                maxX = std::max<int64_t>(maxX, x + 1);
                minY = std::min<int64_t>(minY, y);
                maxY = std::max<int64_t>(maxY, y + 1);
            }
        }
    }

    return ZRect(minX, minY, maxX, maxY);
}

void ZBuffer::Blur(float radius, float falloff, ZRect* pRect)
{
    ZRect rArea(mSurfaceArea);
    if (pRect)
        rArea = *pRect;

    assert(rArea.left >= mSurfaceArea.left && rArea.right <= mSurfaceArea.right && rArea.top >= mSurfaceArea.top && rArea.bottom <= mSurfaceArea.bottom);

    const ZRect rRequested(rArea);

    float sigma = radius / 3.0f;

    int64_t kernelSize = int64_t(6 * sigma) + 1;
    if (kernelSize % 2 == 0) 
    {
        kernelSize++; // odd, to be symmetric
    }

    int64_t kernelRadius = kernelSize / 2;

    // Spread past the content as far as the kernel reaches, or a soft edge is cut short; but not
    // past the area asked for.
    rArea = FindContentBounds(rArea);
    rArea.Inflate(kernelRadius, kernelRadius);
    rArea.Intersect(rRequested);

    int64_t srcStride = mSurfaceArea.Width();
    int64_t tempStride = rArea.Width();

    ZBuffer temp;
    temp.Init(rArea.Width(), rArea.Height());

    std::vector<float> kernel(kernelSize);
    float sum = 0.0f;
    for (int64_t i = 0; i < kernelSize; i++)
    {
        int64_t x = i - kernelRadius;
        kernel[i] = expf(-(x * x * falloff) / (2.0f * sigma * sigma));
        sum += kernel[i];
    }

    // Normalize the kernel
    for (int64_t i = 0; i < kernelSize; i++)
    {
        kernel[i] /= sum;
    }

    // Horizontal pass
    for (int64_t tempy = 0; tempy < rArea.Height(); tempy++)
    {
        for (int64_t tempx = 0; tempx < rArea.Width(); tempx++)
        {
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
            int64_t srcy = rArea.top + tempy;

            for (int64_t i = -kernelRadius; i <= kernelRadius; i++)
            {
                int64_t srcx = rArea.left + tempx + i;
                if (srcx < rArea.left || srcx > rArea.right - 1)
                {
                    continue;
                }
                uint32_t pixel = mpPixels[srcy * srcStride + srcx];
                float weight = kernel[i + kernelRadius];
                r += ((pixel >> 16) & 0xFF) * weight;
                g += ((pixel >> 8) & 0xFF) * weight;
                b += (pixel & 0xFF) * weight;
                a += ((pixel >> 24) & 0xFF) * weight;
            }
            temp.mpPixels[tempy * tempStride + tempx] = ((uint32_t(a) & 0xFF) << 24) |
                ((uint32_t(r) & 0xFF) << 16) |
                ((uint32_t(g) & 0xFF) << 8) |
                (uint32_t(b) & 0xFF);
        }
    }

    // Vertical pass
    for (int64_t tempx = 0; tempx < rArea.Width(); tempx++)
    {
        for (int64_t tempy = 0; tempy < rArea.Height(); tempy++)
        {
            float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;

            for (int64_t i = -kernelRadius; i <= kernelRadius; i++)
            {
                int64_t tempSourceY = tempy + i;
                if (tempSourceY < 0 || tempSourceY >= rArea.Height())
                {
                    continue;
                }
                uint32_t pixel = temp.mpPixels[tempSourceY * tempStride + tempx];
                float weight = kernel[i + kernelRadius];
                r += ((pixel >> 16) & 0xFF) * weight;
                g += ((pixel >> 8) & 0xFF) * weight;
                b += (pixel & 0xFF) * weight;
                a += ((pixel >> 24) & 0xFF) * weight;
            }

            int64_t dstx = tempx + rArea.left;
            int64_t dsty = tempy + rArea.top;
            assert(dstx >= 0 && dstx < mSurfaceArea.right && dsty >= 0 && dsty < mSurfaceArea.bottom);
            mpPixels[dsty * srcStride + dstx] = ((uint32_t(a) & 0xFF) << 24) |
                ((uint32_t(r) & 0xFF) << 16) |
                ((uint32_t(g) & 0xFF) << 8) |
                (uint32_t(b) & 0xFF);
        }
    }
}
