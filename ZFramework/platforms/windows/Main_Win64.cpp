#ifdef _WIN64
#define WIN32_LEAN_AND_MEAN
#include "windows.h"
#include "shellapi.h"
#include <commctrl.h>
#include <fstream>

#include "zhelpers/StringHelpers.h"
#include "zhelpers/CLI_Parser.h"
#include "zhelpers/Registry.h"
#include "ZDebug.h"
#include "zhelpers/FileLogger.h"
#include "ZInput.h"
#include "ZTickManager.h"
#include "ZGraphicSystem.h"
#include "ZScreenBuffer.h"
#include "ZOneInstance.h"
#include "ZScreens.h"
#include <algorithm>
#include <vector>
#include "ZFramePerf.h"
#include "ZTimer.h"
#include "ZMainWin.h"
#include "ZAnimator.h"

namespace ZFrameworkApp
{
    extern bool InitRegistry(std::filesystem::path userDataPath);
    extern bool Initialize(int argc, char* argv[], std::filesystem::path userDataPath);
    extern void Shutdown();
    extern const char* AppName();      // the app's own: its window title and class, and its folder in the user's data
};

const char* szAppClass = ZFrameworkApp::AppName();

extern ZTickManager     gTickManager;

using namespace std;
namespace fs = std::filesystem;

ATOM                    MyRegisterClass(HINSTANCE, LPTSTR);
BOOL                    WinInitInstance(int argc, char* argv[]);
extern bool             gbGraphicSystemResetNeeded; 
bool                    gbApplicationExiting = false;
bool                    gbApplicationRestart = false;
ZRect                   grFullArea;
ZRect                   grWindowedArea;
bool                    gbMaximizedBeforeFullscreen = false;    // so leaving full screen maximizes again
ZRect                   grFullScreenArea;


extern bool             gbPaused = false;
bool                    gbWindowSizeChanged = false;
bool                    gbRenderingEnabled = true;
HINSTANCE               g_hInst;                // the current instance
HWND                    ghWnd;

LRESULT CALLBACK        WndProc(HWND, UINT, WPARAM, LPARAM);

const uint64_t          kMinUSBetweenLoops = 8333;  // 120 fps max


// Mouse cursors -----------------------------------------------------------------------------------
//
// Which cursor is up is decided by the window the mouse is over (ZWin::CursorWanted); the cursors
// themselves live here, because an HCURSOR belongs to the thread that owns the OS window. The three that
// aren't stock are rasterized from SVGs at the display's scale, like every other icon in the app.
namespace
{
    HCURSOR ghCursors[kCursorCount] = {};
    eCursor gCursorShown = kCursorArrow;

    // nHotX/nHotY are in the SVG's own 24 x 24 units.
    HCURSOR CursorFromSVG(const string& sFile, int64_t nHotX, int64_t nHotY)
    {
        const int64_t nSide = 32 * std::max<int64_t>(gnDPI, 96) / 96;

        ZBuffer image;
        image.Init(nSide, nSide);
        image.Fill(0);
        if (!image.LoadBuffer(sFile) || image.GetArea().Width() != nSide || image.GetArea().Height() != nSide)
            return nullptr;

        // A 32-bit top-down DIB with a real alpha channel is all an alpha cursor is; the mask is
        // required to exist and is otherwise ignored.
        BITMAPV5HEADER header = {};
        header.bV5Size = sizeof(header);
        header.bV5Width = (LONG)nSide;
        header.bV5Height = -(LONG)nSide;
        header.bV5Planes = 1;
        header.bV5BitCount = 32;
        header.bV5Compression = BI_BITFIELDS;
        header.bV5RedMask = 0x00FF0000;
        header.bV5GreenMask = 0x0000FF00;
        header.bV5BlueMask = 0x000000FF;
        header.bV5AlphaMask = 0xFF000000;

        void* pBits = nullptr;
        HDC hDC = GetDC(NULL);
        HBITMAP hColor = CreateDIBSection(hDC, (BITMAPINFO*)&header, DIB_RGB_COLORS, &pBits, NULL, 0);
        ReleaseDC(NULL, hDC);
        if (!hColor || !pBits)
            return nullptr;

        memcpy(pBits, image.GetPixels(), (size_t)(nSide * nSide * 4));

        HBITMAP hMask = CreateBitmap((int)nSide, (int)nSide, 1, 1, NULL);

        ICONINFO info = {};
        info.fIcon = FALSE;
        info.xHotspot = (DWORD)(nHotX * nSide / 24);
        info.yHotspot = (DWORD)(nHotY * nSide / 24);
        info.hbmMask = hMask;
        info.hbmColor = hColor;

        HCURSOR hCursor = (HCURSOR)CreateIconIndirect(&info);

        DeleteObject(hColor);
        DeleteObject(hMask);
        return hCursor;
    }

    HCURSOR CursorHandle(eCursor cursor)
    {
        if (cursor == kCursorNone)
            return nullptr;     // which hides it

        if (!ghCursors[kCursorArrow])
        {
            const string sRes = (string)gRegistry["apppath"] + "/res/";

            ghCursors[kCursorArrow] = ::LoadCursor(NULL, IDC_ARROW);
            ghCursors[kCursorHand] = CursorFromSVG(sRes + "cursor_hand.svg", 12, 13);
            ghCursors[kCursorCrop] = CursorFromSVG(sRes + "cursor_crop.svg", 7, 7);
            ghCursors[kCursorZoom] = CursorFromSVG(sRes + "cursor_zoom.svg", 10, 10);
            ghCursors[kCursorSizeWE] = ::LoadCursor(NULL, IDC_SIZEWE);
            ghCursors[kCursorSizeNS] = ::LoadCursor(NULL, IDC_SIZENS);
            ghCursors[kCursorSizeNWSE] = ::LoadCursor(NULL, IDC_SIZENWSE);
            ghCursors[kCursorSizeNESW] = ::LoadCursor(NULL, IDC_SIZENESW);
            ghCursors[kCursorRotate] = CursorFromSVG(sRes + "cursor_rotate.svg", 12, 12);
            ghCursors[kCursorPoint] = ::LoadCursor(NULL, IDC_HAND);

            // A missing file must not leave the mouse with no cursor at all.
            if (!ghCursors[kCursorHand])
                ghCursors[kCursorHand] = ::LoadCursor(NULL, IDC_SIZEALL);
            if (!ghCursors[kCursorCrop])
                ghCursors[kCursorCrop] = ::LoadCursor(NULL, IDC_CROSS);
            if (!ghCursors[kCursorZoom])
                ghCursors[kCursorZoom] = ::LoadCursor(NULL, IDC_CROSS);
            if (!ghCursors[kCursorRotate])
                ghCursors[kCursorRotate] = ::LoadCursor(NULL, IDC_SIZEALL);
        }

        return ghCursors[(cursor >= 0 && cursor < kCursorCount) ? cursor : kCursorArrow];
    }

    // A window on another monitor, showing that monitor's region of the screen buffer (ZScreens).
    // Fullscreen, the main window owns it. Windowed, nothing does: window managers such as PowerToys'
    // FancyZones leave an owned window alone. So the main window hides it when minimized, and the two come
    // to the front together (RaiseWith).
    struct ExtraWindow
    {
        HWND        hWnd = nullptr;
        int64_t     nScreen = 0;
        RECT        rMonitor = {};      // the monitor's, as it was when this was opened
        bool        bFullscreen = false;
        string      sTitle;
    };
    std::vector<ExtraWindow> gExtras;
    bool        gbScreensDirty = true;      // monitors came or went, or a window moved
    bool        gbExtrasDamaged = false;    // the OS lost what one of them showed: send it all again
    uint32_t    gnScreensShown = 0;
    bool        gbDragHeld = false;         // the pointer is ours wherever it goes, for a drag between monitors
    bool        gbDragMoved = false;
    POINT       gDragAt = {};               // where it was last, on the desktop

    const ExtraWindow* ExtraFor(HWND hWnd)
    {
        for (const ExtraWindow& extra : gExtras)
        {
            if (extra.hWnd == hWnd)
                return &extra;
        }
        return nullptr;
    }

