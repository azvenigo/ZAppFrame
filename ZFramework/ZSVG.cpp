#include "ZSVG.h"
#include <algorithm>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace
{
    const int64_t kMaxDepth = 256;
    const double  kMaxElements = 1000000;

    struct Element
    {
        int64_t nDepth = 0;
        size_t  nEnd = 0;           // one past its last descendant
        bool    bUse = false;
        std::vector<std::string_view> refs;     // ids it points at
    };

    struct Extent
    {
        double  fElements = 0;      // with everything referred to counted each time
        int64_t nDepth = 0;
        bool    bBusy = false;      // being measured: a reference back to it is a loop, which lunasvg skips
    };

    class Drawing
    {
    public:
        bool IsReasonable(std::string_view sText)
        {
            if (!Parse(sText))
                return false;

            Extent whole;
            return Measure(0, mElements.size(), 0, whole);
        }

    private:
        static bool IsSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

        bool Parse(std::string_view sText)
        {
            std::vector<size_t> open;
            const auto SkipPast = [&](size_t n, std::string_view sEnd)
            {
                n = sText.find(sEnd, n);
                return n == std::string_view::npos ? sText.size() : n + sEnd.size();
            };

            for (size_t n = sText.find('<'); n < sText.size(); n = sText.find('<', n))
            {
                const std::string_view sRest = sText.substr(n);
                if (sRest.starts_with("<!--"))
                    n = SkipPast(n + 4, "-->");
                else if (sRest.starts_with("<![CDATA["))
                    n = SkipPast(n, "]]>");
                else if (sRest.starts_with("<?"))
                    n = SkipPast(n, "?>");
                else if (sRest.starts_with("<!"))
                    n = SkipPast(n, ">");
                else if (sRest.starts_with("</"))
                {
                    if (!open.empty())
                    {
                        mElements[open.back()].nEnd = mElements.size();
                        open.pop_back();
                    }
                    n = SkipPast(n, ">");
                }
                else
                {
                    const size_t nElement = mElements.size();
                    mElements.emplace_back();
                    mElements.back().nDepth = (int64_t)open.size();
                    mElements.back().nEnd = nElement + 1;
                    mElements.back().bUse = sRest.size() > 4 && sRest.starts_with("<use") && (IsSpace(sRest[4]) || sRest[4] == '/' || sRest[4] == '>');

                    if (!ParseTag(sText, n, nElement))
                    {
                        open.push_back(nElement);
                        if ((int64_t)open.size() > kMaxDepth)
                            return false;
                    }
                }
            }

            for (size_t nElement : open)
                mElements[nElement].nEnd = mElements.size();
            return true;
        }

        // From the '<' at n to past the '>'. True if the tag closes itself.
        bool ParseTag(std::string_view sText, size_t& n, size_t nElement)
        {
            size_t nNameStart = ++n;
            for (; n < sText.size() && sText[n] != '>'; n++)
            {
                const char c = sText[n];
                if (IsSpace(c))
                {
                    // "id = " is one name; a new word starts another
                    if (n + 1 < sText.size() && !IsSpace(sText[n + 1]) && sText[n + 1] != '=' && sText[n + 1] != '"' && sText[n + 1] != '\'')
                        nNameStart = n + 1;
                }
                else if (c == '"' || c == '\'')
                {
                    const size_t nClose = sText.find(c, n + 1);
                    if (nClose == std::string_view::npos)
                    {
                        n = sText.size();
                        return false;
                    }
                    std::string_view sName = sText.substr(nNameStart, n - nNameStart);
                    sName = sName.substr(0, sName.find_first_of(" \t\r\n="));
                    AddAttribute(sName, sText.substr(n + 1, nClose - n - 1), nElement);
                    n = nClose;
                    nNameStart = n + 1;
                }
            }

            const bool bClosed = n < sText.size() && sText[n - 1] == '/';
            n = std::min(n + 1, sText.size());
            return bClosed;
        }

        void AddAttribute(std::string_view sName, std::string_view sValue, size_t nElement)
        {
            if (sName == "id")
            {
                mIds.emplace(sValue, nElement);
                return;
            }

            if (sName.ends_with("href"))
            {
                while (!sValue.empty() && IsSpace(sValue.front()))
                    sValue.remove_prefix(1);
                if (sValue.starts_with('#'))
                    mElements[nElement].refs.push_back(sValue.substr(1));
                return;
            }

            for (size_t n = sValue.find("url("); n != std::string_view::npos; n = sValue.find("url(", n))
            {
                n += 4;
                while (n < sValue.size() && (IsSpace(sValue[n]) || sValue[n] == '\'' || sValue[n] == '"'))
                    n++;
                if (n < sValue.size() && sValue[n] == '#')
                    mElements[nElement].refs.push_back(sValue.substr(n + 1, sValue.find_first_of(")'\" ", n) - n - 1));
            }
        }

        // The elements from nFrom up to nTo, and what they refer to. nLevel is how deep this call is.
        bool Measure(size_t nFrom, size_t nTo, int64_t nLevel, Extent& extent)
        {
            if (nLevel > kMaxDepth)
                return false;

            for (size_t i = nFrom; i < nTo; i++)
            {
                const Element& element = mElements[i];
                const int64_t nDepth = element.nDepth - mElements[nFrom].nDepth + 1;
                extent.fElements += 1;
                extent.nDepth = std::max(extent.nDepth, nDepth);

                for (std::string_view sRef : element.refs)
                {
                    const auto id = mIds.find(sRef);
                    if (id == mIds.end())
                        continue;

                    const auto [it, bNew] = mMeasured.try_emplace(id->second);
                    Extent& target = it->second;        // stays put when the map grows
                    if (bNew)
                    {
                        target.bBusy = true;
                        if (!Measure(id->second, mElements[id->second].nEnd, nLevel + 1, target))
                            return false;
                        target.bBusy = false;
                    }
                    if (target.bBusy)
                        continue;

                    // lunasvg fills in a <use> where it stands and again in each copy of it.
                    extent.fElements += target.fElements * (element.bUse ? 2 : 1);
                    extent.nDepth = std::max(extent.nDepth, nDepth + target.nDepth);
                }

                if (extent.fElements > kMaxElements || extent.nDepth > kMaxDepth)
                    return false;
            }
            return true;
        }

        std::vector<Element>                            mElements;
        std::unordered_map<std::string_view, size_t>    mIds;
        std::unordered_map<size_t, Extent>              mMeasured;
    };
}

bool ZSVG::IsReasonable(const char* pData, size_t nSize)
{
    return Drawing().IsReasonable(std::string_view(pData, nSize));
}
