#include "ZMainWin.h"
#include "ZFont.h"
#include "Resources.h"
#include "ZGUIStyle.h"
#include "ZMessageSystem.h"
#include "ZTimer.h"
#include "ZWinRichDoc.h"
#include "zhelpers/StringHelpers.h"
#include "ZWinText.h"
#include <iostream>

extern bool             gbApplicationExiting;
extern bool             gbApplicationRestart;
bool                    (*gpMayQuit)() = nullptr;


#ifdef _DEBUG
#define new new(_NORMAL_BLOCK, THIS_FILE, __LINE__)
#undef THIS_FILE
static char THIS_FILE[] = __FILE__;
#endif

using namespace std;





ZMainWin::ZMainWin()
{
    msWinName = "mainwin";
}

bool ZMainWin::Init()
{
    gMessageSystem.AddNotification("app_restart", this);
    gMessageSystem.AddNotification("theme_changed", this);
    gMessageSystem.AddNotification("quit_app_confirmed", this);
    gMessageSystem.AddNotification("chardown", this);
    gMessageSystem.AddNotification("keydown", this);
    gMessageSystem.AddNotification("keyup", this);
    gMessageSystem.AddNotification("message_box", this);

    mbAcceptsCursorMessages = true;

    mbVisible = false;

    return ZWin::Init();
}

bool ZMainWin::Shutdown()
{
    return ZWin::Shutdown();
}

bool ZMainWin::Paint() 
{
    return ZWin::Paint();
}           

void ZMainWin::RenderToBuffer(tZBufferPtr pDest, const ZRect& rAbsSrc, const ZRect& rDst, ZWin* pThis)
{
    if (!mbInitted || pThis == this)
        return;

    ZRect rAbsIntersection(rAbsSrc);
    if (!rAbsIntersection.Intersect(mAreaAbsolute))
        return;// no intersection

    const std::vector<ZWinPin> children(PinChildren());
    for (auto it = children.rbegin(); it != children.rend(); it++)
        (*it)->RenderToBuffer(pDest, rAbsSrc, rDst, pThis);
}


void ZMainWin::SetArea(const ZRect& newArea)
{
    if (mAreaInParent == newArea)
        return;

    ZWin::SetArea(newArea);
    OnParentAreaChange();
    InvalidateChildren();
}


bool ZMainWin::ComputeVisibility()
{
    // Fails rather than waits when the child list is busy; the caller retries next frame.
    if (!mChildListMutex.try_lock())
        return false;

    for (tWinList::reverse_iterator it = mChildList.rbegin(); it != mChildList.rend(); it++)
    {
        ZWin* pWin = *it;

        if (pWin->mbVisible)
        {
            if (!pWin->ComputeVisibility())
            {
                mChildListMutex.unlock();
                return false;
            }
        }
    }

    mChildListMutex.unlock();
    return true;
}

bool ZMainWin::HandleMessage(const ZMessage& message)
{
    string sType = message.GetType();

    if (sType == "cursor_msg")
    {
        return ZWin::HandleMessage(message);
    }
    else if (sType == "chardown")
    {
        return true;
    }
    else if (sType == "keydown")
    {
        return true;
    }
    else if (sType == "keyup")
    {
        return true;
    }
    else if (sType == "quit_app_confirmed")
    {
        gbApplicationExiting = true;
        InvalidateChildren();       // wakes children that may be waiting on CVs
        return true;
    }
    else if (sType == "app_restart")
    {
        gbApplicationRestart = true;
        gbApplicationExiting = true;
        InvalidateChildren();       // wakes children that may be waiting on CVs
        return true;
    }
    else if (sType == "theme_changed")
    {
        // The palette changed: recompute the globals every window's style is derived from, drop asset
        // variants built against the old palette, then hand the pass to the window tree. Each window
        // restyles on its own thread.
        ZGUI::ComputeLooks();
        gResources.OnThemeChanged();
        ComputeLooks();
        return true;
    }
    else if (sType == "message_box")
    {
        ShowMessageBox(message.GetParam("caption"), message.GetParam("text"), message.GetParam("on_ok"));
    }

    return ZWin::HandleMessage(message);
}


void ZMainWin::ShowMessageBox(std::string caption, std::string text, std::string onOKMessage)
{
    ZWinDialog* pMsgBox = new ZWinDialog();
    pMsgBox->msWinName = "MessageBox";
    pMsgBox->mbAcceptsCursorMessages = true;
    pMsgBox->mbAcceptsFocus = true;

    ZRect r(800, 300);
    pMsgBox->SetArea(r);
    pMsgBox->mBehavior = ZWinDialog::Draggable | ZWinDialog::OKButton;
    pMsgBox->SetStyle(gDefaultDialogStyle);

    pMsgBox->msOnOKMessage = onOKMessage;

    ZRect rCaption(r);
    ZWinLabel* pLabel = new ZWinLabel();
    pLabel->msText = caption;
    pMsgBox->SetArea(rCaption);
    pMsgBox->SetStyle(gStyleCaption);
    pMsgBox->OwnStyle().pos = ZGUI::CT;
    pMsgBox->OwnStyle().fp.nScalePoints = 1000;
    pMsgBox->OwnStyle().fp.nWeight = 500;
    pMsgBox->OwnStyle().look = ZGUI::ZTextLook::kEmbossed;
    pMsgBox->OwnStyle().look.colTop = 0xff999999;
    pMsgBox->OwnStyle().look.colBottom = 0xff777777;
    pMsgBox->ChildAdd(pLabel);



    ZWinRichDoc* pForm = new ZWinRichDoc();
    auto looks = ZWinRichDoc::DefaultLooks();
    looks.body = gStyleGeneralText;
    looks.nBackground = gDefaultDialogFill;
    pForm->SetLooks(looks);

    ZRect rForm(1400, 1000);
    rForm = ZGUI::Arrange(rForm, r, ZGUI::C);
    pForm->SetArea(rForm);
    pForm->mbAcceptsCursorMessages = false;
    pMsgBox->ChildAdd(pForm);
    ChildAdd(pMsgBox);
    pMsgBox->Arrange(ZGUI::C, mAreaLocal);

    pForm->SetText(text);


    pForm->Invalidate();


}