    // The strip of client area along the left, right and bottom edges that acts as the window's sizing
    // border. The OS's own border sits mostly outside the painted edge, so on its own it is nearly
    // impossible to find. The top belongs to the caption bar. pt is in client coordinates; HTCLIENT means
    // it isn't in the strip.
    LRESULT SizingBandHit(POINT pt)
    {
        if (gGraphicSystem.mbFullScreen || IsZoomed(ghWnd))
            return HTCLIENT;

        RECT rClient;
        if (!GetClientRect(ghWnd, &rClient))
            return HTCLIENT;

        const LONG nBand = (LONG)std::max<int64_t>(6, 6 * gnDPI / 96);
        const bool bLeft = pt.x < nBand;
        const bool bRight = pt.x >= rClient.right - nBand;
        const bool bBottom = pt.y >= rClient.bottom - nBand;

        if (bBottom)
            return bLeft ? HTBOTTOMLEFT : bRight ? HTBOTTOMRIGHT : HTBOTTOM;
        if (bLeft)
            return HTLEFT;
        if (bRight)
            return HTRIGHT;
        return HTCLIENT;
    }

    // Every pass of the main loop. A mouse move would get the same answer from WM_SETCURSOR, but a modifier
    // key going down with the mouse standing still sends no mouse message at all, and the cursor has to
    // change then too.
    void UpdateCursor()
    {
        const ZWinPin win(gInput.CursorWin());
        const eCursor wanted = win ? win->CursorWanted() : kCursorArrow;
        if (wanted == gCursorShown)
            return;

        gCursorShown = wanted;

        // Only while the mouse is on our client area: over the frame or another window the cursor is not
        // ours to set, and WM_SETCURSOR picks the new one up when the mouse comes back.
        POINT pt;
        RECT rClient;
        if (GetCursorPos(&pt) && ExtraFor(WindowFromPoint(pt)))
            ::SetCursor(CursorHandle(wanted));
        else if (GetCursorPos(&pt) && WindowFromPoint(pt) == ghWnd && ScreenToClient(ghWnd, &pt) && GetClientRect(ghWnd, &rClient) && PtInRect(&rClient, pt) && SizingBandHit(pt) == HTCLIENT)
            ::SetCursor(CursorHandle(wanted));
    }
}

ZInput                  gInput;
// scales the mouse movements while the window is resized
float                   gfMouseMultX = 1.0f;
float                   gfMouseMultY = 1.0f;

ZDebug                  gDebug;


void SyncScreens();
static void SyncDrag();
static bool DragMouse(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam);
void HandleWindowSizeChanged();
void SwitchFullscreen(bool bFullscreen);
static void ShowApp(bool bShow);
static void MoveToScreen(int64_t nScreen);


class Win64AppMessageHandler : public IMessageTarget
{
public:
    std::string GetTargetName() { return "Win64AppMessageHandler"; }
    bool        ReceiveMessage(const ZMessage& message)
    {
        string type = message.GetType();
        if (type == "toggle_fullscreen")
        {
            SwitchFullscreen(!gGraphicSystem.mbFullScreen);
        }
        else if (type == "minimize_window")
        {
            ShowWindow(ghWnd, SW_MINIMIZE);
        }
        else if (type == "move_to_screen")
        {
            MoveToScreen(SH::ToInt(message.GetParam("screen")));
        }
        else if (type == "hide_app" || type == "show_app")
        {
            ZOneInstance::Listen(type == "show_app");
            ShowApp(type == "show_app");
        }
        else if (type == "set_app_title")
        {
            // Handled here so the title is set on the thread that owns ghWnd. SetWindowText from a
            // ZWin thread sends WM_SETTEXT and blocks until the main thread pumps it.
            SetWindowTextW(ghWnd, SH::s2w(message.GetParam("title")).c_str());
        }
        return true;
    }
};

int main(int argc, char* argv[])
{
    SetUnhandledExceptionFilter([](PEXCEPTION_POINTERS exceptionInfo) -> LONG {
        std::cerr << "Unhandled exception: " << std::hex << exceptionInfo->ExceptionRecord->ExceptionCode << std::endl;
        ZERROR("Unhandled exception: ", exceptionInfo->ExceptionRecord->ExceptionCode, "\n");
        gLogger.Flush();
        return EXCEPTION_EXECUTE_HANDLER;
        });

    string sUserPath(getenv("APPDATA"));
    std::filesystem::path userDataPath(sUserPath);

    gLogger.msLogFilename = sUserPath + "/" + szAppClass + "/" + szAppClass + ".log";

    ZFrameworkApp::InitRegistry(userDataPath);
    if (ZOneInstance::HandOver(argc, argv))
        return 0;

    if (!WinInitInstance(argc, argv))
        return FALSE;




    if (!ZFrameworkApp::Initialize(argc, argv, userDataPath))
        return FALSE;
    ZOneInstance::Listen(true);

    uint64_t nTimeStamp = 0;
    uint64_t nLogFlushTimeStamp = gTimer.GetUSSinceEpoch();

    Win64AppMessageHandler appMessageHandler;
    gMessageSystem.AddNotification("toggle_fullscreen", &appMessageHandler);
    gMessageSystem.AddNotification("set_app_title", &appMessageHandler);
    gMessageSystem.AddNotification("minimize_window", &appMessageHandler);
    gMessageSystem.AddNotification("move_to_screen", &appMessageHandler);
    gMessageSystem.AddNotification("hide_app", &appMessageHandler);
    gMessageSystem.AddNotification("show_app", &appMessageHandler);

    MSG msg;
    memset(&msg, 0, sizeof(msg));
    while (msg.message != WM_QUIT && !gbApplicationExiting)
    {
        if (gbPaused)
        {
            gMessageSystem.Process();  // process messages internally even when paused

            GetMessageW(&msg, NULL, 0, 0);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);

            std::this_thread::sleep_for(std::chrono::microseconds(20000));
        }
        else
        {
            if (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE))
            {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }

        if (!gbPaused && !gbApplicationExiting)
        {
            if (gbWindowSizeChanged)
                HandleWindowSizeChanged();
            SyncScreens();
            SyncDrag();

            gMessageSystem.Process();
            gTickManager.Tick();

            if (!gbApplicationExiting)  // have to check again because the state may have changed during the messagesystem process
            {
                gInput.Process();
                UpdateCursor();

                ZScreenBuffer* pScreenBuffer = gGraphicSystem.GetScreenBuffer();
                if (pScreenBuffer && gbRenderingEnabled)
                {
                    pScreenBuffer->BeginRender();
                    pScreenBuffer->ResetChanged();
                    if (gbExtrasDamaged)
                    {
                        gbExtrasDamaged = false;
                        pScreenBuffer->MarkChanged(pScreenBuffer->GetArea());
                    }

                    // Overlays (tooltips and animator objects) are drawn onto the screen buffer after the
                    // windows have been composited into it, so they have to declare their ground before
                    // compositing runs: where one sits now, and where it sat last frame. The old area gets
                    // rebuilt from the windows underneath (otherwise the overlay leaves a trail once the
                    // windows below it stop repainting), and both end up in the frame's changed region so
                    // the upload covers them.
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
                        int64_t nStartTime = gTimer.GetUSSinceEpoch();

                        // The whole walk sees one consistent set of window positions (ZWin::AreaMutex). The
                        // flag is cleared before the walk, so a move that lands just after it, and sets the
                        // flag again, is recomputed next frame and not cleared away.
                        const std::lock_guard<std::recursive_mutex> areaLock(ZWin::AreaMutex());
                        pScreenBuffer->SetVisibilityComputingFlag(false);
                        pScreenBuffer->ResetVisibilityList();
                        if (gpMainWin->ComputeVisibility())
                        {
                            pScreenBuffer->CommitVisibilityList();
                        }
                        else
                        {
                            // The walk lost a try_lock somewhere and the windows in front are missing.
                            // Compositing that would paint the ones behind over them, so keep using the
                            // list we already have and try again next frame.
                            pScreenBuffer->AbandonVisibilityList();
                            pScreenBuffer->SetVisibilityComputingFlag(true);
                        }

                        int64_t nEndTime = gTimer.GetUSSinceEpoch();
                    }


                    static int64_t nTotalRenderTime = 0;
                    static int64_t nTotalFrames = 0;

                    int64_t nStartRenderVisible = gTimer.GetUSSinceEpoch();

                        int32_t nRenderedCount = pScreenBuffer->RenderVisibleRects();

                        // Nothing changed anywhere: no window repainted, no overlay is live, and the OS has
                        // no damage outstanding. On a still screen that is every frame.
                        if (pScreenBuffer->BeginPresent())
                        {
                            gAnimator.Paint(pScreenBuffer);
                            gInput.Paint(pScreenBuffer);    // tooltips or any other overlays
                            pScreenBuffer->EndPresent();
                        }
                    int64_t nEndRenderVisible = gTimer.GetUSSinceEpoch();

                    int64_t nDelta = nEndRenderVisible - nStartRenderVisible;
                    nTotalRenderTime += nDelta;
                    nTotalFrames += 1;

                    pScreenBuffer->EndRender();

                    ZFramePerf::Tick(pScreenBuffer);
                    // No InvalidateRect here: invalidating the whole window every frame would make genuine
                    // damage from the OS indistinguishable from our own poll. BeginPresent invalidates
                    // exactly the region it is about to send, and reads the update region to pick up damage
                    // the OS knows about and we do not.
                }

                if (gbGraphicSystemResetNeeded && !gbPaused && gbRenderingEnabled)
                {
                    ZDEBUG_OUT("calling HandleModeChanges\n");

                    ZRect rCanvas(ZScreens::Canvas());
                    if (gpGraphicSystem->HandleModeChanges(rCanvas))
                    {
                        gbGraphicSystemResetNeeded = false;
                    }
                }
            }

            gDebug.Flush();
        }
        uint64_t nNewTime = gTimer.GetUSSinceEpoch();
        uint64_t nTimeSinceLastLoop = nNewTime - nTimeStamp;
        nTimeStamp = nNewTime;

        if (nTimeSinceLastLoop < kMinUSBetweenLoops)
        {
            uint64_t nUSToSleep = kMinUSBetweenLoops - nTimeSinceLastLoop;
            std::this_thread::sleep_for(std::chrono::microseconds(nUSToSleep));
        }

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
    {
        // Windows only lets the foreground process hand activation to another one, and only by naming it.
        // Plain ShellExecute doesn't, so the replacement instance would come up behind whatever the user
        // clicked next. argv[0] may be a bare name or relative to a folder that is no longer current, so
        // relaunch the exe by its full path.
        wchar_t exePath[MAX_PATH * 4];
        DWORD nLen = GetModuleFileNameW(nullptr, exePath, (DWORD)(sizeof(exePath) / sizeof(exePath[0])));
        wstring sExe = (nLen > 0 && nLen < sizeof(exePath) / sizeof(exePath[0])) ? wstring(exePath, nLen) : std::filesystem::path(argv[0]).wstring();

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
    }


    return 0;
}


