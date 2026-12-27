#pragma once

#include "ZTypes.h"
#include "ZWin.h"
#include "ZWinBtn.h"
#include "ZTimer.h"


class ZMainWin : public ZWin
{
public:
    ZMainWin();

    bool    Init();
    bool    Shutdown();
    bool    Paint();
    bool    ComputeVisibility();
    void    SetArea(const ZRect& newArea);
    void    RenderToBuffer(tZBufferPtr pTexture, const ZRect& rSrc, const ZRect& rDst, ZWin* pThis = nullptr); // overridden because this window is never visible

    tZBufferPtr GetSurface() { return mpSurface; }

    void    ShowMessageBox(std::string title, std::string message, std::string onOKMessage);

protected:
    bool    HandleMessage(const ZMessage& message);
    void    ShowMainMenu();
};

extern ZMainWin* gpMainWin;

// Asked when the window's close button is pressed, on the thread that owns the window. False keeps
// the app open, so it can ask first and post "quit_app_confirmed" itself. Unset, the app quits.
// "hide_app" takes every window of the app off screen meanwhile; "show_app" puts them back.
extern bool (*gpMayQuit)();


