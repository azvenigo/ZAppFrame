#include "ZPSD.h"
#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstring>
#include "ZByteReader.h"
#include "stb_image.h"

using namespace std;

namespace
{
    const int64_t kMaxSide = 30000;     // the format's own limit
    const int kMaxLayers = 8192;
    const int kMaxDepth = 32;           // groups in groups
    const uint32_t kSignature = ZBoxType("8BIM");

    struct Rect
    {
        int64_t l = 0, t = 0, r = 0, b = 0;

        bool Empty() const { return r <= l || b <= t; }
        int64_t W() const { return r - l; }
        int64_t H() const { return b - t; }
        Rect Within(const Rect& o) const { return { max(l, o.l), max(t, o.t), min(r, o.r), min(b, o.b) }; }
    };

    struct Channel
    {
        int         nID = 0;            // 0.. the colors, -1 transparency, -2 the mask
        uint64_t    nAt = 0;
        uint64_t    nBytes = 0;
    };

    struct Layer
    {
        enum eKind { kPixels, kGroup, kGroupEnd };

        Rect            area;
        vector<Channel> channels;
        uint32_t        nBlend = 0;
        int             nOpacity = 255;     // with the fill opacity
        bool            bClipped = false;   // to the layer under it
        bool            bHidden = false;
        eKind           kind = kPixels;
        bool            bMask = false;
        Rect            maskArea;
        uint8_t         nMaskOutside = 0;
        uint64_t        nLevels = 0;        // where a Levels layer's settings are
        vector<Layer>   children;           // of a group, bottom first
    };

    struct Header
    {
        int64_t     nWidth = 0;
        int64_t     nHeight = 0;
        int         nDepth = 0;
        int         nMode = 0;
        uint64_t    nResources = 0;     // what each section holds, past its length
        uint64_t    nResourcesEnd = 0;
        uint64_t    nLayers = 0;
        uint64_t    nLayersEnd = 0;
    };

    bool ReadHeader(ZByteReader& file, Header& h)
    {
        if (file.U32(0, false) != ZBoxType("8BPS") || file.U16(4, false) != 1)
            return false;
        h.nHeight = file.U32(14, false);
        h.nWidth = file.U32(18, false);
        h.nDepth = (int)file.U16(22, false);
        h.nMode = (int)file.U16(24, false);
        h.nResources = 26 + 4 + (uint64_t)file.U32(26, false) + 4;
        h.nResourcesEnd = h.nResources + file.U32(h.nResources - 4, false);
        h.nLayers = h.nResourcesEnd + 4;
        h.nLayersEnd = h.nLayers + file.U32(h.nResourcesEnd, false);
        return h.nWidth > 0 && h.nHeight > 0 && h.nWidth <= kMaxSide && h.nHeight <= kMaxSide && h.nLayersEnd <= file.Size();
    }

    bool FindResource(ZByteReader& file, const Header& h, uint32_t nWanted, uint64_t& nAt, uint32_t& nBytes)
    {
        uint64_t n = h.nResources;
        for (int i = 0; i < 1000 && n + 12 <= h.nResourcesEnd && file.U32(n, false) == kSignature; i++)
        {
            const uint32_t nID = file.U16(n + 4, false);
            const uint32_t nName = file.U16(n + 6, false) >> 8;
            n += 6 + ((nName + 2) & ~1u);       // with its length byte, padded to even
            nBytes = file.U32(n, false);
            nAt = n + 4;
            if (nID == nWanted)
                return nBytes <= h.nResourcesEnd - min(nAt, h.nResourcesEnd);
            n = nAt + nBytes + (nBytes & 1);
        }
        return false;
    }

    bool HasComposite(ZByteReader& file, const Header& h)
    {
        uint64_t nAt = 0;
        uint32_t nBytes = 0;
        return !FindResource(file, h, 1057, nAt, nBytes) || nBytes < 5 || (file.U16(nAt + 4, false) >> 8) != 0;
    }