void SizeWindowToClientArea(HWND hWnd, int left, int top, int nWidth, int nHeight)
{
    RECT rcClient, rcWindow;
    POINT ptDiff;
    GetClientRect(hWnd, &rcClient);
    GetWindowRect(hWnd, &rcWindow);
    ptDiff.x = (rcWindow.right - rcWindow.left) - rcClient.right;
    ptDiff.y = (rcWindow.bottom - rcWindow.top) - rcClient.bottom;
    MoveWindow(hWnd, left, top, nWidth + ptDiff.x, nHeight + ptDiff.y, TRUE);
    cout << "MoveWindow in SizeWindowToClientArea\n";
}


int WinMain(HINSTANCE hInst, HINSTANCE hPrev, PSTR cmdline, int cmdshow)
{
    return main(__argc, __argv);
}


// The whole of the monitor a saved rect is on (or nearest to), as that monitor is now.
static ZRect MonitorAreaAt(const ZRect& rSaved)
{
    RECT r = { (LONG)rSaved.left, (LONG)rSaved.top, (LONG)rSaved.right, (LONG)rSaved.bottom };
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi))
        return rSaved;
    return ZRect(mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom);
}

// Where a saved window (its corner, and the size of its inside) can go now. As it was, as long as
// its title bar is on some monitor to be taken hold of; with that monitor gone since, or smaller,
// the middle of the nearest one and no larger than it.
static ZRect ReachablePlacement(const ZRect& rSaved)
{
    RECT rFrame = { 0, 0, 0, 0 };
    AdjustWindowRect(&rFrame, WS_OVERLAPPEDWINDOW, FALSE);
    const int64_t nFrameW = rFrame.right - rFrame.left;
    const int64_t nFrameH = rFrame.bottom - rFrame.top;
    const int64_t nCaption = GetSystemMetrics(SM_CYCAPTION) + GetSystemMetrics(SM_CYSIZEFRAME);

    RECT rSavedNow = { (LONG)rSaved.left, (LONG)rSaved.top, (LONG)rSaved.right, (LONG)rSaved.bottom };
    RECT rTitle = { rSavedNow.left, rSavedNow.top, rSavedNow.right, (LONG)(rSaved.top + nCaption) };
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(MonitorFromRect(&rSavedNow, MONITOR_DEFAULTTONEAREST), &mi))
        return rSaved;

    if (HMONITOR hTitle = MonitorFromRect(&rTitle, MONITOR_DEFAULTTONULL))
    {
        MONITORINFO miTitle;
        miTitle.cbSize = sizeof(miTitle);
        RECT rSeen;
        if (GetMonitorInfo(hTitle, &miTitle) && IntersectRect(&rSeen, &rTitle, &miTitle.rcWork) &&
            rSeen.right - rSeen.left >= 100 && rSeen.bottom - rSeen.top >= nCaption / 2)
            return rSaved;
    }

    const int64_t nWorkW = mi.rcWork.right - mi.rcWork.left;
    const int64_t nWorkH = mi.rcWork.bottom - mi.rcWork.top;
    const int64_t nW = std::max<int64_t>(1, std::min<int64_t>(rSaved.Width(), nWorkW - nFrameW));
    const int64_t nH = std::max<int64_t>(1, std::min<int64_t>(rSaved.Height(), nWorkH - nFrameH));
    const int64_t nLeft = mi.rcWork.left + (nWorkW - nW - nFrameW) / 2;
    const int64_t nTop = mi.rcWork.top + (nWorkH - nH - nFrameH) / 2;
    return ZRect(nLeft, nTop, nLeft + nW, nTop + nH);
}

// The height of the monitor the window is (mostly) on: what gM is measured from.
static int64_t WindowMonitorHeight()
{
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!ghWnd || !GetMonitorInfo(MonitorFromWindow(ghWnd, MONITOR_DEFAULTTONEAREST), &mi))
        return 0;
    return mi.rcMonitor.bottom - mi.rcMonitor.top;
}

// The exe's own icon, at a size: the first icon group in it, the one Explorer shows, whatever the
// app's .rc named or numbered it. Null when it has none.
HICON LoadAppIcon(int nSize)
{
    struct First { ULONG_PTR nId = 0; string sName; bool bFound = false; } first;
    EnumResourceNames(g_hInst, RT_GROUP_ICON, [](HMODULE, LPCSTR, LPSTR pName, LONG_PTR pParam) -> BOOL
    {
        First& f = *(First*)pParam;
        if (IS_INTRESOURCE(pName))
            f.nId = (ULONG_PTR)pName;
        else
            f.sName = pName;    // only valid during the callback
        f.bFound = true;
        return FALSE;           // the first is the one
    }, (LONG_PTR)&first);
    if (!first.bFound)
        return nullptr;
    LPCSTR pName = first.sName.empty() ? MAKEINTRESOURCE(first.nId) : first.sName.c_str();
    return (HICON)LoadImage(g_hInst, pName, IMAGE_ICON, nSize, nSize, LR_DEFAULTCOLOR);
}

// The class's icons aren't enough for the title bar: a window made WS_POPUP for fullscreen and given its
// frame later shows none there until its icon changes once the frame is on. Setting the same one again does
// nothing, so it is cleared first.
void SetWindowIcons()
{
    SendMessage(ghWnd, WM_SETICON, ICON_SMALL, 0);
    SendMessage(ghWnd, WM_SETICON, ICON_BIG, 0);
    SendMessage(ghWnd, WM_SETICON, ICON_SMALL, GetClassLongPtr(ghWnd, GCLP_HICONSM));
    SendMessage(ghWnd, WM_SETICON, ICON_BIG, GetClassLongPtr(ghWnd, GCLP_HICON));
}

