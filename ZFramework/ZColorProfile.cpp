#include "ZColorProfile.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>
#include <vector>
#include "zhelpers/SIMD.h"

using namespace std;

namespace
{
    // Entries in the linear -> sRGB 8-bit table. sRGB is steepest at black (slope 12.92), which is what
    // sets the count.
    const int64_t kEncodeSize = 16384;

    // XYZ (D50, the ICC connection space) to linear sRGB.
    const double kXYZToSRGB[3][3] =
    {
        {  3.1338561, -1.6168667, -0.4906146 },
        { -0.9787684,  1.9161415,  0.0334540 },
        {  0.0719453, -0.2289914,  1.4052427 }
    };

    uint32_t BE32(const uint8_t* p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3]; }
    uint32_t BE16(const uint8_t* p) { return ((uint32_t)p[0] << 8) | (uint32_t)p[1]; }
    double   S15Fixed16(const uint8_t* p) { return (double)(int32_t)BE32(p) / 65536.0; }

    constexpr uint32_t Sig(const char s[5]) { return ((uint32_t)s[0] << 24) | ((uint32_t)s[1] << 16) | ((uint32_t)s[2] << 8) | (uint32_t)s[3]; }

    const size_t kHeaderSize = 128;

    double SRGBDecode(double fEncoded)
    {
        if (fEncoded <= 0.04045)
            return fEncoded / 12.92;
        return pow((fEncoded + 0.055) / 1.055, 2.4);
    }

    bool Invert(const double m[3][3], double out[3][3])
    {
        const double fDet = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1])
                          - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
                          + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
        if (fabs(fDet) < 1e-6)
            return false;

        for (int i = 0; i < 3; i++)
        {
            for (int j = 0; j < 3; j++)
            {
                const int r0 = (j + 1) % 3, r1 = (j + 2) % 3;
                const int c0 = (i + 1) % 3, c1 = (i + 2) % 3;
                out[i][j] = (m[r0][c0] * m[r1][c1] - m[r0][c1] * m[r1][c0]) / fDet;
            }
        }
        return true;
    }

    double SRGBEncode(double fLinear)
    {
        if (fLinear <= 0.0031308)
            return 12.92 * fLinear;
        return 1.055 * pow(fLinear, 1.0 / 2.4) - 0.055;
    }

    const uint8_t* SRGBEncodeTable()
    {
        static const vector<uint8_t> table = []
        {
            vector<uint8_t> t(kEncodeSize);
            for (int64_t i = 0; i < kEncodeSize; i++)
                t[i] = (uint8_t)(SRGBEncode((double)i / (double)(kEncodeSize - 1)) * 255.0 + 0.5);
            return t;
        }();
        return table.data();
    }

    // A tag's bytes, bounds-checked against the profile.
    bool FindTag(const uint8_t* pData, size_t nSize, uint32_t nSig, const uint8_t*& pTag, size_t& nTagSize)
    {
        const uint64_t nCount = BE32(pData + kHeaderSize);
        if (kHeaderSize + 4 + nCount * 12 > nSize)
            return false;

        for (uint64_t i = 0; i < nCount; i++)
        {
            const uint8_t* pEntry = pData + kHeaderSize + 4 + i * 12;
            if (BE32(pEntry) != nSig)
                continue;

            const uint64_t nOffset = BE32(pEntry + 4);
            const uint64_t nLength = BE32(pEntry + 8);
            if (nLength < 8 || nOffset + nLength > nSize)
                return false;

            pTag = pData + nOffset;
            nTagSize = (size_t)nLength;
            return true;
        }
        return false;
    }

    bool ReadXYZ(const uint8_t* pData, size_t nSize, uint32_t nSig, double xyz[3])
    {
        const uint8_t* pTag = nullptr;
        size_t nTagSize = 0;
        if (!FindTag(pData, nSize, nSig, pTag, nTagSize) || nTagSize < 20 || BE32(pTag) != Sig("XYZ "))
            return false;

        for (int i = 0; i < 3; i++)
            xyz[i] = S15Fixed16(pTag + 8 + i * 4);
        return true;
    }

    // A tone curve evaluated at each of the 256 encoded values: encoded 0..1 in, linear 0..1 out.
    bool ReadCurve(const uint8_t* pData, size_t nSize, uint32_t nSig, double linear[256])
    {
        const uint8_t* pTag = nullptr;
        size_t nTagSize = 0;
        if (!FindTag(pData, nSize, nSig, pTag, nTagSize) || nTagSize < 12)
            return false;

        const uint32_t nType = BE32(pTag);
        if (nType == Sig("curv"))
        {
            // No entries is the identity, one is a plain gamma, more is a sampled curve.
            const uint64_t nEntries = BE32(pTag + 8);
            if (12 + nEntries * 2 > nTagSize)
                return false;

            for (int i = 0; i < 256; i++)
            {
                const double fX = (double)i / 255.0;
                if (nEntries == 0)
                    linear[i] = fX;
                else if (nEntries == 1)
                    linear[i] = pow(fX, (double)BE16(pTag + 12) / 256.0);
                else
                {
                    const double fPos = fX * (double)(nEntries - 1);
                    const uint64_t n0 = (uint64_t)fPos;
                    const uint64_t n1 = min(n0 + 1, nEntries - 1);
                    const double fFrac = fPos - (double)n0;
                    const double f0 = (double)BE16(pTag + 12 + n0 * 2) / 65535.0;
                    const double f1 = (double)BE16(pTag + 12 + n1 * 2) / 65535.0;
                    linear[i] = f0 + (f1 - f0) * fFrac;
                }
            }
        }
        else if (nType == Sig("para"))
        {
            // Five parametric forms, each a power segment with an optional linear toe:
            //   0: X^g
            //   1: (aX+b)^g          for X >= -b/a, else 0
            //   2: (aX+b)^g + c      for X >= -b/a, else c
            //   3: (aX+b)^g          for X >= d,    else cX
            //   4: (aX+b)^g + e      for X >= d,    else cX + f
            static const int kParamCount[5] = { 1, 3, 4, 5, 7 };
            const uint32_t nForm = BE16(pTag + 8);
            if (nForm > 4 || 12 + (size_t)kParamCount[nForm] * 4 > nTagSize)
                return false;

            double p[7] = { 1.0, 1.0, 0.0, 0.0, 0.0, 0.0, 0.0 };       // g a b c d e f
            for (int i = 0; i < kParamCount[nForm]; i++)
                p[i] = S15Fixed16(pTag + 12 + i * 4);

            const double g = p[0];
            const double a = p[1];
            const double b = p[2];
            const double c = p[3];

            // the same thing for all five: a power segment above fBreak, a line below it
            const double fBreak = (nForm >= 3) ? p[4] : ((a != 0.0) ? -b / a : 0.0);
            const double fPowerOffset = (nForm == 2) ? c : p[5];
            const double fToeSlope = (nForm >= 3) ? c : 0.0;
            const double fToeOffset = (nForm == 2) ? c : p[6];

            for (int i = 0; i < 256; i++)
            {
                const double fX = (double)i / 255.0;
                if (nForm == 0 || fX >= fBreak)
                    linear[i] = pow(max(a * fX + b, 0.0), g) + fPowerOffset;
                else
                    linear[i] = fToeSlope * fX + fToeOffset;
            }
        }
        else
            return false;

        for (int i = 0; i < 256; i++)
            linear[i] = min(max(linear[i], 0.0), 1.0);
        return true;
    }

    // 'desc' is plain ASCII in a v2 profile and UTF-16BE ('mluc') in a v4 one.
    string ReadDescription(const uint8_t* pData, size_t nSize)
    {
        const uint8_t* pTag = nullptr;
        size_t nTagSize = 0;
        if (!FindTag(pData, nSize, Sig("desc"), pTag, nTagSize) || nTagSize < 12)
            return "";

        string sDescription;
        if (BE32(pTag) == Sig("desc"))
        {
            const uint64_t nChars = BE32(pTag + 8);
            if (12 + nChars > nTagSize)
                return "";
            sDescription.assign((const char*)pTag + 12, (size_t)nChars);
        }
        else if (BE32(pTag) == Sig("mluc") && nTagSize >= 28 && BE32(pTag + 8) > 0)
        {
            // first record: language, country, byte length, offset from the start of the tag
            const uint64_t nBytes = BE32(pTag + 20);
            const uint64_t nOffset = BE32(pTag + 24);
            if (nOffset + nBytes > nTagSize)
                return "";
            for (uint64_t i = 0; i + 1 < nBytes; i += 2)
            {
                const uint32_t nChar = BE16(pTag + nOffset + i);
                sDescription += (nChar < 128) ? (char)nChar : '?';
            }
        }

        return sDescription.substr(0, sDescription.find('\0'));
    }
}

