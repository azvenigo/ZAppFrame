#pragma once

#include <list>
#include "ZTypes.h"
#include "ZAnimObjects.h"

class ZBuffer;

typedef std::list<ZAnimObject*> tAnimObjectList;

class ZAnimator
{
public:
    ZAnimator();
    ~ZAnimator();

    bool Paint(ZBuffer* pDest = nullptr);
    bool AddObject(ZAnimObject* pObject, void* pContext = NULL);     // the animator owns the object from here on and deletes it
    bool KillObject(ZAnimObject* pObject);
    bool KillContextObjects(void* pContext);
    bool KillAllObjects();
    
    bool HasActiveObjects() { const std::lock_guard<std::recursive_mutex> lock(mObjectsMutex); return !mAnimObjectList.empty(); }
    bool HasFullScreenDrawObjects();

    bool GetDirtyRects(tRectList& outList); // moves the list out

    // Everywhere an object will draw this frame, plus everywhere one drew last frame. Objects paint
    // straight onto the screen buffer after the windows are composited, so the new area has to be uploaded
    // and the old one rebuilt from the windows underneath. Appends; never clears.
    void GetOverlayRects(tRectList& outList);

protected:
    tRectList mPostPaintDirtyList;        // to be redrawn after an object has moved away
    std::mutex mPostPaintDirtyListMutex;


    void AddDirtyRect(const ZRect& rDirty);

    // Any window's thread adds and removes objects while the main one paints them.
    std::recursive_mutex mObjectsMutex;
    tAnimObjectList mAnimObjectList;
};

extern ZAnimator        gAnimator;
