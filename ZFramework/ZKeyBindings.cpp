#include "ZKeyBindings.h"
#include "ZTypes.h"
#include "ZInput.h"
#include <algorithm>

using namespace std;

ZKeyBindings gKeyBindings;

namespace
{
    struct KeyName
    {
        uint32_t    nVK;
        const char* pName;
    };

    // Letters, digits and the function keys are worked out. The rest of the marks are where a US keyboard has them.
    const KeyName kKeyNames[] =
    {
        { VK_LEFT, "LEFT" }, { VK_RIGHT, "RIGHT" }, { VK_UP, "UP" }, { VK_DOWN, "DOWN" },
        { VK_PRIOR, "PAGE UP" }, { VK_NEXT, "PAGE DOWN" }, { VK_HOME, "HOME" }, { VK_END, "END" },
        { VK_INSERT, "INS" }, { VK_DELETE, "DEL" }, { VK_BACK, "BACKSPACE" }, { VK_TAB, "TAB" },
        { VK_SPACE, "SPACE" }, { VK_RETURN, "ENTER" }, { VK_ESCAPE, "ESC" }, { VK_PAUSE, "PAUSE" },
        { VK_MULTIPLY, "NUM *" }, { VK_ADD, "NUM +" }, { VK_SUBTRACT, "NUM -" }, { VK_DECIMAL, "NUM ." }, { VK_DIVIDE, "NUM /" },
        { VK_OEM_1, ";" }, { VK_OEM_PLUS, "=" }, { VK_OEM_COMMA, "," }, { VK_OEM_MINUS, "-" }, { VK_OEM_PERIOD, "." }, { VK_OEM_2, "/" },
        { VK_OEM_3, "`" }, { VK_OEM_4, "[" }, { VK_OEM_5, "\\" }, { VK_OEM_6, "]" }, { VK_OEM_7, "'" }, { VK_OEM_102, "<" },
    };

    const struct { uint32_t nMod; const char* pText; const char* pDisplay; } kModNames[] =
    {
#ifdef __APPLE__
        { ZKeyChord::kCtrl, "CTRL+", "CMD+" }, { ZKeyChord::kShift, "SHIFT+", "SHIFT+" }, { ZKeyChord::kAlt, "ALT+", "OPTION+" },
#else
        { ZKeyChord::kCtrl, "CTRL+", "CTRL+" }, { ZKeyChord::kShift, "SHIFT+", "SHIFT+" }, { ZKeyChord::kAlt, "ALT+", "ALT+" },
#endif
    };

    string NameOf(uint32_t nVK)
    {
        if ((nVK >= 'A' && nVK <= 'Z') || (nVK >= '0' && nVK <= '9'))
            return string(1, (char)nVK);
        if (nVK >= VK_F1 && nVK <= VK_F24)
            return "F" + to_string(nVK - VK_F1 + 1);
        if (nVK >= VK_NUMPAD0 && nVK <= VK_NUMPAD9)
            return "NUM " + to_string(nVK - VK_NUMPAD0);
        for (const KeyName& key : kKeyNames)
        {
            if (key.nVK == nVK)
                return key.pName;
        }
        return string();
    }

    bool OnlyMoves(uint32_t nVK)
    {
        return nVK >= VK_PRIOR && nVK <= VK_DOWN;      // PAGE UP, PAGE DOWN, END, HOME and the arrows
    }

    bool Contains(const vector<ZKeyChord>& chords, const ZKeyChord& chord)
    {
        return find(chords.begin(), chords.end(), chord) != chords.end();
    }
}

ZKeyChord ZKeyChord::Pressed(uint32_t nVK)
{
    return { nVK, (gInput.IsKeyDown(VK_CONTROL) ? kCtrl : 0u) | (gInput.IsKeyDown(VK_SHIFT) ? kShift : 0u) | (gInput.IsKeyDown(VK_MENU) ? kAlt : 0u) };
}

