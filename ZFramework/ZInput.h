#pragma once

#include "ZTypes.h"
#include "ZMessageSystem.h"
#include "ZGUIStyle.h"
#include "ZGUIElements.h"
#include <atomic>
#include <filesystem>
#include <map>
#include <mutex>
#include <vector>

class ZWin;
class ZWinPin;
typedef std::shared_ptr<ZWin> tZWinPtr;


// The UI's text as this platform has it. It is written for Windows; elsewhere Explorer and the Recycle Bin
// become the file manager and the Trash, and on a Mac the keys change too: "CTRL+S" is "CMD+S", ALT OPTION
// and so on. A key the user can change is written as its action, "%undo%" (ZKeyBindings::Expand). Tooltips go
// through it on their own (ShowTooltip).
std::string PlatformText(const std::string& sText);

class ZInput
{
public:
    ZInput();

    void        OnKeyDown(uint32_t key);
    void        OnKeyUp(uint32_t key);
    void        OnChar(uint32_t key);

    void        OnLButtonDown(int64_t x, int64_t y);
    void        OnLButtonUp(int64_t x, int64_t y);
    void        OnRButtonDown(int64_t x, int64_t y);
    void        OnRButtonUp(int64_t x, int64_t y);
    void        OnMouseMove(int64_t x, int64_t y);
    void        OnMouseWheel(int64_t x, int64_t y, int64_t delta);

    void        CheckForMouseOverNewWindow();
    void        CheckMouseForHover();

    void        Process();

    bool        Paint(ZBuffer* pDst);    // for tooltips
    void        GetOverlayRects(tRectList& outList);    // where the tooltip is, and where it was


    // While a key or mouse message is handled, CTRL, SHIFT and ALT are as they were when it was sent: its
    // window can get to it after they have been let go.
    bool        IsKeyDown(uint8_t k);

    class ModifiersOf
    {
    public:
        explicit ModifiersOf(const ZMessage& message);
        ~ModifiersOf();
        ModifiersOf(const ModifiersOf&) = delete;
        ModifiersOf& operator=(const ModifiersOf&) = delete;
    private:
        int mnBefore;
    };

    // Focus changes: a key let go while another window has focus never reaches us (ALT after an ALT+TAB),
    // so on the way out every held key is let go, keyups posted; on the way back the state is read from the
    // keyboard.
    void        ReleaseKeys();
    void        SyncKeys();

    // nLifetimeMS > 0 takes it down again after that long, unless something has replaced it: for a message
    // about what just happened. A hover tooltip leaves it 0 and goes when the pointer does.
    //
    // "Short||Detail": the short part normally, with a hint that SHIFT shows more; both, wrapped, while
    // SHIFT is held.
    static constexpr const char* kTooltipDetail = "||";
    bool        ShowTooltip(const std::string& tooltip, const ZGUI::Style& style = gStyleTooltip, int64_t nLifetimeMS = 0);
    bool        TooltipVisible();
    std::string TooltipText();      // what it says, less any detail; empty when none is up

    bool        SetClipboard(const std::string& text);
    bool        SetClipboard(class ZBuffer* pBuffer);

    std::string GetClipboard();

    // A different number each time what is on the clipboard changes, whoever changed it.
    uint32_t    ClipboardChange();

    // A picture on the clipboard, into image. False when there isn't one.
    bool        GetClipboardImage(class ZBuffer& image);
    bool        HasClipboardImage();    // without reading it, for a menu

    // Files and folders copied in the file manager, or a path copied as text that names one that exists.
    // Empty when the clipboard holds neither.
    std::vector<std::filesystem::path> GetClipboardPaths();

    // Keys the framework acts on itself, after the app has had them. An app that wants them for something
    // else turns these off.
    bool        mbCtrlFFullscreen = true;       // CTRL+F, beside ALT+ENTER and F11
    bool        mbDeveloperKeys = true;         // the backtick console, CTRL+L for the log, and O for the overlay

    uint8_t     keyState[256];
    bool        lButtonDown;
    bool        rButtonDown;
    ZPoint      lastMouseMove;
    uint64_t    lastMouseMoveTime;

    ZPoint      mouseDown;

    // To compare against from any thread. Only the functions below may follow one: the window's own thread
    // can be closing it.
    std::atomic<ZWin*> captureWin;
    std::atomic<ZWin*> mouseOverWin;
    std::atomic<ZWin*> keyboardFocusWin;

    bool        SetCaptureWin(ZWin* pWin);      // false when one has it already
    bool        SetFocusWin(ZWin* pWin);
    void        WindowGone(ZWin* pWin);         // it is closing: none of the three may point at it from here on
    std::string FocusWinName();                 // empty when none has it
    ZWinPin     CursorWin();                    // the one that says what the pointer looks like

    std::atomic<uint64_t> toolTipExpires;   // gTimer time it comes down at; 0 for not until replaced. Set from any thread, read by Process()
    std::atomic<bool> bWindowsChanged = false;     // a window was shown or hidden. Set from any thread, read by Process()

    std::string mClipboardText;
    std::atomic<uint32_t> mnClipboardChange = 1;    // SDL's: ClipboardChange() where the system keeps no count

protected:
    // The message to the window, or to the main one when there is none.
    void        PostTo(std::atomic<ZWin*>& win, ZMessage message);
    std::mutex  mWinMutex;      // the three windows above, while one is changed or followed

    void        OnShiftChanged();
    bool        UpdateTooltipLocation(ZPoint pt);    // based on the cursor

    bool        bMouseHoverPosted;

    // Windows put tips up from their own threads while the main thread measures and paints the one
    // showing. Held for all of that. Only font, screen list and buffer locks are taken under it.
    std::recursive_mutex mTooltipMutex;
    ZGUI::ToolTip   mTooltip;
    ZPoint      toolTipAppear;
    std::string msTooltipSource;            // as given to ShowTooltip, detail included
    ZGUI::Style mTooltipSourceStyle;
};

extern ZInput   gInput;

