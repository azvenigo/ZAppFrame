#include "ZWinRichDoc.h"
#include "ZMessageSystem.h"
#include "ZDebug.h"
#include "ZEmbedded.h"
#include "zhelpers/Registry.h"
#include <cctype>
#include <cstdlib>
#include <algorithm>

using namespace std;

namespace
{
    string Trim(const string& s)
    {
        size_t b = s.find_first_not_of(" \t");
        if (b == string::npos)
            return "";
        size_t e = s.find_last_not_of(" \t");
        return s.substr(b, e - b + 1);
    }

    // Index of the ']' matching the '[' at i, allowing nesting; npos if there is none.
    size_t MatchBracket(const string& s, size_t i)
    {
        int64_t nDepth = 0;
        for (size_t j = i; j < s.size(); j++)
        {
            if (s[j] == '\\') { j++; continue; }
            if (s[j] == '[') nDepth++;
            else if (s[j] == ']' && --nDepth == 0) return j;
        }
        return string::npos;
    }

    bool IsSeparatorRow(const string& t)
    {
        for (char c : t)
            if (c != '|' && c != '-' && c != ':' && c != ' ')
                return false;
        return t.find('-') != string::npos;
    }

    uint32_t WithAlpha(uint32_t col, uint32_t a) { return (col & 0x00ffffff) | (a << 24); }
}


ZWinRichDoc::ZWinRichDoc()
{
    mnInset             = 0;
    mnContentHeight     = 0;
    mnLaidOutWidth      = 0;
    mbLayoutInvalid     = true;
    mbPageInvalid       = true;
    mpSlider            = nullptr;
    mnScroll            = 0;
    mnSliderWidth       = 20;

    mbAcceptsCursorMessages = true;
    msWinName = "ZWinRichDoc_" + gMessageSystem.GenerateUniqueTargetName();

    SetLooks(DefaultLooks());
}

ZWinRichDoc::Looks ZWinRichDoc::DefaultLooks()
{
    auto Role = [](ZGUI::eColorRole r) { return gAppPalette.Get(r); };
    const string& sFace = gStyleGeneralText.fp.sFacename;

    Looks l;
    l.body = gStyleGeneralText;
    l.body.fp = ZGUI::TextFont(ZGUI::kTextSubsection, sFace, ZGUI::TextWeight(ZGUI::kTextBody));
    l.body.look.SetCol(Role(ZGUI::kRoleText));
    l.body.look.decoration = ZGUI::ZTextLook::kNormal;
    l.body.pad = ZGUI::Padding();

    l.h1 = l.body;
    l.h1.fp = ZGUI::TextFont(ZGUI::kTextTitle, sFace, 700);

    l.h2 = l.body;
    l.h2.fp = ZGUI::TextFont(ZGUI::kTextSection, sFace, 700);
    l.h2.look.SetCol(Role(ZGUI::kRoleAccent));

    l.h3 = l.body;
    l.h3.fp = ZGUI::TextFont(ZGUI::kTextSubsection, sFace, 700);
    l.h3.look.SetCol(Role(ZGUI::kRoleTextSubtle));

    l.nBackground   = Role(ZGUI::kRoleSurfaceSunken);
    l.nLink         = Role(ZGUI::kRoleAccent);
    l.nSubtle       = Role(ZGUI::kRoleTextSubtle);
    l.nKeyFill      = Role(ZGUI::kRoleSurfaceRaised);
    l.nKeyEdge      = Role(ZGUI::kRoleBorder);
    l.nKeyText      = Role(ZGUI::kRoleText);
    l.nQuoteFill    = Role(ZGUI::kRoleSurfaceWell);
    l.nQuoteBar     = Role(ZGUI::kRoleAccent);
    l.nTileHover    = WithAlpha(Role(ZGUI::kRoleHighlightBg), 0x50);
    return l;
}

void ZWinRichDoc::SetLooks(const Looks& looks)
{
    std::lock_guard<std::recursive_mutex> lk(mMutex);
    mLooks = looks;

    mnBodyH     = mLooks.body.Font()->Height();
    mnKeyPadH   = std::max<int64_t>(3, mnBodyH * 35 / 100);
    mnKeyPadV   = std::max<int64_t>(1, mnBodyH * 12 / 100);
    mnLeading   = mnBodyH / 8;          // on top of the keycap padding every line reserves
    mnParaGap   = mnBodyH * 6 / 10;
    mnIndent    = mnBodyH * 14 / 10;

    mImageCache.clear();
    mbLayoutInvalid = true;
}

bool ZWinRichDoc::Init()
{
    if (!ZWin::Init())
        return false;

    mIdleSleepMS = 10000;
    Layout();
    return true;
}

void ZWinRichDoc::SetArea(const ZRect& newArea)
{
    ZWin::SetArea(newArea);
    Layout();
}

void ZWinRichDoc::AddPage(const string& sName, const string& sMarkdown)
{
    std::lock_guard<std::recursive_mutex> lk(mMutex);
    mPages[sName] = ParseBlocks(sMarkdown);
    if (msFirstPage.empty())
    {
        msFirstPage = sName;
        msPage = sName;
        mbLayoutInvalid = true;
    }
}

bool ZWinRichDoc::ShowPage(const string& sName)
{
    {
        std::lock_guard<std::recursive_mutex> lk(mMutex);
        if (mPages.find(sName) == mPages.end())
        {
            ZERROR("ZWinRichDoc: no page named ", sName);
            return false;
        }
        msPage = sName;
        mnScroll = 0;
        msHoverLink.clear();
        Layout();
    }
    Invalidate();
    return true;
}

void ZWinRichDoc::SetRows(const vector<vector<Cell>>& rows)
{
    std::lock_guard<std::recursive_mutex> lk(mMutex);
    Block table;
    table.kind = kTable;
    size_t columns = 0;
    for (const auto& row : rows)
        columns = std::max(columns, row.size());
    for (const auto& row : rows)
    {
        vector<tSpans> cells(columns);
        for (size_t i = 0; i < row.size(); ++i)
        {
            Span span;
            span.sText = row[i].text;
            span.sLink = row[i].link;
            span.nFlags = row[i].bold ? kBold : 0;
            cells[i].push_back(std::move(span));
        }
        if (columns)
            table.rows.push_back(std::move(cells));
    }
    mPages["document"] = { std::move(table) };
    ShowPage("document");
}

