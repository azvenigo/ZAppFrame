#pragma once

#include <cstdint>
#include <cstring>
#include <iterator>
#include <vector>
#include "ZByteReader.h"

// The directories of a TIFF, which is what most RAW files are.
struct ZTIFFEntry
{
    uint32_t    nTag = 0;
    uint32_t    nType = 0;
    uint32_t    nCount = 0;
    uint64_t    nData = 0;          // where the values are, in the file
    uint64_t    nBytes = 0;
};

// One TIFF structure: offsets in it count from nBase.
struct ZTIFF
{
    ZByteReader&    file;
    uint64_t        nBase = 0;
    bool            bIntel = true;

    bool Open(uint64_t nAt)
    {
        uint8_t head[4] = {};
        if (!file.Read(nAt, head, 4))
            return false;
        nBase = nAt;
        bIntel = head[0] == 'I' && head[1] == 'I';
        if (!bIntel && !(head[0] == 'M' && head[1] == 'M'))
            return false;
        const uint32_t nMagic = file.U16(nAt + 2, bIntel);
        return nMagic == 0x2a || nMagic == 0x55 || nMagic == 0x4f52 || nMagic == 0x5352;    // TIFF, Panasonic, Olympus (two)
    }

    uint64_t First() { return file.U32(nBase + 4, bIntel); }

    // The entries at an offset from the base, and the offset of the next directory (0: none).
    bool Directory(uint64_t nOffset, std::vector<ZTIFFEntry>& entries, uint64_t& nNext)
    {
        static const uint32_t kTypeBytes[] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4 };

        entries.clear();
        nNext = 0;
        const uint64_t nAt = nBase + nOffset;
        const uint32_t nCount = file.U16(nAt, bIntel);
        if (nOffset == 0 || nCount == 0 || nCount > 1024)
            return false;

        for (uint32_t i = 0; i < nCount; i++)
        {
            const uint64_t nEntry = nAt + 2 + (uint64_t)i * 12;
            ZTIFFEntry e;
            e.nTag = file.U16(nEntry, bIntel);
            e.nType = file.U16(nEntry + 2, bIntel);
            e.nCount = file.U32(nEntry + 4, bIntel);
            if (e.nType == 0 || e.nType >= std::size(kTypeBytes))
                continue;
            e.nBytes = (uint64_t)e.nCount * kTypeBytes[e.nType];
            e.nData = e.nBytes <= 4 ? nEntry + 8 : nBase + file.U32(nEntry + 8, bIntel);
            if (e.nBytes > file.Size() || e.nData > file.Size() - e.nBytes)
                continue;
            entries.push_back(e);
        }
        nNext = file.U32(nAt + 2 + (uint64_t)nCount * 12, bIntel);
        return true;
    }

    uint32_t Value(const ZTIFFEntry& e, uint32_t n = 0)
    {
        if (n >= e.nCount)
            return 0;
        if (e.nType == 3)
            return file.U16(e.nData + n * 2, bIntel);
        if (e.nType == 4 || e.nType == 13)
            return file.U32(e.nData + (uint64_t)n * 4, bIntel);
        return 0;
    }

    // A value of any type as a number, 0 if it has none.
    double Real(const ZTIFFEntry& e, uint32_t n = 0)
    {
        if (n >= e.nCount)
            return 0.0;
        const uint64_t nAt = e.nData + (uint64_t)n * (e.nBytes / e.nCount);
        if (e.nType == 1 || e.nType == 7)
        {
            uint8_t nByte = 0;
            file.Read(nAt, &nByte, 1);
            return nByte;
        }
        if (e.nType == 5 || e.nType == 10)
        {
            const uint32_t nOver = file.U32(nAt, bIntel);
            const uint32_t nUnder = file.U32(nAt + 4, bIntel);
            if (nUnder == 0)
                return 0.0;
            return e.nType == 5 ? (double)nOver / nUnder : (double)(int32_t)nOver / (int32_t)nUnder;
        }
        if (e.nType == 11)
        {
            const uint32_t nBits = file.U32(nAt, bIntel);
            float f = 0.0f;
            memcpy(&f, &nBits, 4);
            return f;
        }
        return Value(e, n);
    }

    static const ZTIFFEntry* Find(const std::vector<ZTIFFEntry>& entries, uint32_t nTag)
    {
        for (const ZTIFFEntry& e : entries)
        {
            if (e.nTag == nTag)
                return &e;
        }
        return nullptr;
    }
};
