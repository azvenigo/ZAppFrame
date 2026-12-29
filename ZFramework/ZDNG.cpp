#include "ZDNG.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <functional>
#include <thread>
#include "ZGuard.h"
#include "ZJPEGError.h"
#include "ZTIFF.h"

using namespace std;

namespace
{
    const int64_t kMaxSide = 32768;
    const int64_t kMaxPixels = 256 * 1024 * 1024;
    const int kLevels = 65536;

    typedef array<double, 9> tMatrix;

    const tMatrix kSRGBToXYZ = { 0.4124564, 0.3575761, 0.1804375, 0.2126729, 0.7151522, 0.0721750, 0.0193339, 0.1191920, 0.9503041 };
    const tMatrix kSRGBToProPhoto = { 0.5293, 0.3301, 0.1406, 0.0982, 0.8735, 0.0283, 0.0169, 0.1177, 0.8654 };

    tMatrix Multiply(const tMatrix& a, const tMatrix& b)
    {
        tMatrix out{};
        for (int i = 0; i < 9; i++)
        {
            for (int k = 0; k < 3; k++)
                out[i] += a[i / 3 * 3 + k] * b[k * 3 + i % 3];
        }
        return out;
    }

    tMatrix Inverse(const tMatrix& m)
    {
        const double fDet = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
        tMatrix out = { m[4] * m[8] - m[5] * m[7], m[2] * m[7] - m[1] * m[8], m[1] * m[5] - m[2] * m[4],
                        m[5] * m[6] - m[3] * m[8], m[0] * m[8] - m[2] * m[6], m[2] * m[3] - m[0] * m[5],
                        m[3] * m[7] - m[4] * m[6], m[1] * m[6] - m[0] * m[7], m[0] * m[4] - m[1] * m[3] };
        for (double& f : out)
            f /= fDet;
        return out;
    }

    struct Matrix32
    {
        float m[9];

        explicit Matrix32(const tMatrix& from)
        {
            for (int i = 0; i < 9; i++)
                m[i] = (float)from[i];
        }
        void Apply(const float* pIn, float* pOut) const
        {
            for (int i = 0; i < 3; i++)
                pOut[i] = m[i * 3] * pIn[0] + m[i * 3 + 1] * pIn[1] + m[i * 3 + 2] * pIn[2];
        }
    };

    // These make indices of what a file says, so anything that isn't a number has to come out as 0.
    inline float Within(float f, float fMax) { return f > 0.0f ? (f < fMax ? f : fMax) : 0.0f; }
    inline size_t Level(float f) { return (size_t)(Within(f, 1.0f) * (kLevels - 1)); }

    // Runs work(from, to) over [0, n) on several threads; false if some of it failed.
    bool InParallel(int64_t n, int64_t nStep, const function<void(int64_t, int64_t)>& work)
    {
        atomic<int64_t> nNext{ 0 };
        atomic<bool> bFailed{ false };
        auto Take = [&]()
        {
            const bool bDone = ZGuarded("develop a RAW", [&]()
            {
                for (int64_t nFrom = nNext.fetch_add(nStep); nFrom < n && !bFailed; nFrom = nNext.fetch_add(nStep))
                    work(nFrom, min(nFrom + nStep, n));
            });
            if (!bDone)
                bFailed = true;
        };

        const int64_t nThreads = clamp<int64_t>((int64_t)thread::hardware_concurrency(), 1, 16);
        vector<thread> workers;
        ZGuarded("start a RAW thread", [&]()
        {
            workers.reserve((size_t)nThreads);
            while ((int64_t)workers.size() < nThreads - 1)
                workers.emplace_back(Take);
        });
        Take();
        for (thread& worker : workers)
            worker.join();
        return !bFailed;
    }

    // One tile: a lossless JPEG whose components are the columns side by side, in place of colors. pOut has
    // room for nWidth x nHeight.
    bool DecodeTile(const uint8_t* pData, size_t nBytes, uint16_t* pOut, int64_t nWidth, int64_t nHeight)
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
        jpeg_mem_src(&cinfo, pData, (unsigned long)nBytes);
        jpeg_read_header(&cinfo, TRUE);
        cinfo.out_color_space = cinfo.jpeg_color_space;
        if (cinfo.data_precision <= 12 || (int64_t)cinfo.image_width * cinfo.num_components != nWidth || (int64_t)cinfo.image_height != nHeight)
        {
            jpeg_destroy_decompress(&cinfo);
            return false;
        }