    Rect ReadRect(ZByteReader& file, uint64_t n)
    {
        return { (int32_t)file.U32(n + 4, false), (int32_t)file.U32(n, false), (int32_t)file.U32(n + 12, false), (int32_t)file.U32(n + 8, false) };
    }

    // The layers as the file lists them, bottom first.
    bool ReadLayers(ZByteReader& file, const Header& h, vector<Layer>& layers)
    {
        if (h.nLayersEnd < h.nLayers + 8)
            return false;

        // With 16 bits the list is in a block of its own, after the one that is empty.
        uint64_t n = h.nLayers + 4;
        uint64_t nEnd = n + file.U32(h.nLayers, false);
        if (nEnd == n)
        {
            n += 4 + (uint64_t)file.U32(n, false);      // the global mask
            for (int i = 0; i < 1000 && n + 12 <= h.nLayersEnd && nEnd < n; i++)
            {
                const uint32_t nBytes = file.U32(n + 8, false);
                if (file.U32(n + 4, false) == ZBoxType("Lr16"))
                    nEnd = n + 12 + nBytes;
                n += 12 + (nEnd > n ? 0 : (((uint64_t)nBytes + 3) & ~3ull));
            }
        }
        if (nEnd <= n || nEnd > h.nLayersEnd)
            return false;

        const int nCount = abs((int)(int16_t)file.U16(n, false));
        n += 2;
        if (nCount == 0 || nCount > kMaxLayers)
            return false;

        for (int i = 0; i < nCount; i++)
        {
            Layer layer;
            layer.area = ReadRect(file, n);
            const uint32_t nChannels = file.U16(n + 16, false);
            n += 18;
            if (nChannels > 64 || n + nChannels * 6 + 16 > nEnd)
                return false;
            for (uint32_t c = 0; c < nChannels; c++, n += 6)
                layer.channels.push_back({ (int16_t)file.U16(n, false), 0, file.U32(n + 2, false) });

            if (file.U32(n, false) != kSignature)
                return false;
            layer.nBlend = file.U32(n + 4, false);
            layer.nOpacity = (int)(file.U16(n + 8, false) >> 8);
            layer.bClipped = (file.U16(n + 8, false) & 0xff) != 0;
            layer.bHidden = (file.U16(n + 10, false) & 0x0200) != 0;
            const uint64_t nExtra = n + 16;
            const uint64_t nNext = nExtra + file.U32(n + 12, false);
            if (nNext > nEnd)
                return false;

            const uint32_t nMask = file.U32(nExtra, false);
            if (nMask >= 18)
            {
                layer.maskArea = ReadRect(file, nExtra + 4);
                layer.nMaskOutside = (uint8_t)(file.U16(nExtra + 20, false) >> 8);
                layer.bMask = (file.U16(nExtra + 20, false) & 0x02) == 0;       // else it is turned off
            }

            n = nExtra + 4 + nMask;
            n += 4 + (uint64_t)file.U32(n, false);                              // blending ranges
            n += ((file.U16(n, false) >> 8) + 4) & ~3u;                         // the name
            while (n + 12 <= nNext)
            {
                const uint32_t nKey = file.U32(n + 4, false);
                const uint32_t nBytes = file.U32(n + 8, false);
                if (nKey == ZBoxType("lsct") || nKey == ZBoxType("lsdk"))
                {
                    const uint32_t nType = file.U32(n + 12, false);
                    layer.kind = (nType == 1 || nType == 2) ? Layer::kGroup : nType == 3 ? Layer::kGroupEnd : Layer::kPixels;
                    if (nBytes >= 12 && layer.kind == Layer::kGroup)
                        layer.nBlend = file.U32(n + 20, false);
                }
                else if (nKey == ZBoxType("levl") && nBytes >= 292)
                {
                    layer.nLevels = n + 12;
                }
                else if (nKey == ZBoxType("iOpa"))
                {
                    layer.nOpacity = layer.nOpacity * (int)(file.U16(n + 12, false) >> 8) / 255;
                }
                n += 12 + (uint64_t)nBytes;
            }
            n = nNext;
            layers.push_back(std::move(layer));
        }

        for (Layer& layer : layers)
        {
            for (Channel& channel : layer.channels)
            {
                channel.nAt = n;
                n += channel.nBytes;
            }
        }
        return n <= nEnd;
    }

