#include "ZInput.h"
#include "ZScreens.h"
#include "zhelpers/StringHelpers.h"
#include "ZTimer.h"
#include "ZMainWin.h"
#include "ZKeyBindings.h"
#include <bit>

#ifdef _WIN64
#include <shellapi.h>   // DragQueryFileW, for files copied in Explorer
#endif

using namespace std;

#ifndef _WIN32
namespace
{
    void ReplaceText(string& s, const string& sFrom, const string& sTo)
    {
        for (size_t n = s.find(sFrom); n != string::npos; n = s.find(sFrom, n + sTo.length()))
            s.replace(n, sFrom.length(), sTo);
    }
}
#endif

#ifdef __APPLE__
namespace
{
    // Whole words only, and not part of a name: tooltips show file names and paths as well.
    void ReplaceKeyName(string& s, const string& sFrom, const string& sTo)
    {
        auto InName = [](char c) { return isalnum((uint8_t)c) || strchr("_-./\\{}", c) != nullptr; };
        for (size_t n = s.find(sFrom); n != string::npos; n = s.find(sFrom, n))
        {
            const size_t nEnd = n + sFrom.length();
            const bool bBefore = n == 0 || !InName(s[n - 1]);
            const bool bPeriod = nEnd < s.length() && s[nEnd] == '.' && (nEnd + 1 == s.length() || isspace((uint8_t)s[nEnd + 1]));
            const bool bAfter = nEnd == s.length() || bPeriod || !InName(s[nEnd]);
            if (bBefore && bAfter)
            {
                s.replace(n, sFrom.length(), sTo);
                n += sTo.length();
            }
            else
            {
                n = nEnd;
            }
        }
    }
}

static string PlatformWords(const string& sText)
{
    string s(sText);

    // A function key takes FN on a Mac's own keyboard, and settings are CMD+comma in every Mac app. Only
    // where it is plainly a key: "F2" is an aperture too.
    if (s == "F3")
        return "Cmd+,";
    if (s == "F11")
        return "Ctrl+Cmd+F";
    if (s.length() == 2 && s[0] == 'F' && isdigit((uint8_t)s[1]))
        return "Fn+" + s;
    ReplaceText(s, "(F3)", "(CMD+,)");
    ReplaceText(s, "`F3`", "`CMD+,`");
    ReplaceText(s, "(F1)", "(FN+F1)");
    ReplaceText(s, "`F1`", "`FN+F1`");
    ReplaceText(s, "press F1 ", "press FN+F1 ");

    ReplaceKeyName(s, "SHIFT+DEL", "CMD+DELETE");     // as in the Finder
    ReplaceKeyName(s, "CTRL+Y", "CMD+SHIFT+Z");
    ReplaceKeyName(s, "Ctrl+Y", "Cmd+Shift+Z");
    ReplaceKeyName(s, "CTRL", "CMD");
    ReplaceKeyName(s, "Ctrl", "Cmd");
    ReplaceKeyName(s, "ALT", "OPTION");
    ReplaceKeyName(s, "Alt", "Option");
    ReplaceKeyName(s, "DEL", "DELETE");
    ReplaceKeyName(s, "BACKSPACE", "DELETE");
    ReplaceKeyName(s, "ENTER", "RETURN");
    ReplaceText(s, "(Enter)", "(Return)");
    ReplaceText(s, "(F11)", "(CTRL+CMD+F)");      // F11 is the system's, for showing the desktop. After CTRL: this one is Control
    ReplaceText(s, "`F11`", "`CTRL+CMD+F`");

    ReplaceText(s, " in Explorer", " in Finder");
    ReplaceText(s, " from Explorer", " from Finder");
    ReplaceText(s, "the Recycle Bin", "the Trash");
    ReplaceText(s, "no Recycle Bin", "no Trash");
    ReplaceText(s, "No Recycle Bin", "No Trash");
    ReplaceText(s, "This PC", "This Mac");
    return s;
}
#elif !defined(_WIN32)
static string PlatformWords(const string& sText)
{
    string s(sText);
    ReplaceText(s, " in Explorer", " in the file manager");
    ReplaceText(s, " from Explorer", " from the file manager");
    ReplaceText(s, "the Recycle Bin", "the Trash");
    ReplaceText(s, "no Recycle Bin", "no Trash");
    ReplaceText(s, "No Recycle Bin", "No Trash");
    ReplaceText(s, "This PC", "This computer");
    return s;
}
#else
static string PlatformWords(const string& sText)
{
    return sText;
}
#endif

