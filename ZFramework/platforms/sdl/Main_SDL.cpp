// The SDL3 platform layer: the window, the event pump into gInput, and getting the screen buffer onto the
// screen. It stands in for platforms/windows/Main_Win64.cpp when ZFRAMEWORK_SDL is on, and does the same
// job the same way: everything above the OS (the windows' threads, compositing into the ZScreenBuffer,
// dirty rects) is untouched. Only the changed region of the screen buffer goes out.
//
// Keys travel as Windows virtual-key codes, since that is what every ZWin speaks; VKFromSDL is the
// translation.
#ifdef ZPLATFORM_SDL

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>      // supplies WinMain on Windows and calls main below

#ifdef _WIN64
#define WIN32_LEAN_AND_MEAN
#include "windows.h"
#include "shellapi.h"
#endif

#include "zhelpers/StringHelpers.h"
#include "zhelpers/CLI_Parser.h"
#include "zhelpers/Registry.h"
#include "zhelpers/OSHelpers.h"
#include "ZDebug.h"
#include "zhelpers/FileLogger.h"
#include "ZInput.h"
#include "ZTickManager.h"
#include "ZGraphicSystem.h"
#include "ZScreenBuffer.h"
#include "ZOneInstance.h"
#include "ZScreens.h"
#include "ZX11Monitors.h"
#include "ZFramePerf.h"
#include "ZTimer.h"
#include "ZMainWin.h"
#include "ZAnimator.h"
#include "ZColorProfile.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <vector>

namespace ZFrameworkApp
{
    extern bool InitRegistry(std::filesystem::path userDataPath);
    extern bool Initialize(int argc, char* argv[], std::filesystem::path userDataPath);
    extern void Shutdown();
    extern const char* AppName();      // the app's own: its window title and class, and its folder in the user's data
};

extern ZTickManager     gTickManager;
extern bool             gbGraphicSystemResetNeeded;

using namespace std;

bool                    gbApplicationExiting = false;
bool                    gbApplicationRestart = false;
ZRect                   grFullArea;
ZRect                   grWindowedArea;
ZRect                   grFullScreenArea;

ZInput                  gInput;
ZDebug                  gDebug;

#ifdef _WIN64
HWND                    ghWnd = nullptr;        // GDI glyph rasterizing and the app want it
#endif

namespace
{
    const char*         kAppName = ZFrameworkApp::AppName();
    const uint64_t      kMinUSBetweenLoops = 8333;  // 120 fps max

    SDL_Window*         gpWindow = nullptr;
    bool                gbWindowSizeChanged = false;
    bool                gbRenderingEnabled = true;
    bool                gbFullPresent = false;      // the OS lost what was on screen: send all of it
    float               gfPixelDensity = 1.0f;      // window coordinates to pixels

    // A window on another monitor, showing that monitor's region of the screen buffer (ZScreens).
    struct ExtraWindow
    {
        SDL_Window*     pWindow = nullptr;
        int64_t         nScreen = 0;
        SDL_Rect        rBounds = {};       // the monitor's, as it was when this was opened
        bool            bFullscreen = false;
        string          sTitle;
    };
    std::vector<ExtraWindow> gExtras;
    std::vector<ZRect>  gX11Monitors;               // the ones switched on, on X; empty elsewhere
    uint64_t            gnX11CheckedMS = 0;
    bool                gbScreensDirty = true;      // monitors came or went, or a window moved
    uint32_t            gnScreensShown = 0;
    uint64_t            gnScreensMS = 0;            // when monitors last came or went
    uint64_t            gnMinimizedMS = 0;          // when a window of ours last was
    const uint64_t      kScreensSettleMS = 1000;
    bool                gbDragHeld = false;         // the pointer is ours wherever it goes, for a drag between monitors
    bool                gbDragMoved = false;
    SDL_Point           gDragAt = {};               // where it was last, on the desktop

    // The profile of the monitor each window is on. The screen buffer is sRGB; what goes to the screen is
    // converted on the way.
    struct MonitorColor
    {
        std::vector<uint8_t>    icc;            // what profile was made from; empty: sent as it is
        ZMonitorProfile         profile;
        bool                    bConvert = false;
    };
    std::map<SDL_WindowID, MonitorColor> gMonitorColors;
    bool                gbMonitorColorsDirty = true;    // a window changed monitors, or a monitor its profile

    SDL_Cursor*         gpCursors[kCursorCount] = {};
    eCursor             gCursorShown = kCursorArrow;


    // Keys ------------------------------------------------------------------------------------------

    // The virtual-key code Windows would have sent. Letters by what the layout prints on the key, the rest
    // by position, which is how Windows assigns VKs on a US layout.
    uint32_t VKFromSDL(const SDL_KeyboardEvent& k)
    {
        if (k.key >= 'a' && k.key <= 'z')
            return (uint32_t)(k.key - 'a' + 'A');

        const SDL_Scancode s = k.scancode;

        // With NumLock off the keypad is the navigation keys, as Windows reports it.
        if (!(k.mod & SDL_KMOD_NUM))
        {
            switch (s)
            {
            case SDL_SCANCODE_KP_1:         return VK_END;
            case SDL_SCANCODE_KP_2:         return VK_DOWN;
            case SDL_SCANCODE_KP_3:         return VK_NEXT;
            case SDL_SCANCODE_KP_4:         return VK_LEFT;
            case SDL_SCANCODE_KP_5:         return VK_CLEAR;
            case SDL_SCANCODE_KP_6:         return VK_RIGHT;
            case SDL_SCANCODE_KP_7:         return VK_HOME;
            case SDL_SCANCODE_KP_8:         return VK_UP;
            case SDL_SCANCODE_KP_9:         return VK_PRIOR;
            case SDL_SCANCODE_KP_0:         return VK_INSERT;
            case SDL_SCANCODE_KP_PERIOD:    return VK_DELETE;
            default:                        break;
            }
        }

        if (s >= SDL_SCANCODE_1 && s <= SDL_SCANCODE_9)
            return (uint32_t)('1' + (s - SDL_SCANCODE_1));
        if (s >= SDL_SCANCODE_F1 && s <= SDL_SCANCODE_F12)
            return (uint32_t)(VK_F1 + (s - SDL_SCANCODE_F1));
        if (s >= SDL_SCANCODE_KP_1 && s <= SDL_SCANCODE_KP_9)
            return (uint32_t)(VK_NUMPAD1 + (s - SDL_SCANCODE_KP_1));
        if (s >= SDL_SCANCODE_A && s <= SDL_SCANCODE_Z)     // a layout with no Latin letter there
            return (uint32_t)('A' + (s - SDL_SCANCODE_A));

        switch (s)
        {
        case SDL_SCANCODE_0:            return '0';
        case SDL_SCANCODE_RETURN:       return VK_RETURN;
        case SDL_SCANCODE_KP_ENTER:     return VK_RETURN;
        case SDL_SCANCODE_ESCAPE:       return VK_ESCAPE;
        case SDL_SCANCODE_BACKSPACE:    return VK_BACK;
        case SDL_SCANCODE_TAB:          return VK_TAB;
        case SDL_SCANCODE_SPACE:        return VK_SPACE;
        case SDL_SCANCODE_MINUS:        return VK_OEM_MINUS;
        case SDL_SCANCODE_EQUALS:       return VK_OEM_PLUS;
        case SDL_SCANCODE_LEFTBRACKET:  return VK_OEM_4;
        case SDL_SCANCODE_RIGHTBRACKET: return VK_OEM_6;
        case SDL_SCANCODE_BACKSLASH:    return VK_OEM_5;
        case SDL_SCANCODE_SEMICOLON:    return VK_OEM_1;
        case SDL_SCANCODE_APOSTROPHE:   return VK_OEM_7;
        case SDL_SCANCODE_GRAVE:        return VK_OEM_3;
        case SDL_SCANCODE_COMMA:        return VK_OEM_COMMA;
        case SDL_SCANCODE_PERIOD:       return VK_OEM_PERIOD;
        case SDL_SCANCODE_SLASH:        return VK_OEM_2;
        case SDL_SCANCODE_CAPSLOCK:     return VK_CAPITAL;
        case SDL_SCANCODE_PRINTSCREEN:  return VK_SNAPSHOT;
        case SDL_SCANCODE_SCROLLLOCK:   return VK_SCROLL;
        case SDL_SCANCODE_PAUSE:        return VK_PAUSE;
        case SDL_SCANCODE_INSERT:       return VK_INSERT;
        case SDL_SCANCODE_HOME:         return VK_HOME;
        case SDL_SCANCODE_PAGEUP:       return VK_PRIOR;
        case SDL_SCANCODE_DELETE:       return VK_DELETE;
        case SDL_SCANCODE_END:          return VK_END;
        case SDL_SCANCODE_PAGEDOWN:     return VK_NEXT;
        case SDL_SCANCODE_RIGHT:        return VK_RIGHT;
        case SDL_SCANCODE_LEFT:         return VK_LEFT;
        case SDL_SCANCODE_DOWN:         return VK_DOWN;
        case SDL_SCANCODE_UP:           return VK_UP;
        case SDL_SCANCODE_NUMLOCKCLEAR: return VK_NUMLOCK;
        case SDL_SCANCODE_KP_DIVIDE:    return VK_DIVIDE;
        case SDL_SCANCODE_KP_MULTIPLY:  return VK_MULTIPLY;
        case SDL_SCANCODE_KP_MINUS:     return VK_SUBTRACT;
        case SDL_SCANCODE_KP_PLUS:      return VK_ADD;
        case SDL_SCANCODE_KP_0:         return VK_NUMPAD0;
        case SDL_SCANCODE_KP_PERIOD:    return VK_DECIMAL;
        case SDL_SCANCODE_APPLICATION:  return VK_APPS;
        case SDL_SCANCODE_LCTRL:
        case SDL_SCANCODE_RCTRL:        return VK_CONTROL;
        case SDL_SCANCODE_LSHIFT:
        case SDL_SCANCODE_RSHIFT:       return VK_SHIFT;
        case SDL_SCANCODE_LALT:
        case SDL_SCANCODE_RALT:         return VK_MENU;
#ifdef __APPLE__
        case SDL_SCANCODE_LGUI:                                     // CMD does on a Mac what CTRL does elsewhere;
        case SDL_SCANCODE_RGUI:         return VK_CONTROL;          // CTRL goes on doing it too
#else
        case SDL_SCANCODE_LGUI:         return VK_LWIN;
        case SDL_SCANCODE_RGUI:         return VK_RWIN;
#endif
        case SDL_SCANCODE_AC_BACK:      return VK_BROWSER_BACK;
        case SDL_SCANCODE_AC_FORWARD:   return VK_BROWSER_FORWARD;
        default:                        return 0;
        }
    }

