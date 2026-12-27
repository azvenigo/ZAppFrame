#pragma once

#include "ZWin.h"
#include "ZWinBtn.h"
#include "ZGUIStyle.h"
#include "ZGUIElements.h"
#include <string>
#include <vector>

// What the keys do while modifier keys are held, laid straight over the window it is a child of so the
// picture shows through. Down the left, a keyboard key for each action (or a picture of the mouse gesture,
// for one that isn't a key) with what it does written beside it; along the bottom, the modifiers being
// held, drawn pressed down. A key shows only itself: which modifiers it takes is said once, at the bottom.
// A hint with a picture shows it under its caption, framed.
//
// A click on a key does what pressing it would. A click anywhere else goes through to the window
// underneath.
//
// Fill in mHints and mModifiers, call Arrange, then ChildAdd it to the window it goes over. It is built for
// the keys held when it was made: when they change, make another.
class ZWinKeyHints : public ZWin
{
public:
    struct Hint
    {
        std::string sKey;       // on the key: "O", "(", "DEL"; LEFT, RIGHT, UP and DOWN are drawn as arrows
        std::string sCaption;   // what it does, beside the key
        std::string sMessage;   // posted on a click; empty for a key that only says what it does
        std::string sIcon;      // a mouse gesture: this picture (an SVG path) in place of a key
        tZBufferPtr pPicture;   // what the key would act on (the picture CTRL+V would paste): shown under the caption
    };

    ZWinKeyHints();

    virtual bool        Init();

    // Sizes it for its hints, with keys nKeyH square, and puts its bottom left corner at ptBottomLeft in
    // the parent's space. A legend too long for a square key at 70% of its size widens the key. Taller
    // than nMaxH, the hints go into more columns; 0 is no limit.
    void                Arrange(int64_t nKeyH, ZPoint ptBottomLeft, int64_t nMaxH = 0);

    virtual bool        OnMouseDownL(int64_t x, int64_t y);
    virtual bool        OnMouseUpL(int64_t x, int64_t y);
    virtual bool        OnMouseDownR(int64_t x, int64_t y);
    virtual bool        OnMouseUpR(int64_t x, int64_t y);
    virtual bool        OnMouseMove(int64_t x, int64_t y);
    virtual bool        OnMouseWheel(int64_t x, int64_t y, int64_t nDelta);
    virtual eCursor     CursorWanted() { return mpParentWin ? mpParentWin->CursorWanted() : kCursorArrow; }

    std::vector<Hint>           mHints;
    std::vector<std::string>    mModifiers;     // "CTRL", "SHIFT": along the bottom, held down

    ZGUI::Style                 mCaptionStyle;  // the words beside the keys, and the '+' between modifiers: white and shadowed, over a picture
    ZGUI::Style                 mKeyStyle;      // the legends on the keys: its font; the color is the key's

protected:
    virtual bool        Paint();

    int64_t                     mnKeyH;
    std::vector<ZRect>          mrKeys;         // one per hint: its key, or its gesture's picture
    std::vector<ZRect>          mrCaptions;     // one per hint
    std::vector<ZRect>          mrModifiers;    // one per modifier
    std::vector<ZRect>          mrPluses;       // between modifiers
    std::vector<ZGUI::ImageBox> mIcons;         // one per hint; only a gesture's has a picture
    std::vector<ZRect>          mrPictures;     // one per hint; empty where it has no pPicture
    std::vector<tZBufferPtr>    mPictures;      // each pPicture at the size it is shown
};


// A keyboard key: a dished cap with its legend embossed on it, on a darker body, a lip showing below the
// cap and a shadow on what is under it, so it reads as a key on any picture. Pressed, or held as a
// modifier, the cap sinks into the body. A key with a message is a button; one without leaves the mouse to
// the window under it.
class ZWinKeyCap : public ZWinBtn
{
public:
    ZWinKeyCap(const std::string& sLegend, bool bHeld);

    virtual bool        Init();

    ZGUI::Style         mLegendStyle;   // the font; it shrinks to as little as 70% to fit the cap

    static bool         IsArrow(const std::string& sLegend);                // LEFT, RIGHT, UP, DOWN
    static int64_t      WidthFor(int64_t nKeyH, int64_t nLegendW);          // a key nKeyH tall that fits a legend nLegendW wide; at least square

protected:
    virtual bool        Paint();
    void                PaintArrow(const ZRect& rCap, const std::string& sDir, uint32_t nCol, int64_t nOffset);

    std::string         msLegend;
    bool                mbHeld;
};
