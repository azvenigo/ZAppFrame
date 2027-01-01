#pragma once

#include "ZWin.h"
#include <atomic>
#include <functional>
#include <mutex>
#include <string>

// Two controls for a number, drawn as etched shapes rather than as a track with a knob:
//
//   ZWinWedge   a ramp, thin where the value is low and tall where it is high, filled up to the value. A range
//               either side of its zero is two ramps that meet there, and fills from the middle. Lying, or
//               standing when its area is taller than it is wide.
//   ZWinDial    a ring with a pointer and the value inside. For an angle, where the pointer is the angle
//               itself, or for any bounded value, over three quarters of a turn.
//
// Both have a label and the value beside the shape, and both take a drag, the wheel, the arrow keys (PAGE UP
// and DOWN for more, HOME and END for the ends) and a double-click for the default. SHIFT makes a drag, the
// wheel or a key ten times finer. They are bound to the caller's number, as ZWinSlider is.
class ZWinGauge : public ZWin
{
public:
    enum eTextPlace : uint8_t
    {
        kTextNone,      // the shape alone: the value is shown elsewhere
        kTextAbove,     // label at the left and value at the right, over the shape
        kTextInside     // a dial's disc; a wedge has no inside and puts it above
    };

    explicit ZWinGauge(int64_t* pnValue);
    explicit ZWinGauge(double* pfValue);

    void            SetRange(double fMin, double fMax, double fDefault);
    void            SetStep(double fStep, double fPage = 0.0);      // of an arrow key or a notch of the wheel, and of PAGE UP; the value keeps to whole steps, but for SHIFT's tenths where it isn't an integer
    void            SetText(const std::string& sLabel, const std::string& sUnit = "", int32_t nDecimals = 0, eTextPlace place = kTextAbove);
    void            SetFormat(std::function<std::string(double)> format);   // the value in the owner's words, in place of the number and its unit
    void            SetMessage(const std::string& sMessage, bool bWhileDragging = false);   // posted when the value is set; with bWhileDragging at every step of a drag too

    double          GetValue() const;
    void            SetValue(double fValue);                        // from any thread; posts nothing
    void            SetEnabled(bool bEnabled);
    bool            Enabled() const { return mbEnabled; }

    static int64_t  TextRowHeight();                                // what kTextAbove takes from the top of the area

    bool            Init() override;
    void            ComputeLooks() override;
    bool            OnMouseDownL(int64_t x, int64_t y) override;
    bool            OnMouseUpL(int64_t x, int64_t y) override;
    bool            OnMouseMove(int64_t x, int64_t y) override;
    bool            OnMouseWheel(int64_t x, int64_t y, int64_t nDelta) override;
    bool            OnMouseIn() override;
    bool            OnMouseOut() override;
    bool            OnKeyDown(uint32_t key) override;
    bool            OnKeyUp(uint32_t key) override;
    bool            OnChar(uint32_t c) override;

protected:
    bool            Process() override;
    bool            Paint() override;

    virtual void    PaintShape(ZBuffer* pDst, const ZRect& r) = 0;
    virtual double  DragFrom(int64_t x, int64_t y) = 0;             // the press: the value the drag starts at
    virtual double  DragBy(int64_t x, int64_t y, int64_t xWas, int64_t yWas) = 0;   // how far that move takes the value, before SHIFT
    virtual double  Detent() const { return 0.0; }                  // how near the default a drag snaps to it

    struct Look     // for the finish and the state it is in
    {
        uint32_t    nFill;          // the part up to the value
        uint32_t    nFillLow;       // where that starts
        uint32_t    nUnder;         // the same under zero
        uint32_t    nUnderLow;
        uint32_t    nRest;          // the part after it
        uint32_t    nLine;          // round the shape
        uint32_t    nCatch;         // the light along its lower edge
        uint32_t    nMark;          // the thumb, the pointer
        uint32_t    nMarkEdge;
        uint32_t    nTick;
        uint32_t    nText;
        uint32_t    nDim;
        bool        bRound;         // Studio's corners
    };
    Look            GetLook() const;
    ZRect           ShapeArea() const;
    std::string     ValueText() const;
    double          Norm(double fValue) const;                      // 0 to 1 along the range
    bool            Focused() const;
    bool            Hot() const { return mbEnabled && (mbHover || mbDragging); }
    bool            BothWays() const { return mfMin < 0.0 && mfMax > 0.0; }

    double          mfMin = 0.0;
    double          mfMax = 100.0;
    double          mfDefault = 0.0;
    double          mfStep = 1.0;
    double          mfPage = 10.0;
    bool            mbWraps = false;
    std::string     msLabel;
    std::string     msUnit;
    int32_t         mnDecimals = 0;
    eTextPlace      mTextPlace = kTextAbove;

private:
    double          Kept(double fValue, bool bFine) const;          // in the range and on a step
    bool            Change(double fValue, bool bFine);              // true when it did
    void            Post();
    void            Step(double fBy);

    int64_t*        mpnValue = nullptr;
    double*         mpfValue = nullptr;
    std::function<std::string(double)> mFormat;
    std::string     msMessage;
    bool            mbPostWhileDragging = false;
    std::atomic<bool> mbEnabled = true;
    bool            mbHover = false;
    bool            mbDragging = false;
    bool            mbFocusShown = false;
    double          mfDrag = 0.0;       // where the drag has got to, off the steps
    double          mfShown = 0.0;      // at the last paint: an owner that writes to its number directly is seen too
    int64_t         mnDragX = 0;
    int64_t         mnDragY = 0;
    int64_t         mnLastPressMS = 0;
};

class ZWinWedge : public ZWinGauge
{
public:
    using ZWinGauge::ZWinGauge;

protected:
    void            PaintShape(ZBuffer* pDst, const ZRect& r) override;
    double          DragFrom(int64_t x, int64_t y) override;
    double          DragBy(int64_t x, int64_t y, int64_t xWas, int64_t yWas) override;
    double          Detent() const override;

private:
    static bool     Standing(const ZRect& r) { return r.Height() > r.Width(); }
    static double   HeadHalf(double fAcross);
    static int64_t  Inset(const ZRect& r);      // from the area's ends to the shape's: half the thumb
};

class ZWinDial : public ZWinGauge
{
public:
    using ZWinGauge::ZWinGauge;

    // The value is an angle in degrees, clockwise from the top, and the pointer shows it as it is. A range of
    // a whole turn goes round and round. Without this the range is spread over 270 degrees.
    void            SetAngle(double fMin, double fMax, double fDefault = 0.0);

protected:
    void            PaintShape(ZBuffer* pDst, const ZRect& r) override;
    double          DragFrom(int64_t x, int64_t y) override;
    double          DragBy(int64_t x, int64_t y, int64_t xWas, int64_t yWas) override;
    double          Detent() const override;

private:
    double          AngleOf(double fValue) const;

    bool            mbAngle = false;
};
