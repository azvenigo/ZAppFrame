#pragma once

#include "ZWinText.h"
#include "ZTimer.h"
#include <cctype>
#include <algorithm>
#include "ZInput.h"
#include "ZGraphicSystem.h"
#include "ZScreenBuffer.h"
#include "ZWinMenu.h"


using namespace std;

ZWinLabel::ZWinLabel(uint8_t _behavior)
{
    mBehavior = (eBehavior)_behavior;
    mbAcceptsCursorMessages = (mBehavior&CloseOnClick)!=0;
}

void ZWinLabel::ComputeLooks()
{
    if (!mbStyleFromOwner)
        mStyle = gStyleCaption;

    ZWin::ComputeLooks();
}


bool ZWinLabel::OnMouseDownL(int64_t x, int64_t y)
{
    if (mBehavior & CloseOnClick)
    {
        gMessageSystem.Post(ZMessage("kill_child", GetTopWindow(), "name", GetTargetName()));
    }

    return ZWin::OnMouseDownL(x, y);
}

bool ZWinLabel::OnMouseHover(int64_t x, int64_t y)
{
    if (!msTooltipText.empty())
    {
        ZWinLabel* pWin = new ZWinLabel(ZWinLabel::CloseOnMouseOut | ZWinLabel::CloseOnClick);
        pWin->msText = msTooltipText;
        pWin->SetStyle(mStyleTooltip);

        ZRect rTextArea;
        
        tZFontPtr pTooltipFont = gpFontSystem->GetFont(mStyleTooltip.fp);
        rTextArea = pTooltipFont->Arrange(mAreaLocal, msTooltipText, mStyleTooltip.pos);
        rTextArea.Inflate(pTooltipFont->Height()/4, pTooltipFont->Height()/4);


        // ensure the tooltip is entirely visible on the window
        ZPoint pt(x - rTextArea.Width() + 16, y - rTextArea.Height() + 16);
        limit<int64_t>(pt.x, grFullArea.left, grFullArea.right - rTextArea.Width());
        limit<int64_t>(pt.y, grFullArea.top, grFullArea.bottom - rTextArea.Height());


        rTextArea.Move(pt);
        pWin->SetArea(rTextArea);

        GetTopWindow()->ChildAdd(pWin);
    }

    return ZWin::OnMouseHover(x, y);
}

bool ZWinLabel::Process()
{
    if (mBehavior & CloseOnMouseOut && gInput.captureWin == nullptr)   // only process this if no window has capture
    {
        if (!mAreaAbsolute.PtInRect(gInput.lastMouseMove))        // if the mouse is outside of our area we hide. (Not OnMouseOut, which is also called when the mouse goes over one of our controls.)
        {
            SetVisible(false);
            mBehavior = None;   // no further actions
            gMessageSystem.Post(ZMessage("kill_child", GetTopWindow(), "name", GetTargetName()));
        }
    }

    return ZWin::Process();
}

bool ZWinLabel::Paint()
{
    if (!mpParentWin || !mpParentWin->mbVisible)
        return false;
    if (!PrePaintCheck())
        return false;

    const lock_guard<recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());

    if (ARGB_A(mStyle.bgCol) > 0xf0)
    {
        mpSurface->Fill(mStyle.bgCol);
    }
    else if (ARGB_A(mStyle.bgCol) > 0x0f)
    {
        // Translucent fill: expensive to render, but not frequent or large.
        GetTopWindow()->RenderToBuffer(mpSurface, mAreaAbsolute, mAreaLocal, this);

        mpSurface->FillAlpha(mStyle.bgCol);
        mpSurface->DrawRectAlpha(0xff000000 | mStyle.bgCol, mpSurface->GetArea());
    }
    else
    {
        if (!PaintFromParent())
            return true;
    }

    if (!msText.empty())
    {
        if (mStyle.pos == ZGUI::Fit)
            mStyle.fp.nScalePoints = ZFontParams::ScalePoints(mAreaLocal.Height() / 2);

        if (mStyle.wrap)
        {
            mStyle.Font()->DrawTextParagraph(mpSurface.get(), msText, mAreaLocal, &mStyle);
        }
        else
        {
            ZRect rOut = mStyle.Font()->Arrange(mAreaLocal, msText, mStyle.pos);
            mStyle.Font()->DrawText(mpSurface.get(), msText, rOut, &mStyle.look);
        }
    }

    return ZWin::Paint();
}