void ZWinRichDoc::SetText(const string& text)
{
    std::lock_guard<std::recursive_mutex> lk(mMutex);
    vector<Block> blocks;
    size_t offset = 0;
    while (offset < text.size())
    {
        size_t end = text.find('\n', offset);
        Block block;
        Span span;
        span.sText = text.substr(offset, end == string::npos ? end : end - offset);
        if (!span.sText.empty() && span.sText.back() == '\r')
            span.sText.pop_back();
        block.spans.push_back(std::move(span));
        blocks.push_back(std::move(block));
        if (end == string::npos)
            break;
        offset = end + 1;
    }
    mPages["document"] = std::move(blocks);
    ShowPage("document");
}

void ZWinRichDoc::ScrollToLink(const string& link)
{
    std::lock_guard<std::recursive_mutex> lk(mMutex);
    if (mbLayoutInvalid)
        Layout();
    if (!mpSlider || link.empty())
        return;
    const int64_t viewHeight = mAreaLocal.Height() - mnInset * 2;
    for (const Run& run : mRuns)
    {
        if (run.sLink == link)
        {
            mnScroll = std::clamp(run.r.top - viewHeight / 2, int64_t(0), std::max<int64_t>(0, mnContentHeight - viewHeight));
            mpSlider->SetSliderValue(mnScroll);
            Invalidate();
            return;
        }
    }
}


// Parsing

ZWinRichDoc::tSpans ZWinRichDoc::ParseInline(const string& s)
{
    tSpans out;
    Span cur;
    uint32_t nFlags = 0;

    auto Flush = [&]()
    {
        if (!cur.sText.empty())
        {
            cur.nFlags = nFlags;
            out.push_back(cur);
        }
        cur = Span();
    };

    for (size_t i = 0; i < s.size(); )
    {
        const char c = s[i];

        if (c == '\\' && i + 1 < s.size())
        {
            cur.sText += s[i + 1];
            i += 2;
            continue;
        }

        if (c == '*')
        {
            Flush();
            if (i + 1 < s.size() && s[i + 1] == '*')
            {
                nFlags ^= kBold;
                i += 2;
            }
            else
            {
                nFlags ^= kItalic;
                i++;
            }
            continue;
        }

        if (c == '`')
        {
            size_t nEnd = s.find('`', i + 1);
            if (nEnd != string::npos)
            {
                Flush();
                Span key;
                key.sText = s.substr(i + 1, nEnd - i - 1);
                key.nFlags = nFlags | kKey;
                out.push_back(key);
                i = nEnd + 1;
                continue;
            }
        }

        // ![caption](path =WxH)
        if (c == '!' && i + 1 < s.size() && s[i + 1] == '[')
        {
            size_t nClose = MatchBracket(s, i + 1);
            if (nClose != string::npos && nClose + 1 < s.size() && s[nClose + 1] == '(')
            {
                size_t nParen = s.find(')', nClose + 2);
                if (nParen != string::npos)
                {
                    Flush();
                    Span img;
                    img.nFlags = nFlags | kImage;
                    img.sText = s.substr(i + 2, nClose - i - 2);
                    string sTarget = Trim(s.substr(nClose + 2, nParen - nClose - 2));
                    if (sTarget.size() > 1 && sTarget.back() == '"')
                    {
                        size_t nQuote = sTarget.rfind('"', sTarget.size() - 2);
                        if (nQuote != string::npos)
                        {
                            img.sDesc = sTarget.substr(nQuote + 1, sTarget.size() - nQuote - 2);
                            sTarget = Trim(sTarget.substr(0, nQuote));
                        }
                    }
                    size_t nEq = sTarget.rfind(" =");
                    if (nEq != string::npos)
                    {
                        string sSize = sTarget.substr(nEq + 2);
                        sTarget = Trim(sTarget.substr(0, nEq));
                        size_t nX = sSize.find('x');
                        string sW = sSize.substr(0, nX);
                        string sH = (nX == string::npos) ? "" : sSize.substr(nX + 1);
                        img.nW = sW.empty() ? 0 : atoll(sW.c_str());
                        img.nH = sH.empty() ? 0 : atoll(sH.c_str());
                    }
                    img.sImage = sTarget;
                    out.push_back(img);
                    i = nParen + 1;
                    continue;
                }
            }
        }

        // [text](target): the text may itself hold an image or emphasis
        if (c == '[')
        {
            size_t nClose = MatchBracket(s, i);
            if (nClose != string::npos && nClose + 1 < s.size() && s[nClose + 1] == '(')
            {
                size_t nParen = s.find(')', nClose + 2);
                if (nParen != string::npos)
                {
                    Flush();
                    const string sTarget = Trim(s.substr(nClose + 2, nParen - nClose - 2));
                    for (Span& inner : ParseInline(s.substr(i + 1, nClose - i - 1)))
                    {
                        inner.sLink = sTarget;
                        inner.nFlags |= nFlags;
                        out.push_back(inner);
                    }
                    i = nParen + 1;
                    continue;
                }
            }
        }

        cur.sText += c;
        i++;
    }
    Flush();
    return out;
}