string PlatformText(const string& sText)
{
    // The keys last: theirs are in this platform's words already.
    return gKeyBindings.Expand(PlatformWords(sText));
}

ZInput::ZInput() : captureWin(nullptr), mouseOverWin(nullptr), keyboardFocusWin(nullptr), lastMouseMove(-1, -1), lastMouseMoveTime(0), toolTipExpires(0), bMouseHoverPosted(false), lButtonDown(false), rButtonDown(false)
{
}


bool ZInput::SetCaptureWin(ZWin* pWin)
{
    const std::lock_guard<std::mutex> lock(mWinMutex);
    if (captureWin || pWin->ShuttingDown())
        return false;
    captureWin = pWin;
    return true;
}

bool ZInput::SetFocusWin(ZWin* pWin)
{
    const std::lock_guard<std::mutex> lock(mWinMutex);
    if (pWin->ShuttingDown())
        return false;
    keyboardFocusWin = pWin;
    return true;
}

void ZInput::WindowGone(ZWin* pWin)
{
    const std::lock_guard<std::mutex> lock(mWinMutex);
    for (std::atomic<ZWin*>* pHeld : { &captureWin, &mouseOverWin, &keyboardFocusWin })
    {
        if (*pHeld == pWin)
            *pHeld = nullptr;
    }
}

string ZInput::FocusWinName()
{
    const std::lock_guard<std::mutex> lock(mWinMutex);
    ZWin* pWin = keyboardFocusWin;
    return pWin ? pWin->GetTargetName() : string();
}

ZWinPin ZInput::CursorWin()
{
    const std::lock_guard<std::mutex> lock(mWinMutex);
    ZWin* pWin = captureWin;
    return ZWinPin(pWin ? pWin : mouseOverWin.load());
}

// The modifiers of the message this thread is handling; -1 when it isn't handling one.
static thread_local int tnModifiers = -1;
static const int kModifierShift = 1;
static const int kModifierCtrl = 2;
static const int kModifierAlt = 4;

ZInput::ModifiersOf::ModifiersOf(const ZMessage& message) : mnBefore(tnModifiers)
{
    if (message.HasParam("mods"))
        tnModifiers = (int)SH::ToInt(message.GetParam("mods"));
}

ZInput::ModifiersOf::~ModifiersOf()
{
    tnModifiers = mnBefore;
}

bool ZInput::IsKeyDown(uint8_t k)
{
    if (tnModifiers >= 0)
    {
        if (k == VK_SHIFT)
            return (tnModifiers & kModifierShift) != 0;
        if (k == VK_CONTROL)
            return (tnModifiers & kModifierCtrl) != 0;
        if (k == VK_MENU)
            return (tnModifiers & kModifierAlt) != 0;
    }
    return (keyState[k] & 0x80) != 0;
}

void ZInput::PostTo(std::atomic<ZWin*>& win, ZMessage message)
{
    const int nModifiers = ((keyState[VK_SHIFT] & 0x80) ? kModifierShift : 0)
                         | ((keyState[VK_CONTROL] & 0x80) ? kModifierCtrl : 0)
                         | ((keyState[VK_MENU] & 0x80) ? kModifierAlt : 0);
    message.SetParam("mods", std::to_string(nModifiers));
    {
        const std::lock_guard<std::mutex> lock(mWinMutex);
        ZWin* pTarget = win;
        if (!pTarget)
            pTarget = gpMainWin;
        if (!pTarget)
            return;
        message.SetTarget(pTarget->GetTargetName());
    }
    gMessageSystem.Post(message);
}