ZWinTextEdit::ZWinTextEdit(string* pText)
{
    ZASSERT(pText);
    mpText = pText;

    mCursorPosition = mpText->length();
    mnViewOffset = 0;
    mbAcceptsCursorMessages = true;
    mbAcceptsFocus = true;
    mbSelecting = false;
    mbMouseDown = false;
    mbEditing = false;
    mnSelectionStart = -1;
    mnSelectionEnd = -1;
    mnCharacterLimit = -1;
    mnLastClickMS = 0;
    mnLastClickX = 0;
    mbMenuUp = false;
    if (msWinName.empty())
        msWinName = "ZWinTextEdit_" + gMessageSystem.GenerateUniqueTargetName();
}

void ZWinTextEdit::ComputeLooks()
{
    if (!mbStyleFromOwner)
        mStyle = gDefaultWinTextEditStyle;

    ZWin::ComputeLooks();
}

bool ZWinTextEdit::Init()
{
    ZASSERT(mpText);
    HandleCursorMove(mpText->length());     // at the end, scrolled so the end shows: a path's file name, say

    return ZWin::Init();
}


bool ZWinTextEdit::OnMouseDownL(int64_t x, int64_t y)
{
    SetCapture();
    BeginEditing();

    // A second click soon after the first, about where it was, selects the word under it.
    const int64_t kDoubleClickMS = 500;
    const int64_t nNow = gTimer.GetMSSinceEpoch();
    const bool bDouble = nNow - mnLastClickMS < kDoubleClickMS && std::abs(x - mnLastClickX) <= 4;
    mnLastClickMS = bDouble ? 0 : nNow;      // a third click starts over
    mnLastClickX = x;

    if (bDouble)
    {
        SelectWordAt(WindowToCharIndex(x));
        mbMouseDown = false;        // no drag from a double-click: it would undo the word
        return ZWin::OnMouseDownL(x, y);
    }

    CancelSelecting();
    HandleCursorMove(WindowToTextPosition(x), false);

    mbMouseDown = true;

    return ZWin::OnMouseDownL(x, y);
}

bool ZWinTextEdit::OnMouseDownR(int64_t x, int64_t y)
{
    if (gInput.keyboardFocusWin != this)
        SetFocus();
    BeginEditing();

    mbMenuUp = true;
    ZWinMenu::Item copy{ "Copy", PlatformText("Ctrl+C"), ZMessage("textedit_copy", this) };
    copy.bEnabled = HasSelection();
    const ZWinMenu::Item all{ "Select All", PlatformText("Ctrl+A"), ZMessage("textedit_selectall", this) };
    ZWinMenu::Show({ copy, all }, LocalToAbs(ZRect(x, y, x, y)));
    return true;
}

bool ZWinTextEdit::HandleMessage(const ZMessage& message)
{
    const string sType(message.GetType());
    if (sType == "textedit_copy")
    {
        Copy();
        return true;
    }
    else if (sType == "textedit_selectall")
    {
        SelectAll();
        return true;
    }

    return ZWin::HandleMessage(message);
}

bool ZWinTextEdit::MenuUp()
{
    if (mbMenuUp && !ZWinMenu::Up())
        mbMenuUp = false;
    return mbMenuUp;
}

void AppendUTF8(string& s, uint32_t nCodepoint)
{
    if (nCodepoint < 0x80)
    {
        s += (char)nCodepoint;
    }
    else if (nCodepoint < 0x800)
    {
        s += (char)(0xC0 | (nCodepoint >> 6));
        s += (char)(0x80 | (nCodepoint & 0x3F));
    }
    else if (nCodepoint < 0x10000)
    {
        s += (char)(0xE0 | (nCodepoint >> 12));
        s += (char)(0x80 | ((nCodepoint >> 6) & 0x3F));
        s += (char)(0x80 | (nCodepoint & 0x3F));
    }
    else if (nCodepoint < 0x110000)
    {
        s += (char)(0xF0 | (nCodepoint >> 18));
        s += (char)(0x80 | ((nCodepoint >> 12) & 0x3F));
        s += (char)(0x80 | ((nCodepoint >> 6) & 0x3F));
        s += (char)(0x80 | (nCodepoint & 0x3F));
    }
}