vector<ZWinRichDoc::Block> ZWinRichDoc::ParseBlocks(const string& sMarkdown)
{
    vector<Block> blocks;

    Block cur;
    string sAccum;
    bool bOpen = false;
    auto Close = [&]()
    {
        if (bOpen)
        {
            cur.spans = ParseInline(sAccum);
            blocks.push_back(cur);
        }
        bOpen = false;
        sAccum.clear();
        cur = Block();
    };

    Block table;
    bool bInTable = false;
    auto CloseTable = [&]()
    {
        if (bInTable)
            blocks.push_back(table);
        bInTable = false;
        table = Block();
    };

    size_t nPos = 0;
    while (nPos <= sMarkdown.size())
    {
        size_t nEOL = sMarkdown.find('\n', nPos);
        if (nEOL == string::npos)
            nEOL = sMarkdown.size();
        string sLine = sMarkdown.substr(nPos, nEOL - nPos);
        nPos = nEOL + 1;

        if (!sLine.empty() && sLine.back() == '\r')
            sLine.pop_back();

        const bool bIndented = !sLine.empty() && (sLine[0] == ' ' || sLine[0] == '\t');
        const string t = Trim(sLine);

        if (t.empty())
        {
            Close();
            CloseTable();
            continue;
        }

        if (t[0] == '|')
        {
            Close();
            if (!bInTable)
            {
                bInTable = true;
                table.kind = kTable;
            }
            if (IsSeparatorRow(t))
            {
                if (table.rows.size() == 1)
                    table.bHeaderRow = true;
                continue;
            }

            string sRow = t.substr(1);
            if (!sRow.empty() && sRow.back() == '|')
                sRow.pop_back();

            vector<tSpans> row;
            string sCell;
            for (size_t i = 0; i < sRow.size(); i++)
            {
                if (sRow[i] == '\\' && i + 1 < sRow.size() && sRow[i + 1] == '|')
                {
                    sCell += '|';
                    i++;
                }
                else if (sRow[i] == '|')
                {
                    row.push_back(ParseInline(Trim(sCell)));
                    sCell.clear();
                }
                else
                    sCell += sRow[i];
            }
            row.push_back(ParseInline(Trim(sCell)));
            table.rows.push_back(row);
            continue;
        }
        CloseTable();

        if (t.size() >= 3 && t.find_first_not_of('-') == string::npos)
        {
            Close();
            Block rule;
            rule.kind = kRule;
            blocks.push_back(rule);
            continue;
        }

        if (t[0] == '#')
        {
            size_t nLevel = t.find_first_not_of('#');
            if (nLevel != string::npos && nLevel <= 3 && t[nLevel] == ' ')
            {
                Close();
                Block heading;
                heading.kind = kHeading;
                heading.nLevel = (int64_t)nLevel;
                heading.spans = ParseInline(Trim(t.substr(nLevel)));
                blocks.push_back(heading);
                continue;
            }
        }

        if (!bIndented && t.size() > 2 && (t[0] == '-' || t[0] == '*') && t[1] == ' ')
        {
            Close();
            bOpen = true;
            cur.kind = kBullet;
            sAccum = Trim(t.substr(2));
            continue;
        }

        if (!bIndented && isdigit((uint8_t)t[0]))
        {
            size_t nDot = t.find_first_not_of("0123456789");
            if (nDot != string::npos && t[nDot] == '.' && nDot + 1 < t.size() && t[nDot + 1] == ' ')
            {
                Close();
                bOpen = true;
                cur.kind = kNumbered;
                cur.nLevel = atoll(t.substr(0, nDot).c_str());
                sAccum = Trim(t.substr(nDot + 2));
                continue;
            }
        }

        if (t[0] == '>')
        {
            const string sBody = Trim(t.substr(1));
            if (bOpen && cur.kind == kQuote)
            {
                sAccum += " " + sBody;
            }
            else
            {
                Close();
                bOpen = true;
                cur.kind = kQuote;
                sAccum = sBody;
            }
            continue;
        }

        // continues whatever is open (a paragraph, a list item, a quote) or starts a paragraph
        if (bOpen)
        {
            sAccum += " " + t;
            continue;
        }

        bOpen = true;
        cur.kind = kPara;
        sAccum = t;
    }
    Close();
    CloseTable();

    return blocks;
}


// Layout

ZGUI::Style ZWinRichDoc::SpanStyle(const ZGUI::Style& base, const Span& span)
{
    ZGUI::Style s(base);
    if (span.nFlags & kBold)
        s.fp.nWeight = (s.fp.nWeight >= 700) ? 800 : 700;
    if (span.nFlags & kItalic)
        s.fp.bItalic = true;

    if (span.nFlags & kKey)
    {
        s.fp.nWeight = std::max<int64_t>(s.fp.nWeight, 600);
        s.look.SetCol(mLooks.nKeyText);
    }
    else if (!span.sLink.empty())
    {
        s.look.SetCol(mLooks.nLink);
    }
    return s;
}