    // Windows follows these keys' WM_KEYDOWN with a WM_CHAR, and the text editors act on it (Enter,
    // Escape). SDL's text events carry printable text only, so the control characters are made here.
    uint32_t ControlCharFor(uint32_t nVK)
    {
        switch (nVK)
        {
        case VK_RETURN: return 13;
        case VK_ESCAPE: return 27;
        case VK_BACK:   return 8;
        case VK_TAB:    return 9;
        }

        if (nVK >= 'A' && nVK <= 'Z' && gInput.IsKeyDown(VK_CONTROL) && !gInput.IsKeyDown(VK_MENU))
            return nVK - 'A' + 1;   // ctrl+C is 3, as WM_CHAR has it
        return 0;
    }

    void OnText(const char* pUTF8)
    {
        for (const uint8_t* p = (const uint8_t*)pUTF8; *p; )
        {
            uint32_t c = *p++;
            int nMore = (c >= 0xf0) ? 3 : (c >= 0xe0) ? 2 : (c >= 0xc0) ? 1 : 0;
            if (nMore)
                c &= (0x3f >> nMore);
            for (; nMore > 0 && (*p & 0xc0) == 0x80; nMore--)
                c = (c << 6) | (*p++ & 0x3f);
            gInput.OnChar(c);
        }
    }


    // Cursors ---------------------------------------------------------------------------------------

    // nHotX/nHotY are in the SVG's own 24 x 24 units.
    SDL_Cursor* CursorFromSVG(const string& sFile, int64_t nHotX, int64_t nHotY)
    {
        const int64_t nSide = 32 * std::max<int64_t>(gnDPI, 96) / 96;

        ZBuffer image;
        image.Init(nSide, nSide);
        image.Fill(0);
        if (!image.LoadBuffer(sFile) || image.GetArea().Width() != nSide || image.GetArea().Height() != nSide)
            return nullptr;

        SDL_Surface* pSurface = SDL_CreateSurfaceFrom((int)nSide, (int)nSide, SDL_PIXELFORMAT_ARGB8888, image.GetPixels(), (int)(nSide * 4));
        if (!pSurface)
            return nullptr;

        SDL_Cursor* pCursor = SDL_CreateColorCursor(pSurface, (int)(nHotX * nSide / 24), (int)(nHotY * nSide / 24));
        SDL_DestroySurface(pSurface);
        return pCursor;
    }

    // The app's res/appicon.png, when it has one, for the title bar and the task switcher. Needs the
    // app's res folder, so it is set after the app has initialized.
    void SetAppIcon()
    {
        ZBuffer icon;
        if (!icon.LoadBuffer((string)gRegistry["apppath"] + "/res/appicon.png"))
            return;

        const ZRect rArea(icon.GetArea());
        SDL_Surface* pSurface = SDL_CreateSurfaceFrom((int)rArea.Width(), (int)rArea.Height(), SDL_PIXELFORMAT_ARGB8888, icon.GetPixels(), (int)(rArea.Width() * 4));
        if (!pSurface)
            return;
        SDL_SetWindowIcon(gpWindow, pSurface);
        SDL_DestroySurface(pSurface);
    }