        jpeg_start_decompress(&cinfo);
        while (cinfo.output_scanline < cinfo.output_height)
        {
            J16SAMPROW pRow = pOut + cinfo.output_scanline * nWidth;
            jpeg16_read_scanlines(&cinfo, &pRow, 1);
        }
        jpeg_finish_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        return true;
    }

    // Lightens or darkens each part of the picture by how light it is there: a grid over the picture, with a
    // row of gains from dark to light at each point.
    struct GainMap
    {
        int64_t         nRows = 0;
        int64_t         nCols = 0;
        int64_t         nPoints = 0;                // 0: the file has none
        double          fStepY = 1.0;
        double          fStepX = 1.0;
        double          fTop = 0.0;
        double          fLeft = 0.0;
        float           weights[5] = {};            // of red, green, blue, the least and the most of them
        vector<float>   gains;
        vector<float>   positions;                  // along the row of gains, by the lightness

        bool Read(ZTIFF& tiff, const ZTIFFEntry& entry)
        {
            const size_t kHeader = 80;
            vector<uint8_t> data;
            if (entry.nBytes < kHeader || !tiff.file.Read(entry.nData, data, (size_t)entry.nBytes))
                return false;

            auto Get = [&](size_t nAt, auto& value) { memcpy(&value, data.data() + nAt, sizeof(value)); };
            uint32_t size[3] = {};
            uint32_t nType = 0;
            float fGamma = 1.0f;
            float range[2] = {};
            Get(0, size[0]);
            Get(4, size[1]);
            Get(8, fStepY);
            Get(16, fStepX);
            Get(24, fTop);
            Get(32, fLeft);
            Get(40, size[2]);
            Get(44, weights);
            Get(64, nType);
            Get(68, fGamma);
            Get(72, range);
            if (nType != 1 || any_of(begin(size), end(size), [](uint32_t n) { return n == 0 || n > 4096; }))
                return false;
            const uint64_t nGains = (uint64_t)size[0] * size[1] * size[2];
            if (nGains * 2 > entry.nBytes - kHeader)
                return false;

            gains.resize((size_t)nGains);
            for (size_t i = 0; i < gains.size(); i++)
            {
                uint16_t n = 0;
                Get(kHeader + i * 2, n);
                gains[i] = range[0] + (range[1] - range[0]) * n / 65535.0f;
            }
            positions.resize(kLevels);
            for (int i = 0; i < kLevels; i++)
                positions[i] = Within((float)pow(i / (kLevels - 1.0), fGamma) * size[2], size[2] - 1.0f);
            nRows = size[0];
            nCols = size[1];
            nPoints = size[2];
            return true;
        }

        struct Place
        {
            int64_t n0;
            int64_t n1;
            float   f;
        };
        static Place At(double f, int64_t nCount)
        {
            const float fAt = Within((float)f, nCount - 1.0f);
            const int64_t n = (int64_t)fAt;
            return { n, min(n + 1, nCount - 1), fAt - n };
        }
        Place Row(double fV) const { return At((fV - fTop) / fStepY, nRows); }
        Place Col(double fU) const { return At((fU - fLeft) / fStepX, nCols); }

        void Apply(float* pRGB, const Place& row, const Place& col) const
        {
            const float fLightness = weights[0] * pRGB[0] + weights[1] * pRGB[1] + weights[2] * pRGB[2]
                + weights[3] * min({ pRGB[0], pRGB[1], pRGB[2] }) + weights[4] * max({ pRGB[0], pRGB[1], pRGB[2] });
            const float fAt = positions[Level(fLightness)];
            const int64_t n0 = (int64_t)fAt;
            const int64_t n1 = min(n0 + 1, nPoints - 1);

            auto Gain = [&](int64_t nRow, int64_t nCol)
            {
                const float* p = gains.data() + (nRow * nCols + nCol) * nPoints;
                return p[n0] + (p[n1] - p[n0]) * (fAt - n0);
            };
            const float fTopGain = Gain(row.n0, col.n0) * (1.0f - col.f) + Gain(row.n0, col.n1) * col.f;
            const float fBottomGain = Gain(row.n1, col.n0) * (1.0f - col.f) + Gain(row.n1, col.n1) * col.f;
            const float fGain = fTopGain * (1.0f - row.f) + fBottomGain * row.f;
            for (int c = 0; c < 3; c++)
                pRGB[c] *= fGain;
        }
    };

    // The camera app's look: a cube of colors, red outermost, in and out in ProPhoto at gamma 2.2.
    struct ColorCube
    {
        int             nSide = 0;                  // 0: the file has none
        vector<float>   colors;                     // each three followed by a spare
        vector<float>   positions;

        bool Read(ZTIFF& tiff, const ZTIFFEntry& entry)
        {
            vector<uint8_t> data;
            if (entry.nBytes < 8 || !tiff.file.Read(entry.nData, data, (size_t)entry.nBytes))
                return false;

            // The one without a name is for whatever the masks of the others don't cover.
            const uint32_t nCubes = data[0];
            size_t nAt = 8;
            for (uint32_t i = 0; i < nCubes && nAt + 2 <= data.size(); i++)
            {
                const size_t nName = data[nAt] | (data[nAt + 1] << 8);
                nAt += 2 + nName;
                if (nAt + 5 > data.size())
                    return false;
                const uint8_t* pHead = data.data() + nAt;
                const size_t nColors = (size_t)pHead[0] * pHead[0] * pHead[0];
                nAt += 5;
                if (pHead[0] < 2 || pHead[0] > 32 || pHead[1] != 1 || nColors * 6 > data.size() - nAt)
                    return false;
                if (nName == 0 && pHead[2] == 3 && pHead[3] == 4)
                {
                    nSide = pHead[0];
                    colors.resize(nColors * 4);
                    for (size_t n = 0; n < nColors * 3; n++)
                        colors[n / 3 * 4 + n % 3] = (float)(data[nAt + n * 2] | (data[nAt + n * 2 + 1] << 8)) / 65535.0f;
                    positions.resize(kLevels);
                    for (int n = 0; n < kLevels; n++)
                        positions[n] = (float)(pow(n / (kLevels - 1.0), 1.0 / 2.2) * (nSide - 1));
                    return true;
                }
                nAt += nColors * 6;
            }
            return false;
        }

        // Leaves the color at gamma 2.2.
        void Apply(float* pRGB) const
        {
            size_t at[3];
            float part[3];
            for (int c = 0; c < 3; c++)
            {
                const float f = positions[Level(pRGB[c])];
                at[c] = min((size_t)f, (size_t)nSide - 2);
                part[c] = f - at[c];
            }

            float sum[3] = {};
            for (int n = 0; n < 8; n++)
            {
                const float fWeight = (n & 4 ? part[0] : 1.0f - part[0]) * (n & 2 ? part[1] : 1.0f - part[1]) * (n & 1 ? part[2] : 1.0f - part[2]);
                const float* p = colors.data() + (((at[0] + (n >> 2)) * nSide + at[1] + ((n >> 1) & 1)) * nSide + at[2] + (n & 1)) * 4;
                for (int c = 0; c < 3; c++)
                    sum[c] += fWeight * p[c];
            }
            copy(sum, sum + 3, pRGB);
        }
    };

    class Developer
    {
    public:
        explicit Developer(const filesystem::path& path) : mFile(path), mTIFF{ mFile } {}

        bool Develop(ZDNG::Image& image, int64_t nFitWidth, int64_t nFitHeight)
        {
            if (!mTIFF.Open(0) || !mTIFF.bIntel || !FindSensor() || !ReadLayout() || !ReadColors() || !ReadSensor())
                return false;

            const bool bHalf = nFitWidth > 0 && nFitHeight > 0 && min((double)nFitWidth / mnCropW, (double)nFitHeight / mnCropH) <= 0.5;
            image.nSourceWidth = mnCropW;
            image.nSourceHeight = mnCropH;
            image.nWidth = bHalf ? mnCropW / 2 : mnCropW;
            image.nHeight = bHalf ? mnCropH / 2 : mnCropH;
            image.pixels.resize((size_t)(image.nWidth * image.nHeight));
            return InParallel(image.nHeight, 16, [&](int64_t nFrom, int64_t nTo)
            {
                vector<float> row((size_t)image.nWidth * 3);
                for (int64_t y = nFrom; y < nTo; y++)
                {
                    if (bHalf)
                        BinRow(mnCropY + y * 2, row.data(), image.nWidth);
                    else
                        InterpolateRow(mnCropY + y, row.data(), image.nWidth);
                    ColorRow(y, row.data(), image.pixels.data() + y * image.nWidth, image);
                }
            });
        }

    private:
        double Real(const vector<ZTIFFEntry>& entries, uint32_t nTag, uint32_t n, double fDefault)
        {
            const ZTIFFEntry* p = ZTIFF::Find(entries, nTag);
            return p && n < p->nCount ? mTIFF.Real(*p, n) : fDefault;
        }
        int64_t Number(uint32_t nTag, uint32_t n = 0, int64_t nDefault = 0)
        {
            const double f = Real(mSensorTags, nTag, n, (double)nDefault);
            return f >= 0.0 && f < 4294967296.0 ? (int64_t)f : -1;
        }

        // The sensor's picture is in the first directory or in one under it; the colors are always in the first.
        bool FindSensor()
        {
            uint64_t nNext = 0;
            if (!mTIFF.Directory(mTIFF.First(), mTags, nNext))
                return false;
            mSensorTags = mTags;
            const ZTIFFEntry* pSubs = ZTIFF::Find(mTags, 0x014a);
            const uint32_t nSubs = pSubs ? min(pSubs->nCount, 16u) : 0;
            for (uint32_t i = 0; Number(0x0106) != 32803; i++)
            {
                if (i >= nSubs)
                    return false;
                mTIFF.Directory(mTIFF.Value(*pSubs, i), mSensorTags, nNext);
            }
            return true;
        }

        bool ReadLayout()
        {
            mnWidth = Number(0x0100);
            mnHeight = Number(0x0101);
            mnTileW = Number(0x0142);
            mnTileH = Number(0x0143);
            if (mnWidth < 16 || mnHeight < 16 || mnWidth > kMaxSide || mnHeight > kMaxSide || mnWidth * mnHeight > kMaxPixels)
                return false;
            if (mnTileW < 16 || mnTileH < 16 || mnTileW > kMaxSide || mnTileH > kMaxSide || mnTileW * mnTileH > kMaxPixels)
                return false;
            // one lossless JPEG value per pixel, no curve of its own to undo, a 2 x 2 pattern
            if (Number(0x0103) != 7 || Number(0x0115, 0, 1) != 1 || ZTIFF::Find(mSensorTags, 0xc618) || Number(0x828d, 0, 2) != 2 || Number(0x828d, 1, 2) != 2)
                return false;

            const int64_t nTop = Number(0xc68d, 0, 0);
            const int64_t nLeft = Number(0xc68d, 1, 0);
            const int64_t nBottom = Number(0xc68d, 2, mnHeight);
            const int64_t nRight = Number(0xc68d, 3, mnWidth);
            if (nTop < 0 || nLeft < 0 || nBottom > mnHeight || nRight > mnWidth || nTop >= nBottom || nLeft >= nRight)
                return false;
            const int64_t nCropX = Number(0xc61f, 0, 0);
            const int64_t nCropY = Number(0xc61f, 1, 0);
            mnCropX = nLeft + nCropX;
            mnCropY = nTop + nCropY;
            mnCropW = Number(0xc620, 0);
            mnCropH = Number(0xc620, 1);
            if (mnCropW == 0 || mnCropH == 0)       // some have 0/0 there for "not set"
            {
                mnCropW = nRight - mnCropX;
                mnCropH = nBottom - mnCropY;
            }
            if (nCropX < 0 || nCropY < 0 || mnCropW < 16 || mnCropH < 16 || mnCropX + mnCropW > nRight || mnCropY + mnCropH > nBottom)
                return false;
            mnActiveX = nLeft;
            mnActiveY = nTop;
            mnActiveW = nRight - nLeft;
            mnActiveH = nBottom - nTop;

            // The pattern starts at the active area; here it is by the pixel's place on the sensor. Each color
            // has to be there, with green on one diagonal.
            int nGreens = 0;
            for (uint32_t i = 0; i < 4; i++)
            {
                const int64_t nColor = Number(0x828e, i, -1);
                if (nColor < 0 || nColor > 2)
                    return false;
                mPattern[((i / 2 + nTop) & 1) * 2 + ((i + nLeft) & 1)] = (int)nColor;
                nGreens += nColor == 1;
            }
            const int nFirst = mPattern[0] == 1 ? 1 : 0;
            return nGreens == 2 && mPattern[nFirst] != 1 && mPattern[3 - nFirst] == 2 - mPattern[nFirst];
        }

        bool ReadColors()
        {
            const double fBlack = Real(mSensorTags, 0xc61a, 0, 0.0);
            const double fWhite = Real(mSensorTags, 0xc61d, 0, 65535.0);
            if (!(fWhite > fBlack))
                return false;
            mfBlack = (float)fBlack;
            for (int c = 0; c < 3; c++)
            {
                const double fNeutral = Real(mTags, 0xc628, c, 1.0);
                if (!(fNeutral > 0.001))
                    return false;
                mScale[c] = (float)(1.0 / ((fWhite - fBlack) * fNeutral));
            }

            // From the camera's colors to linear ProPhoto, with its white kept white. The second matrix is the
            // daylight one.
            const uint32_t nMatrix = ZTIFF::Find(mTags, 0xc622) ? 0xc622 : 0xc621;
            tMatrix camera;
            for (int i = 0; i < 9; i++)
                camera[i] = Real(mTags, nMatrix, i, i % 4 == 0 ? 1.0 : 0.0);
            camera = Multiply(camera, kSRGBToXYZ);
            for (int i = 0; i < 9; i += 3)
            {
                const double fSum = camera[i] + camera[i + 1] + camera[i + 2];
                for (int j = 0; j < 3; j++)
                    camera[i + j] /= fSum;
            }
            tMatrix color = Multiply(kSRGBToProPhoto, Inverse(camera));
            const double fExposure = pow(2.0, clamp(Real(mTags, 0xc62a, 0, 0.0), -8.0, 8.0));
            for (double& f : color)
                f *= fExposure;
            mToProPhoto = Matrix32(color);

            if (const ZTIFFEntry* pMap = ZTIFF::Find(mTags, 0xcd40))
                mGains.Read(mTIFF, *pMap);
            if (const ZTIFFEntry* pCube = ZTIFF::Find(mTags, 0xcd3f))
                mCube.Read(mTIFF, *pCube);

            mLinear.resize(kLevels);
            mSRGB.resize(kLevels);
            for (int i = 0; i < kLevels; i++)
            {
                const double f = i / (kLevels - 1.0);
                mLinear[i] = (float)pow(f, 2.2);
                mSRGB[i] = (uint8_t)((f <= 0.0031308 ? f * 12.92 : 1.055 * pow(f, 1.0 / 2.4) - 0.055) * 255.0 + 0.5);
            }
            ReadVignette();
            return true;
        }

        // How much darker the lens is toward the corners: a polynomial, in a list of corrections that is big
        // endian whatever the file is.
        void ReadVignette()
        {
            const ZTIFFEntry* pList = ZTIFF::Find(mSensorTags, 0xc74e);
            if (!pList || pList->nBytes < 4)
                return;
            const uint32_t nCount = min(mFile.U32(pList->nData, false), 64u);
            uint64_t nAt = pList->nData + 4;
            for (uint32_t i = 0; i < nCount && nAt + 16 <= pList->nData + pList->nBytes; i++)
            {
                if (mFile.U32(nAt, false) == 3)
                {
                    for (int n = 0; n < 7; n++)
                    {
                        const uint64_t nBits = mFile.BE64(nAt + 16 + n * 8);
                        memcpy(&mVignette[n], &nBits, 8);
                    }
                    return;
                }
                nAt += 16 + (uint64_t)mFile.U32(nAt + 12, false);
            }
        }

        // The tiles, to values with the black, the white, the vignette and the color of the light taken out.
        bool ReadSensor()
        {
            const ZTIFFEntry* pOffsets = ZTIFF::Find(mSensorTags, 0x0144);
            const ZTIFFEntry* pLengths = ZTIFF::Find(mSensorTags, 0x0145);
            const int64_t nAcross = (mnWidth + mnTileW - 1) / mnTileW;
            const int64_t nTiles = nAcross * ((mnHeight + mnTileH - 1) / mnTileH);
            if (!pOffsets || !pLengths || (int64_t)pOffsets->nCount != nTiles || (int64_t)pLengths->nCount != nTiles)
                return false;

            // They follow each other, so they are read in one go.
            vector<pair<uint64_t, uint64_t>> tiles((size_t)nTiles);
            uint64_t nFrom = mFile.Size();
            uint64_t nTo = 0;
            for (uint32_t i = 0; i < (uint32_t)nTiles; i++)
            {
                tiles[i] = { mTIFF.Value(*pOffsets, i), mTIFF.Value(*pLengths, i) };
                nFrom = min(nFrom, tiles[i].first);
                nTo = max(nTo, tiles[i].first + tiles[i].second);
            }
            vector<uint8_t> data;
            if (nTo <= nFrom || !mFile.Read(nFrom, data, (size_t)(nTo - nFrom)))
                return false;

            const double fCenterX = mnActiveX + mVignette[5] * mnActiveW;
            const double fCenterY = mnActiveY + mVignette[6] * mnActiveH;
            const double fFarX = max(fCenterX - mnActiveX, mnActiveX + mnActiveW - fCenterX);
            const double fFarY = max(fCenterY - mnActiveY, mnActiveY + mnActiveH - fCenterY);
            const double fOverRadius = 1.0 / (fFarX * fFarX + fFarY * fFarY);

            mSensor.resize((size_t)(mnWidth * mnHeight));
            atomic<bool> bDamaged{ false };
            const bool bDone = InParallel(nTiles, 1, [&](int64_t nTile, int64_t)
            {
                vector<uint16_t> tile((size_t)(mnTileW * mnTileH));
                const auto& [nOffset, nBytes] = tiles[(size_t)nTile];
                if (!DecodeTile(data.data() + (nOffset - nFrom), (size_t)nBytes, tile.data(), mnTileW, mnTileH))
                {
                    bDamaged = true;
                    return;
                }

                const int64_t nLeft = nTile % nAcross * mnTileW;
                const int64_t nTop = nTile / nAcross * mnTileH;
                const int64_t nRight = min(nLeft + mnTileW, mnWidth);
                for (int64_t y = nTop; y < min(nTop + mnTileH, mnHeight); y++)
                {
                    const uint16_t* pIn = tile.data() + (y - nTop) * mnTileW;
                    float* pOut = mSensor.data() + y * mnWidth;
                    const int* pPattern = mPattern + (y & 1) * 2;
                    for (int64_t x = nLeft; x < nRight; x++)
                    {
                        const float r = (float)(((x - fCenterX) * (x - fCenterX) + (y - fCenterY) * (y - fCenterY)) * fOverRadius);
                        const float fGain = 1.0f + r * ((float)mVignette[0] + r * ((float)mVignette[1] + r * ((float)mVignette[2] + r * ((float)mVignette[3] + r * (float)mVignette[4]))));
                        pOut[x] = max(0.0f, *pIn++ - mfBlack) * mScale[pPattern[x & 1]] * fGain;
                    }
                }
            });
            return bDone && !bDamaged;
        }

        // Each 2 x 2 of the pattern to one pixel.
        void BinRow(int64_t y, float* pOut, int64_t nWidth) const
        {
            for (int64_t i = 0; i < nWidth; i++, pOut += 3)
            {
                const int64_t x = mnCropX + i * 2;
                float sum[3] = {};
                for (int n = 0; n < 4; n++)
                    sum[mPattern[((y + n / 2) & 1) * 2 + ((x + n) & 1)]] += mSensor[(size_t)((y + n / 2) * mnWidth + x + n % 2)];
                pOut[0] = sum[0];
                pOut[1] = sum[1] * 0.5f;
                pOut[2] = sum[2];
            }
        }

        // The two colors each pixel didn't measure, by Malvar, He and Cutler: the mean of the nearest that did,
        // corrected by how the pixel's own color bends there.
        void InterpolateRow(int64_t y, float* pOut, int64_t nWidth) const
        {
            auto Row = [&](int64_t nRow) { return mSensor.data() + (nRow < 0 ? -nRow : nRow >= mnHeight ? 2 * mnHeight - 2 - nRow : nRow) * mnWidth; };
            const float* const rows[5] = { Row(y - 2), Row(y - 1), Row(y), Row(y + 1), Row(y + 2) };
            const int* const pPattern = mPattern + (y & 1) * 2;

            for (int64_t i = 0; i < nWidth; i++, pOut += 3)
            {
                const int64_t x = mnCropX + i;
                const int64_t l = x < 1 ? 1 : x - 1;                            // mirrored at the edges
                const int64_t l2 = x < 2 ? 2 - x : x - 2;
                const int64_t r = x + 1 < mnWidth ? x + 1 : mnWidth - 2;
                const int64_t r2 = x + 2 < mnWidth ? x + 2 : 2 * mnWidth - 4 - x;

                const float fOwn = rows[2][x];
                const float fUpDown = rows[1][x] + rows[3][x];
                const float fSides = rows[2][l] + rows[2][r];
                const float fUpDown2 = rows[0][x] + rows[4][x];
                const float fSides2 = rows[2][l2] + rows[2][r2];
                const float fCorners = rows[1][l] + rows[1][r] + rows[3][l] + rows[3][r];
                const int nColor = pPattern[x & 1];
                if (nColor == 1)
                {
                    const int nBeside = pPattern[(x + 1) & 1];
                    pOut[1] = fOwn;
                    pOut[nBeside] = (5.0f * fOwn + 4.0f * fSides - fCorners - fSides2 + 0.5f * fUpDown2) / 8.0f;
                    pOut[2 - nBeside] = (5.0f * fOwn + 4.0f * fUpDown - fCorners - fUpDown2 + 0.5f * fSides2) / 8.0f;
                }
                else
                {
                    pOut[nColor] = fOwn;
                    pOut[1] = (4.0f * fOwn + 2.0f * (fUpDown + fSides) - fUpDown2 - fSides2) / 8.0f;
                    pOut[2 - nColor] = (6.0f * fOwn + 2.0f * fCorners - 1.5f * (fUpDown2 + fSides2)) / 8.0f;
                }
            }
        }

        // The camera's linear colors to the picture's.
        void ColorRow(int64_t y, const float* pIn, uint32_t* pOut, const ZDNG::Image& image) const
        {
            const double fPerPixelX = (double)mnCropW / image.nWidth;
            const double fPerPixelY = (double)mnCropH / image.nHeight;
            const GainMap::Place row = mGains.Row((mnCropY - mnActiveY + (y + 0.5) * fPerPixelY) / mnActiveH);

            for (int64_t x = 0; x < image.nWidth; x++, pIn += 3)
            {
                // Past white the three no longer say what color it was, so all end there.
                const float camera[3] = { Within(pIn[0], 1.0f), Within(pIn[1], 1.0f), Within(pIn[2], 1.0f) };
                float color[3];
                mToProPhoto.Apply(camera, color);
                for (float& f : color)
                    f = max(f, 0.0f);

                if (mGains.nPoints != 0)
                    mGains.Apply(color, row, mGains.Col((mnCropX - mnActiveX + (x + 0.5) * fPerPixelX) / mnActiveW));
                if (mCube.nSide != 0)
                {
                    mCube.Apply(color);
                    for (float& f : color)
                        f = mLinear[Level(f)];
                }

                float srgb[3];
                mToSRGB.Apply(color, srgb);
                pOut[x] = 0xff000000 | ((uint32_t)mSRGB[Level(srgb[0])] << 16) | ((uint32_t)mSRGB[Level(srgb[1])] << 8) | mSRGB[Level(srgb[2])];
            }
        }

        ZByteReader         mFile;
        ZTIFF               mTIFF;
        vector<ZTIFFEntry>  mTags;                  // of the first directory
        vector<ZTIFFEntry>  mSensorTags;

        int64_t             mnWidth = 0;            // of the sensor's picture; the rest is in its pixels
        int64_t             mnHeight = 0;
        int64_t             mnTileW = 0;
        int64_t             mnTileH = 0;
        int64_t             mnActiveX = 0;
        int64_t             mnActiveY = 0;
        int64_t             mnActiveW = 0;
        int64_t             mnActiveH = 0;
        int64_t             mnCropX = 0;            // what is to be shown of it
        int64_t             mnCropY = 0;
        int64_t             mnCropW = 0;
        int64_t             mnCropH = 0;
        int                 mPattern[4] = {};       // 0 red, 1 green, 2 blue, by odd row and column

        float               mfBlack = 0.0f;
        float               mScale[3] = {};
        double              mVignette[7] = {};      // five factors and the center
        Matrix32            mToProPhoto{ tMatrix{} };
        Matrix32            mToSRGB{ Inverse(kSRGBToProPhoto) };
        GainMap             mGains;
        ColorCube           mCube;
        vector<float>       mLinear;                // by the value at gamma 2.2
        vector<uint8_t>     mSRGB;                  // by the linear value
        vector<float>       mSensor;
    };
}

bool ZDNG::Develop(const std::string& sFilename, Image& image, int64_t nFitWidth, int64_t nFitHeight)
{
    return Developer(filesystem::path(sFilename)).Develop(image, nFitWidth, nFitHeight);
}
