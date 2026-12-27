#pragma once

#include "ZTypes.h"
#include "ZFont.h"
#include "ZGUIHelpers.h"
#include "ZGUIStyle.h"
#include "lunasvg.h"
#include <map>
#include <mutex>

namespace ZGUI
{

    class Shadow
    {
    public:
        Shadow(uint32_t _col = 0xff000000, float _radius = 1.0f);

        bool Render(ZBuffer* pSrc, ZRect rCastSrc, bool bForceInvalid = false);
        bool Paint(ZBuffer* pDst, ZPoint tl);
        bool IsInvalid() { return renderedColor != col || renderedRadius != radius ; }

        ZRect Bounds(ZRect r); // limits of the shadow, from its offset and radius



        uint32_t    col;
        float       radius;

        ZPoint      offset;


    private:
        tZBufferPtr renderedShadow;
        uint32_t    renderedColor;
        float       renderedRadius;
    };



    typedef std::map<std::string, class TextBox> tTextboxMap;

    class TextBox
    {
    public:
        TextBox() { Clear(); }
        bool        Paint(ZBuffer* pDst);
        static void Paint(ZBuffer* pDst, tTextboxMap& textBoxMap);
        void        Clear()
        {
            const std::lock_guard<std::mutex> lock(clearMutex);

            sText.clear();
            style = {};
            area = {};
            visible = true;
            blurBackground = 0.0;
            sFootnote.clear();
            footnoteStyle = {};
        }

        bool IsInvalid()
        {
            return renderedBuf.GetArea().Width() != area.Width() || renderedBuf.GetArea().Height() != area.Height() || renderedText != sText || renderedFootnote != sFootnote || renderedFootnoteStyle != footnoteStyle || renderedStyle != style || shadow.IsInvalid();
        };

        // Text in footnoteStyle (usually smaller) under the main text, inside the same box: a line
        // centered under it, or, when footnoteStyle.wrap, a left-aligned paragraph. With a footnote
        // the box is `area` exactly, which FootnotedArea sizes (call it with both texts and styles set).
        std::string sFootnote;
        Style       footnoteStyle;
        ZRect       FootnotedArea(int64_t nMaxWidth);

        // The region Paint writes to, which is not `area`: Arrange positions the label inside that box
        // according to pos and padding, and the drop shadow spills outside it. Anything that has to rebuild
        // the ground under a TextBox needs this one (see ZScreenBuffer's restore rects), as restoring
        // `area` leaves the shadow's fringe behind.
        ZRect       PaintBounds();
        ZRect       mrLastPainted;  // what Paint drew last time; empty when it drew nothing

        std::string sText;
        Style       style;
        ZRect       area;
        float       blurBackground;

        ZBuffer     renderedBuf;
        std::string renderedText;
        std::string renderedFootnote;
        Style       renderedFootnoteStyle;
        Style       renderedStyle;
        class Shadow      shadow;

    protected:
        // The box (text, footnote and padding) within rArea, and where the text and the footnote go in it.
        ZRect       LabelRect(Style& textStyle, const ZRect& rArea, ZRect& rText, ZRect& rFootnote);
        int64_t     FootnoteGap();
    public:


        std::mutex  clearMutex;

        bool        visible;
    };


    class ToolTip 
    {
    public:
        ToolTip();
        bool    Paint(ZBuffer* pDst);

        TextBox mTextbox;

        // Everywhere this tooltip needs the screen buffer rebuilt or uploaded this frame: where it is about
        // to draw, and where it drew last. A tooltip is drawn over the composited windows and belongs to
        // none of them, so nothing else records the ground it covered. Appends; never clears.
        void    GetOverlayRects(tRectList& outList);

        ZBuffer renderedImage;
        ZRect renderedArea;
        std::string renderedText;
    };



    // Images made while running, for anywhere an image's filename goes: a name starting with kNamedImage
    // is looked up here instead of on disk.
    inline const std::string kNamedImage = "image:";
    void        SetNamedImage(const std::string& sName, tZBufferPtr pImage);
    tZBufferPtr NamedImage(const std::string& sName, int64_t nW, int64_t nH);      // scaled to fit; null if there is none


    typedef std::map<std::string, class ImageBox> tSVGImageMap;

    class ImageBox
    {
    public:
        ImageBox() { Clear(); }

        bool    Paint(ZBuffer* pDst);
        static void Paint(ZBuffer* pDst, tSVGImageMap& svgImageBoxMap);

        ZRect       RenderRect();
        void        Clear()
        {
            style = {};
            area = {};
            visible = true;
        }

        Style       style;
        ZRect       area;
        bool        visible;
        bool        faded = false;      // drawn gray at half strength: a toggle that is off

        std::string imageFilename;
        tZBufferPtr mRendered;

    private:
        bool    Load();
        void    BuildFaded();

        std::string loadedFilename;

        // mRendered in gray at half alpha, and the mRendered it was made from, so a reload rebuilds it.
        tZBufferPtr mFaded;
        tZBufferPtr mFadedFrom;

        // The look generation mRendered was themed against. A themable SVG is recolored from the active
        // palette on the way in (see ZGUI::ThemeSVG), so a palette change makes every cached icon stale
        // without any owner having to know.
        uint64_t    loadedLookGeneration = 0;
    };