// Positions in a text are bytes, and one between two bytes of the same UTF-8 character isn't a place
// for the cursor.
static bool InsideCharacter(const string& s, int64_t n)
{
    return n > 0 && n < (int64_t)s.length() && ((uint8_t)s[n] & 0xC0) == 0x80;
}

static int64_t NextCharacter(const string& s, int64_t n)
{
    n++;
    while (InsideCharacter(s, n))
        n++;
    return n;
}

static int64_t PreviousCharacter(const string& s, int64_t n)
{
    n--;
    while (InsideCharacter(s, n))
        n--;
    return n;
}

int64_t ZWinTextEdit::WindowToTextPosition(int64_t x)
{
    int64_t nPixelsIntoString = (x - mrVisibleTextArea.left) + mnViewOffset-StyleOffset();
    int64_t i;
    for (i = 0; i < (int64_t)mpText->length() && mStyle.Font()->StringWidth(mpText->substr(0, i)) < nPixelsIntoString; i = NextCharacter(*mpText, i));
    return i;
}

int64_t ZWinTextEdit::WindowToCharIndex(int64_t x)
{
    int64_t nPixelsIntoString = (x - mrVisibleTextArea.left) + mnViewOffset - StyleOffset();
    int64_t i = 0;
    for (int64_t nNext = NextCharacter(*mpText, i); nNext < (int64_t)mpText->length() && mStyle.Font()->StringWidth(mpText->substr(0, nNext)) <= nPixelsIntoString; nNext = NextCharacter(*mpText, i))
        i = nNext;
    return i;
}

// A word is letters, digits and '_' (and any non-ASCII byte, so a UTF-8 letter counts); on a run of
// blanks it's the run, on anything else the one character. A path's separators and a name's dot
// are each their own.
void ZWinTextEdit::SelectWordAt(int64_t nChar)
{
    const int64_t nLen = (int64_t)mpText->length();
    if (nLen == 0)
        return;
    nChar = std::clamp<int64_t>(nChar, 0, nLen - 1);

    auto Class = [this](int64_t i)
    {
        const uint8_t c = (uint8_t)(*mpText)[i];
        if (c >= 128 || isalnum(c) || c == '_')
            return 1;
        if (isblank(c))
            return 2;
        return 0;
    };

    const int nClass = Class(nChar);
    int64_t nStart = nChar;
    int64_t nEnd = nChar + 1;
    if (nClass != 0)
    {
        while (nStart > 0 && Class(nStart - 1) == nClass)
            nStart--;
        while (nEnd < nLen && Class(nEnd) == nClass)
            nEnd++;
    }

    CancelSelecting();
    HandleCursorMove(nStart, false);
    StartSelecting();
    HandleCursorMove(nEnd);
}

bool ZWinTextEdit::HasSelection() const
{
    return mbSelecting && mnSelectionStart >= 0 && mnSelectionEnd >= 0 && mnSelectionStart != mnSelectionEnd;
}

void ZWinTextEdit::Copy()
{
    if (HasSelection())
        gInput.SetClipboard(SelectedText());
}

void ZWinTextEdit::SelectAll()
{
    CancelSelecting();
    HandleCursorMove(0, false);
    StartSelecting();
    HandleCursorMove(mpText->length());
}


bool ZWinTextEdit::OnMouseUpL(int64_t x, int64_t y)
{
    ReleaseCapture();
    mbMouseDown = false;
    return ZWin::OnMouseUpL(x, y);
}

bool ZWinTextEdit::OnMouseMove(int64_t x, int64_t y)
{
    if (mbMouseDown && AmCapturing())
    {
        StartSelecting();

        HandleCursorMove(WindowToTextPosition(x), false);
    }

    return ZWin::OnMouseMove(x, y);
}