BOOL WinInitInstance(int argc, char* argv[])
{
    g_hInst = GetModuleHandle(nullptr);

    // A Unicode window, so that WM_CHAR brings whole characters whatever the keyboard.
    static const std::wstring sClass(SH::s2w(szAppClass));

    WNDCLASSEXW wc;
    wc.cbSize = sizeof(wc);
    wc.style = 0;
    wc.lpfnWndProc = (WNDPROC)WndProc;
    wc.cbClsExtra = 0;
    wc.cbWndExtra = 0;
    wc.hInstance = g_hInst;
    wc.hIcon = LoadAppIcon(GetSystemMetrics(SM_CXICON));        // Alt+Tab, the taskbar
    wc.hIconSm = LoadAppIcon(GetSystemMetrics(SM_CXSMICON));    // the title bar
    wc.hCursor = LoadCursor(g_hInst, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wc.lpszMenuName = 0;
    wc.lpszClassName = sClass.c_str();
    RegisterClassExW(&wc);

    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    gnDPI = (int64_t)GetDpiForSystem();     // after the line above: to an unaware thread this is always 96

    // Default width/height
    grFullScreenArea.Set(0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    grWindowedArea.Set(0, 0, GetSystemMetrics(SM_CXSCREEN) * 3 / 4, GetSystemMetrics(SM_CYSCREEN) * 3 / 4);
    grWindowedArea.Move((GetSystemMetrics(SM_CXSCREEN) - grWindowedArea.Width()) / 2, (GetSystemMetrics(SM_CYSCREEN) - grWindowedArea.Height()) / 2);



    // placement saved in the registry, if any
    if (!gRegistry.Get("appwin", "window_l", grWindowedArea.left))
        gRegistry.SetDefault("appwin", "window_l", grWindowedArea.left);
    if (!gRegistry.Get("appwin", "window_t", grWindowedArea.top))
        gRegistry.SetDefault("appwin", "window_t", grWindowedArea.top);
    if (!gRegistry.Get("appwin", "window_r", grWindowedArea.right))
        gRegistry.SetDefault("appwin", "window_r", grWindowedArea.right);
    if (!gRegistry.Get("appwin", "window_b", grWindowedArea.bottom))
        gRegistry.SetDefault("appwin", "window_b", grWindowedArea.bottom);

    if (!gRegistry.Get("appwin", "full_l", grFullScreenArea.left))
        gRegistry.SetDefault("appwin", "full_l", grFullScreenArea.left);
    if (!gRegistry.Get("appwin", "full_t", grFullScreenArea.top))
        gRegistry.SetDefault("appwin", "full_t", grFullScreenArea.top);
    if (!gRegistry.Get("appwin", "full_r", grFullScreenArea.right))
        gRegistry.SetDefault("appwin", "full_r", grFullScreenArea.right);
    if (!gRegistry.Get("appwin", "full_b", grFullScreenArea.bottom))
        gRegistry.SetDefault("appwin", "full_b", grFullScreenArea.bottom);

    if (!gRegistry.Get("appwin", "fullscreen", gGraphicSystem.mbFullScreen))
        gRegistry.SetDefault("appwin", "fullscreen", gGraphicSystem.mbFullScreen);


    // and the command line overrides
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





    if (gGraphicSystem.mbFullScreen)
    {
        // The saved rect only says which monitor; the size is the monitor's as it is now. A remote session,
        // a resolution change or a monitor unplugged since would otherwise bring the window up at the old
        // size, past the edges of a smaller screen.
        grFullScreenArea = MonitorAreaAt(grFullScreenArea);

        ghWnd = CreateWindowExW(0, sClass.c_str(), sClass.c_str(), WS_POPUP, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, g_hInst, NULL);
        grFullArea.Set(0, 0, grFullScreenArea.Width(), grFullScreenArea.Height());
        SizeWindowToClientArea(ghWnd, (int)grFullScreenArea.left, (int)grFullScreenArea.top, (int)grFullArea.Width(), (int)grFullArea.Height());
    }
    else
    {
        ghWnd = CreateWindowExW(0, sClass.c_str(), sClass.c_str(), WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, NULL, NULL, g_hInst, NULL);
        grWindowedArea = ReachablePlacement(grWindowedArea);
        SizeWindowToClientArea(ghWnd, (int)grWindowedArea.left, (int)grWindowedArea.top, (int)grWindowedArea.Width(), (int)grWindowedArea.Height());

        // What it got, which is more than was asked for when that was under the smallest allowed.
        RECT rC = { 0, 0, 0, 0 };
        GetClientRect(ghWnd, &rC);
        grFullArea.Set(0, 0, rC.right, rC.bottom);
    }

    if (!ghWnd)
    {
        return FALSE;
    }

    SetWindowIcons();

    gnMonitorHeight = WindowMonitorHeight();
    gGraphicSystem.SetHWND(ghWnd);


    HCURSOR hCursor = ::LoadCursor(NULL, IDC_ARROW);
    ::SetCursor(hCursor);

    // Closed maximized, it comes back maximized, over the placement it restores to.
    bool bMaximized = false;
    gRegistry.Get("appwin", "maximized", bMaximized);
    gbMaximizedBeforeFullscreen = bMaximized;       // started in full screen, that is what it leaves it to
    if (bMaximized && !gGraphicSystem.mbFullScreen && !parser.GetParamWasFound("width") && !parser.GetParamWasFound("height"))
    {
        ShowWindow(ghWnd, SW_SHOWMAXIMIZED);
        RECT rC;
        GetClientRect(ghWnd, &rC);
        grFullArea.Set(0, 0, rC.right, rC.bottom);
    }
    else
    {
        ShowWindow(ghWnd, SW_SHOW);
    }
    UpdateWindow(ghWnd);

    // Files dropped from Explorer arrive as WM_DROPFILES; let them through even if we run elevated.
    DragAcceptFiles(ghWnd, TRUE);
    ChangeWindowMessageFilterEx(ghWnd, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(ghWnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(ghWnd, 0x0049 /*WM_COPYGLOBALDATA*/, MSGFLT_ALLOW, nullptr);

    // Only meaningful on the restart path, where the outgoing instance calls AllowSetForegroundWindow for
    // this process. A cold launch gets foreground from the shell, and this is a no-op.
    SetForegroundWindow(ghWnd);

    return TRUE;
}

// The whole of the monitor the window is on, as it is now: after switching to fullscreen, and when
// the display changes under a fullscreen window (a remote session connecting, a resolution change).
void FitFullscreenToMonitor()
{
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    HMONITOR h = MonitorFromWindow(ghWnd, MONITOR_DEFAULTTONEAREST);
    if (!GetMonitorInfo(h, &mi))
        return;

    grFullScreenArea.Set(mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom);
    MoveWindow(ghWnd, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top, TRUE);
}

static void SaveArea(const string& sPrefix, const ZRect& r)
{
    gRegistry.Set("appwin", sPrefix + "l", r.left);
    gRegistry.Set("appwin", sPrefix + "t", r.top);
    gRegistry.Set("appwin", sPrefix + "r", r.right);
    gRegistry.Set("appwin", sPrefix + "b", r.bottom);
}

// r, a window with its frame, from the monitor it is on to the same place in another's work area.
static ZRect CarriedToMonitor(const RECT& r, HMONITOR hTo)
{
    const ZRect rWindow(r.left, r.top, r.right, r.bottom);
    const HMONITOR hFrom = MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST);
    MONITORINFO from = { sizeof(MONITORINFO) };
    MONITORINFO to = { sizeof(MONITORINFO) };
    if (hFrom == hTo || !GetMonitorInfo(hFrom, &from) || !GetMonitorInfo(hTo, &to))
        return rWindow;
    return ZScreens::CarriedTo(rWindow, ZRect(from.rcWork.left, from.rcWork.top, from.rcWork.right, from.rcWork.bottom), ZRect(to.rcWork.left, to.rcWork.top, to.rcWork.right, to.rcWork.bottom));
}

// Windows maximizes a window on the monitor its placement is on, but one moved while maximized
// (WIN+SHIFT+arrow, or dragged by its title bar) leaves the placement behind. This brings it along.
static void CarryWindowedArea(HMONITOR hTo)
{
    RECT rFrame = { 0, 0, 0, 0 };
    AdjustWindowRect(&rFrame, WS_OVERLAPPEDWINDOW, FALSE);
    const LONG nFrameW = rFrame.right - rFrame.left;
    const LONG nFrameH = rFrame.bottom - rFrame.top;
    const ZRect r(CarriedToMonitor({ (LONG)grWindowedArea.left, (LONG)grWindowedArea.top, (LONG)grWindowedArea.right + nFrameW, (LONG)grWindowedArea.bottom + nFrameH }, hTo));
    grWindowedArea.Set(r.left, r.top, r.right - nFrameW, r.bottom - nFrameH);
    SaveArea("window_", grWindowedArea);
}

void SwitchFullscreen(bool bFullscreen)
{
    if (gGraphicSystem.mbFullScreen == bFullscreen)
        return;

    gGraphicSystem.mbFullScreen = bFullscreen;
    if (gGraphicSystem.mbFullScreen)
    {
        // Full screen is a plain window over the monitor, not a maximized one; what it was is for the
        // way back.
        gbMaximizedBeforeFullscreen = IsZoomed(ghWnd) != FALSE;

        DWORD nStyle = GetWindowLong(ghWnd, GWL_STYLE);
        DWORD dwRemove = WS_OVERLAPPEDWINDOW | WS_MAXIMIZE;
        nStyle &= ~dwRemove;

        SetWindowLongPtr(ghWnd, GWL_STYLE, nStyle);
        FitFullscreenToMonitor();
    }
    else
    {
        DWORD nStyle = GetWindowLong(ghWnd, GWL_STYLE);
        DWORD dwAdd = WS_OVERLAPPEDWINDOW;
        nStyle |= dwAdd;

        SetWindowLongPtr(ghWnd, GWL_STYLE, nStyle);
        SetWindowIcons();

        // grWindowedArea's extent is the client size (see SavePlacementToRegistry), so the frame has to be
        // added back, as MoveWindow takes the outer size. SizeWindowToClientArea can't be used here: it
        // measures the frame from the window's current rects, which still describe the WS_POPUP frame this
        // line just replaced.
        grWindowedArea = ReachablePlacement(grWindowedArea);
        if (gbMaximizedBeforeFullscreen)
            CarryWindowedArea(MonitorFromWindow(ghWnd, MONITOR_DEFAULTTONEAREST));      // it maximizes on the monitor full screen was on
        RECT rAdj = { 0, 0, (LONG)grWindowedArea.Width(), (LONG)grWindowedArea.Height() };
        AdjustWindowRect(&rAdj, nStyle, FALSE);

        SetWindowPos(ghWnd, nullptr, (int)grWindowedArea.left, (int)grWindowedArea.top, (int)(rAdj.right - rAdj.left), (int)(rAdj.bottom - rAdj.top), SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if (gbMaximizedBeforeFullscreen)
            ShowWindow(ghWnd, SW_SHOWMAXIMIZED);
    }

    gbWindowSizeChanged = true;
}

// grWindowedArea / grFullScreenArea are (the window's top-left in screen coords, client size), exactly the
// pair SizeWindowToClientArea() takes when the saved placement is restored at startup. So position comes
// from GetWindowRect and size from GetClientRect, whose left/top are always 0.
void SavePlacementToRegistry()
{
    if (!ghWnd)
        return;

    // A minimized window's rect is (-32000, -32000) and a maximized one's position isn't a place to
    // restore to; in both cases the last real placement is the one worth keeping. A maximized one's is
    // kept on the monitor it is on, so that the next launch maximizes there.
    if (IsIconic(ghWnd))
        return;
    if (!gGraphicSystem.mbFullScreen)
        gRegistry.Set("appwin", "maximized", IsZoomed(ghWnd) != FALSE);
    if (IsZoomed(ghWnd))
    {
        CarryWindowedArea(MonitorFromWindow(ghWnd, MONITOR_DEFAULTTONEAREST));
        return;
    }

    RECT rC, rW;
    GetClientRect(ghWnd, &rC);
    GetWindowRect(ghWnd, &rW);

    const LONG nClientW = rC.right - rC.left;
    const LONG nClientH = rC.bottom - rC.top;
    if (nClientW <= 0 || nClientH <= 0)
        return;

    ZRect& rTarget = gGraphicSystem.mbFullScreen ? grFullScreenArea : grWindowedArea;
    rTarget.Set(rW.left, rW.top, rW.left + nClientW, rW.top + nClientH);
    SaveArea(gGraphicSystem.mbFullScreen ? "full_" : "window_", rTarget);
}

void HandleWindowSizeChanged()
{
    if (!gpGraphicSystem || !gpGraphicSystem->GetScreenBuffer() || !gpMainWin)
        return;

    gbWindowSizeChanged = false;

    RECT rC;
    GetClientRect(ghWnd, &rC);
    SavePlacementToRegistry();


    // if minimized, stop rendering
    const bool bWasRenderingDisabled = !gbRenderingEnabled;
    if (rC.right - rC.left == 0 || rC.bottom - rC.top == 0)
        gbRenderingEnabled = false;
    else
        gbRenderingEnabled = true;

    if (gbRenderingEnabled)
    {
        if (bWasRenderingDisabled)
        {
            // Rendering is resuming after the window was minimized, so the OS threw its pixels away while
            // every window sat clean and unchanged, and compositing only copies windows that changed.
            // Recomputing visibility is the "all of it" signal: AddScreenRectAndComputeVisibility marks
            // every source buffer kReadyToRender on the way through.
            gGraphicSystem.GetScreenBuffer()->SetVisibilityComputingFlag(true);
        }

        // A window dragged to a monitor of another height is restyled for it, same size or not.
        const int64_t nMonitorH = WindowMonitorHeight();
        if (grFullArea.right != rC.right || grFullArea.bottom != rC.bottom || nMonitorH != gnMonitorHeight)
        {
            grFullArea.Set(0, 0, rC.right, rC.bottom);
            gnMonitorHeight = nMonitorH;
            ZGUI::ComputeLooks();

            gRegistry.Set("appwin", "fullscreen", gGraphicSystem.mbFullScreen);

            ZRect rCanvas(ZScreens::Canvas());     // the other monitors' regions move with our right edge
            gpGraphicSystem->HandleModeChanges(rCanvas);
            gpMainWin->SetArea(grFullArea);

            // gM just moved, so every size the type and spacing ramps derive is stale too: the same restyle
            // the palette path runs, for the other input ComputeLooks() reads.
            gpMainWin->PostComputeLooks();
            if (!gExtras.empty())
                gMessageSystem.Post(ZMessage("screens_moved"));

            gGraphicSystem.GetScreenBuffer()->SetVisibilityComputingFlag(true);
        }
    }
}


static std::wstring ExtraTitle(int64_t nScreen, const string& sTitle)
{
    return SH::s2w(string(szAppClass) + " - " + (sTitle.empty() ? "Monitor " + std::to_string(nScreen) : sTitle));
}

// The app's other windows come to the front under the one that was just activated, as if owned.
static void RaiseWith(HWND hActive)
{
    static bool bRaising = false;
    if (bRaising || gGraphicSystem.mbFullScreen)
        return;
    bRaising = true;
    const UINT nFlags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    const std::vector<ExtraWindow> extras(gExtras);
    for (const ExtraWindow& extra : extras)
    {
        if (extra.hWnd != hActive && IsWindowVisible(extra.hWnd) && !IsIconic(extra.hWnd))
            SetWindowPos(extra.hWnd, hActive, 0, 0, 0, 0, nFlags);
    }
    if (hActive != ghWnd && !IsIconic(ghWnd))
        SetWindowPos(ghWnd, hActive, 0, 0, 0, 0, nFlags);
    bRaising = false;
}

// The windows on other monitors. The keyboard and the focus are the main window's business whichever has
// them; the pointer is put in the screen buffer's space, past the main window's own.
LRESULT CALLBACK ExtraWndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    const ExtraWindow* pExtra = ExtraFor(hWnd);
    if (!pExtra || gbApplicationExiting)
        return DefWindowProcW(hWnd, message, wParam, lParam);
    if (DragMouse(hWnd, message, wParam, lParam))
        return 0;

    const ZRect rRegion(ZScreens::Area(pExtra->nScreen));
    const int64_t x = rRegion.left + GET_X_LPARAM(lParam);
    const int64_t y = rRegion.top + GET_Y_LPARAM(lParam);

    switch (message)
    {
    case WM_MOUSEMOVE:      gInput.OnMouseMove(x, y);       return 0;
    case WM_LBUTTONDOWN:    gInput.OnLButtonDown(x, y);     return 0;
    case WM_LBUTTONUP:      gInput.OnLButtonUp(x, y);       return 0;
    case WM_RBUTTONDOWN:    gInput.OnRButtonDown(x, y);     return 0;
    case WM_RBUTTONUP:      gInput.OnRButtonUp(x, y);       return 0;
    case WM_MOUSEWHEEL:
    {
        POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };      // this one is in screen coordinates
        ScreenToClient(hWnd, &pt);
        gInput.OnMouseWheel(rRegion.left + pt.x, rRegion.top + pt.y, (int64_t)-GET_WHEEL_DELTA_WPARAM(wParam));
        return 0;
    }
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT)
        {
            ::SetCursor(CursorHandle(gCursorShown));
            return TRUE;
        }
        return DefWindowProcW(hWnd, message, wParam, lParam);

    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_KEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYDOWN:
    case WM_SYSKEYUP:
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
    case WM_KILLFOCUS:
    case WM_SETFOCUS:
        return WndProc(hWnd, message, wParam, lParam);
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE)
            RaiseWith(hWnd);
        return WndProc(hWnd, message, wParam, lParam);

    case WM_CLOSE:
        gMessageSystem.Post(ZMessage("screen_closed", "screen", SH::FromInt(pExtra->nScreen)));
        return 0;
    case WM_WINDOWPOSCHANGED:
        gbScreensDirty = true;      // its size, most likely
        return DefWindowProcW(hWnd, message, wParam, lParam);
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(hWnd, nullptr);
        gbExtrasDamaged = true;
        return 0;
    default:
        return DefWindowProcW(hWnd, message, wParam, lParam);
    }
}

