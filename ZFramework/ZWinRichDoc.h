#pragma once

#include "ZWin.h"
#include "ZBuffer.h"
#include "ZGUIStyle.h"
#include "ZWinSlider.h"
#include <map>
#include <mutex>
#include <string>
#include <vector>

// A scrolling document that lays out a subset of markdown, for help pages and the like.
//
//   # / ## / ###        headings
//   blank line          ends a paragraph; consecutive lines join into one
//   - item / * item     bullets (indented lines continue the item); 1. item numbers
//   > text              a callout box
//   ---                 a rule
//   | a | b |           a table row; a |---| row after the first marks it as a header. Every table
//                       on a page with the same number of columns shares column widths, so a run of
//                       small tables under headings lines up as one.
//   **bold** *italic*   ('_' is not emphasis, so a name like _FAVORITES_ is written as is)
//   `CTRL+O`            a keycap
//   [text](target)      a link: "#page" shows that page, anything else is posted as a ZMessage
//   ![caption](path =W "description")   sizes are relative to the text: 16 is one line
//                       an image W wide (=WxH, =xH also work; natural size, capped to the
//                       column, when omitted; SVGs default to 4 lines high and are themed from the
//                       palette). Relative paths load from <apppath>/. Inline among words it sits on
//                       the line like a word. A paragraph made only of images is a grid, left
//                       aligned in equal columns: each picture with its caption in bold beside it and
//                       the description under that. [![Title](res/icon.svg =64 "What it is")](#page)
//                       makes a cell that is one clickable target.
//   \x                  x literally
//
// Pages: AddPage each one, ShowPage to switch. A page that should lead back starts with a link to
// where it leads back to, e.g. [< All topics](#home).
//
// Layout happens once per width into positioned runs; paint and hit testing read the same runs, so
// what is measured is what is drawn. Text uses only the font's lower 128 characters: write ASCII.
class ZWinRichDoc : public ZWin
{
public:
    struct Looks
    {
        ZGUI::Style body;           // everything else derives from this
        ZGUI::Style h1, h2, h3;
        uint32_t    nBackground;    // 0 = leave the surface alone
        uint32_t    nLink;
        uint32_t    nSubtle;        // captions, rules, numbers
        uint32_t    nKeyFill, nKeyEdge, nKeyText;
        uint32_t    nQuoteFill, nQuoteBar;
        uint32_t    nTileHover;
    };

    ZWinRichDoc();

    static Looks        DefaultLooks();                 // from the app palette and gStyleGeneralText
    void                SetLooks(const Looks& looks);

    void                AddPage(const std::string& sName, const std::string& sMarkdown);   // the first page added is shown first
    bool                ShowPage(const std::string& sName);
    std::string         CurrentPage() const { return msPage; }

    struct Cell
    {
        std::string text;
        std::string link;
        bool bold = false;
    };

    // Programmatically generated documents contain literal text, including any markup characters.
    void                SetRows(const std::vector<std::vector<Cell>>& rows);
    void                SetText(const std::string& text);
    void                ScrollToLink(const std::string& link);

    virtual bool        Init();
    virtual bool        Paint();
    virtual void        SetArea(const ZRect& newArea);
    virtual bool        OnMouseDownL(int64_t x, int64_t y);
    virtual bool        OnMouseMove(int64_t x, int64_t y);
    virtual bool        OnMouseOut();
    virtual bool        OnMouseWheel(int64_t x, int64_t y, int64_t nDelta);

    int64_t             mnInset;                        // margin around the text, all sides

private:
    // Parsed form
    enum eSpanFlags : uint32_t { kBold = 1, kItalic = 2, kKey = 4, kImage = 8 };

    struct Span
    {
        std::string sText;          // the text, the keycap caption, or the image's caption
        uint32_t    nFlags = 0;
        std::string sLink;
        std::string sImage;
        std::string sDesc;          // an image's "description", shown under its caption in a grid
        int64_t     nW = 0, nH = 0; // requested image size, 0 = natural
    };
    typedef std::vector<Span> tSpans;

