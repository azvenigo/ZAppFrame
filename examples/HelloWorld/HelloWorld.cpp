// A window with a panel of controls beside it. Click to drop a ball.

#include "App.h"
#include "ZMainWin.h"
#include "ZWinControlPanel.h"
#include "ZGUIStyle.h"
#include "ZMessageSystem.h"
#include "ZTimer.h"
#include "Resources.h"
#include "zhelpers/ZColor.h"
#include <algorithm>
#include <vector>

using namespace std;

const char* gpAppName = "HelloWorld";

const int64_t kFrameMS = 16;

static uint32_t Hue(int64_t nDegrees, double fSaturation, double fValue)
{
    return COL::AHSV_To_ARGB(255, (uint32_t)(nDegrees % 360 * 1023 / 360), (uint32_t)(fSaturation * 1023), (uint32_t)(fValue * 1023));
}

struct Ball
{
    double x, y, dx, dy, r;
    Z3D::Vec3f color;
};

class HelloWin : public ZWin
{
public:
    HelloWin()
    {
        msWinName = "hello";                // messages are sent to a window by this name
        mbAcceptsCursorMessages = true;
        mIdleSleepMS = 1000;                // a message or a click wakes it at once
    }

    // Runs on this window's own thread, as Paint and HandleMessage do. Nothing to move means nothing to
    // paint, and the thread goes back to sleep.
    bool Process() override
    {
        const int64_t nNow = gTimer.GetMSSinceEpoch();
        if (!mbAnimate || mBalls.empty() || !mpSurface)
        {
            mIdleSleepMS = 1000;
            return false;
        }

        mIdleSleepMS = max<int64_t>(1, mnNextFrame - nNow);
        if (nNow < mnNextFrame)
            return false;
        mnNextFrame = nNow + kFrameMS;
        mIdleSleepMS = kFrameMS;

        MoveBalls();
        mbInvalid = true;                   // have Paint called
        return true;
    }

    bool Paint() override
    {
        if (!PrePaintCheck())
            return false;

        const lock_guard<recursive_mutex> lock(mpSurface->GetMutex());

        // top left, top right, bottom right, bottom left
        uint32_t background[4] = { Hue(mnHue, 0.6, 0.35), Hue(mnHue + 30, 0.7, 0.5), Hue(mnHue + 60, 0.8, 0.2), Hue(mnHue + 30, 0.8, 0.1) };
        mpSurface->FillGradient(background);

        const Z3D::Vec3f light(-1, -2, 2), eye(0, 0, 1), ambient(0.05f, 0.05f, 0.05f), shine(0.7f, 0.7f, 0.7f);
        for (const Ball& b : mBalls)
            mpSurface->DrawSphere(ZPoint((int64_t)b.x, (int64_t)b.y), (int64_t)b.r, light, eye, ambient, b.color, shine, 30.0f);

        ZGUI::Style text(gStyleCaption);
        text.fp.nScalePoints = mnTextSize * 100;
        text.look.decoration = ZGUI::ZTextLook::kShadowed;
        text.look.SetCol(0xffffffff, Hue(mnHue + 180, 0.4, 1.0));
        text.Font()->DrawTextParagraph(mpSurface.get(), "Hello World", mAreaLocal, &text);

        ZGUI::Style hint(gStyleCaption);
        hint.pos = ZGUI::CB;
        hint.pad.v = (int32_t)gM;
        hint.Font()->DrawTextParagraph(mpSurface.get(), "Click to drop a ball", mAreaLocal, &hint);

        return ZWin::Paint();
    }

    bool OnMouseDownL(int64_t x, int64_t y) override
    {
        const uint32_t c = Hue((int64_t)mnBalls++ * 47, 0.8, 1.0);
        const double r = gM * (1.0 + mnBalls % 4 * 0.7);
        mBalls.push_back({ (double)x, (double)y, r * (mnBalls % 2 ? 0.12 : -0.12), 0, r,
            Z3D::Vec3f(ARGB_R(c) / 255.0f, ARGB_G(c) / 255.0f, ARGB_B(c) / 255.0f) });
        mbInvalid = true;
        return true;
    }

    // What the controls below send
    bool HandleMessage(const ZMessage& message) override
    {
        const string sType(message.GetType());
        if (sType == "changed")
        {
            mbInvalid = true;
            return true;
        }
        if (sType == "clear")
        {
            mBalls.clear();
            mbInvalid = true;
            return true;
        }
        return ZWin::HandleMessage(message);
    }

    bool OnParentAreaChange() override
    {
        SetArea(mpParentWin->GetArea());    // fill the app's window
        return ZWin::OnParentAreaChange();
    }

    // The controls write straight into these.
    int64_t mnTextSize = 60;
    int64_t mnHue = 210;
    bool    mbAnimate = true;

private:
    void MoveBalls()
    {
        const double fFloor = (double)mAreaLocal.Height(), fRight = (double)mAreaLocal.Width();
        for (Ball& b : mBalls)
        {
            b.dy += gM * 0.02;
            b.x += b.dx;
            b.y += b.dy;
            if (b.y > fFloor - b.r)
            {
                b.y = fFloor - b.r;
                b.dy *= -0.9;
            }
            if (b.x < b.r || b.x > fRight - b.r)
            {
                b.x = clamp(b.x, b.r, max(b.r, fRight - b.r));
                b.dx = -b.dx;
            }
        }
    }

    vector<Ball>    mBalls;
    int64_t         mnBalls = 0;
    int64_t         mnNextFrame = 0;
};

void CreateWindows()
{
    HelloWin* pHello = new HelloWin();
    pHello->SetArea(grFullArea);
    gpMainWin->ChildAdd(pHello);

    gnControlPanelButtonHeight = gM * 2;
    gnControlPanelEdge = gSpacer;

    ZWinControlPanel* pPanel = new ZWinControlPanel();
    pPanel->SetArea(ZRect(gM, gM, gM * 15, gM * 30));
    pPanel->Init();
    pPanel->Caption("size", "Text size");
    pPanel->Slider("size", &pHello->mnTextSize, 10, 150, 1, 0.1, "{changed;target=hello}", true);
    pPanel->Caption("hue", "Color");
    pPanel->Slider("hue", &pHello->mnHue, 0, 359, 1, 0.1, "{changed;target=hello}", true);
    pPanel->AddSpace(gSpacer);
    pPanel->Toggle("animate", &pHello->mbAnimate, "Animate", "{changed;target=hello}", "{changed;target=hello}");
    pPanel->Button("clear", "Clear", "{clear;target=hello}");
    pPanel->Button("fullscreen", "Full screen", "{toggle_fullscreen}");
    pPanel->Button("quit", "Quit", "{quit_app_confirmed}");
    pPanel->FitToControls();
    gpMainWin->ChildAdd(pPanel);
}