// The primaries, already adapted to D50, as [R,G,B][X,Y,Z], and the tone curves of an RGB profile.
static bool ReadMatrixProfile(const uint8_t* pData, size_t nSize, double primary[3][3], double linear[3][256])
{
    if (!pData || nSize < kHeaderSize + 4)
        return false;

    // header: 'acsp' signature, RGB data, XYZ connection space
    if (BE32(pData + 36) != Sig("acsp") || BE32(pData + 16) != Sig("RGB ") || BE32(pData + 20) != Sig("XYZ "))
        return false;

    static const char* kXYZTags[3] = { "rXYZ", "gXYZ", "bXYZ" };
    static const char* kTRCTags[3] = { "rTRC", "gTRC", "bTRC" };
    for (int c = 0; c < 3; c++)
    {
        if (!ReadXYZ(pData, nSize, Sig(kXYZTags[c]), primary[c]) || !ReadCurve(pData, nSize, Sig(kTRCTags[c]), linear[c]))
            return false;
    }
    return true;
}

ZColorProfile::ZColorProfile()
{
    memset(mFromChannel, 0, sizeof(mFromChannel));
    mbSRGB = false;
}

bool ZColorProfile::Parse(const uint8_t* pData, size_t nSize)
{
    double primary[3][3];
    double linear[3][256];
    if (!ReadMatrixProfile(pData, nSize, primary, linear))
        return false;

    // toSRGB[out][in]: linear source RGB to linear sRGB
    double toSRGB[3][3];
    for (int nOut = 0; nOut < 3; nOut++)
    {
        for (int nIn = 0; nIn < 3; nIn++)
            toSRGB[nOut][nIn] = kXYZToSRGB[nOut][0] * primary[nIn][0] + kXYZToSRGB[nOut][1] * primary[nIn][1] + kXYZToSRGB[nOut][2] * primary[nIn][2];
    }

    const double fScale = (double)(kEncodeSize - 1);
    for (int c = 0; c < 3; c++)
    {
        for (int i = 0; i < 256; i++)
        {
            mFromChannel[c][i][0] = (float)(toSRGB[2][c] * linear[c][i] * fScale);   // blue
            mFromChannel[c][i][1] = (float)(toSRGB[1][c] * linear[c][i] * fScale);   // green
            mFromChannel[c][i][2] = (float)(toSRGB[0][c] * linear[c][i] * fScale);   // red
            mFromChannel[c][i][3] = 0.0f;
        }
    }

    // sRGB under any name: the same primaries, and a curve that lands every value within a code
    // of where it started.
    mbSRGB = true;
    for (int nOut = 0; nOut < 3; nOut++)
    {
        for (int nIn = 0; nIn < 3; nIn++)
        {
            if (fabs(toSRGB[nOut][nIn] - ((nOut == nIn) ? 1.0 : 0.0)) > 0.005)
                mbSRGB = false;
        }
    }
    for (int c = 0; c < 3 && mbSRGB; c++)
    {
        for (int i = 0; i < 256; i++)
        {
            if (fabs(SRGBEncode(linear[c][i]) * 255.0 - (double)i) > 1.0)
            {
                mbSRGB = false;
                break;
            }
        }
    }

    msDescription = ReadDescription(pData, nSize);
    return true;
}