bool ZWinTextEdit::Process()
{
   
    if (gInput.keyboardFocusWin == this)
    {
        BeginEditing();
        mbCursorVisible = (gTimer.GetMSSinceEpoch() / 250) % 2;
        Invalidate();
    }
    else if (!MenuUp())     // its right-click menu has the keyboard for now, and acts on the selection
    {
        // Focus went elsewhere: only the box being typed in shows a selection.
        if (mbEditing)
        {
            mbEditing = false;
            mUndo.clear();
            CancelSelecting();
        }

        if (mbCursorVisible)
        {
            mbCursorVisible = false;
            Invalidate();
        }
    }

    return ZWin::Process();
}

void ZWinTextEdit::SetArea(const ZRect& area)
{
    ZWin::SetArea(area);
    mrVisibleTextArea = mAreaLocal;
    mrVisibleTextArea.Deflate(mStyle.pad.h, mStyle.pad.v);
    mrVisibleTextArea = ZGUI::Arrange(mrVisibleTextArea, mAreaLocal, mStyle.pos, mStyle.pad.h, mStyle.pad.v);

    mnLeftBoundary = mrVisibleTextArea.Width() / 4;
    mnRightBoundary = (mrVisibleTextArea.Width() * 3) / 4;

    if (mbInitted)
    {
        mnViewOffset = 0;
        HandleCursorMove(mCursorPosition);
    }
}

// The one line of text: the visible area's width, the font's height, placed as the style says.
ZRect ZWinTextEdit::LineArea()
{
    ZRect rLine(ZGUI::Arrange(ZRect(0, 0, mrVisibleTextArea.Width(), mStyle.Font()->Height()), mrVisibleTextArea, mStyle.pos));
    rLine.left = mrVisibleTextArea.left;
    rLine.right = mrVisibleTextArea.right;
    return rLine;
}

bool ZWinTextEdit::Paint()
{
    if (!PrePaintCheck())
        return false;

    const lock_guard<recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());

    mpSurface.get()->Fill(mStyle.bgCol);

    const ZRect rLine(LineArea());

    if (!mpText->empty())
    {
        // Always one line, as wide as the string: too wide for the box, it scrolls and is clipped.
        ZRect rString(mStyle.Font()->StringRect(*mpText));
        rString.Offset(mrVisibleTextArea.left + StyleOffset() - mnViewOffset, rLine.top);

        ZRect rClip(mrVisibleTextArea);
        mStyle.Font()->DrawText(mpSurface.get(), *mpText, rString, &mStyle.look, &rClip);

        if (mnSelectionStart != mnSelectionEnd &&
            mnSelectionStart >= 0 && mnSelectionEnd >= 0 &&
            mnSelectionStart <= (int64_t)mpText->length() && mnSelectionEnd <= (int64_t)mpText->length())
        {
            int64_t nMin = min<int64_t>(mnSelectionStart, mnSelectionEnd);
            int64_t nMax = max<int64_t>(mnSelectionStart, mnSelectionEnd);

            int64_t nWidthBefore = mStyle.Font()->StringWidth(mpText->substr(0, nMin));
            int64_t nWidthHighlighted = mStyle.Font()->StringWidth(mpText->substr(nMin, nMax - nMin));
            ZRect rHighlight(0, rLine.top, nWidthHighlighted, rLine.bottom);
            rHighlight.Offset(mrVisibleTextArea.left + nWidthBefore - mnViewOffset + StyleOffset(), 0);
            rHighlight.Intersect(mrVisibleTextArea);
            mpSurface.get()->FillAlpha(0x8800ffff, &rHighlight);
        }
    }

    if (mbCursorVisible)
        mpSurface.get()->Fill(mStyle.look.colTop, &mrCursorArea);

    return ZWin::Paint();
}