    enum eBlock { kPara, kHeading, kBullet, kNumbered, kQuote, kRule, kTable };

    struct Block
    {
        eBlock              kind = kPara;
        int64_t             nLevel = 0;     // heading level, or the item's number
        tSpans              spans;
        std::vector<std::vector<tSpans>> rows;  // kTable
        bool                bHeaderRow = false;
    };

    // Laid out form
    struct Run
    {
        enum eKind { kText, kKeyCap, kImage, kDot, kFill, kTile };
        eKind       kind = kText;
        ZRect       r;                  // document coordinates
        std::string sText;
        ZGUI::Style style;
        tZBufferPtr pImage;
        std::string sLink;
        uint32_t    nCol = 0;
    };

    struct Item                         // one unbreakable piece of a line while it is being filled
    {
        Run         run;
        int64_t     nW = 0;
        int64_t     nTextH = 0;         // height of the text band it needs (0 for images)
        int64_t     nH = 0;             // full height
        bool        bSpaceBefore = false;
        int64_t     nSpaceW = 0;
    };

    static tSpans       ParseInline(const std::string& s);
    static std::vector<Block> ParseBlocks(const std::string& sMarkdown);

    void                Layout();               // lays out the current page at the current width
    int64_t             LayoutAt(int64_t nWidth);
    void                LayoutInline(const tSpans& spans, const ZGUI::Style& base, int64_t nLeft, int64_t nRight, int64_t& y, int64_t* pFirstBandMid = nullptr);
    void                LayoutGallery(const tSpans& spans, int64_t nLeft, int64_t nRight, int64_t& y);
    void                MakeItems(const tSpans& spans, const ZGUI::Style& base, std::vector<Item>& items);
    int64_t             NaturalWidth(const tSpans& spans, const ZGUI::Style& base);
    bool                IsGallery(const tSpans& spans);
    ZGUI::Style         SpanStyle(const ZGUI::Style& base, const Span& span);
    tZBufferPtr         Image(const std::string& sPath, int64_t nW, int64_t nH, int64_t nMaxW);
    void                PushText(const std::string& sText, const ZGUI::Style& style, const ZRect& r, const std::string& sLink = "");

    void                DrawRuns(ZBuffer* pDst, const ZRect& rClip, int64_t ox, int64_t oy);
    void                RenderPage();                   // the whole laid out page into mpPage
    void                RenderLink(const std::string& sLink);   // redraws just what a link covers, for hover
    ZRect               PageArea() const;               // the part of mpPage the view shows

    const Run*          LinkAt(int64_t x, int64_t y);
    void                FollowLink(const std::string& sLink);
    void                UpdateScrollbar();

    Looks               mLooks;
    std::map<std::string, std::vector<Block>>   mPages;
    std::string         msPage;
    std::string         msFirstPage;

    std::vector<Run>    mRuns;
    int64_t             mnContentHeight;
    int64_t             mnLaidOutWidth;
    bool                mbLayoutInvalid;
    std::recursive_mutex mMutex;

    std::map<std::string, tZBufferPtr>  mImageCache;     // path + size -> image at that size

    ZWinSlider*         mpSlider;
    int64_t             mnScroll;
    int64_t             mnSliderWidth;
    std::string         msHoverLink;

    // The page drawn once, whole, so scrolling is a blit. Hover redraws only the link's runs.
    tZBufferPtr         mpPage;
    bool                mbPageInvalid;
    std::vector<std::string> mDirtyLinks;

    // Measures derived from the body font by SetLooks
    int64_t             mnBodyH;
    int64_t             mnKeyPadH, mnKeyPadV;
    int64_t             mnLeading;
    int64_t             mnParaGap;
    int64_t             mnIndent;
};