bool ZKeyChord::Parse(const string& sText, ZKeyChord& chord)
{
    ZKeyChord parsed;
    string s(sText);
    for (const auto& mod : kModNames)
    {
        if (s.starts_with(mod.pText))
        {
            parsed.nMods |= mod.nMod;
            s.erase(0, string(mod.pText).length());
        }
    }
    for (uint32_t nVK = 1; nVK < 256 && !s.empty(); nVK++)
    {
        if (NameOf(nVK) == s)
        {
            parsed.nVK = nVK;
            chord = parsed;
            return true;
        }
    }
    return false;
}

string ZKeyChord::Text() const
{
    const string sKey(NameOf(nVK));
    if (sKey.empty())
        return sKey;
    string s;
    for (const auto& mod : kModNames)
    {
        if (nMods & mod.nMod)
            s += mod.pText;
    }
    return s + sKey;
}

string ZKeyChord::KeyText() const
{
#ifdef __APPLE__
    if (nVK == VK_DELETE || nVK == VK_BACK)
        return "DELETE";
    if (nVK == VK_RETURN)
        return "RETURN";
#endif
    return NameOf(nVK);
}

string ZKeyChord::DisplayText() const
{
    const string sKey(KeyText());
    if (sKey.empty())
        return sKey;
    string s;
    for (const auto& mod : kModNames)
    {
        if (nMods & mod.nMod)
            s += mod.pDisplay;
    }
    return s + sKey;
}

string ZKeyChord::MenuText() const
{
    // Each word with one capital. The letters and F1 to F24 are one letter and digits, and stay.
    string s(DisplayText());
    bool bInWord = false;
    for (char& c : s)
    {
        const bool bLetter = c >= 'A' && c <= 'Z';
        if (bLetter && bInWord)
            c += 'a' - 'A';
        bInWord = bLetter;
    }
    return s;
}


void ZKeyBindings::SetActions(vector<Action> actions)
{
    const lock_guard<mutex> lock(mMutex);
    mEntries.clear();
    for (Action& action : actions)
    {
        Entry entry;
        entry.action = std::move(action);
        mEntries.push_back(std::move(entry));
    }
    Update();
}

const ZKeyBindings::Entry* ZKeyBindings::Get(int32_t nID) const
{
    for (const Entry& entry : mEntries)
    {
        if (entry.action.nID == nID)
            return &entry;
    }
    return nullptr;
}

ZKeyBindings::Entry* ZKeyBindings::Get(int32_t nID)
{
    return const_cast<Entry*>(static_cast<const ZKeyBindings*>(this)->Get(nID));
}

int32_t ZKeyBindings::Exact(const ZKeyChord& chord, int32_t nContext) const
{
    for (const Entry& entry : mEntries)
    {
        if (entry.action.nContext == nContext && Contains(entry.chords, chord))
            return entry.action.nID;
    }
    return kNone;
}

int32_t ZKeyBindings::Find(const ZKeyChord& chord, int32_t nContext) const
{
    const lock_guard<mutex> lock(mMutex);
    const int32_t nID = Exact(chord, nContext);
    if (nID != kNone || chord.nMods == 0)
        return nID;
    if (chord.nMods == ZKeyChord::kShift || OnlyMoves(chord.nVK))
        return Exact({ chord.nVK, 0 }, nContext);
    return kNone;
}

int32_t ZKeyBindings::UsedBy(const ZKeyChord& chord, int32_t nContext) const
{
    const lock_guard<mutex> lock(mMutex);
    return Exact(chord, nContext);
}

vector<ZKeyChord> ZKeyBindings::Chords(int32_t nID) const
{
    const lock_guard<mutex> lock(mMutex);
    const Entry* pEntry = Get(nID);
    return pEntry ? pEntry->chords : vector<ZKeyChord>();
}