// The monitors in ZScreens' order: the primary, then the rest from left to right.
static std::vector<HMONITOR> Monitors()
{
    struct Found { HMONITOR h; MONITORINFO mi; };
    std::vector<Found> found;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR h, HDC, LPRECT, LPARAM lParam) -> BOOL
    {
        Found f = { h, {} };
        f.mi.cbSize = sizeof(f.mi);
        if (GetMonitorInfo(h, &f.mi))
            ((std::vector<Found>*)lParam)->push_back(f);
        return TRUE;
    }, (LPARAM)&found);

    std::stable_sort(found.begin(), found.end(), [](const Found& a, const Found& b)
    {
        const bool bA = (a.mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        const bool bB = (b.mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
        if (bA != bB)
            return bA;
        return a.mi.rcMonitor.left != b.mi.rcMonitor.left ? a.mi.rcMonitor.left < b.mi.rcMonitor.left : a.mi.rcMonitor.top < b.mi.rcMonitor.top;
    });

    std::vector<HMONITOR> monitors;
    for (const Found& f : found)
    {
        if (monitors.size() < (size_t)ZScreens::kMaxScreens)
            monitors.push_back(f.h);
    }
    return monitors;
}

// The main window to another monitor as it is: in full screen, maximized, or at the same place in it.
// What it is restored to goes along, so neither that nor the next launch takes it back.
static void MoveToScreen(int64_t nScreen)
{
    const std::vector<HMONITOR> monitors(Monitors());
    if (nScreen < 1 || nScreen > (int64_t)monitors.size() || IsIconic(ghWnd) || monitors[nScreen - 1] == MonitorFromWindow(ghWnd, MONITOR_DEFAULTTONEAREST))
        return;
    const HMONITOR hTo = monitors[nScreen - 1];
    MONITORINFO to = { sizeof(MONITORINFO) };
    if (!GetMonitorInfo(hTo, &to))
        return;

    if (gGraphicSystem.mbFullScreen)
    {
        CarryWindowedArea(hTo);
        grFullScreenArea.Set(to.rcMonitor.left, to.rcMonitor.top, to.rcMonitor.right, to.rcMonitor.bottom);
        MoveWindow(ghWnd, to.rcMonitor.left, to.rcMonitor.top, to.rcMonitor.right - to.rcMonitor.left, to.rcMonitor.bottom - to.rcMonitor.top, TRUE);
    }
    else
    {
        const bool bMaximized = IsZoomed(ghWnd) != FALSE;
        if (bMaximized)
            ShowWindow(ghWnd, SW_SHOWNOACTIVATE);       // it is maximized on the monitor it is restored to
        RECT rWas = {};
        GetWindowRect(ghWnd, &rWas);
        const ZRect r(CarriedToMonitor(rWas, hTo));
        SetWindowPos(ghWnd, nullptr, (int)r.left, (int)r.top, (int)r.Width(), (int)r.Height(), SWP_NOZORDER | SWP_NOACTIVATE);
        SavePlacementToRegistry();
        if (bMaximized)
            ShowWindow(ghWnd, SW_SHOWMAXIMIZED);
    }

    gbWindowSizeChanged = true;
}

static void OpenExtra(int64_t nScreen, HMONITOR hMonitor, bool bFullscreen)
{
    static bool bRegistered = false;
    if (!bRegistered)
    {
        WNDCLASSEXW wc = {};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = ExtraWndProc;
        wc.hInstance = g_hInst;
        wc.hIcon = (HICON)GetClassLongPtr(ghWnd, GCLP_HICON);
        wc.hIconSm = (HICON)GetClassLongPtr(ghWnd, GCLP_HICONSM);
        wc.hCursor = ::LoadCursor(NULL, IDC_ARROW);
        wc.lpszClassName = L"ZScreenWindow";
        RegisterClassExW(&wc);
        bRegistered = true;
    }

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(hMonitor, &mi))
        return;

    ExtraWindow extra;
    extra.nScreen = nScreen;
    extra.rMonitor = mi.rcMonitor;
    extra.bFullscreen = bFullscreen;
    const RECT& r = bFullscreen ? mi.rcMonitor : mi.rcWork;
    extra.sTitle = ZScreens::Title(nScreen);
    extra.hWnd = CreateWindowExW(0, L"ZScreenWindow", ExtraTitle(nScreen, extra.sTitle).c_str(), bFullscreen ? WS_POPUP : WS_OVERLAPPEDWINDOW,
        r.left, r.top, r.right - r.left, r.bottom - r.top, bFullscreen ? ghWnd : nullptr, nullptr, g_hInst, nullptr);
    if (!extra.hWnd)
    {
        ZERROR("CreateWindow failed for monitor ", nScreen, ": ", (int64_t)GetLastError(), "\n");
        return;
    }

    gExtras.push_back(extra);
    ShowWindow(extra.hWnd, bFullscreen ? SW_SHOWNOACTIVATE : SW_SHOWMAXIMIZED);
    SetForegroundWindow(ghWnd);     // the keyboard stays where it was
}