tZBufferPtr ZWinRichDoc::Image(const string& sPath, int64_t nW, int64_t nH, int64_t nMaxW)
{
    const string sKey = sPath + "|" + std::to_string(nW) + "x" + std::to_string(nH) + "<" + std::to_string(nMaxW);
    auto found = mImageCache.find(sKey);
    if (found != mImageCache.end())
        return found->second;

    string sFull(sPath);
    if (sPath.find(':') == string::npos && !sPath.empty() && sPath[0] != '/' && sPath[0] != '\\')
        sFull = (string)gRegistry["apppath"] + "/" + sPath;

    // An SVG renders at the size it is asked for (square, body height x4 if none), recolored from the
    // palette when it carries a theme block, as ImageBox does for toolbar icons.
    string sExt = sFull.size() > 4 ? sFull.substr(sFull.size() - 4) : "";
    for (char& c : sExt)
        c = (char)tolower((uint8_t)c);
    // Requested sizes are relative to the text, so a page reads the same at any window size or
    // DPI: 16 is one line of body text.
    nW = nW * mnBodyH / 16;
    nH = nH * mnBodyH / 16;

    if (sExt == ".svg")
    {
        if (nW <= 0) nW = (nH > 0) ? nH : mnBodyH * 4;
        if (nH <= 0) nH = nW;
        if (nMaxW > 0 && nW > nMaxW)
        {
            nH = nH * nMaxW / nW;
            nW = nMaxW;
        }

        tZBufferPtr pSVG(new ZBuffer());
        pSVG->Init(nW, nH);
        string sSVG;
        bool bLoaded = false;
        if (ZEmbedded::Read(sFull, sSVG) && !sSVG.empty())
        {
            ZGUI::ThemeSVG(sSVG);
            bLoaded = pSVG->LoadFromSVGData(sSVG);
        }
        if (!bLoaded && !pSVG->LoadBuffer(sFull))
        {
            ZERROR("ZWinRichDoc: couldn't load image ", sFull);
            pSVG = nullptr;
        }
        mImageCache[sKey] = pSVG;
        return pSVG;
    }

    tZBufferPtr pSrc(new ZBuffer());
    if (!pSrc->LoadBuffer(sFull))
    {
        ZERROR("ZWinRichDoc: couldn't load image ", sFull);
        mImageCache[sKey] = nullptr;
        return nullptr;
    }

    const int64_t nSrcW = pSrc->GetArea().Width();
    const int64_t nSrcH = pSrc->GetArea().Height();
    if (nW <= 0 && nH <= 0)
    {
        nW = nSrcW;
        nH = nSrcH;
    }
    else if (nW <= 0)
        nW = nH * nSrcW / nSrcH;
    else if (nH <= 0)
        nH = nW * nSrcH / nSrcW;

    if (nMaxW > 0 && nW > nMaxW)
    {
        nH = nH * nMaxW / nW;
        nW = nMaxW;
    }

    tZBufferPtr pResult(pSrc);
    if (nW != nSrcW || nH != nSrcH)
    {
        if (nW <= nSrcW && nH <= nSrcH)
            pResult = pSrc->GetScaledDown(nW, nH);
        else
        {
            pResult.reset(new ZBuffer());
            pResult->Init(nW, nH);
            pResult->BltScaled(pSrc.get());
        }
    }

    mImageCache[sKey] = pResult;
    return pResult;
}

void ZWinRichDoc::MakeItems(const tSpans& spans, const ZGUI::Style& base, vector<Item>& items)
{
    bool bPendingSpace = false;
    for (const Span& span : spans)
    {
        ZGUI::Style style(SpanStyle(base, span));
        tZFontPtr pFont(style.Font());
        const int64_t nSpaceW = pFont->StringWidth(" ");

        if (span.nFlags & kImage)
        {
            Item it;
            it.run.kind = Run::kImage;
            it.run.pImage = Image(span.sImage, span.nW, span.nH, mnLaidOutWidth);
            it.run.sLink = span.sLink;
            if (it.run.pImage)
            {
                it.nW = it.run.pImage->GetArea().Width();
                it.nH = it.run.pImage->GetArea().Height();
            }
            it.bSpaceBefore = bPendingSpace;
            it.nSpaceW = nSpaceW;
            bPendingSpace = false;
            items.push_back(it);
        }
        else if (span.nFlags & kKey)
        {
            Item it;
            it.run.kind = Run::kKeyCap;
            it.run.sText = span.sText;
            it.run.style = style;
            it.run.sLink = span.sLink;
            it.nW = pFont->StringWidth(span.sText) + mnKeyPadH * 2;
            it.nTextH = pFont->Height();
            it.nH = it.nTextH + mnKeyPadV * 2;
            it.bSpaceBefore = bPendingSpace;
            it.nSpaceW = nSpaceW;
            bPendingSpace = false;
            items.push_back(it);
        }
        else
        {
            string sWord;
            auto EndWord = [&]()
            {
                if (sWord.empty())
                    return;
                Item it;
                it.run.kind = Run::kText;
                it.run.sText = sWord;
                it.run.style = style;
                it.run.sLink = span.sLink;
                it.nW = pFont->StringWidth(sWord);
                it.nTextH = pFont->Height();
                it.nH = it.nTextH;
                it.bSpaceBefore = bPendingSpace;
                it.nSpaceW = nSpaceW;
                bPendingSpace = false;
                items.push_back(it);
                sWord.clear();
            };

            for (char c : span.sText)
            {
                if (c == ' ' || c == '\t')
                {
                    EndWord();
                    bPendingSpace = true;
                }
                else
                    sWord += c;
            }
            EndWord();
        }
    }
}

int64_t ZWinRichDoc::NaturalWidth(const tSpans& spans, const ZGUI::Style& base)
{
    vector<Item> items;
    MakeItems(spans, base, items);
    int64_t w = 0;
    for (size_t i = 0; i < items.size(); i++)
        w += items[i].nW + ((i > 0 && items[i].bSpaceBefore) ? items[i].nSpaceW : 0);
    return w;
}

bool ZWinRichDoc::IsGallery(const tSpans& spans)
{
    bool bAnyImage = false;
    for (const Span& span : spans)
    {
        if (span.nFlags & kImage)
            bAnyImage = true;
        else if (!Trim(span.sText).empty())
            return false;
    }
    return bAnyImage;
}

void ZWinRichDoc::PushText(const string& sText, const ZGUI::Style& style, const ZRect& r, const string& sLink)
{
    Run run;
    run.kind = Run::kText;
    run.sText = sText;
    run.style = style;
    run.r = r;
    run.sLink = sLink;
    mRuns.push_back(run);
}