    SDL_Cursor* CursorFor(eCursor cursor)
    {
        if (!gpCursors[kCursorArrow])
        {
            const string sRes = (string)gRegistry["apppath"] + "/res/";

            gpCursors[kCursorArrow] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
            gpCursors[kCursorHand] = CursorFromSVG(sRes + "cursor_hand.svg", 12, 13);
            gpCursors[kCursorCrop] = CursorFromSVG(sRes + "cursor_crop.svg", 7, 7);
            gpCursors[kCursorZoom] = CursorFromSVG(sRes + "cursor_zoom.svg", 10, 10);
            gpCursors[kCursorSizeWE] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_EW_RESIZE);
            gpCursors[kCursorSizeNS] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NS_RESIZE);
            gpCursors[kCursorSizeNWSE] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NWSE_RESIZE);
            gpCursors[kCursorSizeNESW] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_NESW_RESIZE);
            gpCursors[kCursorRotate] = CursorFromSVG(sRes + "cursor_rotate.svg", 12, 12);
            gpCursors[kCursorPoint] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);

            if (!gpCursors[kCursorHand])
                gpCursors[kCursorHand] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
            if (!gpCursors[kCursorCrop])
                gpCursors[kCursorCrop] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
            if (!gpCursors[kCursorZoom])
                gpCursors[kCursorZoom] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
            if (!gpCursors[kCursorRotate])
                gpCursors[kCursorRotate] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_MOVE);
        }

        return gpCursors[(cursor >= 0 && cursor < kCursorCount) ? cursor : kCursorArrow];
    }

    // Every pass of the main loop: a modifier going down with the mouse standing still changes the
    // cursor too. SDL only shows it while the mouse is over the window, so no hit testing here.
    void UpdateCursor()
    {
        const ZWinPin win(gInput.CursorWin());
        const eCursor wanted = win ? win->CursorWanted() : kCursorArrow;
        if (wanted == gCursorShown && gpCursors[kCursorArrow])
            return;

        gCursorShown = wanted;
        if (wanted == kCursorNone)
        {
            SDL_HideCursor();
            return;
        }
        SDL_SetCursor(CursorFor(wanted));
        SDL_ShowCursor();
    }


    // Window ----------------------------------------------------------------------------------------

    bool IsFullscreen() { return (SDL_GetWindowFlags(gpWindow) & SDL_WINDOW_FULLSCREEN) != 0; }

    // The height, in pixels, of the display the window is on: what gM is measured from.
    int64_t WindowMonitorHeight()
    {
        const SDL_DisplayMode* pMode = gpWindow ? SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(gpWindow)) : nullptr;
        if (!pMode)
            return 0;
        return (int64_t)(pMode->h * (pMode->pixel_density > 0.0f ? pMode->pixel_density : 1.0f) + 0.5f);
    }

    void SaveArea(const string& sPrefix, const ZRect& r)
    {
        gRegistry.Set("appwin", sPrefix + "l", r.left);
        gRegistry.Set("appwin", sPrefix + "t", r.top);
        gRegistry.Set("appwin", sPrefix + "r", r.right);
        gRegistry.Set("appwin", sPrefix + "b", r.bottom);
    }

    // What a maximized or full screen window is restored to, brought along to the monitor it is on
    // now: the next launch opens there.
    void CarryWindowedArea()
    {
        const SDL_Rect rWas = { (int)grWindowedArea.left, (int)grWindowedArea.top, (int)grWindowedArea.Width(), (int)grWindowedArea.Height() };
        const SDL_DisplayID from = SDL_GetDisplayForRect(&rWas);
        const SDL_DisplayID to = SDL_GetDisplayForWindow(gpWindow);
        SDL_Rect rFrom = {}, rTo = {};
        if (from == to || !SDL_GetDisplayUsableBounds(from, &rFrom) || !SDL_GetDisplayUsableBounds(to, &rTo))
            return;
        grWindowedArea = ZScreens::CarriedTo(grWindowedArea, ZRect(rFrom.x, rFrom.y, rFrom.x + rFrom.w, rFrom.y + rFrom.h), ZRect(rTo.x, rTo.y, rTo.x + rTo.w, rTo.y + rTo.h));
        SaveArea("window_", grWindowedArea);
    }

    // Position and size, in SDL's window coordinates, as the next launch should restore them.
    void SavePlacementToRegistry()
    {
        const SDL_WindowFlags flags = gpWindow ? SDL_GetWindowFlags(gpWindow) : 0;
        if (!gpWindow || (flags & SDL_WINDOW_MINIMIZED))
            return;
        const bool bMaximized = (flags & SDL_WINDOW_MAXIMIZED) != 0;
        if (!IsFullscreen())
            gRegistry.Set("appwin", "maximized", bMaximized);
        if (bMaximized || IsFullscreen())
            CarryWindowedArea();
        if (bMaximized)
            return;

        int x = 0, y = 0, w = 0, h = 0;
        SDL_GetWindowPosition(gpWindow, &x, &y);
        SDL_GetWindowSize(gpWindow, &w, &h);
        if (w <= 0 || h <= 0)
            return;

        const bool bFull = IsFullscreen();
        ZRect& rTarget = bFull ? grFullScreenArea : grWindowedArea;
        rTarget.Set(x, y, x + w, y + h);

        SaveArea(bFull ? "full_" : "window_", rTarget);
    }

    void SwitchFullscreen(bool bFullscreen)
    {
        if (IsFullscreen() == bFullscreen)
            return;

        SDL_SetWindowFullscreen(gpWindow, bFullscreen);     // borderless, at the desktop's mode
        gGraphicSystem.mbFullScreen = bFullscreen;
        gbWindowSizeChanged = true;
    }

    void HandleWindowSizeChanged()
    {
        if (!gpGraphicSystem || !gpGraphicSystem->GetScreenBuffer() || !gpMainWin)
            return;

        gbWindowSizeChanged = false;
        SavePlacementToRegistry();

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(gpWindow, &w, &h);
        gfPixelDensity = SDL_GetWindowPixelDensity(gpWindow);

        const bool bWasRenderingDisabled = !gbRenderingEnabled;
        gbRenderingEnabled = w > 0 && h > 0 && !(SDL_GetWindowFlags(gpWindow) & SDL_WINDOW_MINIMIZED);
        if (!gbRenderingEnabled)
            return;

        gbFullPresent = true;       // a resized window surface starts out empty
        if (bWasRenderingDisabled)
            gGraphicSystem.GetScreenBuffer()->SetVisibilityComputingFlag(true);

        // A window moved to a display of another height is restyled for it, same size or not.
        const int64_t nMonitorH = WindowMonitorHeight();
        if (grFullArea.right != w || grFullArea.bottom != h || nMonitorH != gnMonitorHeight)
        {
            grFullArea.Set(0, 0, w, h);
            gnMonitorHeight = nMonitorH;
            ZGUI::ComputeLooks();

            gRegistry.Set("appwin", "fullscreen", gGraphicSystem.mbFullScreen);

            ZRect rCanvas(ZScreens::Canvas());     // the other monitors' regions move with our right edge
            gpGraphicSystem->HandleModeChanges(rCanvas);
            gpMainWin->SetArea(grFullArea);
            gpMainWin->PostComputeLooks();
            if (!gExtras.empty())
                gMessageSystem.Post(ZMessage("screens_moved"));

            gGraphicSystem.GetScreenBuffer()->SetVisibilityComputingFlag(true);
        }
    }

    // Other monitors --------------------------------------------------------------------------------

    // The monitors in ZScreens' order: the primary, then the rest from left to right.
    std::vector<SDL_DisplayID> Displays()
    {
        std::vector<SDL_DisplayID> ids;
        int nCount = 0;
        if (SDL_DisplayID* pIDs = SDL_GetDisplays(&nCount))
        {
            ids.assign(pIDs, pIDs + nCount);
            SDL_free(pIDs);
        }

        // Not the ones X has switched off (see ZX11Monitors.cpp). By position: a mirrored one is one place.
        if (!gX11Monitors.empty())
        {
            std::erase_if(ids, [](SDL_DisplayID id)
            {
                SDL_Rect r = {};
                SDL_GetDisplayBounds(id, &r);
                return std::none_of(gX11Monitors.begin(), gX11Monitors.end(), [&r](const ZRect& m) { return m.left == r.x && m.top == r.y; });
            });
        }

        const SDL_DisplayID primary = SDL_GetPrimaryDisplay();
        std::stable_sort(ids.begin(), ids.end(), [&](SDL_DisplayID a, SDL_DisplayID b)
        {
            if ((a == primary) != (b == primary))
                return a == primary;
            SDL_Rect ra = {}, rb = {};
            SDL_GetDisplayBounds(a, &ra);
            SDL_GetDisplayBounds(b, &rb);
            return ra.x != rb.x ? ra.x < rb.x : ra.y < rb.y;
        });
        if (ids.size() > (size_t)ZScreens::kMaxScreens)
            ids.resize((size_t)ZScreens::kMaxScreens);
        return ids;
    }

    ExtraWindow* ExtraFor(SDL_WindowID id)
    {
        for (ExtraWindow& extra : gExtras)
        {
            if (SDL_GetWindowID(extra.pWindow) == id)
                return &extra;
        }
        return nullptr;
    }

    string ExtraTitle(int64_t nScreen, const string& sTitle)
    {
        return string(kAppName) + " - " + (sTitle.empty() ? "Monitor " + std::to_string(nScreen) : sTitle);
    }

    void OpenExtra(int64_t nScreen, SDL_DisplayID display, bool bFullscreen)
    {
        ExtraWindow extra;
        extra.nScreen = nScreen;
        extra.bFullscreen = bFullscreen;
        SDL_GetDisplayBounds(display, &extra.rBounds);
        SDL_Rect r = extra.rBounds;
        if (!bFullscreen)
            SDL_GetDisplayUsableBounds(display, &r);

        extra.sTitle = ZScreens::Title(nScreen);
        const string sTitle(ExtraTitle(nScreen, extra.sTitle));
        const SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN | (bFullscreen ? SDL_WINDOW_BORDERLESS : 0);
        extra.pWindow = SDL_CreateWindow(sTitle.c_str(), r.w, r.h, flags);
        if (!extra.pWindow)
        {
            ZERROR("SDL_CreateWindow failed for monitor ", nScreen, ": ", SDL_GetError());
            return;
        }
        SDL_SetWindowPosition(extra.pWindow, r.x, r.y);
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, gbDragHeld ? "0" : "1");       // the pointer would be let go of
        SDL_ShowWindow(extra.pWindow);
        SDL_SyncWindow(extra.pWindow);      // in place first: in full screen on the main window's monitor, it would minimize that
        if (bFullscreen)
            SDL_SetWindowFullscreen(extra.pWindow, true);
        else
            SDL_MaximizeWindow(extra.pWindow);
        SDL_StartTextInput(extra.pWindow);
        gExtras.push_back(extra);
        if (!gbDragHeld)
            SDL_RaiseWindow(gpWindow);      // the keyboard stays where it was
    }

    // SyncScreens replaces it. One that was hidden comes back this way: shown again in full screen it
    // would land on the main window's monitor and minimize that.
    void Reopen(ExtraWindow& extra)
    {
        extra.rBounds = {};
        gbScreensDirty = true;
    }

    // A window in full screen whose monitor goes away lands on another, and SDL minimizes the one in
    // full screen there. Nobody asked for that: once the monitors have settled, it comes back.
    void RestorePushed()
    {
        if (gnScreensMS == 0 || SDL_GetTicks() - gnScreensMS < kScreensSettleMS)
            return;
        const bool bPushed = gnMinimizedMS + kScreensSettleMS > gnScreensMS;
        gnScreensMS = 0;
        gnMinimizedMS = 0;
        if (!bPushed)
            return;

        const SDL_WindowFlags kPushed = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MINIMIZED;
        for (ExtraWindow& extra : gExtras)
        {
            if ((SDL_GetWindowFlags(extra.pWindow) & kPushed) == kPushed)
                Reopen(extra);
        }
        if ((SDL_GetWindowFlags(gpWindow) & kPushed) == kPushed)
            SDL_RestoreWindow(gpWindow);
    }

    // The main window to another monitor as it is: in full screen, maximized, or at the same place in it.
    // It is moved as a plain window, so what it is restored to goes along, and the next launch.
    void MoveToScreen(int64_t nScreen)
    {
        const std::vector<SDL_DisplayID> displays(Displays());
        const SDL_DisplayID from = SDL_GetDisplayForWindow(gpWindow);
        const SDL_WindowFlags flags = SDL_GetWindowFlags(gpWindow);
        if (nScreen < 1 || nScreen > (int64_t)displays.size() || displays[nScreen - 1] == from || (flags & SDL_WINDOW_MINIMIZED))
            return;

        SDL_Rect rFrom = {}, rTo = {};
        if (!SDL_GetDisplayUsableBounds(from, &rFrom) || !SDL_GetDisplayUsableBounds(displays[nScreen - 1], &rTo))
            return;

        if (flags & SDL_WINDOW_FULLSCREEN)
            SDL_SetWindowFullscreen(gpWindow, false);
        if (flags & SDL_WINDOW_MAXIMIZED)
            SDL_RestoreWindow(gpWindow);
        SDL_SyncWindow(gpWindow);

        int x = 0, y = 0, w = 0, h = 0, nTop = 0, nLeft = 0, nBottom = 0, nRight = 0;
        SDL_GetWindowPosition(gpWindow, &x, &y);
        SDL_GetWindowSize(gpWindow, &w, &h);
        SDL_GetWindowBordersSize(gpWindow, &nTop, &nLeft, &nBottom, &nRight);
        const ZRect r(ZScreens::CarriedTo(ZRect(x - nLeft, y - nTop, x + w + nRight, y + h + nBottom),
            ZRect(rFrom.x, rFrom.y, rFrom.x + rFrom.w, rFrom.y + rFrom.h), ZRect(rTo.x, rTo.y, rTo.x + rTo.w, rTo.y + rTo.h)));
        SDL_SetWindowSize(gpWindow, (int)r.Width() - nLeft - nRight, (int)r.Height() - nTop - nBottom);
        SDL_SetWindowPosition(gpWindow, (int)r.left + nLeft, (int)r.top + nTop);
        SDL_SyncWindow(gpWindow);
        SavePlacementToRegistry();

        if (flags & SDL_WINDOW_MAXIMIZED)
            SDL_MaximizeWindow(gpWindow);
        if (flags & SDL_WINDOW_FULLSCREEN)
            SDL_SetWindowFullscreen(gpWindow, true);
        gbWindowSizeChanged = true;
        gbScreensDirty = true;
    }

    // Opens, closes and measures the windows on the other monitors, for what the app wants and what
    // is plugged in now. Cheap when nothing moved: the main loop calls it every pass.
    void SyncScreens()
    {
        if (!gpGraphicSystem || !gpGraphicSystem->GetScreenBuffer() || !gpMainWin)
            return;

        // SDL says nothing of a monitor switched off but still plugged in, so X is asked, now and then.
        if (const uint64_t nNow = SDL_GetTicks(); gnX11CheckedMS == 0 || nNow - gnX11CheckedMS > 1500)
        {
            gnX11CheckedMS = nNow;
            std::vector<ZRect> monitors(X11Monitors(SDL_GetPointerProperty(SDL_GetWindowProperties(gpWindow), SDL_PROP_WINDOW_X11_DISPLAY_POINTER, nullptr)));
            if (monitors != gX11Monitors)
            {
                gX11Monitors = std::move(monitors);
                gnScreensMS = nNow;
                gbScreensDirty = true;
            }
        }

        RestorePushed();

        for (ExtraWindow& extra : gExtras)
        {
            const string sTitle(ZScreens::Title(extra.nScreen));
            if (sTitle != extra.sTitle)
            {
                extra.sTitle = sTitle;
                SDL_SetWindowTitle(extra.pWindow, ExtraTitle(extra.nScreen, sTitle).c_str());
            }
        }

        if (!gbScreensDirty && ZScreens::Wanted() == gnScreensShown)
            return;
        gbScreensDirty = false;

        const std::vector<SDL_DisplayID> displays(Displays());
        if (displays.empty())
            return;         // between display modes: the change that ends it comes back here
        const SDL_DisplayID mainDisplay = SDL_GetDisplayForWindow(gpWindow);
        const auto itMain = std::find(displays.begin(), displays.end(), mainDisplay);
        const bool bFullscreen = IsFullscreen();
        bool bChanged = ZScreens::SetScreens((int64_t)displays.size(), itMain == displays.end() ? 1 : (itMain - displays.begin()) + 1, bFullscreen);

        const uint32_t nWanted = ZScreens::Wanted();
        for (size_t i = gExtras.size(); i-- > 0; )
        {
            const ExtraWindow& extra = gExtras[i];
            bool bKeep = (nWanted & (1u << extra.nScreen)) != 0 && extra.bFullscreen == bFullscreen;
            if (bKeep)
            {
                SDL_Rect r = {};
                SDL_GetDisplayBounds(displays[extra.nScreen - 1], &r);
                bKeep = SDL_RectsEqual(&r, &extra.rBounds);     // a monitor moved or resized gets a new one
            }
            if (!bKeep)
            {
                bChanged |= ZScreens::SetAreaSize(extra.nScreen, 0, 0);
                SDL_DestroyWindow(extra.pWindow);
                gExtras.erase(gExtras.begin() + i);
            }
        }
        for (int64_t n = 1; n <= (int64_t)displays.size(); n++)
        {
            if ((nWanted & (1u << n)) && std::none_of(gExtras.begin(), gExtras.end(), [n](const ExtraWindow& e) { return e.nScreen == n; }))
                OpenExtra(n, displays[n - 1], bFullscreen);
        }
        gnScreensShown = nWanted;

        for (const ExtraWindow& extra : gExtras)
        {
            int w = 0, h = 0;
            SDL_GetWindowSizeInPixels(extra.pWindow, &w, &h);
            if (w > 0 && h > 0)
                bChanged |= ZScreens::SetAreaSize(extra.nScreen, w, h);
        }

        if (bChanged)
        {
            ZRect rCanvas(ZScreens::Canvas());
            gpGraphicSystem->HandleModeChanges(rCanvas);
            gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
            gbFullPresent = true;
            gMessageSystem.Post(ZMessage("screens_changed"));
        }
    }