// Every window of the app at once: hidden while it finishes on the way out, or back if it stays after all.
static void ShowApp(bool bShow)
{
    const std::vector<ExtraWindow> extras(gExtras);
    for (const ExtraWindow& extra : extras)
        ShowWindow(extra.hWnd, bShow && !IsIconic(ghWnd) ? SW_SHOWNA : SW_HIDE);
    ShowWindow(ghWnd, bShow ? SW_SHOW : SW_HIDE);
    if (bShow)
        SetForegroundWindow(ghWnd);
}

// Opens, closes and measures the windows on the other monitors, for what the app wants and what is
// plugged in now. Cheap when nothing moved: the main loop calls it every pass.
void SyncScreens()
{
    // Minimized, the app takes its other windows along. Hidden, not minimized: they come back as they were,
    // snapped or maximized, and don't take the keyboard.
    static bool bHidden = false;
    if (const bool bHide = IsIconic(ghWnd) != FALSE; bHide != bHidden)
    {
        bHidden = bHide;
        const std::vector<ExtraWindow> extras(gExtras);
        for (const ExtraWindow& extra : extras)
        {
            if (!extra.bFullscreen)
                ShowWindow(extra.hWnd, bHide ? SW_HIDE : SW_SHOWNA);
        }
    }

    if (!gpGraphicSystem || !gpGraphicSystem->GetScreenBuffer() || !gpMainWin || IsIconic(ghWnd))
        return;
    for (ExtraWindow& extra : gExtras)
    {
        const string sTitle(ZScreens::Title(extra.nScreen));
        if (sTitle != extra.sTitle)
        {
            extra.sTitle = sTitle;
            SetWindowTextW(extra.hWnd, ExtraTitle(extra.nScreen, sTitle).c_str());
        }
    }
    if (!gbScreensDirty && ZScreens::Wanted() == gnScreensShown)
        return;
    gbScreensDirty = false;
    SavePlacementToRegistry();      // moved between monitors alike, it has the size it had

    const std::vector<HMONITOR> monitors(Monitors());
    if (monitors.empty())
        return;         // between display modes: the change that ends it comes back here
    const auto itMain = std::find(monitors.begin(), monitors.end(), MonitorFromWindow(ghWnd, MONITOR_DEFAULTTONEAREST));
    const bool bFullscreen = gGraphicSystem.mbFullScreen;
    bool bChanged = ZScreens::SetScreens((int64_t)monitors.size(), itMain == monitors.end() ? 1 : (itMain - monitors.begin()) + 1, bFullscreen);

    const uint32_t nWanted = ZScreens::Wanted();
    for (size_t i = gExtras.size(); i-- > 0; )
    {
        const ExtraWindow extra = gExtras[i];
        bool bKeep = (nWanted & (1u << extra.nScreen)) != 0 && extra.bFullscreen == bFullscreen;
        if (bKeep)
        {
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            bKeep = GetMonitorInfo(monitors[extra.nScreen - 1], &mi) && EqualRect(&mi.rcMonitor, &extra.rMonitor);     // a monitor moved or resized gets a new one
        }
        if (!bKeep)
        {
            bChanged |= ZScreens::SetAreaSize(extra.nScreen, 0, 0);
            gExtras.erase(gExtras.begin() + i);     // first: destroying it sends it messages
            DestroyWindow(extra.hWnd);
        }
    }
    for (int64_t n = 1; n <= (int64_t)monitors.size(); n++)
    {
        if ((nWanted & (1u << n)) && std::none_of(gExtras.begin(), gExtras.end(), [n](const ExtraWindow& e) { return e.nScreen == n; }))
            OpenExtra(n, monitors[n - 1], bFullscreen);
    }
    gnScreensShown = nWanted;

    for (const ExtraWindow& extra : gExtras)
    {
        RECT r = {};
        GetClientRect(extra.hWnd, &r);
        if (r.right > 0 && r.bottom > 0)
            bChanged |= ZScreens::SetAreaSize(extra.nScreen, r.right, r.bottom);
    }

    if (bChanged)
    {
        ZRect rCanvas(ZScreens::Canvas());
        gpGraphicSystem->HandleModeChanges(rCanvas);
        gpGraphicSystem->GetScreenBuffer()->SetVisibilityComputingFlag(true);
        gbExtrasDamaged = true;
        gMessageSystem.Post(ZMessage("screens_changed"));
    }
}