    // Groups with their layers inside. A group's own entry comes after them, and a divider before.
    vector<Layer> Nest(vector<Layer>& layers)
    {
        vector<vector<Layer>> open(1);
        for (Layer& layer : layers)
        {
            if (layer.kind == Layer::kGroupEnd)
            {
                open.emplace_back();
            }
            else
            {
                if (layer.kind == Layer::kGroup && open.size() > 1)
                {
                    layer.children = std::move(open.back());
                    open.pop_back();
                }
                open.back().push_back(std::move(layer));
            }
        }
        while (open.size() > 1)     // never closed
        {
            vector<Layer> inner(std::move(open.back()));
            open.pop_back();
            for (Layer& layer : inner)
                open.back().push_back(std::move(layer));
        }
        return std::move(open.front());
    }

    const Channel* FindChannel(const Layer& layer, int nID)
    {
        for (const Channel& channel : layer.channels)
        {
            if (channel.nID == nID && channel.nBytes > 2)
                return &channel;
        }
        return nullptr;
    }

    bool Drawable(const Layer& layer) { return layer.kind == Layer::kPixels && !layer.area.Empty() && FindChannel(layer, 0); }

    bool AnyDrawn(const vector<Layer>& layers, int nDepth = 0)
    {
        return nDepth < kMaxDepth && any_of(layers.begin(), layers.end(), [&](const Layer& layer)
        {
            return !layer.bHidden && layer.nOpacity > 0 && (Drawable(layer) || AnyDrawn(layer.children, nDepth + 1));
        });
    }

    bool ReadTree(ZByteReader& file, Header& h, vector<Layer>& tree)
    {
        if ((h.nMode != 3 && h.nMode != 1) || (h.nDepth != 8 && h.nDepth != 16))
            return false;
        vector<Layer> layers;
        if (!ReadLayers(file, h, layers))
            return false;
        tree = Nest(layers);
        return AnyDrawn(tree);
    }