#ifdef _WIN64
    WNDPROC gpSDLWndProc = nullptr;

    // What SDL has no event for. These messages are sent, not posted, so its message hook doesn't see them either.
    LRESULT CALLBACK SentWndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
    {
        if (message == WM_COPYDATA && ZOneInstance::Received(hWnd, lParam))
            return TRUE;
        // Signing out or shutting down: the process can be ended as soon as this returns.
        if (message == WM_ENDSESSION && wParam)
        {
            gbApplicationExiting = true;
            ZFrameworkApp::Shutdown();
            TerminateProcess(GetCurrentProcess(), 0);
        }
        return CallWindowProcW(gpSDLWndProc, hWnd, message, wParam, lParam);
    }

    // Where a saved window (the inside of it) can go now: as it was, as long as its title bar is on
    // some monitor to be taken hold of. With that monitor gone since, or smaller, it is moved onto
    // the nearest one, no larger than that. Elsewhere the window manager sees to it.
    ZRect ReachablePlacement(const ZRect& rSaved)
    {
        const int nCaption = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYSIZEFRAME);
        const SDL_Rect rTitle = { (int)rSaved.left, (int)rSaved.top - nCaption, (int)rSaved.Width(), nCaption };
        SDL_Rect rWork, rSeen;
        const SDL_DisplayID title = SDL_GetDisplayForRect(&rTitle);
        if (!title || !SDL_GetDisplayUsableBounds(title, &rWork))
            return rSaved;
        if (SDL_GetRectIntersection(&rTitle, &rWork, &rSeen) && rSeen.w >= 100 && rSeen.h >= nCaption / 2)
            return rSaved;

        const int64_t nW = std::min<int64_t>(rSaved.Width(), rWork.w);
        const int64_t nH = std::min<int64_t>(rSaved.Height(), rWork.h - nCaption);
        const int64_t nLeft = std::clamp<int64_t>(rSaved.left, rWork.x, rWork.x + rWork.w - nW);
        const int64_t nTop = std::clamp<int64_t>(rSaved.top, rWork.y + nCaption, rWork.y + rWork.h - nH);
        return ZRect(nLeft, nTop, nLeft + nW, nTop + nH);
    }
#endif

    bool InitWindow(int argc, char* argv[])
    {
        SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");    // a click on the other monitor's window acts, not only activates it
        SDL_SetHint(SDL_HINT_MAC_CTRL_CLICK_EMULATE_RIGHT_CLICK, "1");
#ifdef SDL_PLATFORM_LINUX
        SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "x11,wayland");      // Wayland doesn't let an app place its windows, XWayland does