int64_t ZWinTextEdit::FindNextBreak(int64_t nDir)
{
    // Any non-ASCII byte counts as a letter, as in SelectWordAt.
    auto isalnum = [](char c) { return (uint8_t)c >= 128 || std::isalnum((uint8_t)c); };
    auto isblank = [](char c) { return c == ' ' || c == '\t'; };

    int64_t nCursor = mCursorPosition;
    if (nDir > 0)
    {
        nCursor++;
        if (nCursor < (int64_t)mpText->length())
        {
            if (isalnum((*mpText)[nCursor]))
            {
                while (nCursor < (int64_t)mpText->length() && isalnum((*mpText)[nCursor]))   // while an alphanumeric character, skip
                    nCursor++;
            }

            while (nCursor < (int64_t)mpText->length() && isblank((*mpText)[nCursor]))    // while whitespace, skip
                nCursor++;
        }
    }
    else
    {
        nCursor--;
        if (nCursor > 0)
        {
            if (isalnum((*mpText)[nCursor]))
            {
                while (nCursor > 0 && isalnum((*mpText)[nCursor - 1]))   // while an alphanumeric character, skip
                    nCursor--;
            }
            else
            {
                while (nCursor > 0 && isblank((*mpText)[nCursor - 1]))    // while whitespace, skip
                    nCursor--;

                while (nCursor > 0 && isalnum((*mpText)[nCursor - 1]))   // while an alphanumeric character, skip
                    nCursor--;
            }
        }
    }

    if (nCursor < 0)
        return 0;
    if (nCursor > (int64_t)mpText->length())
        return (int64_t)mpText->length();

    return nCursor;
}


// After a key: an edit that changed the text can be stepped back, and the owner hears of it.
void ZWinTextEdit::Edited(const string& sBefore, int64_t nCursorBefore, bool bRecordUndo)
{
    if (sBefore == *mpText)
        return;

    if (bRecordUndo)
        mUndo.push_back({ sBefore, nCursorBefore });

    if (!msOnChangeMessage.empty())
        gMessageSystem.Post(msOnChangeMessage);
}

void ZWinTextEdit::BeginEditing()
{
    if (mbEditing)
        return;

    mbEditing = true;
    msBeforeEdit = *mpText;
    mUndo.clear();
}

void ZWinTextEdit::Undo()
{
    if (mUndo.empty())
        return;

    UndoEntry entry(std::move(mUndo.back()));
    mUndo.pop_back();

    CancelSelecting();
    *mpText = std::move(entry.text);
    HandleCursorMove(entry.nCursor);
}

// Esc: the text goes back to what it was when focus came, and focus goes back to the parent.
void ZWinTextEdit::CancelEdit()
{
    CancelSelecting();
    if (*mpText != msBeforeEdit)
    {
        *mpText = msBeforeEdit;
        HandleCursorMove(mpText->length());
    }

    if (mpParentWin)
        mpParentWin->SetFocus();
}

void ZWinTextEdit::Paste()
{
    // One line only: a copied path often brings its line break along.
    string sInsert;
    for (char c : gInput.GetClipboard())
    {
        if ((uint8_t)c >= 32)
            sInsert += c;
    }
    if (sInsert.empty())
        return;

    DeleteSelection();
    mpText->insert(mCursorPosition, sInsert);
    HandleTextCharacterLimit();
    HandleCursorMove(mCursorPosition + sInsert.length());
}

bool ZWinTextEdit::OnChar(uint32_t c)
{
    BeginEditing();
    const string sBeforeEdit(*mpText);
    const int64_t nCursorBefore = mCursorPosition;

    switch (c)
    {
    case VK_RETURN:
        if (!msOnEnterMessage.empty())
            gMessageSystem.Post(msOnEnterMessage);
        break;
    case VK_ESCAPE:
        CancelEdit();
        break;
    default:
        // Neither control codes nor CTRL with a letter. AltGr, which types '@' on some keyboards, is CTRL+ALT.
        if (c > 31 && c != 127 && !(c >= 0x80 && c < 0xA0) && (!gInput.IsKeyDown(VK_CONTROL) || gInput.IsKeyDown(VK_MENU)))
        {
            DeleteSelection();

            string sTyped;
            AppendUTF8(sTyped, c);
            if (mnCharacterLimit < 0 || (int64_t)(mpText->length() + sTyped.length()) <= mnCharacterLimit)
            {
                mpText->insert(mCursorPosition, sTyped);
                HandleCursorMove(mCursorPosition + (int64_t)sTyped.length());
            }
        }
        break;
    }

    Edited(sBeforeEdit, nCursorBefore, c != VK_ESCAPE);
    return true;
}