    // One channel of an area, 8 bits a pixel. False if the file doesn't hold it as it should.
    bool ReadChannel(ZByteReader& file, const Channel& channel, const Rect& area, int nDepth, vector<uint8_t>& out)
    {
        if (area.W() > kMaxSide * 10 || area.H() > kMaxSide * 10 || area.W() * area.H() > INT_MAX / 2)
            return false;

        vector<uint8_t> data;
        if (channel.nBytes < 2 || channel.nBytes > INT_MAX || !file.Read(channel.nAt, data, (size_t)channel.nBytes))
            return false;

        const int nPacking = (data[0] << 8) | data[1];
        const uint8_t* pSrc = data.data() + 2;
        const size_t nSrc = data.size() - 2;
        const size_t nRows = (size_t)area.H();
        const size_t nRow = (size_t)area.W() * (nDepth / 8);
        vector<uint8_t> plain;

        if (nPacking == 0)
        {
            if (nSrc < nRow * nRows)
                return false;
            plain.assign(pSrc, pSrc + nRow * nRows);
        }
        else if (nPacking == 1)
        {
            // how long each packed row is, then the rows
            if (nSrc < nRows * 2)
                return false;
            plain.resize(nRow * nRows);
            size_t nAt = nRows * 2;
            for (size_t y = 0; y < nRows; y++)
            {
                const size_t nLength = (size_t)((pSrc[y * 2] << 8) | pSrc[y * 2 + 1]);
                if (nLength > nSrc - nAt)
                    return false;
                const uint8_t* p = pSrc + nAt;
                const uint8_t* const pEnd = p + nLength;
                nAt += nLength;

                uint8_t* pOut = plain.data() + y * nRow;
                uint8_t* const pOutEnd = pOut + nRow;
                while (p < pEnd && pOut < pOutEnd)
                {
                    const int n = (int8_t)*p++;
                    if (n >= 0)
                    {
                        const size_t nCopy = min({ (size_t)n + 1, (size_t)(pEnd - p), (size_t)(pOutEnd - pOut) });
                        memcpy(pOut, p, nCopy);
                        p += nCopy;
                        pOut += nCopy;
                    }
                    else if (n != -128 && p < pEnd)
                    {
                        const size_t nFill = min((size_t)(1 - n), (size_t)(pOutEnd - pOut));
                        memset(pOut, *p++, nFill);
                        pOut += nFill;
                    }
                }
            }
        }
        else if (nPacking == 2 || nPacking == 3)
        {
            plain.resize(nRow * nRows);
            if (stbi_zlib_decode_buffer((char*)plain.data(), (int)plain.size(), (const char*)pSrc, (int)nSrc) != (int)plain.size())
                return false;
            for (size_t y = 0; nPacking == 3 && y < nRows; y++)     // each value as the difference from the one before
            {
                uint8_t* p = plain.data() + y * nRow;
                if (nDepth == 8)
                {
                    for (size_t x = 1; x < nRow; x++)
                        p[x] = (uint8_t)(p[x] + p[x - 1]);
                }
                else
                {
                    for (size_t x = 2; x + 1 < nRow; x += 2)
                    {
                        const int n = ((p[x] << 8) | p[x + 1]) + ((p[x - 2] << 8) | p[x - 1]);
                        p[x] = (uint8_t)(n >> 8);
                        p[x + 1] = (uint8_t)n;
                    }
                }
            }
        }
        else
        {
            return false;
        }

        if (nDepth == 16)
        {
            const size_t nPixels = plain.size() / 2;
            for (size_t i = 0; i < nPixels; i++)
                plain[i] = plain[i * 2];
            plain.resize(nPixels);
        }
        out = std::move(plain);
        return true;
    }

    struct Canvas
    {
        Rect                area;       // of the picture
        vector<uint32_t>    pixels;     // ARGB, not premultiplied

        void Set(const Rect& r)
        {
            area = r;
            pixels.assign(r.Empty() ? 0 : (size_t)(r.W() * r.H()), 0);
        }
        uint32_t* Row(int64_t y) { return pixels.data() + (y - area.t) * area.W(); }
    };

    inline int Div255(int n) { return (n + 128 + ((n + 128) >> 8)) >> 8; }

