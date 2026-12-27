#include "ZAnimator.h"
#include <string>
#include "ZAnimObjects.h"
#include <algorithm>

#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif


ZAnimator::ZAnimator()
{
}

ZAnimator::~ZAnimator()
{
   for (tAnimObjectList::iterator it = mAnimObjectList.begin(); it != mAnimObjectList.end(); it++)
   {
      ZAnimObject* pObject = *it;
      delete pObject;
   }   
}

bool ZAnimator::Paint(ZBuffer* pDest)
{
    const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex);
    if (mAnimObjectList.empty())
        return false;

    tAnimObjectList::iterator it;

    for (it = mAnimObjectList.begin(); it != mAnimObjectList.end(); it++)
    {
        ZAnimObject* pObject = *it;
        if (pObject->GetState() != ZAnimObject::kHidden)
            pObject->Paint(pDest);
    }

    for (it = mAnimObjectList.begin(); it != mAnimObjectList.end();)
    {
        ZAnimObject* pObject = *it;
        

        if (pObject->GetState() == ZAnimObject::kFinished)
        {
            AddDirtyRect(pObject->mrLastDrawArea);
            tAnimObjectList::iterator itNext = it;
            itNext++;

            mAnimObjectList.erase(it);
            delete pObject;

            it = itNext;
            continue;
        }

        it++;
    }

   return mAnimObjectList.empty();  // true when nothing is left to animate
}


void ZAnimator::AddDirtyRect(const ZRect& rDirty)
{
    const std::lock_guard<std::mutex> lock(mPostPaintDirtyListMutex);
    mPostPaintDirtyList.push_back(rDirty);
}

void ZAnimator::GetOverlayRects(tRectList& outList)
{
    // Rects left behind by objects that have finished and been deleted: no live object can report them.
    {
        const std::lock_guard<std::mutex> lock(mPostPaintDirtyListMutex);
        for (auto& r : mPostPaintDirtyList)
            outList.push_back(r);
        mPostPaintDirtyList.clear();
    }

    const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex);
    for (auto& pObject : mAnimObjectList)
    {
        if (pObject->GetState() == ZAnimObject::kHidden)
            continue;

        if (pObject->mbFullScreenDraw)
        {
            outList.push_back(grFullArea);
            continue;
        }

        outList.push_back(pObject->mrDrawArea);
        outList.push_back(pObject->mrLastDrawArea);
    }
}

bool ZAnimator::GetDirtyRects(tRectList& outList)
{
    const std::lock_guard<std::mutex> lock(mPostPaintDirtyListMutex);
    if (mPostPaintDirtyList.empty())
        return false;

    outList = std::move(mPostPaintDirtyList);
    return true;
}

bool ZAnimator::HasFullScreenDrawObjects()
{
    const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex);
    for (auto& o : mAnimObjectList)
    {
        if (o->mbFullScreenDraw)
            return true;
    }

    return false;
}


bool ZAnimator::AddObject(ZAnimObject* pObject, void* pContext)
{
   pObject->SetContext(pContext);
   const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex);
   mAnimObjectList.push_back(pObject);
   return true;
}

bool ZAnimator::KillObject(ZAnimObject* pObject)
{
   const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex);
   tAnimObjectList::iterator it = std::find(mAnimObjectList.begin(), mAnimObjectList.end(), pObject);
   if (it != mAnimObjectList.end())
   {
      ZAnimObject* pObject = *it;

      mAnimObjectList.erase(it);
      delete pObject;

      return true;
   }

   return false;
}

bool ZAnimator::KillContextObjects(void* pContext)
{
    const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex);
    for (tAnimObjectList::iterator it = mAnimObjectList.begin(); it != mAnimObjectList.end();)
    {
        tAnimObjectList::iterator itNext = it;
        itNext++;

        ZAnimObject* pObject = *it;
        if (pObject->GetContext() == pContext)
        {
            mAnimObjectList.erase(it);
            delete pObject;
        }

        it = itNext;
    }

    return true;
}

bool ZAnimator::KillAllObjects()
{
    const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex);
    for (tAnimObjectList::iterator it = mAnimObjectList.begin(); it != mAnimObjectList.end(); it++)
    {
        ZAnimObject* pObject = *it;
        delete pObject;
    }
    mAnimObjectList.clear();

    return true;
}