void ZInput::OnKeyDown(uint32_t key)
{
    // these don't repeat
    if (key == VK_MENU || key == VK_CONTROL || key == VK_SHIFT)
    {
        if ((keyState[(uint8_t)key] & 0x80) != 0)
            return;
    }

    keyState[(uint8_t)key] |= 0x80;

    PostTo(keyboardFocusWin, ZMessage("keydown", "code", key));

    if (key == VK_SHIFT)
        OnShiftChanged();
}

void ZInput::OnKeyUp(uint32_t key)
{
    keyState[(uint8_t)key] &= ~0x80;

    PostTo(keyboardFocusWin, ZMessage("keyup", "code", key));

    if (key == VK_SHIFT)
        OnShiftChanged();
}

void ZInput::OnShiftChanged()
{
    const std::lock_guard<std::recursive_mutex> lock(mTooltipMutex);
    if (mTooltip.mTextbox.visible && msTooltipSource.find(kTooltipDetail) != string::npos)
        ShowTooltip(msTooltipSource, mTooltipSourceStyle);
}

void ZInput::ReleaseKeys()
{
    for (int k = 1; k < 256; k++)
    {
        if ((keyState[k] & 0x80) == 0)
            continue;
        if (k == VK_LBUTTON || k == VK_RBUTTON || k == VK_MBUTTON)
            keyState[k] &= ~0x80;   // the mouse has its own up messages
        else
            OnKeyUp((uint32_t)k);
    }
}

void ZInput::SyncKeys()
{
#ifdef _WIN64
    // GetKeyboardState is this thread's view, as of the last key message it saw: stale after
    // focus was elsewhere. The toggles (caps lock and the like) come from it; up or down is asked
    // of the keyboard now.
    BYTE state[256] = {};
    GetKeyboardState(state);
    for (int k = 0; k < 256; k++)
        keyState[k] = (uint8_t)((state[k] & 0x01) | ((GetAsyncKeyState(k) & 0x8000) ? 0x80 : 0));
#endif
}

void ZInput::OnChar(uint32_t key)
{
    PostTo(keyboardFocusWin, ZMessage("chardown", "code", key));
}

void ZInput::OnLButtonUp(int64_t x, int64_t y)
{
    lButtonDown = false;
    PostTo(captureWin, ZMessage("cursor_msg", "subtype", "l_up", "x", x, "y", y));
}

void ZInput::OnLButtonDown(int64_t x, int64_t y)
{
    lButtonDown = true;
    PostTo(captureWin, ZMessage("cursor_msg", "subtype", "l_down", "x", x, "y", y));
}

void ZInput::OnRButtonUp(int64_t x, int64_t y)
{
    rButtonDown = false;
    PostTo(captureWin, ZMessage("cursor_msg", "subtype", "r_up", "x", x, "y", y));
}

void ZInput::OnRButtonDown(int64_t x, int64_t y)
{
    rButtonDown = true;
    mouseDown.Set(x, y);

    PostTo(captureWin, ZMessage("cursor_msg", "subtype", "r_down", "x", x, "y", y));
}


void ZInput::OnMouseMove(int64_t x, int64_t y)
{
    if (lastMouseMove != ZPoint(x,y))
    {
        lastMouseMove.Set(x, y);
        lastMouseMoveTime = gTimer.GetElapsedTime();

        if (!gpMainWin)
            return;

        PostTo(captureWin, ZMessage("cursor_msg", "subtype", "move", "x", x, "y", y));

        CheckForMouseOverNewWindow();
        UpdateTooltipLocation(lastMouseMove);
    }
}