// A drag between monitors (ZScreens::BeginDrag). The pointer is taken for the main window, so that it is
// followed over other programs' windows and the bare desktop too, and each position is put in the region
// of the monitor it is on.
//
// Where a point of the desktop is in the screen buffer. One of our windows under it says; otherwise the
// nearest point of the window we have on that monitor. A monitor without one is given one, and until that
// is up the pointer stays where it was.
static ZPoint DragPoint(POINT pt)
{
    HWND hWnd = WindowFromPoint(pt);
    if (hWnd != ghWnd && !ExtraFor(hWnd))
    {
        const std::vector<HMONITOR> monitors(Monitors());
        const int64_t nScreen = (std::find(monitors.begin(), monitors.end(), MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)) - monitors.begin()) + 1;
        hWnd = ghWnd;
        if (nScreen != ZScreens::MainScreen() && nScreen <= (int64_t)monitors.size())
        {
            const auto it = std::find_if(gExtras.begin(), gExtras.end(), [nScreen](const ExtraWindow& e) { return e.nScreen == nScreen; });
            if (it == gExtras.end() || ZScreens::Area(nScreen).Width() <= 0)
            {
                ZScreens::DragOver(nScreen);
                return gInput.lastMouseMove;
            }
            hWnd = it->hWnd;
        }
    }

    RECT rC = {};
    GetClientRect(hWnd, &rC);
    ScreenToClient(hWnd, &pt);
    const int64_t x = std::clamp<int64_t>(pt.x, 0, std::max<int64_t>(0, rC.right - 1));
    const int64_t y = std::clamp<int64_t>(pt.y, 0, std::max<int64_t>(0, rC.bottom - 1));
    if (const ExtraWindow* pExtra = ExtraFor(hWnd))
        return ZScreens::Area(pExtra->nScreen).TL() + ZPoint(x, y);
    return ZPoint((int64_t)((float)x / gfMouseMultX), (int64_t)((float)y / gfMouseMultY));
}

static void EndDragHold()
{
    gbDragHeld = false;
    if (GetCapture() == ghWnd)
        ReleaseCapture();
}

// Every pass of the main loop. Opening a window takes the capture away, and moves the regions under a
// pointer that isn't moving.
static void SyncDrag()
{
    if (!ZScreens::Dragging() || !gInput.lButtonDown)
    {
        if (gbDragHeld)
            EndDragHold();
        return;
    }

    if (!gbDragHeld)
        gbDragMoved = false;
    gbDragHeld = true;
    if (GetCapture() != ghWnd)
        SetCapture(ghWnd);
    if (gbDragMoved)
    {
        const ZPoint at(DragPoint(gDragAt));
        gInput.OnMouseMove(at.x, at.y);     // nothing, if it is where it was
    }
}

// The mouse while the pointer is held for a drag; false for any other message.
static bool DragMouse(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (!gbDragHeld || (message != WM_MOUSEMOVE && message != WM_LBUTTONUP))
        return false;

    // Not from lParam: Windows scales the desktop for us where monitors differ in DPI, leaving gaps between
    // them, and one window's coordinates carried on past its own monitor needn't land on the right one.
    if (!GetCursorPos(&gDragAt))
    {
        gDragAt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
        ClientToScreen(hWnd, &gDragAt);
    }
    gbDragMoved = true;
    const ZPoint at(DragPoint(gDragAt));
    gInput.OnMouseMove(at.x, at.y);
    if (message == WM_LBUTTONUP || (wParam & MK_LBUTTON) == 0)     // let go where we weren't told
    {
        EndDragHold();
        gInput.OnLButtonUp(at.x, at.y);
    }
    return true;
}

// The rest of a present, for ZScreenBuffer::EndPresent: rClip of the screen buffer onto the windows
// on other monitors. See PaintToSystem for how SetDIBitsToDevice counts its source.
void PlatformPresentExtras(ZScreenBuffer* pScreen, const ZRect& rClip)
{
    const ZRect rBuffer(pScreen->GetArea());
    for (const ExtraWindow& extra : gExtras)
    {
        const ZRect rRegion(ZScreens::Area(extra.nScreen));
        ZRect r(rClip);
        if (rRegion.Width() <= 0 || !r.Intersect(rRegion) || !r.Intersect(rBuffer))
            continue;

        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biWidth = (LONG)rBuffer.Width();
        info.bmiHeader.biHeight = (LONG)-rBuffer.Height();

        HDC hDC = GetDC(extra.hWnd);
        SetDIBitsToDevice(hDC, (int)(r.left - rRegion.left), (int)(r.top - rRegion.top), (DWORD)r.Width(), (DWORD)r.Height(),
            (int)r.left, (int)(rBuffer.Height() - r.bottom), 0, (UINT)rBuffer.Height(), pScreen->GetPixels(), &info, DIB_RGB_COLORS);
        ReleaseDC(extra.hWnd, hDC);
    }
}