    // What a blend mode makes of one color over another, 0 to 1.
    float BlendOne(uint32_t nMode, float b, float s)
    {
        auto Burn = [](float b, float s) { return b >= 1.f ? 1.f : s <= 0.f ? 0.f : 1.f - min(1.f, (1.f - b) / s); };
        auto Dodge = [](float b, float s) { return b <= 0.f ? 0.f : s >= 1.f ? 1.f : min(1.f, b / (1.f - s)); };
        auto HardLight = [](float b, float s) { return s <= .5f ? 2.f * b * s : 1.f - 2.f * (1.f - b) * (1.f - s); };
        auto VividLight = [&](float b, float s) { return s <= .5f ? Burn(b, 2.f * s) : Dodge(b, 2.f * s - 1.f); };

        switch (nMode)
        {
        case ZBoxType("mul "): return b * s;
        case ZBoxType("scrn"): return b + s - b * s;
        case ZBoxType("over"): return HardLight(s, b);
        case ZBoxType("hLit"): return HardLight(b, s);
        case ZBoxType("sLit"): return s <= .5f ? b - (1.f - 2.f * s) * b * (1.f - b) : b + (2.f * s - 1.f) * (sqrt(b) - b);
        case ZBoxType("vLit"): return VividLight(b, s);
        case ZBoxType("lLit"): return clamp(b + 2.f * s - 1.f, 0.f, 1.f);
        case ZBoxType("pLit"): return s <= .5f ? min(b, 2.f * s) : max(b, 2.f * s - 1.f);
        case ZBoxType("hMix"): return VividLight(b, s) < .5f ? 0.f : 1.f;
        case ZBoxType("dark"): return min(b, s);
        case ZBoxType("lite"): return max(b, s);
        case ZBoxType("diff"): return fabs(b - s);
        case ZBoxType("smud"): return b + s - 2.f * b * s;
        case ZBoxType("lddg"): return min(1.f, b + s);
        case ZBoxType("lbrn"): return max(0.f, b + s - 1.f);
        case ZBoxType("div "): return Dodge(b, s);
        case ZBoxType("idiv"): return Burn(b, s);
        case ZBoxType("fsub"): return max(0.f, b - s);
        case ZBoxType("fdiv"): return s <= 0.f ? (b <= 0.f ? 0.f : 1.f) : min(1.f, b / s);
        default:               return s;
        }
    }

    bool MixesColors(uint32_t nMode)
    {
        return nMode == ZBoxType("hue ") || nMode == ZBoxType("sat ") || nMode == ZBoxType("colr") || nMode == ZBoxType("lum ") ||
               nMode == ZBoxType("dkCl") || nMode == ZBoxType("lgCl");
    }

    typedef array<float, 3> tColor;

    float Lum(const tColor& c) { return .3f * c[0] + .59f * c[1] + .11f * c[2]; }
    float Sat(const tColor& c) { return max({ c[0], c[1], c[2] }) - min({ c[0], c[1], c[2] }); }

    tColor WithLum(tColor c, float fLum)
    {
        const float fAdd = fLum - Lum(c);
        for (float& f : c)
            f += fAdd;
        const float fLow = min({ c[0], c[1], c[2] });
        const float fHigh = max({ c[0], c[1], c[2] });
        for (float& f : c)
        {
            if (fLow < 0.f)
                f = fLum + (f - fLum) * fLum / (fLum - fLow);
            if (fHigh > 1.f)
                f = fLum + (f - fLum) * (1.f - fLum) / (fHigh - fLum);
        }
        return c;
    }

    tColor WithSat(tColor c, float fSat)
    {
        const float fLow = min({ c[0], c[1], c[2] });
        const float fRange = Sat(c);
        for (float& f : c)
            f = fRange > 0.f ? (f - fLow) * fSat / fRange : 0.f;
        return c;
    }

    tColor BlendColors(uint32_t nMode, const tColor& b, const tColor& s)
    {
        switch (nMode)
        {
        case ZBoxType("hue "): return WithLum(WithSat(s, Sat(b)), Lum(b));
        case ZBoxType("sat "): return WithLum(WithSat(b, Sat(s)), Lum(b));
        case ZBoxType("colr"): return WithLum(s, Lum(b));
        case ZBoxType("lum "): return WithLum(b, Lum(s));
        case ZBoxType("dkCl"): return Lum(s) < Lum(b) ? s : b;
        default:               return Lum(s) > Lum(b) ? s : b;
        }
    }