void ZInput::Process()
{
    const uint64_t nExpires = toolTipExpires;
    if (nExpires && (uint64_t)gTimer.GetElapsedTime() >= nExpires)
        ShowTooltip("");

    CheckMouseForHover();
}

bool ZInput::Paint(ZBuffer* pDst)
{
    const std::lock_guard<std::recursive_mutex> lock(mTooltipMutex);
    mTooltip.Paint(pDst);

    return true;
}

void ZInput::GetOverlayRects(tRectList& outList)
{
    const std::lock_guard<std::recursive_mutex> lock(mTooltipMutex);
    mTooltip.GetOverlayRects(outList);
}


void ZInput::OnMouseWheel(int64_t x, int64_t y, int64_t delta)
{
    PostTo(captureWin, ZMessage("cursor_msg", "subtype", "wheel", "x", x, "y", y, "delta", delta));
}

void ZInput::CheckForMouseOverNewWindow()
{
    ZWinPin over(gpMainWin->GetChildWindowByPoint(lastMouseMove.x, lastMouseMove.y));
    ZWin* pMouseOverWin = over.Get();

    // The cursor has left the window it was over.
    if (mouseOverWin != pMouseOverWin)
    {
        bMouseHoverPosted = false;  // one hover message per window entered

        ZWinPin old;
        {
            const std::lock_guard<std::mutex> lock(mWinMutex);
            old = ZWinPin(mouseOverWin);
            mouseOverWin = pMouseOverWin && !pMouseOverWin->ShuttingDown() ? pMouseOverWin : nullptr;
        }
        if (old)
            old->OnMouseOut();

        if (pMouseOverWin)
            pMouseOverWin->OnMouseIn();

        // A tooltip is up and the cursor has moved to a different window, or to none: pMouseOverWin is null
        // over a gap between windows or off the app. An empty string hides the tooltip. A message on its
        // timer stays: the menu closing under the pointer would take down what its item had to say.
        if (TooltipVisible() && !toolTipExpires)
        {
            if (pMouseOverWin)
                ShowTooltip(pMouseOverWin->GetTooltip());
            else
                ShowTooltip("");
        }
    }
}

uint32_t    kMouseHoverInitialTime = 25;

void ZInput::CheckMouseForHover()
{
    if (lButtonDown || rButtonDown)
        return;

    uint64_t nCurTime = gTimer.GetElapsedTime();

    if (nCurTime - lastMouseMoveTime <= kMouseHoverInitialTime)
        return;

    // A window may have come or gone under a pointer that hasn't moved. A message on its timer is left alone.
    if ((bWindowsChanged || !bMouseHoverPosted) && !toolTipExpires)
    {
        bWindowsChanged = false;
        CheckForMouseOverNewWindow();
    }

    if (!bMouseHoverPosted)
    {
        const ZWinPin over(gpMainWin->GetChildWindowByPoint(lastMouseMove.x, lastMouseMove.y));
        if (over)
        {
            const string sTooltip(over->GetTooltip());
            if (!sTooltip.empty() || !toolTipExpires)
                ShowTooltip(sTooltip);
            PostTo(captureWin, ZMessage("cursor_msg", "subtype", "hover", "x", lastMouseMove.x, "y", lastMouseMove.y));
        }

        bMouseHoverPosted = true;
    }
}