LRESULT CALLBACK WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{   
    if (gbApplicationExiting)
        return 0;
    if (DragMouse(hWnd, message, wParam, lParam))
        return 0;

    int wmId, wmEvent;

    static int count = 0;
    switch (message) 
    {
    case WM_GETMINMAXINFO:
    {
        // A floor for dragging a window's edges. Not for fullscreen, which is the monitor's size whatever
        // that is: a smaller one (a remote session's) would be overrun.
        if (!gGraphicSystem.mbFullScreen)
        {
            // 1600 x 1024 on a 4K monitor, and the same share of a smaller one: type and controls
            // are sized from the monitor's height, so as much fits. Asked with hWnd, since this
            // comes before CreateWindow has returned.
            int64_t nMonitorH = 2160;
            MONITORINFO mi;
            mi.cbSize = sizeof(mi);
            if (GetMonitorInfo(MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST), &mi))
                nMonitorH = std::min<int64_t>(nMonitorH, mi.rcMonitor.bottom - mi.rcMonitor.top);
            LPMINMAXINFO lpMMI = (LPMINMAXINFO)lParam;
            lpMMI->ptMinTrackSize.x = (LONG)(1600 * nMonitorH / 2160);
            lpMMI->ptMinTrackSize.y = (LONG)(1024 * nMonitorH / 2160);
        }
    }
    break;
    case WM_DISPLAYCHANGE:
        gbScreensDirty = true;
        if (gGraphicSystem.mbFullScreen)
            FitFullscreenToMonitor();
        break;
    case WM_WINDOWPOSCHANGED:
    {
        gbScreensDirty = true;      // it may be on another monitor now
        RECT rC;
        GetClientRect(ghWnd, &rC);
        if (rC.right-rC.left != grFullArea.Width() ||
            rC.bottom-rC.top != grFullArea.Height() ||
            WindowMonitorHeight() != gnMonitorHeight)
            gbWindowSizeChanged = true;
        else if (!gbRenderingEnabled && rC.right > rC.left && rC.bottom > rC.top)
        {
            // Restored from minimized at the same size. Minimizing reports a 0x0 client rect, which turns
            // rendering off but deliberately leaves grFullArea alone, so on the way back the size matches
            // and the test above says nothing happened. Without this, rendering would stay off and the
            // window blank.
            gbWindowSizeChanged = true;
        }
    }
        break;
    case WM_SYSCOMMAND:
        DefWindowProcW(hWnd, message, wParam, lParam);
        if (wParam == SC_MAXIMIZE || wParam == SC_RESTORE)
        {
            gbWindowSizeChanged = true;
        }
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_ENTERSIZEMOVE:
        break;
    case WM_EXITSIZEMOVE:
        DefWindowProcW(hWnd, message, wParam, lParam);
        RECT rC;
        GetClientRect(ghWnd, &rC);
        if (rC.right - rC.left != grFullArea.Width() || rC.bottom - rC.top != grFullArea.Height())
            gbWindowSizeChanged = true;
        // A drag that only moves the window never sets gbWindowSizeChanged, so HandleWindowSizeChanged
        // would not persist the new position.
        SavePlacementToRegistry();
        break;
    case WM_COMMAND:
        wmId    = LOWORD(wParam); 
        wmEvent = HIWORD(wParam); 
        switch (wmId)
        {   
        case IDOK:
            SendMessage (hWnd, WM_CLOSE, 0, 0);
            break;
        default:
            return DefWindowProcW(hWnd, message, wParam, lParam);
        }
        break;
    case WM_PAINT:
        return TRUE;
    case WM_DESTROY:
        gbApplicationExiting = true;
        break;
    case WM_CLOSE:
        if (gpMayQuit && !gpMayQuit())
            return 0;
        return DefWindowProcW(hWnd, message, wParam, lParam);
    case WM_ENDSESSION:
        // Signing out or shutting down: the process can be ended as soon as this returns.
        if (wParam)
        {
            gbApplicationExiting = true;
            ZFrameworkApp::Shutdown();
            TerminateProcess(GetCurrentProcess(), 0);
        }
        break;
    case WM_CHAR:
    {
        // UTF-16: a character past 0xFFFF comes as two messages
        static uint32_t nHigh = 0;
        const uint32_t c = (uint32_t)wParam;
        if (c >= 0xD800 && c < 0xDC00)
        {
            nHigh = c;
            break;
        }
        if (c >= 0xDC00 && c < 0xE000)
        {
            if (nHigh)
                gInput.OnChar(0x10000 + ((nHigh - 0xD800) << 10) + (c - 0xDC00));
        }
        else
        {
            gInput.OnChar(c);
        }
        nHigh = 0;
        break;
    }
    case WM_SYSCHAR:
        // An ALT+key, which has been through OnKeyDown. Windows would look for it in a menu bar we don't
        // have, and beep. ALT+SPACE still opens the window's own menu.
        if (wParam == VK_SPACE)
            return DefWindowProcW(hWnd, message, wParam, lParam);
        break;
    case WM_SYSKEYDOWN:
    case WM_KEYDOWN:
        gInput.OnKeyDown((uint32_t)wParam);
        if ((wParam == VK_RETURN && gInput.IsKeyDown(VK_MENU)) || wParam == VK_F11)   // alt-enter, or F11 as browsers have it
        {
            SwitchFullscreen(!gGraphicSystem.mbFullScreen);
        }
        // ~, with CTRL: on other keyboards the key alone is a letter or an apostrophe.
        else if (wParam == VK_OEM_3 && gInput.IsKeyDown(VK_CONTROL) && gInput.mbDeveloperKeys)
        {
            gMessageSystem.Post(ZMessage("toggleconsole"));
        }
        else if (wParam == 'f' || wParam == 'F')
        {
            if (gInput.IsKeyDown(VK_CONTROL) && gInput.mbCtrlFFullscreen)
                SwitchFullscreen(!gGraphicSystem.mbFullScreen);
        }
        else if (wParam == 'O' && gInput.mbDeveloperKeys)
        {
            gMessageSystem.Post(ZMessage("{toggleoverlay;target=MainAppMessageTarget}"));
        }
#ifdef _WIN32
        else if (wParam == 'L' && gInput.IsKeyDown(VK_CONTROL) && gInput.mbDeveloperKeys)
        {
            string sURL;
            ShellExecute(0, "open", gLogger.msLogFilename.c_str(), 0, 0, SW_SHOWNORMAL);

            return true;
        }
#endif
        break;
    case WM_SYSKEYUP:
    case WM_KEYUP:
        gInput.OnKeyUp((uint32_t)wParam);
        break;
    case WM_LBUTTONDOWN:
        gInput.OnLButtonDown((int64_t)((float)GET_X_LPARAM(lParam) / gfMouseMultX), (int64_t)((float)GET_Y_LPARAM(lParam) / gfMouseMultY));
        break;
    case WM_LBUTTONUP:
        gInput.OnLButtonUp((int64_t)((float)GET_X_LPARAM(lParam) / gfMouseMultX), (int64_t)((float)GET_Y_LPARAM(lParam) / gfMouseMultY));
        break;
    case WM_RBUTTONDOWN:
        gInput.OnRButtonDown((int64_t)((float)GET_X_LPARAM(lParam) / gfMouseMultX), (int64_t)((float)GET_Y_LPARAM(lParam) / gfMouseMultY));
        break;
    case WM_RBUTTONUP:
        gInput.OnRButtonUp((int64_t)((float)GET_X_LPARAM(lParam) / gfMouseMultX), (int64_t)((float)GET_Y_LPARAM(lParam) / gfMouseMultY));
        break;
    case WM_XBUTTONDOWN:
    case WM_XBUTTONUP:
        // The mouse's side buttons go out as the keys Windows names them (VK_XBUTTON1 is Back), so a window
        // handles them along with the rest of its keys. TRUE, as the docs ask, which also keeps
        // DefWindowProc from sending the same press again as WM_APPCOMMAND.
        if (message == WM_XBUTTONDOWN)
            gInput.OnKeyDown(GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2);
        else
            gInput.OnKeyUp(GET_XBUTTON_WPARAM(wParam) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2);
        return TRUE;
    case WM_MOUSEMOVE:
        gInput.OnMouseMove((int64_t)((float)GET_X_LPARAM(lParam) / gfMouseMultX), (int64_t)((float)GET_Y_LPARAM(lParam) / gfMouseMultY));
        break;
    case WM_NCHITTEST:
    {
        LRESULT hit = DefWindowProcW(hWnd, message, wParam, lParam);
        if (hit == HTCLIENT)
        {
            POINT pt = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
            ScreenToClient(hWnd, &pt);
            hit = SizingBandHit(pt);
        }
        return hit;
    }
    case WM_SETCURSOR:
        // Sent on every mouse move. Left to DefWindowProc, the client area gets the class cursor back
        // each time, which would undo UpdateCursor a pixel later. The frame keeps its resize arrows.
        if (LOWORD(lParam) == HTCLIENT)
        {
            ::SetCursor(CursorHandle(gCursorShown));
            return TRUE;
        }
        // Not ours: the frame and the sizing strip. DefWindowProc sets the resize arrows.
        return DefWindowProcW(hWnd, message, wParam, lParam);
    case WM_MOUSEWHEEL:
        {
            // Wheel messages return the mouse position in screen coords; we need client coords

            POINT clientTopLeft;
            clientTopLeft.x = 0;
            clientTopLeft.y = 0;
            ClientToScreen(hWnd, &clientTopLeft);
            gInput.OnMouseWheel((int64_t)((GET_X_LPARAM(lParam) - clientTopLeft.x) / gfMouseMultX), (int64_t)((GET_Y_LPARAM(lParam) - clientTopLeft.y) / gfMouseMultY), (int64_t)-GET_WHEEL_DELTA_WPARAM(wParam));  // negated, since wheel up is a positive number
    }
        break;
    case WM_KILLFOCUS:
        gInput.ReleaseKeys();       // their keyups go to whichever window has focus now
        gTimer.Stop();
        break;
    case WM_SETFOCUS:
    {
        ZScreenBuffer* pSB = gGraphicSystem.GetScreenBuffer();
        gInput.SyncKeys();          // keys pressed or let go while the window didn't have focus

        if (pSB)
            pSB->SetVisibilityComputingFlag(true);

        gTimer.Start();
        gMessageSystem.Post(ZMessage("pause", "set", "0"));
    }
        break;
    case WM_COPYDATA:
        return ZOneInstance::Received(hWnd, lParam) ? TRUE : DefWindowProcW(hWnd, message, wParam, lParam);
    case WM_DROPFILES:
    {
        // The first thing dropped, to whoever listens for "drop_files".
        HDROP hDrop = (HDROP)wParam;
        std::wstring sPath(DragQueryFileW(hDrop, 0, nullptr, 0), L'\0');
        if (!sPath.empty() && DragQueryFileW(hDrop, 0, sPath.data(), (UINT)sPath.size() + 1) > 0)
        {
            try
            {
                gMessageSystem.Post(ZMessage("drop_files", "path", std::filesystem::path(sPath).string()));
            }
            catch (...) {}      // a name the code page can't hold
        }
        DragFinish(hDrop);
        SetForegroundWindow(hWnd);
    }
        break;
    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE)
        {
            gInput.ReleaseKeys();
            gMessageSystem.Post(ZMessage("pause", "set", "1"));
            gTimer.Stop();
        }
        else
        {
            if (hWnd == ghWnd)
                RaiseWith(hWnd);
            gInput.SyncKeys();
            gMessageSystem.Post(ZMessage("pause", "set", "0"));
            gTimer.Start();
        }
        break;
    default:
        return DefWindowProcW(hWnd, message, wParam, lParam);
    }
    return 0;
}

#endif // _WIN64