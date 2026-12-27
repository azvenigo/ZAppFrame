#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

// Parts of a file, by offset, for picking a preview or the EXIF out of a large container (a RAW is 20 to
// 60 MB) without reading the rest. A read past the end fails; nothing throws but running out of memory.
class ZByteReader
{
public:
    explicit ZByteReader(const std::filesystem::path& path) : mFile(path, std::ios::binary)
    {
        if (!mFile)
            return;
        mFile.seekg(0, std::ios::end);
        const std::streamoff nEnd = mFile.tellg();
        mnSize = nEnd > 0 ? (uint64_t)nEnd : 0;
    }

    uint64_t Size() const { return mnSize; }

    bool Read(uint64_t nOffset, void* pOut, size_t nBytes)
    {
        if (nBytes == 0 || nOffset > mnSize || nBytes > mnSize - nOffset)
            return false;
        if (nBytes > kBlock)
            return FromFile(nOffset, (uint8_t*)pOut, nBytes);

        // small ones come from a block kept in memory: a directory is read an entry at a time
        if (nOffset < mnBlockAt || nOffset + nBytes > mnBlockAt + mBlock.size())
        {
            mBlock.resize((size_t)std::min<uint64_t>(kBlock, mnSize - nOffset));
            mnBlockAt = nOffset;
            if (!FromFile(nOffset, mBlock.data(), mBlock.size()))
            {
                mBlock.clear();
                return false;
            }
        }
        memcpy(pOut, mBlock.data() + (nOffset - mnBlockAt), nBytes);
        return true;
    }

    bool Read(uint64_t nOffset, std::vector<uint8_t>& out, size_t nBytes)
    {
        if (nOffset > mnSize || nBytes > mnSize - nOffset)
            return false;
        out.resize(nBytes);
        return Read(nOffset, out.data(), nBytes);
    }

    // 0 past the end
    uint32_t U16(uint64_t nOffset, bool bIntel)
    {
        uint8_t b[2] = {};
        if (!Read(nOffset, b, 2))
            return 0;
        return bIntel ? (uint32_t)(b[0] | (b[1] << 8)) : (uint32_t)((b[0] << 8) | b[1]);
    }

    uint32_t U32(uint64_t nOffset, bool bIntel)
    {
        uint8_t b[4] = {};
        if (!Read(nOffset, b, 4))
            return 0;
        return bIntel ? (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24)
                      : ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | (uint32_t)b[3];
    }

    uint64_t BE64(uint64_t nOffset) { return ((uint64_t)U32(nOffset, false) << 32) | U32(nOffset + 4, false); }

private:
    static constexpr size_t kBlock = 64 * 1024;

    bool FromFile(uint64_t nOffset, uint8_t* pOut, size_t nBytes)
    {
        mFile.clear();
        mFile.seekg((std::streamoff)nOffset);
        return (bool)mFile.read((char*)pOut, (std::streamsize)nBytes);
    }

    std::ifstream           mFile;
    uint64_t                mnSize = 0;
    uint64_t                mnBlockAt = 0;
    std::vector<uint8_t>    mBlock;
};

// The boxes of an ISO media file (CR3, HEIC) between two offsets. nType is the four letters, big endian;
// [nFrom, nTo) is what the box holds. onBox returns false to stop there.
struct ZMediaBox
{
    uint32_t    nType;
    uint64_t    nFrom;
    uint64_t    nTo;
};

constexpr uint32_t ZBoxType(const char s[5]) { return ((uint32_t)(uint8_t)s[0] << 24) | ((uint32_t)(uint8_t)s[1] << 16) | ((uint32_t)(uint8_t)s[2] << 8) | (uint32_t)(uint8_t)s[3]; }

inline void ZForEachBox(ZByteReader& file, uint64_t nFrom, uint64_t nTo, const std::function<bool(const ZMediaBox&)>& onBox)
{
    nTo = std::min(nTo, file.Size());
    for (int nBox = 0; nBox < 1024 && nFrom + 8 <= nTo; nBox++)
    {
        uint64_t nSize = file.U32(nFrom, false);
        const uint32_t nType = file.U32(nFrom + 4, false);
        uint64_t nHeader = 8;
        if (nSize == 1)
        {
            nSize = file.BE64(nFrom + 8);
            nHeader = 16;
        }
        else if (nSize == 0)
            nSize = nTo - nFrom;            // the rest of the file

        if (nSize < nHeader || nSize > nTo - nFrom)
            return;
        if (!onBox({ nType, nFrom + nHeader, nFrom + nSize }))
            return;
        nFrom += nSize;
    }
}