bool ZInput::ShowTooltip(const string& sSource, const ZGUI::Style& style, int64_t nLifetimeMS)
{
    const std::lock_guard<std::recursive_mutex> lock(mTooltipMutex);

    const string tooltip(PlatformText(sSource));
    toolTipExpires = (nLifetimeMS > 0 && !tooltip.empty()) ? (uint64_t)(gTimer.GetElapsedTime() + nLifetimeMS) : 0;
    msTooltipSource = sSource;
    mTooltipSourceStyle = style;

    string sText(tooltip);
    string sFootnote;
    bool bDetail = false;
    const size_t nSplit = tooltip.find(kTooltipDetail);
    if (nSplit != string::npos)
    {
        // "Caption (KEY)": the caption heads it, and the key goes on the small line under it
        sText = tooltip.substr(0, nSplit);
        string sKey;
        const size_t nParen = sText.rfind(" (");
        if (!sText.empty() && sText.back() == ')' && nParen != string::npos)
        {
            sKey = sText.substr(nParen + 2, sText.length() - nParen - 3);
            sText.erase(nParen);
        }

        if (IsKeyDown(VK_SHIFT))
        {
            bDetail = true;
            sFootnote = tooltip.substr(nSplit + strlen(kTooltipDetail));
            if (!sKey.empty())
                sFootnote = "Shortcut: " + sKey + "\n\n" + sFootnote;
        }
        else
        {
            sFootnote = sKey.empty() ? string("Hold SHIFT for more") : sKey + "   \xC2\xB7   Hold SHIFT for more";
        }
    }

    if (tooltip.empty())
    {
        mTooltip.mTextbox.sText = tooltip;
        mTooltip.mTextbox.visible = false;
    }
    else
    {
        ZGUI::TextBox& box = mTooltip.mTextbox;
        box.sText = sText;
        box.style = style;
        box.style.pad.h = 16;
        box.style.pad.v = 8;
        box.style.pad.col = 0xffffffff;
        box.style.bgCol &= 0x88ffffff;
        box.blurBackground = 9.0;
        box.shadow.col = 0x44000000;
        box.shadow.offset.Set(7, 7);
        box.shadow.radius = 12.0;
        box.sFootnote = sFootnote;
        if (bDetail)
            box.style.fp.nWeight = 700;     // the help's title

        ZRect rTooltip;
        tZFontPtr pTooltipFont = box.style.Font();
        if (!sFootnote.empty())
        {
            // Under the caption, smaller: the key and the SHIFT hint on one dim line, or while SHIFT
            // is held the help itself, a left-aligned paragraph at a comfortable measure.
            ZGUI::Style& fs = box.footnoteStyle;
            fs = box.style;
            fs.fp.nWeight = bDetail ? ZGUI::TextWeight(ZGUI::kTextBody) : style.fp.nWeight;
            fs.fp.nScalePoints = fs.fp.nScalePoints * (bDetail ? 78 : 60) / 100;
            const uint32_t nAlpha = bDetail ? 0xf0000000 : 0xa0000000;
            fs.look.colTop = (fs.look.colTop & 0x00ffffff) | nAlpha;
            fs.look.colBottom = (fs.look.colBottom & 0x00ffffff) | nAlpha;
            fs.wrap = bDetail;
            if (bDetail)
                box.style.pos = ZGUI::LT;

            // The help sets the measure, but a caption longer than that, such as a file name, widens
            // the box: it is one line and would be cut short.
            const int64_t nCaptionW = pTooltipFont->StringRect(sText).Width() + box.style.pad.h * 2;
            rTooltip = box.FootnotedArea(std::min<int64_t>(std::max<int64_t>(fs.Font()->Height() * 36, nCaptionW), grFullArea.Width() / 2));
        }
        else if (sText.find('\n') == string::npos)
        {
            rTooltip = pTooltipFont->StringRect(sText);
            rTooltip.Inflate(box.style.pad.h, box.style.pad.v);
        }
        else
        {
            // Left-aligned and wrapped: without wrap the paragraph painter draws only the first line.
            box.style.wrap = true;
            box.style.pos = ZGUI::LT;
            rTooltip = pTooltipFont->StringRect(sText, std::min<int64_t>(pTooltipFont->Height() * 28, grFullArea.Width() / 2));
            rTooltip.Inflate(box.style.pad.h, box.style.pad.v);
        }
        box.area = rTooltip;
        box.visible = true;
        toolTipAppear = lastMouseMove;
        UpdateTooltipLocation(lastMouseMove);
    }
    return true;
}

