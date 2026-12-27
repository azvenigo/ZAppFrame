// Which monitors X has switched on. SDL drops a display when it is unplugged, but not when it is only
// switched off in the desktop's settings; it still lists it, with nothing showing on it.
#if defined(ZPLATFORM_SDL) && !defined(_WIN64) && __has_include(<X11/extensions/Xrandr.h>)

#include "ZX11Monitors.h"
#include <X11/Xlib.h>
#include <X11/extensions/Xrandr.h>
#include <dlfcn.h>

// Loaded as SDL loads it, so the app still starts where there is no X.
std::vector<ZRect> X11Monitors(void* pDisplay)
{
    typedef XRRMonitorInfo* (*tGetMonitors)(Display*, Window, Bool, int*);
    typedef void (*tFreeMonitors)(XRRMonitorInfo*);
    static void* pLib = dlopen("libXrandr.so.2", RTLD_NOW | RTLD_LOCAL);
    static const tGetMonitors GetMonitors = pLib ? (tGetMonitors)dlsym(pLib, "XRRGetMonitors") : nullptr;
    static const tFreeMonitors FreeMonitors = pLib ? (tFreeMonitors)dlsym(pLib, "XRRFreeMonitors") : nullptr;

    std::vector<ZRect> monitors;
    if (!pDisplay || !GetMonitors || !FreeMonitors)
        return monitors;

    Display* pX = (Display*)pDisplay;
    int nCount = 0;
    if (XRRMonitorInfo* pInfo = GetMonitors(pX, DefaultRootWindow(pX), True, &nCount))
    {
        for (int i = 0; i < nCount; i++)
            monitors.push_back(ZRect(pInfo[i].x, pInfo[i].y, pInfo[i].x + pInfo[i].width, pInfo[i].y + pInfo[i].height));
        FreeMonitors(pInfo);
    }
    return monitors;
}

#elif defined(ZPLATFORM_SDL)

#include "ZX11Monitors.h"
std::vector<ZRect> X11Monitors(void*) { return {}; }

#endif