    // Draws src over dst. bKeepAlpha: only where dst already has something, as a clipped layer is.
    void Blend(Canvas& dst, Canvas& src, uint32_t nMode, int nOpacity, bool bKeepAlpha)
    {
        const Rect area = src.area.Within(dst.area);
        if (area.Empty() || nOpacity <= 0)
            return;

        const bool bNormal = nMode == ZBoxType("norm") || nMode == ZBoxType("diss") || nMode == ZBoxType("pass");
        const bool bColors = MixesColors(nMode);
        vector<uint8_t> table;      // by what is under, then what is over
        if (!bNormal && !bColors)
        {
            table.resize(256 * 256);
            for (int b = 0; b < 256; b++)
            {
                for (int s = 0; s < 256; s++)
                    table[b * 256 + s] = (uint8_t)(BlendOne(nMode, b / 255.f, s / 255.f) * 255.f + .5f);
            }
        }

        for (int64_t y = area.t; y < area.b; y++)
        {
            const uint32_t* pSrc = src.Row(y) + (area.l - src.area.l);
            uint32_t* pDst = dst.Row(y) + (area.l - dst.area.l);
            for (int64_t x = area.W(); x > 0; x--, pSrc++, pDst++)
            {
                const uint32_t s = *pSrc;
                const uint32_t b = *pDst;
                const int nSrcAlpha = Div255((int)(s >> 24) * nOpacity);
                const int nDstAlpha = (int)(b >> 24);
                if (nSrcAlpha == 0 || (bKeepAlpha && nDstAlpha == 0))
                    continue;
                if (bNormal && nSrcAlpha == 255)
                {
                    *pDst = bKeepAlpha ? (s & 0xffffff) | (b & 0xff000000) : s;
                    continue;
                }

                int over[3] = { (int)(s >> 16) & 0xff, (int)(s >> 8) & 0xff, (int)s & 0xff };
                const int under[3] = { (int)(b >> 16) & 0xff, (int)(b >> 8) & 0xff, (int)b & 0xff };
                if (!bNormal && nDstAlpha > 0)
                {
                    // Where nothing is under it, a layer shows as it is.
                    int mixed[3];
                    if (bColors)
                    {
                        const tColor c = BlendColors(nMode, { under[0] / 255.f, under[1] / 255.f, under[2] / 255.f }, { over[0] / 255.f, over[1] / 255.f, over[2] / 255.f });
                        for (int i = 0; i < 3; i++)
                            mixed[i] = (int)(clamp(c[i], 0.f, 1.f) * 255.f + .5f);
                    }
                    else
                    {
                        for (int i = 0; i < 3; i++)
                            mixed[i] = table[under[i] * 256 + over[i]];
                    }
                    for (int i = 0; i < 3; i++)
                        over[i] = Div255(over[i] * (255 - nDstAlpha) + mixed[i] * nDstAlpha);
                }

                int out[3];
                int nAlpha = nDstAlpha;
                if (bKeepAlpha || nDstAlpha == 255)
                {
                    for (int i = 0; i < 3; i++)
                        out[i] = Div255(over[i] * nSrcAlpha + under[i] * (255 - nSrcAlpha));
                }
                else
                {
                    const int nUnder = Div255(nDstAlpha * (255 - nSrcAlpha));
                    nAlpha = nSrcAlpha + nUnder;
                    for (int i = 0; i < 3; i++)
                        out[i] = min(255, (over[i] * nSrcAlpha + under[i] * nUnder + nAlpha / 2) / nAlpha);
                }
                *pDst = ((uint32_t)nAlpha << 24) | ((uint32_t)out[0] << 16) | ((uint32_t)out[1] << 8) | (uint32_t)out[2];
            }
        }
    }

    class Composer
    {
    public:
        Composer(ZByteReader& file, const Header& header) : mFile(file), mHeader(header) {}