bool ZInput::TooltipVisible()
{
    const std::lock_guard<std::recursive_mutex> lock(mTooltipMutex);
    return mTooltip.mTextbox.visible;
}

string ZInput::TooltipText()
{
    const std::lock_guard<std::recursive_mutex> lock(mTooltipMutex);
    return mTooltip.mTextbox.visible ? mTooltip.mTextbox.sText : string();
}

bool ZInput::UpdateTooltipLocation(ZPoint pt)
{
    const std::lock_guard<std::recursive_mutex> lock(mTooltipMutex);

    if (!mTooltip.mTextbox.visible)
        return true;

    // Kept on screen by what it paints (the box as laid out, and its shadow), which can reach past `area`.
    ZRect rArea(mTooltip.mTextbox.area);
    rArea.Move(0, 0);
    mTooltip.mTextbox.area = rArea;
    const ZRect rPaint(mTooltip.mTextbox.PaintBounds());

    ZPoint adjustedPt(lastMouseMove.x - rArea.Width()/16, lastMouseMove.y + gM);
    const ZRect rScreen(ZScreens::AreaAt(lastMouseMove.x, lastMouseMove.y));     // the monitor the pointer is on
    limit<int64_t>(adjustedPt.x, rScreen.left + gSpacer - rPaint.left, rScreen.right - gSpacer - rPaint.right);
    limit<int64_t>(adjustedPt.y, rScreen.top + gSpacer - rPaint.top, rScreen.bottom - gSpacer - rPaint.bottom);

    mTooltip.mTextbox.area.Move(adjustedPt);
    return true;
}

#ifdef _WIN64      // elsewhere, ZClipboard_SDL.cpp
string ZInput::GetClipboard()
{
    if (OpenClipboard(nullptr)) 
    {
        // Unicode, not CF_TEXT: CF_TEXT is converted with the clipboard's locale, not our UTF-8.
        HANDLE hData = GetClipboardData(CF_UNICODETEXT);

        if (hData != nullptr)
        {
            const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(hData));

            if (text != nullptr)
            {
                mClipboardText = SH::w2s(text);
                ZOUT("Text copied from clipboard\n");

                GlobalUnlock(hData);
            }
            else 
            {
                ZERROR("Failed to lock memory.\n");
            }
        }
        else 
        {
            ZDEBUG_OUT("Failed to get clipboard data.\n");
        }

        CloseClipboard();
    }
    else 
    {
        ZDEBUG_OUT("Failed to open OS clipboard.\n");
    }

    return mClipboardText;
}

bool ZInput::SetClipboard(const std::string& text)
{
    mClipboardText = text;
    ZOUT("Set Clipboard to:", text);

    if (OpenClipboard(nullptr))
    {
        EmptyClipboard();

        const std::wstring sWide = SH::s2w(mClipboardText);
        HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, (sWide.length() + 1) * sizeof(wchar_t));

        if (hMem != nullptr)
        {
            wcscpy_s(static_cast<wchar_t*>(GlobalLock(hMem)), sWide.length() + 1, sWide.c_str());
            GlobalUnlock(hMem);

            SetClipboardData(CF_UNICODETEXT, hMem);
            CloseClipboard();

            ZOUT("Copied to clipboard\n");
            return true;
        }
        else
        {
            CloseClipboard();
            std::cerr << "Failed to allocate memory." << std::endl;
            return false;
        }
    }
    return false;
}

