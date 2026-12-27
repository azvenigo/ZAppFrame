#pragma once
// Default assets the framework needs, and the runtime manager for assets an app loads itself.


#include <memory>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "ZBuffer.h"
#include "ZFont.h"
#include "ZGUIHelpers.h"
#include "ZGUIStyle.h"
#include "ZMessageSystem.h"

class ZBuffer;


// Application
extern ZRect        grFullArea;

// Dialog
extern tZBufferPtr  gDefaultDialogBackground;
extern tZBufferPtr  gDimRectBackground;
extern ZRect        grDefaultDialogBackgroundEdgeRect;


// Buttons
extern tZBufferPtr  gStandardButtonUpEdgeImage;
extern tZBufferPtr  gStandardButtonDownEdgeImage;
extern ZRect        grStandardButtonEdge;


// Control Panel
extern ZRect        grControlPanelArea;
extern ZRect        grControlPanelTrigger;
extern int64_t      gnControlPanelButtonHeight;
extern int64_t      gnControlPanelEdge;

// Slider
extern tZBufferPtr  gSliderThumbHorizontal;
extern tZBufferPtr  gSliderThumbVertical;
extern tZBufferPtr  gSliderBackground;
extern ZRect        grSliderBgEdge;
extern ZRect        grSliderThumbEdge;

typedef std::map<std::string, tZBufferPtr > tBufferResourceMap;

// Every buffer AddResource() produced, with the raw asset it was derived from. A list and not a map: two
// resources can come from the same file (gSliderBackground and gDimRectBackground are both slider_bg.png)
// as separate buffers.
typedef std::vector<std::pair<std::string, tZBufferPtr> > tDerivedResourceList;

class cResources : public IMessageTarget
{
public:
    cResources();
    ~cResources();

    bool                Init(const std::string& sDefaultResourcePath);
    bool                Shutdown();

    tZBufferPtr         GetBuffer(const std::string& sName);

    // The palette changed: rebuilds every derived asset from its raw source.
    void                OnThemeChanged();

    tBufferResourceMap  mBufferResourceMap;

    std::string         GetTargetName() { return "ZResources"; }
    bool                ReceiveMessage(const ZMessage& message);


protected:
    bool                AddResource(const std::string& sName, tZBufferPtr buffer);
    bool                ColorizeResources(uint32_t nCol);

    // As loaded from disk, one entry per file. ColorizeResources' brightness shift is relative, so it
    // always starts from here and never from an already derived buffer.
    tBufferResourceMap  mRawResourceMap;
    tDerivedResourceList mDerivedResources;
};

extern cResources       gResources;
