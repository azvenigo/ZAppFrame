#include "ZMemBuffer.h"
#include <string.h>

void ZMemBuffer::reset()
{
    mBuffer.clear();
    mBuffer.shrink_to_fit();
    mCurReadOffset = 0;
    mCurrentWriteOffset = 0;
}

bool ZMemBuffer::write(uint8_t* pBytes, uint32_t nBytes)
{
    if (mCurrentWriteOffset + nBytes > mBuffer.size())
        mBuffer.resize(mCurrentWriteOffset + nBytes);   // the vector's own growth keeps repeated writes amortized

    if (nBytes > 0)
        memcpy(mBuffer.data() + mCurrentWriteOffset, pBytes, nBytes);
    mCurrentWriteOffset += nBytes;

    return true;
}

uint8_t* ZMemBuffer::read(uint32_t nBytes)      // returns the current read offset and advances it
{
    assert(mCurReadOffset + nBytes <= mBuffer.size());

    uint8_t* pRead = mBuffer.data() + mCurReadOffset;
    mCurReadOffset += nBytes;
    return pRead;
}

bool ZMemBuffer::read(uint8_t* pDest, uint32_t nOffset, uint32_t nBytes)
{
    assert(nOffset + nBytes <= mBuffer.size());
    memcpy(pDest, mBuffer.data() + nOffset, nBytes);
    mCurReadOffset += nBytes;

    return true;
}

void ZMemBuffer::reserve(uint32_t nBytes)
{
    if (mBuffer.size() < nBytes)
        mBuffer.resize(nBytes);
}

void ZMemBuffer::trim()
{
    mBuffer.resize(mCurrentWriteOffset);
    mBuffer.shrink_to_fit();
}