bool ZInput::SetClipboard(ZBuffer* pBuffer)
{
    if (!OpenClipboard(nullptr)) 
        return false;

    if (!EmptyClipboard()) 
    {
        CloseClipboard();
        return false;
    }

    ZRect r(pBuffer->GetArea());

    // A positive height, so bottom row first. A top-down DIB (negative height) is legal in a file but not
    // on the clipboard: Windows can't make CF_BITMAP out of one, so anything that asks for the bitmap and
    // not the DIB, as WPF does, gets CLIPBRD_E_BAD_DATA.
    BITMAPINFOHEADER bmih;
    ZeroMemory(&bmih, sizeof(bmih));
    bmih.biSize = sizeof(BITMAPINFOHEADER);
    bmih.biWidth = (LONG)r.Width();
    bmih.biHeight = (LONG)r.Height();
    bmih.biPlanes = 1;
    bmih.biBitCount = 32;
    bmih.biCompression = BI_RGB;

    const size_t nRowBytes = r.Width() * 4;
    size_t dataSize = sizeof(bmih) + r.Height() * nRowBytes;
    HGLOBAL hMem = GlobalAlloc(GMEM_MOVEABLE, dataSize);
    if (hMem == NULL)
    {
        CloseClipboard();
        return false;
    }

    void* lpMem = GlobalLock(hMem);
    if (lpMem == NULL)
    {
        GlobalFree(hMem);
        CloseClipboard();
        return false;
    }

    // The pixels start straight after the header: there is no color table at 32 bits.
    memcpy(lpMem, &bmih, sizeof(bmih));
    uint8_t* pDest = (uint8_t*)lpMem + sizeof(bmih);
    for (int64_t y = r.Height() - 1; y >= 0; y--)
    {
        memcpy(pDest, pBuffer->mpPixels + y * r.Width(), nRowBytes);
        pDest += nRowBytes;
    }

    GlobalUnlock(hMem);

    if (!SetClipboardData(CF_DIB, hMem))
    {
        CloseClipboard();
        return false;
    }

    CloseClipboard();
    return true;
}

bool ZInput::HasClipboardImage()
{
    return IsClipboardFormatAvailable(CF_DIB) != FALSE;
}