    // A scrollbar that is not a window: where its thumb is, what a press at a point does, and how it looks.
    // For an owner that paints into its own buffer and handles its own mouse, and for ZWinSlider's vertical
    // bars, so every scrollbar in an app looks and behaves the same.
    //
    // Positions are in whatever unit the owner scrolls by (pixels, rows): 0 shows the start, Max() the end.
    // Rects and points are in the owner's buffer coordinates. Vertical when the track is taller than it is
    // wide.
    class Scrollbar
    {
    public:
        enum eHit { kHitNone = 0, kHitThumb, kHitPageBack, kHitPageForward };

        // A view of nView out of nContent, scrolled to nPos. Keeps a hold taken by BeginDrag.
        void        Set(const ZRect& rTrack, int64_t nContent, int64_t nView, int64_t nPos);

        bool        Needed() const      { return mnMax > 0 && mrTrack.Width() > 0 && mrTrack.Height() > 0; }
        bool        Vertical() const    { return mrTrack.Height() >= mrTrack.Width(); }
        int64_t     Max() const         { return mnMax; }
        int64_t     Pos() const         { return mnPos; }
        const ZRect& Track() const      { return mrTrack; }
        ZRect       ThumbRect() const;
        eHit        HitTest(int64_t x, int64_t y) const;

        // A press on the track: on the thumb it takes hold where it was pressed, and DragTo then
        // follows the pointer; above or below it, a page that way (or, with mbPressJumps, the thumb's
        // middle comes to the pointer and is held). Returns the position to scroll to.
        int64_t     Press(int64_t x, int64_t y);
        int64_t     DragTo(int64_t x, int64_t y) const;
        bool        Holding() const     { return mbHolding; }
        void        Release()           { mbHolding = false; }

        void        Paint(ZBuffer* pDst, bool bHot) const;

        // The thumb's length for a track nLength long and nThickness across showing fView of the
        // whole: in proportion, but never shorter than it is easy to take hold of.
        static int64_t ThumbLength(int64_t nLength, int64_t nThickness, double fView);

        // The look, for a track and a thumb already placed. ZWinSlider paints its bars with it.
        static void PaintBar(ZBuffer* pDst, const ZRect& rTrack, const ZRect& rThumb, bool bSlim, bool bActive);

        bool        mbSlim = false;     // a hairline thumb until hovered or held, for a bar laid over a list
        bool        mbPressJumps = false;

    private:
        int64_t     Along(int64_t x, int64_t y) const { return Vertical() ? y - mrTrack.top : x - mrTrack.left; }
        int64_t     Length() const      { return Vertical() ? mrTrack.Height() : mrTrack.Width(); }
        int64_t     ThumbStart() const;
        int64_t     ThumbLen() const;

        ZRect       mrTrack;
        int64_t     mnContent = 0;
        int64_t     mnView = 0;
        int64_t     mnPos = 0;
        int64_t     mnMax = 0;
        int64_t     mnGrab = 0;         // where along the thumb it was taken hold of
        bool        mbHolding = false;
    };



    class ZCell
    {
    public:
        ZCell(std::string _val = "", ZGUI::Style* _style = nullptr)
        {
            val = _val;
            if (_style)
                style = *_style;
            else
                style = gDefaultDialogStyle;
        };

        std::string val;
        ZGUI::Style style;
    };

    typedef std::vector<ZCell> tCellArray;

    class ZTable
    {
    public:
        ZTable() : mTableStyle(gDefaultDialogStyle), mCellStyle(gDefaultDialogStyle), mColumns(0), mbAreaNeedsComputing(true) {}

        // Table manipulation
        void Clear() 
        { 
            mRows.clear();
            mbAreaNeedsComputing = true;
        }

        template <typename T, typename...Types>
        inline void AddRow(T arg, Types...more)
        {
            tCellArray columns;
            ToCellList(columns, arg, more...);

            // A row with more columns than any before it widens every existing row to match.
            if ((int32_t)columns.size() > mColumns)
            {
                mColumns = (int32_t)columns.size();
                for (auto& row : mRows)
                    row.resize(mColumns);
            }
            else if (columns.size() < mColumns)
                columns.resize(mColumns);

            mRows.push_back(columns);
            mbAreaNeedsComputing = true;
        }

        void AddMultilineRow(std::string& sMultiLine);


        ZCell* ElementAt(int32_t row, int32_t col);

        void SetRowStyle(int32_t row, const ZGUI::Style& style);
        void SetColStyle(int32_t col, const ZGUI::Style& style);

        size_t GetRowCount() const { return mRows.size(); }

        template <typename S, typename...SMore>
        inline void ToCellList(tCellArray& columns, S arg, SMore...moreargs)
        {
            std::stringstream ss;
            ss << arg;
            columns.push_back( ZCell(ss.str(), &mCellStyle));
            return ToCellList(columns, moreargs...);
        }

        inline void ToCellList(tCellArray&) {}   // needed for the variadic with no args

        std::recursive_mutex mTableMutex;

        bool Paint(ZBuffer* pDest);
        ZGUI::Style mTableStyle;
        ZGUI::Style mCellStyle;
        ZRect       mrAreaToDrawTo;

    private:
        std::list<tCellArray> mRows;
        int32_t mColumns;

        bool mbAreaNeedsComputing;      // the table has changed and its area has to be computed again
        void ComputeAreas(const ZRect& rTarget);

        std::vector<int32_t> mColumnWidths;
        std::vector<int32_t> mRowHeights;
    };
};









