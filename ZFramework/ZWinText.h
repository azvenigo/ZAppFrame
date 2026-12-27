#pragma once

#include "ZWin.h"
#include <string>
#include <vector>
#include "ZMessageSystem.h"
#include "ZFont.h"
#include "ZGUIHelpers.h"
#include "ZGUIStyle.h"

class ZBuffer;
class ZFont;

class ZWinLabel : public ZWin
{
public:
    enum eBehavior : uint32_t
    {
        None                = 0,
        TooltipOnHover      = 1,
        CloseOnMouseOut     = 1 << 1,
        CloseOnClick        = 1 << 2,
    };

    ZWinLabel(uint8_t _behavior = None);
    virtual void        ComputeLooks();

    virtual bool        OnMouseDownL(int64_t x, int64_t y);
    virtual bool        OnMouseHover(int64_t x, int64_t y);
    virtual bool        Process();

    std::string         msText;
    uint32_t            mBehavior;

    std::string         msTooltipText;
    ZGUI::Style         mStyleTooltip;

protected:   
    virtual bool        Paint();

};


class ZWinTextEdit;

void AppendUTF8(std::string& s, uint32_t nCodepoint);

// Right-click on a text edit: the framework has no menu of its own, so the app shows one. Show gets the box
// and where the click was (absolute), and for each item picked posts "textedit_copy" or
// "textedit_selectall" to the box. Up says whether that menu is still open, so the box keeps its selection
// while the menu has the keyboard. Unset, right-click does nothing.
extern void (*gpTextEditMenuShow)(ZWinTextEdit* pEdit, const ZRect& rAnchorAbs);
extern bool (*gpTextEditMenuUp)();

class ZWinTextEdit : public ZWin
{
public:
    ZWinTextEdit(std::string* pText);
    virtual void    ComputeLooks();
    virtual bool    Init();

    virtual void    SetArea(const ZRect& area);

    virtual bool    OnChar(uint32_t c);
    virtual bool    OnKeyDown(uint32_t c);


    virtual bool    OnMouseDownL(int64_t x, int64_t y);
    virtual bool    OnMouseMove(int64_t x, int64_t y);
    virtual bool    OnMouseUpL(int64_t x, int64_t y);
    virtual bool    OnMouseDownR(int64_t x, int64_t y);
    virtual bool    Process();
    virtual bool    HandleMessage(const ZMessage& message);

    bool            HasSelection() const;
    void            Copy();
    void            SelectAll();


    int64_t         mnCharacterLimit;    // in bytes of UTF-8; no limit if -1

    std::string     msOnChangeMessage;
    std::string     msOnEnterMessage;

protected:
    std::string*    mpText;

    virtual bool    Paint();
    void            StartSelecting();
    void            CancelSelecting();
    void            DeleteSelection();
    std::string     SelectedText() const;

    // An edit session runs from taking focus to losing it: Esc puts back the text it started with,
    // Ctrl-Z steps back through it, and losing focus drops the selection.
    void            BeginEditing();
    void            Edited(const std::string& sBefore, int64_t nCursorBefore, bool bRecordUndo);
    void            Undo();
    void            CancelEdit();
    void            Paste();

    void            HandleCursorMove(int64_t newCursorPos, bool bScrollView = true);
    void            HandleTextCharacterLimit();
    int64_t         FindNextBreak(int64_t nDir);
    void            ConstrainCursorPosition();
    int64_t         StyleOffset();      // if the style is centered, helps compute the view offset
    ZRect           LineArea();         // the line of text within the visible area

    int64_t         WindowToTextPosition(int64_t x);
    int64_t         WindowToCharIndex(int64_t x);       // the character under x, not the gap nearest it
    void            SelectWordAt(int64_t nChar);
    bool            MenuUp();                           // the right-click menu this box opened is still open

    int64_t         mnLastClickMS;      // for telling a double-click
    int64_t         mnLastClickX;
    bool            mbMenuUp;

    int64_t         mCursorPosition;
    int64_t         mnViewOffset;

    ZRect           mrCursorArea;
    ZRect           mrVisibleTextArea;
    int64_t         mnLeftBoundary;
    int64_t         mnRightBoundary;
    bool            mbCursorVisible;
    bool            mbMouseDown;

    bool            mbSelecting;
    int64_t         mnSelectionStart;
    int64_t         mnSelectionEnd;

    bool            mbEditing;          // has had focus since it last lost it
    std::string     msBeforeEdit;       // the text when focus came, for Esc
    struct UndoEntry
    {
        std::string text;
        int64_t     nCursor;
    };
    std::vector<UndoEntry> mUndo;

};