string ZKeyBindings::Name(int32_t nID) const
{
    const lock_guard<mutex> lock(mMutex);
    const Entry* pEntry = Get(nID);
    return pEntry ? pEntry->action.sName : string();
}

string ZKeyBindings::MenuText(int32_t nID) const
{
    const lock_guard<mutex> lock(mMutex);
    const Entry* pEntry = Get(nID);
    return pEntry && !pEntry->chords.empty() ? pEntry->chords.front().MenuText() : string();
}

bool ZKeyBindings::Changed(int32_t nID) const
{
    const lock_guard<mutex> lock(mMutex);
    const Entry* pEntry = Get(nID);
    return pEntry && pEntry->chords != pEntry->action.defaults;
}

bool ZKeyBindings::AnyChanged() const
{
    const lock_guard<mutex> lock(mMutex);
    return any_of(mEntries.begin(), mEntries.end(), [](const Entry& entry) { return entry.chords != entry.action.defaults; });
}

// What is in force: an action's own keys, less those given to another.
void ZKeyBindings::Update()
{
    for (Entry& entry : mEntries)
    {
        if (entry.bCustom && entry.custom == entry.action.defaults)
        {
            entry.bCustom = false;
            entry.custom.clear();
        }
    }
    for (Entry& entry : mEntries)
    {
        entry.chords = entry.bCustom ? entry.custom : entry.action.defaults;
        if (entry.bCustom)
            continue;
        erase_if(entry.chords, [&](const ZKeyChord& chord)
        {
            return any_of(mEntries.begin(), mEntries.end(), [&](const Entry& other)
            {
                return other.bCustom && other.action.nContext == entry.action.nContext && Contains(other.custom, chord);
            });
        });
    }
    mnGeneration++;
}

void ZKeyBindings::Customize(Entry& entry)
{
    if (!entry.bCustom)
        entry.custom = entry.chords;
    entry.bCustom = true;
}

// From those the user has changed; one with the keys it came with loses it in Update.
void ZKeyBindings::TakeFromOthers(const Entry& entry, const ZKeyChord& chord)
{
    for (Entry& other : mEntries)
    {
        if (&other != &entry && other.bCustom && other.action.nContext == entry.action.nContext)
            std::erase(other.custom, chord);
    }
}

void ZKeyBindings::Assign(int32_t nID, const ZKeyChord& chord, int64_t nReplace)
{
    const lock_guard<mutex> lock(mMutex);
    Entry* pEntry = Get(nID);
    if (!pEntry || chord.Text().empty())
        return;

    TakeFromOthers(*pEntry, chord);
    Customize(*pEntry);
    vector<ZKeyChord>& custom = pEntry->custom;
    const bool bReplace = nReplace >= 0 && nReplace < (int64_t)custom.size();
    if (bReplace && custom[nReplace] != chord)
    {
        if (Contains(custom, chord))
            custom.erase(custom.begin() + nReplace);        // it has the new one already
        else
            custom[nReplace] = chord;
    }
    else if (!bReplace && !Contains(custom, chord))
    {
        custom.push_back(chord);
    }
    Update();
}

void ZKeyBindings::Remove(int32_t nID, const ZKeyChord& chord)
{
    const lock_guard<mutex> lock(mMutex);
    if (Entry* pEntry = Get(nID))
    {
        Customize(*pEntry);
        std::erase(pEntry->custom, chord);
        Update();
    }
}

void ZKeyBindings::Reset(int32_t nID)
{
    const lock_guard<mutex> lock(mMutex);
    if (Entry* pEntry = Get(nID))
    {
        for (const ZKeyChord& chord : pEntry->action.defaults)
            TakeFromOthers(*pEntry, chord);
        pEntry->bCustom = false;
        pEntry->custom.clear();
        Update();
    }
}

void ZKeyBindings::ResetAll()
{
    const lock_guard<mutex> lock(mMutex);
    for (Entry& entry : mEntries)
    {
        entry.bCustom = false;
        entry.custom.clear();
    }
    mUnknown = nlohmann::json::object();
    Update();
}