#endif
        if (!SDL_Init(SDL_INIT_VIDEO))
        {
            ZERROR("SDL_Init failed: ", SDL_GetError());
            return false;
        }

        const char* pDriver = SDL_GetCurrentVideoDriver();
        if (pDriver && std::string(pDriver) == "x11")
            SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");    // shared memory rather than a texture

        const SDL_DisplayID display = SDL_GetPrimaryDisplay();
        const float fScale = SDL_GetDisplayContentScale(display);
        gnDPI = (int64_t)(96.0f * (fScale > 0.0f ? fScale : 1.0f) + 0.5f);

        SDL_Rect rDisplay = { 0, 0, 1920, 1080 };
        SDL_GetDisplayBounds(display, &rDisplay);
        grFullScreenArea.Set(rDisplay.x, rDisplay.y, rDisplay.x + rDisplay.w, rDisplay.y + rDisplay.h);
        grWindowedArea.Set(0, 0, rDisplay.w * 3 / 4, rDisplay.h * 3 / 4);
        grWindowedArea.Move(rDisplay.x + (rDisplay.w - grWindowedArea.Width()) / 2, rDisplay.y + (rDisplay.h - grWindowedArea.Height()) / 2);

        if (!gRegistry.Get("appwin", "window_l", grWindowedArea.left))
            gRegistry.SetDefault("appwin", "window_l", grWindowedArea.left);
        if (!gRegistry.Get("appwin", "window_t", grWindowedArea.top))
            gRegistry.SetDefault("appwin", "window_t", grWindowedArea.top);
        if (!gRegistry.Get("appwin", "window_r", grWindowedArea.right))
            gRegistry.SetDefault("appwin", "window_r", grWindowedArea.right);
        if (!gRegistry.Get("appwin", "window_b", grWindowedArea.bottom))
            gRegistry.SetDefault("appwin", "window_b", grWindowedArea.bottom);
        if (!gRegistry.Get("appwin", "fullscreen", gGraphicSystem.mbFullScreen))
            gRegistry.SetDefault("appwin", "fullscreen", gGraphicSystem.mbFullScreen);

        CLP::CLI_Parser parser;
        int64_t width = 0;
        int64_t height = 0;
        parser.RegisterParam(CLP::ParamDesc("width", &width, CLP::kNamed));
        parser.RegisterParam(CLP::ParamDesc("height", &height, CLP::kNamed));
        parser.RegisterParam(CLP::ParamDesc("fullscreen", &gGraphicSystem.mbFullScreen, CLP::kNamed));
        parser.Parse(argc, argv);
        if (parser.GetParamWasFound("width"))
            grWindowedArea.right = grWindowedArea.left + width;
        if (parser.GetParamWasFound("height"))
            grWindowedArea.bottom = grWindowedArea.top + height;
#ifdef _WIN64
        grWindowedArea = ReachablePlacement(grWindowedArea);
#endif

        SDL_WindowFlags flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | SDL_WINDOW_HIDDEN;
        if (gGraphicSystem.mbFullScreen)
            flags |= SDL_WINDOW_FULLSCREEN;

        // Full screen is entered on the monitor the window is on: when it was on another than the
        // window's own place, the window starts in the middle of that one.
        ZRect rStart(grWindowedArea);
        ZRect rFull;
        if (gGraphicSystem.mbFullScreen &&
            gRegistry.Get("appwin", "full_l", rFull.left) && gRegistry.Get("appwin", "full_t", rFull.top) &&
            gRegistry.Get("appwin", "full_r", rFull.right) && gRegistry.Get("appwin", "full_b", rFull.bottom))
        {
            auto DisplayAt = [](const ZRect& r)
            {
                const SDL_Rect area = { (int)r.left, (int)r.top, (int)r.Width(), (int)r.Height() };
                return SDL_GetDisplayForRect(&area);
            };
            const SDL_DisplayID full = DisplayAt(rFull);
            SDL_Rect bounds;
            if (full && full != DisplayAt(grWindowedArea) && SDL_GetDisplayBounds(full, &bounds))
                rStart.Move(bounds.x + (bounds.w - rStart.Width()) / 2, bounds.y + (bounds.h - rStart.Height()) / 2);
        }

        // Created where it goes: moved there afterwards, Windows would resize it for a monitor of
        // another scale and leave it a little higher at each start.
        SDL_PropertiesID props = SDL_CreateProperties();
        SDL_SetStringProperty(props, SDL_PROP_WINDOW_CREATE_TITLE_STRING, kAppName);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_X_NUMBER, rStart.left);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_Y_NUMBER, rStart.top);
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, rStart.Width());
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, rStart.Height());
        SDL_SetNumberProperty(props, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, (Sint64)flags);
        gpWindow = SDL_CreateWindowWithProperties(props);
        SDL_DestroyProperties(props);
        if (!gpWindow)
        {
            ZERROR("SDL_CreateWindow failed: ", SDL_GetError());
            return false;
        }

#ifdef _WIN64
        ghWnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(gpWindow), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
        gGraphicSystem.SetHWND(ghWnd);
        gpSDLWndProc = (WNDPROC)SetWindowLongPtrW(ghWnd, GWLP_WNDPROC, (LONG_PTR)&SentWndProc);