void ZWinTextEdit::StartSelecting()
{
    mbSelecting = true;
    if (mnSelectionStart == -1)
        mnSelectionStart = mCursorPosition;
}

void ZWinTextEdit::CancelSelecting()
{
    if (mbSelecting || mnSelectionStart != -1)
        Invalidate();

    mbSelecting = false;
    mnSelectionStart = -1;
    mnSelectionEnd = -1;
}

string ZWinTextEdit::SelectedText() const
{
    if (!mbSelecting)
        return {};

    const int64_t nLen = (int64_t)mpText->length();
    const int64_t nMin = std::clamp<int64_t>(min<int64_t>(mnSelectionStart, mnSelectionEnd), 0, nLen);
    const int64_t nMax = std::clamp<int64_t>(max<int64_t>(mnSelectionStart, mnSelectionEnd), nMin, nLen);
    return mpText->substr(nMin, nMax - nMin);
}

void ZWinTextEdit::DeleteSelection()
{
    if (mbSelecting)
    {
        mbSelecting = false;

        int64_t nMin = min<int64_t>(mnSelectionStart, mnSelectionEnd);
        int64_t nMax = max<int64_t>(mnSelectionStart, mnSelectionEnd);
        if (nMax > nMin)
        {
            mpText->erase(nMin, nMax - nMin);

            if (mCursorPosition >= nMax)
                HandleCursorMove(mCursorPosition - (nMax - nMin));
        }
        mnSelectionStart = -1;
        mnSelectionEnd = -1;
    }
}

void ZWinTextEdit::HandleTextCharacterLimit()
{
    if (mpText && mnCharacterLimit >= 0 && (int64_t)mpText->length() > mnCharacterLimit)
    {
        int64_t nKeep = mnCharacterLimit;
        while (InsideCharacter(*mpText, nKeep))
            nKeep--;
        *mpText = mpText->substr(0, nKeep);
        HandleCursorMove(mCursorPosition);
    }
}


bool ZWinTextEdit::OnKeyDown(uint32_t c)
{
    BeginEditing();
    const string sBeforeEdit(*mpText);
    const int64_t nCursorBefore = mCursorPosition;
    const bool bCtrl = gInput.IsKeyDown(VK_CONTROL);
    const bool bShift = gInput.IsKeyDown(VK_SHIFT);
    bool bRecordUndo = true;
#ifdef __APPLE__
    // A Mac moves by words with OPTION, and to the ends with CMD (which is VK_CONTROL here).
    const bool bByWord = gInput.IsKeyDown(VK_MENU);
    if (bCtrl && (c == VK_LEFT || c == VK_RIGHT))
        c = (c == VK_LEFT) ? VK_HOME : VK_END;
#else
    const bool bByWord = bCtrl;
#endif

    switch (c)
    {
    case VK_LEFT:
    case VK_RIGHT:
    case VK_HOME:
    case VK_END:
        if (bShift)
            StartSelecting();
        else
            CancelSelecting();

        if (c == VK_HOME)
            HandleCursorMove(0);
        else if (c == VK_END)
            HandleCursorMove(mpText->length());
        else if (bByWord)
            HandleCursorMove(FindNextBreak(c == VK_LEFT ? -1 : 1));
        else
            HandleCursorMove(c == VK_LEFT ? PreviousCharacter(*mpText, mCursorPosition) : NextCharacter(*mpText, mCursorPosition));
        break;
    case VK_DELETE:
        if (mbSelecting)
        {
            if (bShift)     // Shift-Delete is cut
                gInput.SetClipboard(SelectedText());
            DeleteSelection();
        }
        else if (mCursorPosition < (int64_t)mpText->size())
        {
            mpText->erase(mCursorPosition, NextCharacter(*mpText, mCursorPosition) - mCursorPosition);
            HandleCursorMove(mCursorPosition);
        }
        break;
    case VK_BACK:
        if (mbSelecting)
        {
            DeleteSelection();
        }
        else if (mCursorPosition > 0 && !mpText->empty())
        {
            const int64_t nFrom = PreviousCharacter(*mpText, mCursorPosition);
            mpText->erase(nFrom, mCursorPosition - nFrom);
            HandleCursorMove(nFrom);
        }
        break;
    case 'A':
        if (bCtrl)
            SelectAll();
        break;
    case 'C':
        if (bCtrl)
            Copy();
        break;
    case 'X':
        if (bCtrl && mbSelecting)
        {
            gInput.SetClipboard(SelectedText());
            DeleteSelection();
        }
        break;
    case 'V':
        if (bCtrl)
            Paste();
        break;
    case VK_INSERT:
        if (bCtrl && mbSelecting)   // Ctrl-Insert is copy
            gInput.SetClipboard(SelectedText());
        else if (bShift)            // Shift-Insert is paste
            Paste();
        break;
    case 'Z':
        if (bCtrl)
        {
            Undo();
            bRecordUndo = false;
        }
        break;
    }

    Edited(sBeforeEdit, nCursorBefore, bRecordUndo);
    Invalidate();
    return true;
}