        bool Draw(vector<Layer>& layers, Canvas& canvas, int nDepth = 0)
        {
            if (nDepth >= kMaxDepth)
                return false;

            for (size_t i = 0; i < layers.size(); )
            {
                Layer& base = layers[i];
                size_t nEnd = i + 1;
                while (nEnd < layers.size() && layers[nEnd].bClipped)
                    nEnd++;
                const bool bClips = any_of(layers.begin() + i + 1, layers.begin() + nEnd, [](const Layer& layer) { return !layer.bHidden; });

                Canvas drawn;
                if (!base.bHidden && base.nOpacity > 0)
                {
                    // One that lets its layers through to what is under it draws them right there.
                    if (base.kind == Layer::kGroup && base.nBlend == ZBoxType("pass") && base.nOpacity == 255 && !base.bMask && !bClips)
                    {
                        if (!Draw(base.children, canvas, nDepth + 1))
                            return false;
                    }
                    else
                    {
                        if (!Render(base, canvas, drawn, nDepth))
                            return false;
                        for (size_t c = i + 1; c < nEnd && !drawn.pixels.empty(); c++)
                        {
                            Canvas clipped;
                            if (layers[c].bHidden)
                                continue;
                            if (!Render(layers[c], drawn, clipped, nDepth))
                                return false;
                            Blend(drawn, clipped, layers[c].nBlend, layers[c].nOpacity, true);
                        }
                        Blend(canvas, drawn, base.nBlend, base.nOpacity, base.nLevels != 0);
                    }
                }
                i = nEnd;
            }
            return true;
        }

    private:
        // The layer or group by itself, with its mask, no larger than is needed. Nothing for one that has no pixels.
        bool Render(Layer& layer, Canvas& under, Canvas& out, int nDepth)
        {
            const Rect& within = under.area;
            if (layer.nLevels != 0)
            {
                out = under;
                Levels(layer.nLevels, out);
            }
            else if (layer.kind == Layer::kGroup)
            {
                out.Set(within);
                if (!Draw(layer.children, out, nDepth + 1))
                    return false;
            }
            else
            {
                const Rect area = layer.area.Within(within);
                if (!Drawable(layer) || area.Empty())
                    return true;
                out.Set(area);
                fill(out.pixels.begin(), out.pixels.end(), 0xff000000);
                const bool bGray = mHeader.nMode == 1;
                for (int nID = -1; nID < (bGray ? 1 : 3); nID++)
                {
                    const Channel* pChannel = FindChannel(layer, nID);
                    if (!pChannel && nID < 0)
                        continue;       // a background: all of it is there
                    vector<uint8_t> values;
                    if (!pChannel || !ReadChannel(mFile, *pChannel, layer.area, mHeader.nDepth, values))
                        return false;
                    for (int64_t y = area.t; y < area.b; y++)
                    {
                        const uint8_t* p = values.data() + (y - layer.area.t) * layer.area.W() + (area.l - layer.area.l);
                        uint32_t* pOut = out.Row(y);
                        if (nID < 0)
                        {
                            for (int64_t x = 0; x < area.W(); x++)
                                pOut[x] = (uint32_t)p[x] << 24;
                        }
                        else if (bGray)
                        {
                            for (int64_t x = 0; x < area.W(); x++)
                                pOut[x] |= (uint32_t)p[x] * 0x010101;
                        }
                        else
                        {
                            for (int64_t x = 0; x < area.W(); x++)
                                pOut[x] |= (uint32_t)p[x] << (16 - nID * 8);
                        }
                    }
                }
            }
            return !layer.bMask || ApplyMask(layer, out);
        }