#endif

        gfPixelDensity = SDL_GetWindowPixelDensity(gpWindow);
        // 1600 x 1024 on a 4K monitor, and the same share of a smaller one, as on Windows.
        const int64_t nMinFrom = WindowMonitorHeight() > 0 ? std::min<int64_t>(2160, WindowMonitorHeight()) : 2160;
        SDL_SetWindowMinimumSize(gpWindow, (int)(1600 * nMinFrom / 2160 / gfPixelDensity), (int)(1024 * nMinFrom / 2160 / gfPixelDensity));
        SDL_ShowWindow(gpWindow);
        bool bMaximized = false;
        gRegistry.Get("appwin", "maximized", bMaximized);
        if (bMaximized && !gGraphicSystem.mbFullScreen && !parser.GetParamWasFound("width") && !parser.GetParamWasFound("height"))
        {
            SDL_SyncWindow(gpWindow);       // in place first: it is maximized on the monitor it is on
            SDL_MaximizeWindow(gpWindow);
            SDL_SyncWindow(gpWindow);
        }
        SDL_RaiseWindow(gpWindow);
        SDL_StartTextInput(gpWindow);

        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(gpWindow, &w, &h);
        grFullArea.Set(0, 0, w, h);
        gnMonitorHeight = WindowMonitorHeight();
        return true;
    }


    // Events ----------------------------------------------------------------------------------------

    // A point in one of our windows, in the screen buffer's space.
    ZPoint ToCanvas(SDL_WindowID id, float x, float y)
    {
        if (const ExtraWindow* pExtra = ExtraFor(id))
        {
            const float fDensity = SDL_GetWindowPixelDensity(pExtra->pWindow);
            const ZRect r(ZScreens::Area(pExtra->nScreen));
            return ZPoint(r.left + (int64_t)(x * fDensity), r.top + (int64_t)(y * fDensity));
        }
        return ZPoint((int64_t)(x * gfPixelDensity), (int64_t)(y * gfPixelDensity));
    }

    // A drag between monitors (ZScreens::BeginDrag). SDL keeps the pointer for the window the button went
    // down in, wherever it goes; each position is put in the region of the monitor it is on.
    //
    // Where a point of the desktop is in the screen buffer: the nearest one of the window we have on that
    // monitor. A monitor without one is given one, and until that is up the pointer stays where it was.
    ZPoint DragPoint(const SDL_Point& pt)
    {
        const std::vector<SDL_DisplayID> displays(Displays());
        const int64_t nScreen = (std::find(displays.begin(), displays.end(), SDL_GetDisplayForPoint(&pt)) - displays.begin()) + 1;
        SDL_Window* pWindow = gpWindow;
        ZRect rRegion(grFullArea);
        if (nScreen <= (int64_t)displays.size())
        {
            SDL_Rect r = {};
            SDL_GetWindowPosition(gpWindow, &r.x, &r.y);
            SDL_GetWindowSize(gpWindow, &r.w, &r.h);
            const bool bOverMain = SDL_PointInRect(&pt, &r);        // it can reach over to another monitor
            const bool bOnMain = nScreen == ZScreens::MainScreen();

            const auto it = std::find_if(gExtras.begin(), gExtras.end(), [nScreen](const ExtraWindow& e) { return e.nScreen == nScreen; });
            const ZRect rScreen(ZScreens::Area(nScreen));
            if (it != gExtras.end() && rScreen.Width() > 0)
            {
                // With both on one monitor, the one in front: the drag began in it, or it has the focus.
                if (!bOnMain || !bOverMain || SDL_GetKeyboardFocus() == it->pWindow)
                {
                    pWindow = it->pWindow;
                    rRegion = rScreen;
                }
            }
            else if (!bOnMain && !bOverMain)
            {
                ZScreens::DragOver(nScreen);
                return gInput.lastMouseMove;
            }
        }

        int wx = 0, wy = 0;
        SDL_GetWindowPosition(pWindow, &wx, &wy);
        const float fDensity = SDL_GetWindowPixelDensity(pWindow);
        return ZPoint(rRegion.left + std::clamp<int64_t>((int64_t)((pt.x - wx) * fDensity), 0, rRegion.Width() - 1),
                      rRegion.top + std::clamp<int64_t>((int64_t)((pt.y - wy) * fDensity), 0, rRegion.Height() - 1));
    }

    // Every pass of the main loop: opening a window moves the regions under a pointer that isn't moving.
    void SyncDrag()
    {
        if (!ZScreens::Dragging() || !gInput.lButtonDown)
        {
            if (gbDragHeld)
                SDL_CaptureMouse(false);
            gbDragHeld = false;
            return;
        }

        if (!gbDragHeld)
        {
            gbDragHeld = true;
            gbDragMoved = false;
            SDL_CaptureMouse(true);
        }
        if (gbDragMoved)
        {
            const ZPoint at(DragPoint(gDragAt));
            gInput.OnMouseMove(at.x, at.y);     // nothing, if it is where it was
        }
    }

    // Where the mouse is, from an event of the window id.
    ZPoint MousePoint(SDL_WindowID id, float x, float y)
    {
        SDL_Window* pWindow = SDL_GetWindowFromID(id);
        if (!gbDragHeld || !pWindow)
            return ToCanvas(id, x, y);

        int wx = 0, wy = 0;
        SDL_GetWindowPosition(pWindow, &wx, &wy);
        gDragAt = { wx + (int)std::floor(x), wy + (int)std::floor(y) };
        gbDragMoved = true;
        return DragPoint(gDragAt);
    }

    // What happens to a window on another monitor. The keyboard, the mouse and the focus are handled
    // with the main window's. True if there is nothing more to do.
    bool HandleExtraEvent(const SDL_Event& e)
    {
        const ExtraWindow* pExtra = ExtraFor(e.window.windowID);
        if (!pExtra)
            return false;

        switch (e.type)
        {
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            gMessageSystem.Post(ZMessage("screen_closed", "screen", SH::FromInt(pExtra->nScreen)));
            return true;
        case SDL_EVENT_WINDOW_EXPOSED:
            gbFullPresent = true;
            return true;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            return false;
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            return true;
        default:
            gbScreensDirty = true;      // its size, most likely
            gbFullPresent = true;
            return true;
        }
    }

    void OnKeyDown(const SDL_KeyboardEvent& k)
    {
        const uint32_t nVK = VKFromSDL(k);
        if (!nVK)
            return;

#ifdef __APPLE__
        // The menu bar's own keys (SDL's menu): quit, close, minimize, hide, CTRL+CMD+F for full screen, and
        // the system's CMD+` for the next window. They get here first, and CMD+M is not the app's M.
        if (k.mod & SDL_KMOD_GUI)
        {
            if (nVK == 'Q' || nVK == 'W' || nVK == 'M' || nVK == 'H' || nVK == VK_OEM_3 || (nVK == 'F' && (k.mod & SDL_KMOD_CTRL)))
                return;
        }
#endif

        gInput.OnKeyDown(nVK);

        if ((nVK == VK_RETURN && gInput.IsKeyDown(VK_MENU)) || nVK == VK_F11)   // alt-enter, or F11 as browsers have it
            SwitchFullscreen(!IsFullscreen());
        else if (nVK == 'F' && gInput.IsKeyDown(VK_CONTROL) && gInput.mbCtrlFFullscreen)
            SwitchFullscreen(!IsFullscreen());
        else if (nVK == VK_OEM_3 && gInput.IsKeyDown(VK_CONTROL) && gInput.mbDeveloperKeys)     // with CTRL, as on Windows: the key types a letter on some keyboards
            gMessageSystem.Post(ZMessage("toggleconsole"));
        else if (nVK == 'O' && gInput.mbDeveloperKeys)
            gMessageSystem.Post(ZMessage("{toggleoverlay;target=MainAppMessageTarget}"));
        else if (nVK == 'L' && gInput.IsKeyDown(VK_CONTROL) && gInput.mbDeveloperKeys)
            SDL_OpenURL(("file:///" + gLogger.msLogFilename).c_str());

        if (const uint32_t c = ControlCharFor(nVK))
            gInput.OnChar(c);
    }

    void HandleEvent(const SDL_Event& e, bool& bFirstDrop)
    {
        if (e.type == SDL_EVENT_WINDOW_MINIMIZED)
            gnMinimizedMS = SDL_GetTicks();
        if ((e.type >= SDL_EVENT_DISPLAY_FIRST && e.type <= SDL_EVENT_DISPLAY_LAST) || e.type == SDL_EVENT_WINDOW_DISPLAY_CHANGED || e.type == SDL_EVENT_WINDOW_ICCPROF_CHANGED
            || e.type == SDL_EVENT_WINDOW_HDR_STATE_CHANGED || e.type == SDL_EVENT_WINDOW_SHOWN || e.type == SDL_EVENT_WINDOW_FOCUS_GAINED)
            gbMonitorColorsDirty = true;
        if (e.type >= SDL_EVENT_WINDOW_FIRST && e.type <= SDL_EVENT_WINDOW_LAST && HandleExtraEvent(e))
            return;
        if (e.type >= SDL_EVENT_DISPLAY_FIRST && e.type <= SDL_EVENT_DISPLAY_LAST)
        {
            gbScreensDirty = true;
            gnScreensMS = SDL_GetTicks();
            gnX11CheckedMS = 0;
            return;
        }

        switch (e.type)
        {
        case SDL_EVENT_QUIT:
            if (!gpMayQuit || gpMayQuit())
                gbApplicationExiting = true;
            break;

        case SDL_EVENT_KEY_DOWN:
            OnKeyDown(e.key);
            break;
        case SDL_EVENT_KEY_UP:
            if (const uint32_t nVK = VKFromSDL(e.key))
                gInput.OnKeyUp(nVK);
            break;
        case SDL_EVENT_TEXT_INPUT:
            // ctrl+letter already went out as its control character, as WM_CHAR does it
            if (!gInput.IsKeyDown(VK_CONTROL) || gInput.IsKeyDown(VK_MENU))
                OnText(e.text.text);
            break;

        case SDL_EVENT_MOUSE_MOTION:
        {
            const ZPoint pt(MousePoint(e.motion.windowID, e.motion.x, e.motion.y));
            gInput.OnMouseMove(pt.x, pt.y);
        }
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
        {
            const bool bDown = (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN);
            const ZPoint pt(MousePoint(e.button.windowID, e.button.x, e.button.y));
            const int64_t x = pt.x;
            const int64_t y = pt.y;
            switch (e.button.button)
            {
            case SDL_BUTTON_LEFT:   bDown ? gInput.OnLButtonDown(x, y) : gInput.OnLButtonUp(x, y); break;
            case SDL_BUTTON_RIGHT:  bDown ? gInput.OnRButtonDown(x, y) : gInput.OnRButtonUp(x, y); break;
            // The side buttons go out as the keys Windows names them (VK_XBUTTON1 is Back).
            case SDL_BUTTON_X1:     bDown ? gInput.OnKeyDown(VK_XBUTTON1) : gInput.OnKeyUp(VK_XBUTTON1); break;
            case SDL_BUTTON_X2:     bDown ? gInput.OnKeyDown(VK_XBUTTON2) : gInput.OnKeyUp(VK_XBUTTON2); break;
            }
        }
            break;
        case SDL_EVENT_MOUSE_WHEEL:
        {
            // In WHEEL_DELTA units (120 a notch), negated as the Windows layer does: wheel up is positive.
            float fY = e.wheel.y;
            if (e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
                fY = -fY;
            const int64_t nDelta = (int64_t)(fY * 120.0f);
            if (nDelta)
            {
                const ZPoint pt(ToCanvas(e.wheel.windowID, e.wheel.mouse_x, e.wheel.mouse_y));
                gInput.OnMouseWheel(pt.x, pt.y, -nDelta);
            }
        }
            break;

        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        case SDL_EVENT_WINDOW_RESTORED:
        case SDL_EVENT_WINDOW_MAXIMIZED:
        case SDL_EVENT_WINDOW_MINIMIZED:
        case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
        case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
            gGraphicSystem.mbFullScreen = IsFullscreen();       // the system can do it without us: a Mac's menu or green button
            [[fallthrough]];
        case SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED:
        case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
            gbWindowSizeChanged = true;
            gbScreensDirty = true;
            // The other monitors' windows go away and come back with the main one.
            for (ExtraWindow& extra : gExtras)
            {
                if (e.type == SDL_EVENT_WINDOW_MINIMIZED)
                    SDL_HideWindow(extra.pWindow);
                else if (SDL_GetWindowFlags(extra.pWindow) & SDL_WINDOW_HIDDEN)
                    Reopen(extra);
            }
            break;
        case SDL_EVENT_WINDOW_MOVED:
            SavePlacementToRegistry();
            break;
        case SDL_EVENT_WINDOW_EXPOSED:
            gbFullPresent = true;
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            gInput.ReleaseKeys();       // their keyups go to whichever window has focus now
            gMessageSystem.Post(ZMessage("pause", "set", "1"));
            gTimer.Stop();
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            gInput.SyncKeys();
            if (ZScreenBuffer* pSB = gGraphicSystem.GetScreenBuffer())
                pSB->SetVisibilityComputingFlag(true);
            gTimer.Start();
            gMessageSystem.Post(ZMessage("pause", "set", "0"));
            break;
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            if (!gpMayQuit || gpMayQuit())
                gbApplicationExiting = true;
            break;

        case SDL_EVENT_CLIPBOARD_UPDATE:        // for what we copy too
            gInput.mnClipboardChange++;
            break;

        case SDL_EVENT_DROP_BEGIN:
            bFirstDrop = true;
            break;
        case SDL_EVENT_DROP_FILE:
            // The first thing dropped, to whoever listens for "drop_files".
            if (bFirstDrop && e.drop.data)
            {
                bFirstDrop = false;
                gMessageSystem.Post(ZMessage("drop_files", "path", string(e.drop.data)));
                SDL_RaiseWindow(gpWindow);
            }
            break;
        }
    }


    // Monitor profiles ------------------------------------------------------------------------------

#ifdef _WIN64
    // In HDR, and with "Automatically manage color for apps", Windows takes every window for sRGB and does
    // the conversion itself.
    bool WindowsManagesColor(SDL_Window* pWindow)
    {
        HWND hWnd = (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(pWindow), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr);
        MONITORINFOEXW monitor = {};
        monitor.cbSize = sizeof(monitor);
        if (!hWnd || !GetMonitorInfoW(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &monitor))
            return false;

        UINT32 nPaths = 0;
        UINT32 nModes = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &nPaths, &nModes) != ERROR_SUCCESS)
            return false;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(nPaths);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(nModes);
        if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &nPaths, paths.data(), &nModes, modes.data(), nullptr) != ERROR_SUCCESS)
            return false;
        paths.resize(nPaths);

        for (const DISPLAYCONFIG_PATH_INFO& path : paths)
        {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME source = {};
            source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            source.header.size = sizeof(source);
            source.header.adapterId = path.sourceInfo.adapterId;
            source.header.id = path.sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || wcscmp(source.viewGdiDeviceName, monitor.szDevice) != 0)
                continue;

            DISPLAYCONFIG_GET_ADVANCED_COLOR_INFO color = {};
            color.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADVANCED_COLOR_INFO;
            color.header.size = sizeof(color);
            color.header.adapterId = path.targetInfo.adapterId;
            color.header.id = path.targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&color.header) == ERROR_SUCCESS && (color.advancedColorEnabled || color.wideColorEnforced))
                return true;
        }
        return false;
    }