// Asked for as a DIB whatever was put there: Windows makes one from a bitmap or a DIBV5.
bool ZInput::GetClipboardImage(ZBuffer& image)
{
    if (!IsClipboardFormatAvailable(CF_DIB) || !OpenClipboard(nullptr))
        return false;

    bool bLoaded = false;
    HANDLE hData = GetClipboardData(CF_DIB);
    const uint8_t* pData = hData ? (const uint8_t*)GlobalLock(hData) : nullptr;
    const size_t nDataSize = pData ? GlobalSize(hData) : 0;
    if (pData && nDataSize >= sizeof(BITMAPINFOHEADER))
    {
        const BITMAPINFOHEADER bmih = *(const BITMAPINFOHEADER*)pData;
        const int64_t w = bmih.biWidth;
        const int64_t h = std::abs((int64_t)bmih.biHeight);
        const int64_t nBits = bmih.biBitCount;
        const bool bBottomUp = (bmih.biHeight > 0);

        // The channel masks sit at the same place either way: inside a V4/V5 header, or straight
        // after a plain one, where they push the pixels along.
        uint32_t nMasks[3] = { 0x00ff0000, 0x0000ff00, 0x000000ff };
        size_t nPixelsAt = bmih.biSize + bmih.biClrUsed * 4;
        if (bmih.biCompression == BI_BITFIELDS && nDataSize >= sizeof(BITMAPINFOHEADER) + 12)
        {
            memcpy(nMasks, pData + sizeof(BITMAPINFOHEADER), sizeof(nMasks));
            if (bmih.biSize == sizeof(BITMAPINFOHEADER))
                nPixelsAt += 12;
        }

        const size_t nStride = (size_t)((w * nBits + 31) / 32) * 4;
        const bool bReadable = w > 0 && h > 0 && (nBits == 24 || nBits == 32) && (bmih.biCompression == BI_RGB || bmih.biCompression == BI_BITFIELDS) &&
                               nMasks[0] && nMasks[1] && nMasks[2] && nPixelsAt + nStride * h <= nDataSize;

        if (bReadable && image.Init(w, h))
        {
            int nShifts[3];
            for (int c = 0; c < 3; c++)
                nShifts[c] = std::countr_zero(nMasks[c]);

            // A 32 bit DIB's fourth byte is alpha only by convention; most that copy a picture leave it
            // zero, which would paste as nothing at all.
            bool bAnyAlpha = false;
            uint32_t* pDst = image.GetPixels();
            for (int64_t y = 0; y < h; y++)
            {
                const uint8_t* pRow = pData + nPixelsAt + nStride * (bBottomUp ? h - 1 - y : y);
                for (int64_t x = 0; x < w; x++)
                {
                    uint32_t nR, nG, nB, nA = 0xff;
                    if (nBits == 32)
                    {
                        uint32_t v;
                        memcpy(&v, pRow + x * 4, 4);
                        nR = (v & nMasks[0]) >> nShifts[0];
                        nG = (v & nMasks[1]) >> nShifts[1];
                        nB = (v & nMasks[2]) >> nShifts[2];
                        nA = v >> 24;
                        bAnyAlpha = bAnyAlpha || nA != 0;
                    }
                    else
                    {
                        nB = pRow[x * 3];
                        nG = pRow[x * 3 + 1];
                        nR = pRow[x * 3 + 2];
                    }
                    *pDst++ = ARGB(nA, nR & 0xff, nG & 0xff, nB & 0xff);
                }
            }

            image.mbHasAlphaPixels = false;
            const int64_t nCount = w * h;
            uint32_t* pPixels = image.GetPixels();
            for (int64_t i = 0; i < nCount; i++)
            {
                if (!bAnyAlpha)
                    pPixels[i] |= 0xff000000;
                else if (ARGB_A(pPixels[i]) != 0xff)
                    image.mbHasAlphaPixels = true;
            }

            bLoaded = true;
        }
    }
    if (pData)
        GlobalUnlock(hData);

    CloseClipboard();
    return bLoaded;
}

std::vector<std::filesystem::path> ZInput::GetClipboardPaths()
{
    std::vector<std::filesystem::path> paths;
    if (!OpenClipboard(nullptr))
        return paths;

    if (HANDLE hDrop = IsClipboardFormatAvailable(CF_HDROP) ? GetClipboardData(CF_HDROP) : nullptr)
    {
        const UINT nCount = DragQueryFileW((HDROP)hDrop, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < nCount; i++)
        {
            std::wstring sPath(DragQueryFileW((HDROP)hDrop, i, nullptr, 0) + 1, L'\0');
            sPath.resize(DragQueryFileW((HDROP)hDrop, i, sPath.data(), (UINT)sPath.size()));
            if (!sPath.empty())
                paths.push_back(sPath);
        }
    }
    else if (HANDLE hText = IsClipboardFormatAvailable(CF_UNICODETEXT) ? GetClipboardData(CF_UNICODETEXT) : nullptr)
    {
        // Explorer's "Copy as path" puts quotes round it.
        if (const wchar_t* pText = (const wchar_t*)GlobalLock(hText))
        {
            std::wstring sText(pText);
            GlobalUnlock(hText);

            const size_t nFirst = sText.find_first_not_of(L" \t\r\n\"");
            const size_t nLast = sText.find_last_not_of(L" \t\r\n\"");
            if (nFirst != std::wstring::npos && sText.find_first_of(L"\r\n", nFirst) > nLast)     // one line only
            {
                std::filesystem::path path(sText.substr(nFirst, nLast - nFirst + 1));
                std::error_code ec;
                if (path.is_absolute() && std::filesystem::exists(path, ec))
                    paths.push_back(path);
            }
        }
    }

    CloseClipboard();
    return paths;
}

uint32_t ZInput::ClipboardChange()
{
    return GetClipboardSequenceNumber();
}
#endif

