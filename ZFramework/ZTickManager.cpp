#include "ZTickManager.h"
#include "ZTransformable.h"
#include <algorithm>

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif


ZTickManager::ZTickManager()
{
}

ZTickManager::~ZTickManager()
{
}

bool ZTickManager::AddObject(ZTransformable* pObject)
{
    std::lock_guard<std::mutex> lock(mMutex);

    if (mTransformableObjectList.empty())
    {
        mTransformableObjectList.push_back(pObject);
        mTickNextIterator = mTransformableObjectList.begin();
    }
    else
    {
        tTransformableObjectList::iterator it = std::find(mTransformableObjectList.begin(), mTransformableObjectList.end(), pObject);
        if (it == mTransformableObjectList.end())
        {
            mTransformableObjectList.push_back(pObject);
        }
    }

    return true;
}

bool ZTickManager::RemoveObject(ZTransformable* pObject)
{
    std::lock_guard<std::mutex> lock(mMutex);

    tTransformableObjectList::iterator it = std::find(mTransformableObjectList.begin(), mTransformableObjectList.end(), pObject);
    if (it != mTransformableObjectList.end())
    {
        // Called from within a Tick callback: keep mTickNextIterator valid by advancing it.
        if (mTickNextIterator == it)
            mTickNextIterator++;

        mTransformableObjectList.erase(it);
        return true;
    }

    return false;
}

bool ZTickManager::Tick()
{
    std::lock_guard<std::mutex> lock(mMutex);
   
    bool bHasMoreTicks = false;
    for (tTransformableObjectList::iterator it = mTransformableObjectList.begin(); it != mTransformableObjectList.end();)
    {
        // A callback may erase its own object, so the next iterator is a member that RemoveObject can
        // advance.
        mTickNextIterator = it;
        mTickNextIterator++;

        ZTransformable* pTransformable = *it;
        bool bTick = pTransformable->Tick();
        bHasMoreTicks |= bTick;

        it = mTickNextIterator;
    }

    return bHasMoreTicks;
}