#endif

    // Empty where the picture goes out as it is. That is always on a Mac and on Wayland: the system knows
    // the monitor's profile there and converts every window.
    std::vector<uint8_t> MonitorICC(SDL_Window* pWindow)
    {
        std::vector<uint8_t> icc;
#ifdef _WIN64
        if (WindowsManagesColor(pWindow))
            return icc;
#else
        const char* pDriver = SDL_GetCurrentVideoDriver();
        if (!pDriver || strcmp(pDriver, "x11") != 0)
            return icc;
#endif
        size_t nBytes = 0;
        if (void* p = SDL_GetWindowICCProfile(pWindow, &nBytes))
        {
            icc.assign((const uint8_t*)p, (const uint8_t*)p + nBytes);
            SDL_free(p);
        }
        return icc;
    }

    void SyncMonitorColors()
    {
        if (!gbMonitorColorsDirty)
            return;
        gbMonitorColorsDirty = false;

        std::vector<SDL_Window*> windows{ gpWindow };
        for (const ExtraWindow& extra : gExtras)
            windows.push_back(extra.pWindow);

        std::map<SDL_WindowID, MonitorColor> colors;
        for (SDL_Window* pWindow : windows)
        {
            const SDL_WindowID nID = SDL_GetWindowID(pWindow);
            MonitorColor& color = colors[nID];
            const auto it = gMonitorColors.find(nID);
            if (it != gMonitorColors.end())
                color = std::move(it->second);

            std::vector<uint8_t> icc(MonitorICC(pWindow));
            if (icc == color.icc)
                continue;

            const bool bConverted = color.bConvert;
            color.icc = std::move(icc);
            color.profile = ZMonitorProfile();
            const bool bUsable = !color.icc.empty() && color.profile.Init(color.icc.data(), color.icc.size());
            color.bConvert = bUsable && !color.profile.IsSRGB();
            if (color.bConvert)
                ZOUT("Colors are converted to the monitor's profile: ", color.profile.msDescription, "\n");
            else if (!color.icc.empty() && !bUsable)
                ZWARNING("The monitor's color profile isn't of a kind this can use, so colors go out as they are\n");
            if (color.bConvert || bConverted)
                gbFullPresent = true;
        }
        gMonitorColors.swap(colors);
    }


    // Frame -----------------------------------------------------------------------------------------

    void RenderFrame()
    {
        ZScreenBuffer* pScreenBuffer = gGraphicSystem.GetScreenBuffer();
        if (!pScreenBuffer || !gbRenderingEnabled)
            return;

        pScreenBuffer->BeginRender();
        pScreenBuffer->ResetChanged();

        SyncMonitorColors();
        if (gbFullPresent)
        {
            gbFullPresent = false;
            pScreenBuffer->MarkChanged(pScreenBuffer->GetArea());
        }

        // Overlays declare their ground before compositing; see Main_Win64.cpp.
        tRectList overlayRects;
        gAnimator.GetOverlayRects(overlayRects);
        gInput.GetOverlayRects(overlayRects);
        for (auto& r : overlayRects)
        {
            pScreenBuffer->AddRestoreRect(r);
            pScreenBuffer->MarkChanged(r);
        }

        if (pScreenBuffer->DoesVisibilityNeedComputing())
        {
            const std::lock_guard<std::recursive_mutex> areaLock(ZWin::AreaMutex());
            pScreenBuffer->SetVisibilityComputingFlag(false);
            pScreenBuffer->ResetVisibilityList();
            if (gpMainWin->ComputeVisibility())
            {
                pScreenBuffer->CommitVisibilityList();
            }
            else
            {
                pScreenBuffer->AbandonVisibilityList();
                pScreenBuffer->SetVisibilityComputingFlag(true);
            }
        }

        pScreenBuffer->RenderVisibleRects();

        if (pScreenBuffer->BeginPresent())
        {
            gAnimator.Paint(pScreenBuffer);
            gInput.Paint(pScreenBuffer);    // tooltips or any other overlays
            pScreenBuffer->EndPresent();
        }

        pScreenBuffer->EndRender();
    }


    class SDLAppMessageHandler : public IMessageTarget
    {
    public:
        std::string GetTargetName() { return "SDLAppMessageHandler"; }
        bool        ReceiveMessage(const ZMessage& message)
        {
            string type = message.GetType();
            if (type == "toggle_fullscreen")
                SwitchFullscreen(!IsFullscreen());
            else if (type == "minimize_window")
                SDL_MinimizeWindow(gpWindow);
            else if (type == "move_to_screen")
                MoveToScreen(SH::ToInt(message.GetParam("screen")));
            else if (type == "hide_app" || type == "show_app")
            {
                // Hidden while it finishes on the way out, or back if it stays after all.
                const bool bShow = (type == "show_app");
                ZOneInstance::Listen(bShow);
                for (ExtraWindow& extra : gExtras)
                {
                    if (bShow)
                        Reopen(extra);
                    else
                        SDL_HideWindow(extra.pWindow);
                }
                bShow ? SDL_ShowWindow(gpWindow) : SDL_HideWindow(gpWindow);
            }
            else if (type == "raise_app")
            {
                if (SDL_GetWindowFlags(gpWindow) & SDL_WINDOW_MINIMIZED)
                    SDL_RestoreWindow(gpWindow);
                SDL_RaiseWindow(gpWindow);
            }
            else if (type == "set_app_title")
                SDL_SetWindowTitle(gpWindow, message.GetParam("title").c_str());
            return true;
        }
    };

    std::filesystem::path UserDataPath()
    {
#ifdef _WIN64
        const char* pAppData = getenv("APPDATA");
        return pAppData ? pAppData : ".";
#else
        if (const char* pXDG = getenv("XDG_CONFIG_HOME"); pXDG && *pXDG)
            return pXDG;
        const char* pHome = getenv("HOME");
        return std::filesystem::path(pHome ? pHome : ".") / ".config";
#endif
    }

    void Relaunch(char* argv0)
    {
#ifdef _WIN64
        // As in Main_Win64.cpp: only the foreground process can hand activation on, and only by name.
        wchar_t exePath[MAX_PATH * 4];
        DWORD nLen = GetModuleFileNameW(nullptr, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
        wstring sExe = (nLen > 0 && nLen < sizeof(exePath) / sizeof(exePath[0])) ? wstring(exePath, nLen) : std::filesystem::path(argv0).wstring();

        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_NOCLOSEPROCESS;
        sei.lpVerb = L"open";
        sei.lpFile = sExe.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei) && sei.hProcess)
        {
            AllowSetForegroundWindow(GetProcessId(sei.hProcess));
            CloseHandle(sei.hProcess);
        }
#else
        const std::filesystem::path exe = OSH::ExecutablePath();
        string sExe = exe.empty() ? string(argv0) : exe.string();
        std::vector<const char*> args{ sExe.c_str(), nullptr };
