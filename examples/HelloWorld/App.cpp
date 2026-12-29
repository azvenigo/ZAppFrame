// Startup and shutdown. The framework has the entry point and the message loop; it calls the
// functions in namespace ZFrameworkApp and expects the app to define its globals. The same on every platform.

#include "App.h"
#include "ZGraphicSystem.h"
#include "ZRasterizer.h"
#include "ZMainWin.h"
#include "ZAnimator.h"
#include "ZTickManager.h"
#include "ZMessageSystem.h"
#include "ZFont.h"
#include "ZGUIStyle.h"
#include "ZTimer.h"
#include "ZEmbedded.h"
#include "Resources.h"
#include "zhelpers/Registry.h"
#include "zhelpers/FileLogger.h"
#include "zhelpers/OSHelpers.h"
#include <filesystem>

using namespace std;

ZMainWin*               gpMainWin = nullptr;
ZGraphicSystem          gGraphicSystem;
ZGraphicSystem*         gpGraphicSystem = &gGraphicSystem;
ZRasterizer             gRasterizer;
bool                    gbGraphicSystemResetNeeded = false;
ZTimer                  gTimer(true);
int64_t                 gnFramesPerSecond = 0;
ZFontSystem*            gpFontSystem = nullptr;
list<string>            gDebugOutQueue;
mutex                   gDebugOutMutex;
list<string>            gDebugOutHistory;
mutex                   gDebugOutHistoryMutex;
size_t                  gDebugHistoryMaxSize = 512;
size_t                  gDebugHistoryCounter = 0;
ZMessageSystem          gMessageSystem;
ZTickManager            gTickManager;
ZAnimator               gAnimator;
REG::Registry           gRegistry;      // settings, saved as json
LOG::FileLogger         gLogger;

// Generated at build time by zframework_embed_resources
extern const ZEmbeddedFile  gEmbeddedFiles[];
extern const size_t         gnEmbeddedFiles;


namespace ZFrameworkApp
{

const char* AppName()
{
    return gpAppName;
}

// Called first, before there is a window: its size and place are kept in the registry.
bool InitRegistry(filesystem::path userDataPath)
{
    const filesystem::path appDataPath(userDataPath / gpAppName);
    error_code ec;
    filesystem::create_directories(appDataPath, ec);

    gRegistry.SetFilename((appDataPath / "prefs.json").string());
    gRegistry.Load();
    if (!gRegistry.Contains("appwin", "fullscreen"))
        gRegistry.Set("appwin", "fullscreen", false);       // otherwise the first run is full screen
    return true;
}

bool Initialize(int, char* [], filesystem::path userDataPath)
{
    error_code ec;
    const filesystem::path appPath(OSH::ExecutablePath().parent_path());
    const filesystem::path appDataPath(userDataPath / gpAppName);
    gRegistry["apppath"] = appPath.string();
    gRegistry["appDataPath"] = appDataPath.string();

    // Anything loaded from <apppath>/res/ comes out of the exe from here on.
    ZEmbedded::Register((appPath / "res").string(), gEmbeddedFiles, gnEmbeddedFiles);

    gGraphicSystem.SetArea(grFullArea);
    if (!gGraphicSystem.Init())
        return false;

    gResources.Init((appPath / "res/").string());
    ZGUI::ComputeLooks();

    const filesystem::path fontCache(appDataPath / "font_cache");
    filesystem::create_directories(fontCache, ec);
    gpFontSystem = new ZFontSystem();
    gpFontSystem->SetCacheFolder(fontCache.string());
    gpFontSystem->SetDefaultFont(gDefaultTextFont);
    gpFontSystem->Init();

    gpMainWin = new ZMainWin();
    gpMainWin->SetArea(grFullArea);
    gpMainWin->Init();

    CreateWindows();
    return true;
}

void Shutdown()
{
    gRegistry.Save();

    if (gpMainWin)
    {
        gpMainWin->Shutdown();
        delete gpMainWin;
        gpMainWin = nullptr;
    }

    delete gpFontSystem;
    gpFontSystem = nullptr;

    gResources.Shutdown();
    gGraphicSystem.Shutdown();
    gAnimator.KillAllObjects();
}

}