void ZColorProfile::ConvertToSRGB(uint32_t* pPixels, int64_t nCount) const
{
    const uint8_t* pEncode = SRGBEncodeTable();
    const __m128 zero = _mm_setzero_ps();
    const __m128 maxIndex = _mm_set1_ps((float)(kEncodeSize - 1));

    for (uint32_t* pPixel = pPixels; pPixel < pPixels + nCount; pPixel++)
    {
        const uint32_t nCol = *pPixel;

        __m128 sum = _mm_add_ps(_mm_loadu_ps(mFromChannel[0][(nCol >> 16) & 0xff]), _mm_loadu_ps(mFromChannel[1][(nCol >> 8) & 0xff]));
        sum = _mm_add_ps(sum, _mm_loadu_ps(mFromChannel[2][nCol & 0xff]));
        sum = _mm_min_ps(_mm_max_ps(sum, zero), maxIndex);

        const __m128i index = _mm_cvtps_epi32(sum);       // rounds to nearest
        const uint32_t b = pEncode[_mm_cvtsi128_si32(index)];
        const uint32_t g = pEncode[_mm_extract_epi32(index, 1)];
        const uint32_t r = pEncode[_mm_extract_epi32(index, 2)];

        *pPixel = (nCol & 0xff000000) | (r << 16) | (g << 8) | b;
    }
}