void ZWinRichDoc::LayoutInline(const tSpans& spans, const ZGUI::Style& base, int64_t nLeft, int64_t nRight, int64_t& y, int64_t* pFirstBandMid)
{
    vector<Item> items;
    MakeItems(spans, base, items);
    if (items.empty())
        return;

    vector<Item*> line;
    int64_t x = nLeft;
    bool bFirstLine = true;

    auto Flush = [&]()
    {
        if (line.empty())
            return;

        int64_t nBand = 0;
        int64_t nFull = 0;
        for (Item* it : line)
        {
            nBand = std::max(nBand, it->nTextH);
            nFull = std::max(nFull, it->nH);
        }
        // Every line reserves the keycap padding, so a line of keys and a line of words are the
        // same height and table columns of each line up.
        const int64_t nLineH = std::max(nFull, nBand + mnKeyPadV * 2);
        const int64_t nBandBottom = y + (nLineH + nBand) / 2;

        for (Item* it : line)
        {
            Run run(it->run);
            switch (run.kind)
            {
            case Run::kImage:
                run.r.top = y + (nLineH - it->nH) / 2;
                run.r.bottom = run.r.top + it->nH;
                break;
            case Run::kKeyCap:
                run.r.top = nBandBottom - it->nTextH - mnKeyPadV;
                run.r.bottom = nBandBottom + mnKeyPadV;
                break;
            default:
                run.r.top = nBandBottom - it->nTextH;
                run.r.bottom = nBandBottom;
                break;
            }
            if (run.kind != Run::kImage || run.pImage)
                mRuns.push_back(run);
        }

        if (bFirstLine && pFirstBandMid)
            *pFirstBandMid = nBandBottom - nBand / 2;

        y += nLineH + mnLeading;
        line.clear();
        x = nLeft;
        bFirstLine = false;
    };

    for (Item& it : items)
    {
        int64_t nSpace = (!line.empty() && it.bSpaceBefore) ? it.nSpaceW : 0;
        if (!line.empty() && x + nSpace + it.nW > nRight)
        {
            Flush();
            nSpace = 0;
        }
        it.run.r.left = x + nSpace;
        it.run.r.right = it.run.r.left + it.nW;
        x = it.run.r.right;
        line.push_back(&it);
    }
    Flush();
    y -= mnLeading;
}

void ZWinRichDoc::LayoutGallery(const tSpans& spans, int64_t nLeft, int64_t nRight, int64_t& y)
{
    // A grid of cells, left aligned in equal columns: the picture on the left, its caption in bold
    // beside it and the description under that. A linked cell is one target, lit as a whole on hover.
    ZGUI::Style title(mLooks.body);
    title.fp.nWeight = 700;
    ZGUI::Style desc(mLooks.body);
    desc.look.SetCol(mLooks.nSubtle);

    const int64_t nPad = mnBodyH / 2;
    const int64_t nGap = mnBodyH / 2;
    const int64_t nAvail = nRight - nLeft;

    struct Cell { tZBufferPtr pImage; const Span* pSpan; };
    vector<Cell> cells;
    int64_t nIconW = 0;
    bool bAnyText = false;
    for (const Span& span : spans)
    {
        if (!(span.nFlags & kImage))
            continue;
        Cell c;
        c.pSpan = &span;
        c.pImage = Image(span.sImage, span.nW, span.nH, nAvail - nPad * 2);
        if (c.pImage)
            nIconW = std::max(nIconW, c.pImage->GetArea().Width());
        bAnyText |= !span.sText.empty() || !span.sDesc.empty();
        cells.push_back(c);
    }
    if (cells.empty())
        return;

    // Columns: as many as leave each cell room for its icon and about ten words of text, at most
    // three. Pictures with no words take only their own width.
    const int64_t nMinCell = bAnyText ? nIconW + nPad * 3 + mnBodyH * 10 : nIconW + nPad * 2;
    const int64_t nCols = std::clamp<int64_t>((nAvail + nGap) / (nMinCell + nGap), 1, bAnyText ? 3 : 8);
    const int64_t nCellW = bAnyText ? (nAvail - nGap * (nCols - 1)) / nCols : nMinCell;

    for (size_t nRowStart = 0; nRowStart < cells.size(); nRowStart += (size_t)nCols)
    {
        const size_t nRowEnd = std::min(cells.size(), nRowStart + (size_t)nCols);
        vector<size_t> tileRuns;
        int64_t nRowBottom = y;

        for (size_t i = nRowStart; i < nRowEnd; i++)
        {
            const Cell& c = cells[i];
            const int64_t x = nLeft + (int64_t)(i - nRowStart) * (nCellW + nGap);

            Run tile;
            tile.kind = Run::kTile;
            tile.r.Set(x, y, x + nCellW, y);       // bottom set once the row's height is known
            tile.sLink = c.pSpan->sLink;
            tileRuns.push_back(mRuns.size());
            mRuns.push_back(tile);

            int64_t nIconH = 0;
            if (c.pImage)
            {
                Run img;
                img.kind = Run::kImage;
                img.pImage = c.pImage;
                img.sLink = c.pSpan->sLink;
                nIconH = c.pImage->GetArea().Height();
                img.r.Set(x + nPad, y + nPad, x + nPad + c.pImage->GetArea().Width(), y + nPad + nIconH);
                mRuns.push_back(img);
            }

            // The words are laid out from the top, then moved down to sit centered on the icon.
            const int64_t nTextLeft = x + nPad * 2 + nIconW;
            const size_t nFirstText = mRuns.size();
            int64_t yText = y + nPad;
            if (!c.pSpan->sText.empty())
            {
                Span s;
                s.sText = c.pSpan->sText;
                s.sLink = c.pSpan->sLink;
                LayoutInline({ s }, title, nTextLeft, x + nCellW - nPad, yText);
            }
            if (!c.pSpan->sDesc.empty())
            {
                if (yText > y + nPad)
                    yText += mnLeading;
                LayoutInline(ParseInline(c.pSpan->sDesc), desc, nTextLeft, x + nCellW - nPad, yText);
            }
            const int64_t nTextH = yText - (y + nPad);
            const int64_t nShift = std::max<int64_t>(0, (nIconH - nTextH) / 2);
            for (size_t n = nFirstText; n < mRuns.size(); n++)
                mRuns[n].r.Offset(0, nShift);

            nRowBottom = std::max(nRowBottom, y + nPad + std::max(nIconH, nTextH) + nPad);
        }

        for (size_t n : tileRuns)
            mRuns[n].r.bottom = nRowBottom;

        y = nRowBottom + nGap;
    }
    y -= nGap;
}