#ifdef __APPLE__
        // An app is opened, as from the Dock. Started directly it would count as part of this process,
        // and macOS would put its questions about folders down to one that is gone.
        const size_t nEnd = sExe.rfind(".app/Contents/MacOS/");
        const string sApp = nEnd == string::npos ? string() : sExe.substr(0, nEnd + 4);
        if (!sApp.empty())
            args = { "/usr/bin/open", "-n", sApp.c_str(), nullptr };
#endif
        if (SDL_Process* pProcess = SDL_CreateProcess(args.data(), false))
            SDL_DestroyProcess(pProcess);   // detaches; it keeps running
#endif
    }
}

// The app window, for whatever parents a window on it (the file dialogs).
SDL_Window* PlatformWindow()
{
    return gpWindow;
}


// The screen buffer's present, for ZScreenBuffer::EndPresent: rClip of it onto the window.
static bool PresentTo(SDL_Window* pWindow, const ZRect& rRegion, ZScreenBuffer* pScreen, const ZRect& rClip)
{
    const auto color = gMonitorColors.find(pWindow ? SDL_GetWindowID(pWindow) : 0);
    const bool bConvert = color != gMonitorColors.end() && color->second.bConvert;

#ifdef _WIN32
    // Straight from the screen buffer, half the time of going by way of SDL's surface. Not for a monitor whose
    // colors are converted, which takes a copy to do it on.
    HWND hWnd = pWindow && !bConvert ? (HWND)SDL_GetPointerProperty(SDL_GetWindowProperties(pWindow), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr) : nullptr;
    if (HDC dc = hWnd ? GetDC(hWnd) : nullptr)
    {
        ZRect rPart(rClip);
        int nSent = 1;
        if (rPart.Intersect(pScreen->GetArea()) && rPart.Intersect(rRegion) && rPart.Width() > 0 && rPart.Height() > 0)
        {
            // The rows sent are all there is of the bitmap, as far as GDI is told.
            const int64_t nStride = pScreen->GetArea().Width();
            BITMAPINFO info = {};
            info.bmiHeader.biSize = sizeof(info.bmiHeader);
            info.bmiHeader.biWidth = (LONG)nStride;
            info.bmiHeader.biHeight = (LONG)-rPart.Height();
            info.bmiHeader.biPlanes = 1;
            info.bmiHeader.biBitCount = 32;
            info.bmiHeader.biCompression = BI_RGB;
            nSent = SetDIBitsToDevice(dc, (int)(rPart.left - rRegion.left), (int)(rPart.top - rRegion.top), (DWORD)rPart.Width(), (DWORD)rPart.Height(),
                                      (int)rPart.left, 0, 0, (UINT)rPart.Height(), pScreen->GetPixels() + rPart.top * nStride, &info, DIB_RGB_COLORS);
        }
        ReleaseDC(hWnd, dc);
        if (nSent > 0)
            return true;
    }
#endif

    SDL_Surface* pWinSurface = pWindow ? SDL_GetWindowSurface(pWindow) : nullptr;
    if (!pWinSurface)
    {
        static bool bReported = false;
        if (pWindow && !bReported)
            ZERROR("No window surface, nothing will be shown: ", SDL_GetError());
        bReported = bReported || pWindow;
        return false;
    }

    const ZRect rArea(pScreen->GetArea());
    ZRect r(rClip);
    r.Intersect(rArea);
    if (r.Width() <= 0 || r.Height() <= 0 || !r.Intersect(rRegion) || !r.Intersect(ZRect(rRegion.left, rRegion.top, rRegion.left + pWinSurface->w, rRegion.top + pWinSurface->h)))
        return true;

    // A view of the buffer's pixels, not a copy. ARGB8888 is ZBuffer's own layout.
    SDL_Surface* pSrc = SDL_CreateSurfaceFrom((int)rArea.Width(), (int)rArea.Height(), SDL_PIXELFORMAT_ARGB8888, pScreen->GetPixels(), (int)(rArea.Width() * 4));
    if (!pSrc)
        return false;
    SDL_SetSurfaceBlendMode(pSrc, SDL_BLENDMODE_NONE);

    SDL_Rect sr = { (int)r.left, (int)r.top, (int)r.Width(), (int)r.Height() };
    SDL_Rect dr = { (int)(r.left - rRegion.left), (int)(r.top - rRegion.top), sr.w, sr.h };
    SDL_BlitSurface(pSrc, &sr, pWinSurface, &dr);
    SDL_DestroySurface(pSrc);

    // On the window's own copy: the screen buffer stays sRGB, for whatever is drawn over it next.
    if (bConvert && (pWinSurface->format == SDL_PIXELFORMAT_XRGB8888 || pWinSurface->format == SDL_PIXELFORMAT_ARGB8888) && SDL_LockSurface(pWinSurface))
    {
        uint32_t* pPixels = (uint32_t*)((uint8_t*)pWinSurface->pixels + (int64_t)dr.y * pWinSurface->pitch) + dr.x;
        color->second.profile.Convert(pPixels, dr.w, dr.h, pWinSurface->pitch);
        SDL_UnlockSurface(pWinSurface);
    }

    SDL_UpdateWindowSurfaceRects(pWindow, &dr, 1);
    return true;
}

bool PlatformPresent(ZScreenBuffer* pScreen, const ZRect& rClip)
{
    const bool bDone = PresentTo(gpWindow, grFullArea, pScreen, rClip);
    for (const ExtraWindow& extra : gExtras)
    {
        const ZRect r(ZScreens::Area(extra.nScreen));
        if (r.Width() > 0)
            PresentTo(extra.pWindow, r, pScreen, rClip);
    }
    return bDone;
}


int main(int argc, char* argv[])
{
#ifdef _WIN64
    SetUnhandledExceptionFilter([](PEXCEPTION_POINTERS exceptionInfo) -> LONG {
        ZERROR("Unhandled exception: ", exceptionInfo->ExceptionRecord->ExceptionCode, "\n");
        gLogger.Flush();
        return EXCEPTION_EXECUTE_HANDLER;
        });
#endif

    const std::filesystem::path userDataPath(UserDataPath());
    gLogger.msLogFilename = (userDataPath / kAppName / (string(kAppName) + ".log")).string();

    ZFrameworkApp::InitRegistry(userDataPath);
    if (ZOneInstance::HandOver(argc, argv))
        return 0;

    if (!InitWindow(argc, argv))
        return 1;

    if (!ZFrameworkApp::Initialize(argc, argv, userDataPath))
        return 1;
    SetAppIcon();

    SDLAppMessageHandler appMessageHandler;
    gMessageSystem.AddNotification("toggle_fullscreen", &appMessageHandler);
    gMessageSystem.AddNotification("set_app_title", &appMessageHandler);
    gMessageSystem.AddNotification("minimize_window", &appMessageHandler);
    gMessageSystem.AddNotification("move_to_screen", &appMessageHandler);
    gMessageSystem.AddNotification("hide_app", &appMessageHandler);
    gMessageSystem.AddNotification("show_app", &appMessageHandler);
    gMessageSystem.AddNotification("raise_app", &appMessageHandler);
    ZOneInstance::Listen(true);

    uint64_t nTimeStamp = 0;
    uint64_t nLogFlushTimeStamp = gTimer.GetUSSinceEpoch();
    bool bFirstDrop = true;

    while (!gbApplicationExiting)
    {
        SDL_Event e;
        while (SDL_PollEvent(&e))
            HandleEvent(e, bFirstDrop);

        if (!gbApplicationExiting)
        {
            if (gbWindowSizeChanged)
                HandleWindowSizeChanged();
            SyncScreens();
            SyncDrag();

            gMessageSystem.Process();
            gTickManager.Tick();

            if (!gbApplicationExiting)
            {
                gInput.Process();
                UpdateCursor();
                RenderFrame();
                ZFramePerf::Tick(gGraphicSystem.GetScreenBuffer());

                ZRect rCanvas(ZScreens::Canvas());
                if (gbGraphicSystemResetNeeded && gbRenderingEnabled && gpGraphicSystem->HandleModeChanges(rCanvas))
                    gbGraphicSystemResetNeeded = false;
            }

            gDebug.Flush();
        }

        const uint64_t nNewTime = gTimer.GetUSSinceEpoch();
        const uint64_t nTimeSinceLastLoop = nNewTime - nTimeStamp;
        nTimeStamp = nNewTime;
        if (nTimeSinceLastLoop < kMinUSBetweenLoops)
            std::this_thread::sleep_for(std::chrono::microseconds(kMinUSBetweenLoops - nTimeSinceLastLoop));

        if (nNewTime - nLogFlushTimeStamp > 1000000)
        {
            nLogFlushTimeStamp = nNewTime;
            gLogger.Flush();
        }
    }

    ZOneInstance::Listen(false);
    ZFrameworkApp::Shutdown();
    gDebug.Flush();

    if (gbApplicationRestart)
        Relaunch(argv[0]);

    for (const ExtraWindow& extra : gExtras)
        SDL_DestroyWindow(extra.pWindow);
    SDL_DestroyWindow(gpWindow);
    SDL_Quit();
    return 0;
}

#endif // ZPLATFORM_SDL