bool ZMonitorProfile::Init(const uint8_t* pData, size_t nSize)
{
    ZColorProfile profile;
    double primary[3][3];
    double linear[3][256];
    if (!profile.Parse(pData, nSize) || !ReadMatrixProfile(pData, nSize, primary, linear))
        return false;
    msDescription = profile.msDescription;
    mbSRGB = profile.IsSRGB();

    double toXYZ[3][3];         // linear sRGB
    double monitorXYZ[3][3];    // the monitor's own linear light, [X,Y,Z][R,G,B]
    double fromXYZ[3][3];
    for (int i = 0; i < 3; i++)
    {
        for (int j = 0; j < 3; j++)
            monitorXYZ[i][j] = primary[j][i];
    }
    if (!Invert(kXYZToSRGB, toXYZ) || !Invert(monitorXYZ, fromXYZ))
        return false;

    double toMonitor[3][3];
    for (int i = 0; i < 3; i++)
    {
        double fSum = 0.0;
        for (int j = 0; j < 3; j++)
        {
            toMonitor[i][j] = fromXYZ[i][0] * toXYZ[0][j] + fromXYZ[i][1] * toXYZ[1][j] + fromXYZ[i][2] * toXYZ[2][j];
            fSum += toMonitor[i][j];
        }

        // White is the monitor's white. A profile whose primaries don't add up to that isn't one to use.
        if (fSum < 0.8 || fSum > 1.25)
            return false;
        for (int j = 0; j < 3; j++)
            toMonitor[i][j] /= fSum;
    }

    const double fScale = (double)(kEncodeSize - 1);
    for (int c = 0; c < 3; c++)
    {
        for (int i = 0; i < 256; i++)
        {
            const double fLinear = SRGBDecode((double)i / 255.0) * fScale;
            for (int nOut = 0; nOut < 3; nOut++)
                mFromChannel[c][i][nOut] = (float)(toMonitor[2 - nOut][c] * fLinear);
            mFromChannel[c][i][3] = 0.0f;
        }
    }

    // Each tone curve turned around: for every amount of light, the value that comes nearest to it.
    mEncode.resize((size_t)kEncodeSize * 3);
    for (int nOut = 0; nOut < 3; nOut++)
    {
        const double* pCurve = linear[2 - nOut];
        const double fMost = *max_element(pCurve, pCurve + 256);
        if (fMost <= 0.0)
            return false;

        int n = 0;
        for (int64_t i = 0; i < kEncodeSize; i++)
        {
            const double fLight = (double)i / fScale * fMost;
            while (n < 255 && pCurve[n + 1] < fLight)
                n++;
            const bool bNext = n < 255 && fLight > pCurve[n] && (fLight - pCurve[n]) > (pCurve[n + 1] - fLight);
            mEncode[(size_t)(nOut * kEncodeSize + i)] = (uint8_t)(n + (bNext ? 1 : 0));
        }
    }
    return true;
}

void ZMonitorProfile::ConvertRow(uint32_t* pPixels, int64_t nCount) const
{
    const uint8_t* pBlue = mEncode.data();
    const uint8_t* pGreen = pBlue + kEncodeSize;
    const uint8_t* pRed = pGreen + kEncodeSize;
    const __m128 zero = _mm_setzero_ps();
    const __m128 maxIndex = _mm_set1_ps((float)(kEncodeSize - 1));

    // Most of a window is runs of one color.
    uint32_t nLast = 0xff000000;
    uint32_t nLastOut = 0;
    bool bHaveLast = false;
    for (uint32_t* pPixel = pPixels; pPixel < pPixels + nCount; pPixel++)
    {
        const uint32_t nCol = *pPixel;
        if (!bHaveLast || ((nCol ^ nLast) & 0x00ffffff) != 0)
        {
            __m128 sum = _mm_add_ps(_mm_loadu_ps(mFromChannel[0][(nCol >> 16) & 0xff]), _mm_loadu_ps(mFromChannel[1][(nCol >> 8) & 0xff]));
            sum = _mm_add_ps(sum, _mm_loadu_ps(mFromChannel[2][nCol & 0xff]));
            sum = _mm_min_ps(_mm_max_ps(sum, zero), maxIndex);

            const __m128i index = _mm_cvtps_epi32(sum);
            nLastOut = ((uint32_t)pRed[_mm_extract_epi32(index, 2)] << 16) | ((uint32_t)pGreen[_mm_extract_epi32(index, 1)] << 8) | pBlue[_mm_cvtsi128_si32(index)];
            nLast = nCol;
            bHaveLast = true;
        }
        *pPixel = (nCol & 0xff000000) | nLastOut;
    }
}

void ZMonitorProfile::Convert(uint32_t* pPixels, int64_t nWidth, int64_t nHeight, int64_t nStride) const
{
    auto Rows = [&](int64_t nFrom, int64_t nTo)
    {
        for (int64_t y = nFrom; y < nTo; y++)
            ConvertRow((uint32_t*)((uint8_t*)pPixels + y * nStride), nWidth);
    };

    // A thread costs about what half a megapixel does.
    const int64_t nMost = clamp<int64_t>((int64_t)thread::hardware_concurrency() / 2, 1, 8);
    const int64_t nThreads = clamp<int64_t>(nWidth * nHeight / (256 * 1024), 1, nMost);
    vector<thread> threads;
    for (int64_t i = 1; i < nThreads; i++)
        threads.emplace_back(Rows, nHeight * i / nThreads, nHeight * (i + 1) / nThreads);
    Rows(0, nHeight / nThreads);
    for (thread& t : threads)
        t.join();
}