int64_t ZWinRichDoc::LayoutAt(int64_t nWidth)
{
    mRuns.clear();
    mnLaidOutWidth = nWidth;

    auto page = mPages.find(msPage);
    if (page == mPages.end() || nWidth <= 0)
        return 0;
    const vector<Block>& blocks = page->second;

    // Tables with the same number of columns share column widths, so a run of them reads as one.
    map<size_t, vector<int64_t>> tableCols;
    map<size_t, vector<int64_t>> tableMins;     // the widest keycap in each, which can't wrap
    for (const Block& b : blocks)
    {
        if (b.kind != kTable)
            continue;
        for (size_t r = 0; r < b.rows.size(); r++)
        {
            ZGUI::Style style(mLooks.body);
            if (r == 0 && b.bHeaderRow)
                style.fp.nWeight = 700;
            vector<int64_t>& cols = tableCols[b.rows[r].size()];
            cols.resize(b.rows[r].size());
            vector<int64_t>& mins = tableMins[b.rows[r].size()];
            mins.resize(b.rows[r].size());
            for (size_t c = 0; c < b.rows[r].size(); c++)
            {
                cols[c] = std::max(cols[c], NaturalWidth(b.rows[r][c], style));
                for (const Span& s : b.rows[r][c])
                {
                    if (s.nFlags & kKey)
                        mins[c] = std::max(mins[c], NaturalWidth({ s }, style));
                }
            }
        }
    }

    const int64_t nLeft = 0;
    const int64_t nRight = nWidth;
    int64_t y = 0;

    for (size_t i = 0; i < blocks.size(); i++)
    {
        const Block& b = blocks[i];
        const bool bListItem = (b.kind == kBullet || b.kind == kNumbered);

        switch (b.kind)
        {
        case kHeading:
        {
            const ZGUI::Style& style = (b.nLevel == 1) ? mLooks.h1 : (b.nLevel == 2) ? mLooks.h2 : mLooks.h3;
            if (i > 0)
                y += (b.nLevel == 1) ? mnBodyH * 12 / 10 : (b.nLevel == 2) ? mnBodyH * 9 / 10 : mnBodyH * 6 / 10;
            LayoutInline(b.spans, style, nLeft, nRight, y);
            y += mnBodyH * 3 / 10;
            continue;       // a heading's own gap below replaces the paragraph gap
        }

        case kPara:
            if (IsGallery(b.spans))
                LayoutGallery(b.spans, nLeft, nRight, y);
            else
                LayoutInline(b.spans, mLooks.body, nLeft, nRight, y);
            break;

        case kBullet:
        case kNumbered:
        {
            int64_t nMid = y + mnBodyH / 2;
            LayoutInline(b.spans, mLooks.body, nLeft + mnIndent, nRight, y, &nMid);
            if (b.kind == kBullet)
            {
                const int64_t nR = std::max<int64_t>(2, mnBodyH * 14 / 100);
                const int64_t cx = nLeft + mnIndent * 45 / 100;
                Run dot;
                dot.kind = Run::kDot;
                dot.r.Set(cx - nR, nMid - nR, cx + nR, nMid + nR);
                dot.nCol = mLooks.nLink;
                mRuns.push_back(dot);
            }
            else
            {
                ZGUI::Style num(mLooks.body);
                num.fp.nWeight = 700;
                num.look.SetCol(mLooks.nLink);
                const string sNum = std::to_string(b.nLevel) + ".";
                const int64_t nNumW = num.Font()->StringWidth(sNum);
                const int64_t nH = num.Font()->Height();
                const int64_t nNumRight = nLeft + mnIndent - mnBodyH / 3;
                PushText(sNum, num, ZRect(nNumRight - nNumW, nMid - nH / 2, nNumRight, nMid - nH / 2 + nH));
            }
            break;
        }

        case kQuote:
        {
            const int64_t nPad = mnBodyH / 2;
            const int64_t nBar = std::max<int64_t>(3, mnBodyH / 6);
            const size_t nFillIndex = mRuns.size();
            const int64_t nTop = y;
            y += nPad;
            LayoutInline(b.spans, mLooks.body, nLeft + nBar + nPad * 2, nRight - nPad * 2, y);
            y += nPad;

            Run fill;
            fill.kind = Run::kFill;
            fill.r.Set(nLeft, nTop, nRight, y);
            fill.nCol = mLooks.nQuoteFill;
            Run bar(fill);
            bar.r.right = nLeft + nBar;
            bar.nCol = mLooks.nQuoteBar;
            mRuns.insert(mRuns.begin() + nFillIndex, { fill, bar });   // under the text
            break;
        }

        case kRule:
        {
            y += mnParaGap / 2;
            Run rule;
            rule.kind = Run::kFill;
            rule.r.Set(nLeft, y, nRight, y + 1);
            rule.nCol = WithAlpha(mLooks.nSubtle, 0x60);
            mRuns.push_back(rule);
            y += 1 + mnParaGap / 2;
            break;
        }

        case kTable:
        {
            if (b.rows.empty())
                break;
            vector<int64_t> cols = tableCols[b.rows[0].size()];
            const vector<int64_t>& mins = tableMins[b.rows[0].size()];
            const int64_t nColGap = mnBodyH;
            const int64_t nAvail = nRight - nLeft;
            int64_t nTotal = nColGap * (int64_t)(cols.size() - 1);
            for (int64_t w : cols)
                nTotal += w;

            // Too wide: the widest columns give way first. Every column is capped at the same width, the
            // cap chosen so the whole fits: narrow columns keep their natural width and the wide ones share
            // what is left and wrap. No column goes below its widest keycap, which would be drawn over the
            // next one.
            if (nTotal > nAvail && !cols.empty())
            {
                const int64_t nSpace = nAvail - nColGap * (int64_t)(cols.size() - 1);
                int64_t nLo = 1, nHi = *std::max_element(cols.begin(), cols.end());
                while (nLo < nHi)
                {
                    const int64_t nCap = (nLo + nHi + 1) / 2;
                    int64_t nSum = 0;
                    for (size_t c = 0; c < cols.size(); c++)
                        nSum += std::min(cols[c], std::max(nCap, mins[c]));
                    if (nSum <= nSpace)
                        nLo = nCap;
                    else
                        nHi = nCap - 1;
                }
                for (size_t c = 0; c < cols.size(); c++)
                    cols[c] = std::min(cols[c], std::max(nLo, mins[c]));
            }

            for (size_t r = 0; r < b.rows.size(); r++)
            {
                ZGUI::Style style(mLooks.body);
                if (r == 0 && b.bHeaderRow)
                    style.fp.nWeight = 700;

                int64_t x = nLeft;
                int64_t nRowBottom = y;
                for (size_t c = 0; c < b.rows[r].size() && c < cols.size(); c++)
                {
                    int64_t yy = y;
                    LayoutInline(b.rows[r][c], style, x, x + cols[c], yy);
                    nRowBottom = std::max(nRowBottom, yy);
                    x += cols[c] + nColGap;
                }
                y = nRowBottom + mnLeading * 2;
            }
            y -= mnLeading * 2;
            break;
        }
        }

        const bool bNextListItem = (i + 1 < blocks.size()) && (blocks[i + 1].kind == kBullet || blocks[i + 1].kind == kNumbered);
        y += (bListItem && bNextListItem) ? mnBodyH * 3 / 10 : mnParaGap;
    }

    return y;
}

