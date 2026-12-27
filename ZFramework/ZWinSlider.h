#pragma once

#include "ZWin.h"
#include "ZFont.h"

extern ZRect    grSliderBgEdge;
extern ZRect    grSliderThumbEdge;


template <class T>
class tZWinSlider : public ZWin
{

public:
    enum eBehavior
    {
        kNone                       = 0,
        kInvalidateOnMouseUp        = 1,
        kInvalidateOnMove           = 2,
        kDrawSliderValueOnMouseOver = 4,
        kDrawSliderValueAlways      = 8,
        kPostOnMove                 = 16    // msSliderSetMessage on every step of a drag too, for a live preview
    };


    tZWinSlider(T* pnSliderValue);
    void    ComputeLooks();
    ~tZWinSlider();

    bool    Init();
    bool    Shutdown();

    void    SetSliderSetMessage(const std::string& sMessage) { msSliderSetMessage = sMessage; }
    void    SetSliderRange(T nMin, T nMax, T nMultiplier = 1, double fThumbSizeRatio = 0.1);

    void    GetSliderRange(T& nMin, T& nMax) { nMin = mnSliderUnscaledValMin; nMax = mnSliderUnscaledValMax; }
    void    SetSliderValue(T nVal);

    bool    OnMouseIn();
    bool    OnMouseOut();

    bool    OnMouseDownL(int64_t x, int64_t y);
    bool    OnMouseUpL(int64_t x, int64_t y);
    bool    OnMouseMove(int64_t x, int64_t y);
    bool    OnMouseWheel(int64_t x, int64_t y, int64_t nDelta);

    bool    IsVertical() { return mAreaLocal.Height() > mAreaLocal.Width(); }

protected:
    bool    Paint();

public:

    std::string msSliderSetMessage;     // on release
    uint32_t    mBehavior;

    // A value slider drawn as a slot (razor finish, horizontal only): a thin well lit with the accent
    // up to the knob, and a round knob with a glowing accent dot at its center.
    bool        mbSlot = false;

private:
    bool        IsScrollbar();          // vertical, stock art, drawn finish: ZGUI::Scrollbar's look and thumb
    bool        IsSlot();               // mbSlot, where it applies
    int64_t     KnobDiameter();         // a slot's round knob
    ZRect       ThumbRect();
    int64_t     ThumbSize();
    int64_t     PageSize();

    T           WindowToScaledValue(int64_t x, int64_t y);    // uses y for vertical, x for horizontal
    ZPoint      ScaledValueToWindowPosition(T val);     // returns y for vertical, x for horizontal


    tZBufferPtr mCustomSliderThumb;
    tZBufferPtr mCustomSliderBackground;
    ZRect       mrCustomThumbEdge;
    ZRect       mrCustomBackgroundEdge;

    T*      mpnSliderValue; // bound value
    T       mnSliderUnscaledValMin;
    T       mnSliderUnscaledValMax;
    T       mnSliderValScalar;
    double  mfThumbSizeRatio;

    ZPoint  mSliderGrabAnchor;
};

using ZWinSlider = tZWinSlider<int64_t>;
using ZWinSliderF = tZWinSlider<float>;