nlohmann::json ZKeyBindings::Save() const
{
    const lock_guard<mutex> lock(mMutex);
    nlohmann::json saved(mUnknown);
    for (const Entry& entry : mEntries)
    {
        if (!entry.bCustom)
            continue;
        nlohmann::json keys = nlohmann::json::array();
        for (const ZKeyChord& chord : entry.custom)
            keys.push_back(chord.Text());
        saved[entry.action.sID] = keys;
    }
    return saved;
}

void ZKeyBindings::Load(const nlohmann::json& saved)
{
    const lock_guard<mutex> lock(mMutex);
    for (Entry& entry : mEntries)
    {
        entry.bCustom = false;
        entry.custom.clear();
    }
    mUnknown = nlohmann::json::object();
    if (saved.is_object())
    {
        for (const auto& [sID, keys] : saved.items())
        {
            const auto it = find_if(mEntries.begin(), mEntries.end(), [&](const Entry& entry) { return entry.action.sID == sID; });
            if (it == mEntries.end() || !keys.is_array())
            {
                mUnknown[sID] = keys;
                continue;
            }
            it->bCustom = true;
            for (const auto& key : keys)
            {
                // Edited by hand, two may claim the same: the first has it.
                ZKeyChord chord;
                if (!key.is_string() || !ZKeyChord::Parse(key.get<string>(), chord))
                    continue;
                const bool bTaken = any_of(mEntries.begin(), mEntries.end(), [&](const Entry& other)
                {
                    return other.bCustom && other.action.nContext == it->action.nContext && Contains(other.custom, chord);
                });
                if (!bTaken)
                    it->custom.push_back(chord);
            }
            if (it->custom.empty() && !keys.empty())
                it->bCustom = false;        // none could be read: it keeps those it came with
        }
    }
    Update();
}

string ZKeyBindings::Expand(const string& sText) const
{
    static const string kAll(":all");

    size_t nAt = sText.find('%');
    if (nAt == string::npos)
        return sText;

    const lock_guard<mutex> lock(mMutex);
    string s;
    size_t nFrom = 0;
    while (nAt != string::npos)
    {
        size_t nEnd = nAt + 1;
        while (nEnd < sText.length() && (islower((uint8_t)sText[nEnd]) || isdigit((uint8_t)sText[nEnd]) || sText[nEnd] == '_'))
            nEnd++;
        const string sID(sText, nAt + 1, nEnd - nAt - 1);
        const bool bAll = sText.compare(nEnd, kAll.length(), kAll) == 0;
        if (bAll)
            nEnd += kAll.length();

        const auto it = nEnd < sText.length() && sText[nEnd] == '%' && !sID.empty()
            ? find_if(mEntries.begin(), mEntries.end(), [&](const Entry& entry) { return entry.action.sID == sID; }) : mEntries.end();
        if (it == mEntries.end())       // just a percent sign
        {
            nAt = sText.find('%', nAt + 1);
            continue;
        }

        s.append(sText, nFrom, nAt - nFrom);
        nFrom = nEnd + 1;
        const vector<ZKeyChord>& chords = it->chords;
        if (bAll)
        {
            string sKeys;
            for (const ZKeyChord& chord : chords)
                sKeys += (sKeys.empty() ? "" : "` or `") + chord.DisplayText();
            s += sKeys.empty() ? string("not set") : sKeys;
        }
        else if (!chords.empty())
        {
            s += chords.front().DisplayText();
        }
        else if (s.ends_with(" (") && nFrom < sText.length() && sText[nFrom] == ')')
        {
            s.erase(s.length() - 2);
            nFrom++;
        }
        else
        {
            s += it->action.sName;
        }
        nAt = sText.find('%', nFrom);
    }
    return s.append(sText, nFrom, string::npos);
}
