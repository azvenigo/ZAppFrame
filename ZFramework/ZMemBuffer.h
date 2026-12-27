#pragma once

#include <stdint.h>
#include <memory>
#include <assert.h>
#include <vector>

// A growable byte buffer with separate read and write offsets. The bytes live in a std::vector, so
// copies and assignment are deep and nothing leaks. "Allocated" is the vector's size: data() is
// valid that far, which is what a caller filling it directly (reserve, then data(), then seekp)
// relies on; size() is how much has been written.
class ZMemBuffer
{
public:
    ZMemBuffer() {}
    ZMemBuffer(uint32_t nInitialSize) : mBuffer(nInitialSize) {}                                // data() is valid for nInitialSize bytes
    ZMemBuffer(uint8_t* pBytes, uint32_t nBytes) { write(pBytes, nBytes); }                     // copy from existing memory

    void reset();

    bool write(uint8_t* pBytes, uint32_t nBytes);
    void append(const ZMemBuffer& rhs) { write((uint8_t*)rhs.mBuffer.data(), rhs.mCurrentWriteOffset); }

    uint8_t* read(uint32_t nBytes);
    bool read(uint8_t* pDest, uint32_t nOffset, uint32_t nBytes);

    void seekg(uint32_t nOffset = 0) { mCurReadOffset = nOffset; }
    void seekp(uint32_t nOffset = 0) { mCurrentWriteOffset = nOffset; }

    void reserve(uint32_t nBytes);
    void trim();

    uint8_t* data() { return mBuffer.data(); }
    uint8_t* end()  { return mBuffer.data() + mCurrentWriteOffset; }

    uint32_t tellg() { return mCurReadOffset; }
    uint32_t tellp() { return mCurrentWriteOffset; }
    uint32_t size() { return mCurrentWriteOffset; } // as tellp, however much is allocated

    uint8_t& operator[](uint32_t nOffset)
    {
        assert(nOffset < mBuffer.size());
        return mBuffer[nOffset];
    }

    ZMemBuffer& operator += (const ZMemBuffer& rhs)
    {
        append(rhs);
        return *this;
    }

private:
    std::vector<uint8_t> mBuffer;
    uint32_t mCurrentWriteOffset = 0;
    uint32_t mCurReadOffset = 0;
};

typedef std::shared_ptr<ZMemBuffer> ZMemBufferPtr;