        // What is under a Levels layer, with its levels.
        void Levels(uint64_t nAt, Canvas& canvas)
        {
            // Input black and white, output black and white, and a hundred times the gamma: for all colors, then for each.
            array<array<float, 256>, 4> curves;
            for (int c = 0; c < 4; c++)
            {
                const uint64_t n = nAt + 2 + c * 10;
                const float fBlack = (float)mFile.U16(n, false);
                const float fWhite = max((float)mFile.U16(n + 2, false), fBlack + 1.f);
                const float fOutBlack = (float)mFile.U16(n + 4, false);
                const float fOutWhite = (float)mFile.U16(n + 6, false);
                const float fGamma = max((float)mFile.U16(n + 8, false), 1.f) / 100.f;
                for (int i = 0; i < 256; i++)
                    curves[c][i] = clamp(fOutBlack + (fOutWhite - fOutBlack) * pow(clamp((i - fBlack) / (fWhite - fBlack), 0.f, 1.f), 1.f / fGamma), 0.f, 255.f);
            }

            uint8_t table[3][256];
            for (int c = 0; c < 3; c++)
            {
                for (int i = 0; i < 256; i++)
                    table[c][i] = (uint8_t)(curves[0][(int)(curves[c + 1][i] + .5f)] + .5f);
            }
            for (uint32_t& col : canvas.pixels)
                col = (col & 0xff000000) | ((uint32_t)table[0][(col >> 16) & 0xff] << 16) | ((uint32_t)table[1][(col >> 8) & 0xff] << 8) | table[2][col & 0xff];
        }

        bool ApplyMask(const Layer& layer, Canvas& canvas)
        {
            vector<uint8_t> values;
            const Channel* pChannel = FindChannel(layer, -2);
            const Rect& area = layer.maskArea;
            const bool bValues = pChannel && !area.Empty();
            if (bValues && !ReadChannel(mFile, *pChannel, area, mHeader.nDepth, values))
                return false;

            for (int64_t y = canvas.area.t; y < canvas.area.b; y++)
            {
                uint32_t* p = canvas.Row(y);
                const bool bRow = bValues && y >= area.t && y < area.b;
                for (int64_t x = canvas.area.l; x < canvas.area.r; x++, p++)
                {
                    const int nMask = bRow && x >= area.l && x < area.r ? values[(size_t)((y - area.t) * area.W() + x - area.l)] : layer.nMaskOutside;
                    if (nMask != 255)
                        *p = (*p & 0xffffff) | ((uint32_t)Div255((int)(*p >> 24) * nMask) << 24);
                }
            }
            return true;
        }

        ZByteReader&    mFile;
        const Header&   mHeader;
    };
}

bool ZPSD::HasComposite(const std::filesystem::path& filename)
{
    ZByteReader file(filename);
    Header header;
    return !ReadHeader(file, header) || ::HasComposite(file, header);
}

bool ZPSD::CanShow(const std::filesystem::path& filename)
{
    ZByteReader file(filename);
    Header header;
    vector<Layer> tree;
    return !ReadHeader(file, header) || ::HasComposite(file, header) || ReadTree(file, header, tree);
}

bool ZPSD::Compose(const std::filesystem::path& filename, Image& image)
{
    ZByteReader file(filename);
    Header header;
    vector<Layer> tree;
    if (!ReadHeader(file, header) || !ReadTree(file, header, tree))
        return false;

    Canvas canvas;
    canvas.Set({ 0, 0, header.nWidth, header.nHeight });
    if (!Composer(file, header).Draw(tree, canvas))
        return false;

    for (uint32_t& col : canvas.pixels)     // on white, as Photoshop flattens
    {
        const int nAlpha = (int)(col >> 24);
        if (nAlpha == 255)
            continue;
        uint32_t out = 0xff000000;
        for (int nShift = 0; nShift < 24; nShift += 8)
            out |= (uint32_t)Div255((int)((col >> nShift) & 0xff) * nAlpha + 255 * (255 - nAlpha)) << nShift;
        col = out;
    }
    image.pixels = std::move(canvas.pixels);
    image.nWidth = header.nWidth;
    image.nHeight = header.nHeight;
    return true;
}

std::vector<uint8_t> ZPSD::Profile(const std::filesystem::path& filename)
{
    ZByteReader file(filename);
    Header header;
    uint64_t nAt = 0;
    uint32_t nBytes = 0;
    vector<uint8_t> icc;
    if (!ReadHeader(file, header) || header.nMode != 3 || !FindResource(file, header, 1039, nAt, nBytes) || !file.Read(nAt, icc, nBytes))
        icc.clear();
    return icc;
}