void ZWinRichDoc::Layout()
{
    std::lock_guard<std::recursive_mutex> lk(mMutex);

    const int64_t nViewH = mAreaLocal.Height() - mnInset * 2;
    const int64_t nFullW = mAreaLocal.Width() - mnInset * 2;
    if (nViewH <= 0 || nFullW <= 0)
        return;

    // Laid out at full width first; only if that overflows is it laid out again, narrower, beside a
    // scrollbar. Either way the wrap is done at the width it is drawn at.
    mnContentHeight = LayoutAt(nFullW);
    const bool bScroll = mnContentHeight > nViewH;
    if (bScroll)
        mnContentHeight = LayoutAt(nFullW - mnSliderWidth);
    mbLayoutInvalid = false;
    mbPageInvalid = true;

    if (bScroll)
    {
        if (!mpSlider)
        {
            // Given its area before it is added: ChildAdd shows it, and a window may not be shown empty.
            mpSlider = new ZWinSlider(&mnScroll);
            mpSlider->mBehavior = ZWinSlider::kInvalidateOnMove;
            mpSlider->SetArea(ZRect(mAreaLocal.right - mnSliderWidth, mnInset, mAreaLocal.right, mAreaLocal.bottom - mnInset));
            mpSlider->Init();
            ChildAdd(mpSlider);
        }
        mpSlider->SetArea(ZRect(mAreaLocal.right - mnSliderWidth, mnInset, mAreaLocal.right, mAreaLocal.bottom - mnInset));
        mpSlider->SetSliderRange(0, mnContentHeight - nViewH, 1, (double)nViewH / (double)mnContentHeight);
        mpSlider->SetSliderValue(mnScroll);
        mpSlider->Invalidate();
    }
    else
    {
        mnScroll = 0;
        if (mpSlider)
        {
            ChildDelete(mpSlider);
            mpSlider = nullptr;
        }
    }
}


// Paint and input

// Draws every run that reaches rClip, offset by (ox, oy), into pDst.
void ZWinRichDoc::DrawRuns(ZBuffer* pDst, const ZRect& rClipIn, int64_t ox, int64_t oy)
{
    ZRect rClip(rClipIn);
    for (Run& run : mRuns)
    {
        ZRect r(run.r);
        r.Offset(ox, oy);
        if (r.bottom < rClip.top || r.top > rClip.bottom)
            continue;

        const bool bHover = !run.sLink.empty() && run.sLink == msHoverLink;

        switch (run.kind)
        {
        case Run::kText:
        {
            tZFontPtr pFont(run.style.Font());
            // Drawn from its left edge with room to spare: the run was measured with the same font,
            // and a pixel of disagreement must not cost the last letter.
            ZRect rDraw(r.left, r.top, r.right + r.Height(), r.bottom);
            pFont->DrawText(pDst, run.sText, rDraw, &run.style.look, &rClip);
            if (bHover)
            {
                ZRect rUnder(r.left, r.bottom - 1, r.right, r.bottom);
                rUnder.Intersect(&rClip);
                pDst->FillAlpha(run.style.look.colTop, &rUnder);
            }
            break;
        }

        case Run::kKeyCap:
        {
            const int64_t nRadius = r.Height() / 4;
            pDst->DrawRoundedOutline(r, bHover ? mLooks.nLink : mLooks.nKeyEdge, mLooks.nKeyFill, nRadius);
            tZFontPtr pFont(run.style.Font());
            ZRect rText(pFont->Arrange(r, run.sText, ZGUI::C));
            rText.right += rText.Height();
            pFont->DrawText(pDst, run.sText, rText, &run.style.look, &rClip);
            break;
        }

        case Run::kImage:
            if (run.pImage)
                pDst->Blt(run.pImage.get(), run.pImage->GetArea(), r, &rClip);
            break;

        case Run::kDot:
            pDst->FillRounded(r, run.nCol, r.Width() / 2);
            break;

        case Run::kFill:
            if (r.Height() < 4)
            {
                r.Intersect(&rClip);
                pDst->FillAlpha(run.nCol, &r);
            }
            else
                pDst->FillRounded(r, run.nCol, std::min<int64_t>(ZGUI::CornerRadius(), r.Height() / 2));
            break;

        case Run::kTile:
            if (bHover)
                pDst->FillRounded(r, mLooks.nTileHover, ZGUI::CardRadius());
            break;
        }
    }
}

// The page is as wide as the view (insets included, scrollbar not) and as tall as the content;
// runs sit in it at (mnInset, 0) from their document position.
void ZWinRichDoc::RenderPage()
{
    const int64_t nW = mAreaLocal.Width() - (mpSlider ? mnSliderWidth : 0);
    const int64_t nH = std::max<int64_t>(1, mnContentHeight);
    mDirtyLinks.clear();
    mbPageInvalid = false;
    // Long lists can be much taller than the screen. Bound the cached page to 64 MB
    // and draw the visible runs directly if it does not fit.
    if (nW <= 0 || nH > (16LL * 1024 * 1024) / nW)
    {
        mpPage.reset();
        return;
    }

    if (!mpPage)
        mpPage.reset(new ZBuffer());
    if ((mpPage->GetArea().Width() != nW || mpPage->GetArea().Height() != nH) && !mpPage->Init(nW, nH))
    {
        mpPage.reset();
        return;
    }
    mpPage->Fill(mLooks.nBackground);
    DrawRuns(mpPage.get(), mpPage->GetArea(), mnInset, 0);
}