void ZWinTextEdit::HandleCursorMove(int64_t newCursorPos, bool bScrollView)
{
    limit<int64_t>(newCursorPos, 0, mpText->length());
    while (InsideCharacter(*mpText, newCursorPos))
        newCursorPos--;

    tZFontPtr pFont = mStyle.Font();

    int64_t nAbsStringPixels = pFont->StringWidth(*mpText);
    int64_t nNewAbsPixelsToCursor = pFont->StringWidth(mpText->substr(0, newCursorPos));

    int64_t nNewVisiblePixelsToCursor = nNewAbsPixelsToCursor - mnViewOffset;   // from the visible area's left edge
    const int64_t nVisibleW = mrVisibleTextArea.Width();
    const int64_t nCursorW = pFont->Height() / 32 + 1;

    if (bScrollView)
    {

        if (newCursorPos < mCursorPosition) // moving left
        {
            if (nNewVisiblePixelsToCursor <= mnLeftBoundary && mnViewOffset > 0)  // crossing left
            {
                // adjust view to put cursor at boundary
                mnViewOffset = nNewAbsPixelsToCursor - mnLeftBoundary;
            }
        }
        else // moving right
        {
            if (newCursorPos < (int64_t)mpText->length())
            {
                if (nNewVisiblePixelsToCursor > mnRightBoundary) // moving right but the cursor is not at the end: adjust
                {
                    mnViewOffset = nNewAbsPixelsToCursor - mnRightBoundary;
                }
            }
            else
            {
                // cursor at end
                if (nNewVisiblePixelsToCursor + nCursorW > nVisibleW)
                {
                    mnViewOffset = nNewAbsPixelsToCursor + nCursorW - nVisibleW;
                }
            }
        }

        // Never scrolled past either end; a string that fits isn't scrolled at all.
        mnViewOffset = std::min<int64_t>(mnViewOffset, nAbsStringPixels + nCursorW - nVisibleW);
        if (mnViewOffset < 0)
            mnViewOffset = 0;
    }


    // The caret is the height of the line of text, not of the box.
    const ZRect rLine(LineArea());
    const int64_t nCursorX = mrVisibleTextArea.left + nNewAbsPixelsToCursor - mnViewOffset + StyleOffset();
    mrCursorArea.Set(nCursorX, rLine.top, nCursorX + nCursorW, rLine.bottom);

    if (newCursorPos >= 0 && newCursorPos <= (int64_t)mpText->length())
    {
        mCursorPosition = newCursorPos;

        if (mbSelecting)
            mnSelectionEnd = mCursorPosition;
    }
    Invalidate();
}

int64_t ZWinTextEdit::StyleOffset()
{
    if (mStyle.pos & ZGUI::HC)
    {
        int64_t nTextWidth = mStyle.Font()->StringWidth(*mpText);


        // if the string is larger than the view width, treat it as a left justified
        if (nTextWidth > mrVisibleTextArea.Width())
            return 0;

        int64_t nOffset = (mrVisibleTextArea.Width() - nTextWidth) / 2;
        return nOffset;
    }
    return 0;
}