// Redrawn through a scratch buffer the size of the link's area: shapes are clipped only to the
// surface they are drawn into, and one straddling the edge must not be blended over itself.
void ZWinRichDoc::RenderLink(const string& sLink)
{
    if (sLink.empty() || !mpPage)
        return;

    ZRect rArea;
    bool bAny = false;
    for (const Run& run : mRuns)
    {
        if (run.sLink != sLink)
            continue;
        ZRect r(run.r);
        r.Offset(mnInset, 0);
        r.right += r.Height();      // text is drawn with slack on the right
        if (bAny)
            rArea = rArea.UnionRect(r);
        else
            rArea = r;
        bAny = true;
    }
    if (!bAny)
        return;
    ZRect rPage(mpPage->GetArea());
    rArea.Intersect(&rPage);
    if (rArea.Width() <= 0 || rArea.Height() <= 0)
        return;

    ZBuffer scratch;
    scratch.Init(rArea.Width(), rArea.Height());
    scratch.Fill(mLooks.nBackground);
    DrawRuns(&scratch, scratch.GetArea(), mnInset - rArea.left, -rArea.top);
    mpPage->Blt(&scratch, scratch.GetArea(), rArea);
}

ZRect ZWinRichDoc::PageArea() const
{
    const int64_t nViewH = mAreaLocal.Height() - mnInset * 2;
    return ZRect(0, mnScroll, mpPage ? mpPage->GetArea().Width() : 0, mnScroll + nViewH);
}

bool ZWinRichDoc::Paint()
{
    if (!PrePaintCheck())
        return false;

    // In this order, and laid out before the surface is locked: Layout() sizes the scrollbar, which holds
    // its own surface while it waits for this one.
    std::lock_guard<std::recursive_mutex> lk(mMutex);
    if (mbLayoutInvalid)
        Layout();

    const std::lock_guard<std::recursive_mutex> surfaceLock(mpSurface.get()->GetMutex());
    if (mbPageInvalid)
        RenderPage();
    for (const string& sLink : mDirtyLinks)
        RenderLink(sLink);
    mDirtyLinks.clear();

    if (mLooks.nBackground)
        mpSurface->Fill(mLooks.nBackground);

    if (mpPage)
    {
        ZRect rSrc(PageArea());
        rSrc.Intersect(mpPage->GetArea());
        if (rSrc.Width() > 0 && rSrc.Height() > 0)
        {
            ZRect rDst(0, mnInset + (rSrc.top - mnScroll), rSrc.Width(), mnInset + (rSrc.top - mnScroll) + rSrc.Height());
            ZRect rClip(0, mnInset, mAreaLocal.right, mAreaLocal.bottom - mnInset);
            mpSurface->Blt(mpPage.get(), rSrc, rDst, &rClip, mLooks.nBackground ? ZBuffer::kAlphaDest : ZBuffer::kAlphaSource);
        }
    }
    else
    {
        ZRect clip(mnInset, mnInset, mAreaLocal.right - mnInset - (mpSlider ? mnSliderWidth : 0), mAreaLocal.bottom - mnInset);
        DrawRuns(mpSurface.get(), clip, mnInset, mnInset - mnScroll);
    }

    return ZWin::Paint();
}

const ZWinRichDoc::Run* ZWinRichDoc::LinkAt(int64_t x, int64_t y)
{
    if (y < mnInset || y > mAreaLocal.bottom - mnInset)
        return nullptr;

    const int64_t dx = x - mnInset;
    const int64_t dy = y - mnInset + mnScroll;
    for (const Run& run : mRuns)
    {
        if (!run.sLink.empty() && run.r.PtInRect(dx, dy))
            return &run;
    }
    return nullptr;
}

void ZWinRichDoc::FollowLink(const string& sLink)
{
    if (!sLink.empty() && sLink[0] == '#')
        ShowPage(sLink.substr(1));
    else
        gMessageSystem.Post(sLink);
}

bool ZWinRichDoc::OnMouseDownL(int64_t x, int64_t y)
{
    string sLink;
    {
        std::lock_guard<std::recursive_mutex> lk(mMutex);
        const Run* pRun = LinkAt(x, y);
        if (pRun)
            sLink = pRun->sLink;
    }
    if (!sLink.empty())
    {
        FollowLink(sLink);
        return true;
    }
    return ZWin::OnMouseDownL(x, y);
}

bool ZWinRichDoc::OnMouseMove(int64_t x, int64_t y)
{
    std::lock_guard<std::recursive_mutex> lk(mMutex);
    const Run* pRun = LinkAt(x, y);
    const string sLink = pRun ? pRun->sLink : "";
    if (sLink != msHoverLink)
    {
        mDirtyLinks.push_back(msHoverLink);
        mDirtyLinks.push_back(sLink);
        msHoverLink = sLink;
        Invalidate();
    }
    return ZWin::OnMouseMove(x, y);
}

bool ZWinRichDoc::OnMouseOut()
{
    {
        std::lock_guard<std::recursive_mutex> lk(mMutex);
        if (!msHoverLink.empty())
        {
            mDirtyLinks.push_back(msHoverLink);
            msHoverLink.clear();
            Invalidate();
        }
    }
    return ZWin::OnMouseOut();
}

bool ZWinRichDoc::OnMouseWheel(int64_t /*x*/, int64_t /*y*/, int64_t nDelta)
{
    if (mpSlider)
    {
        // A notch (120) scrolls three lines.
        mpSlider->SetSliderValue(mnScroll + nDelta * mnBodyH * 3 / 120);
        Invalidate();
    }
    return true;
}
