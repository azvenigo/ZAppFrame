#pragma once

#include "json.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

// A key with the modifiers it is pressed with.
struct ZKeyChord
{
    enum eMods : uint32_t
    {
        kCtrl   = 1,        // CMD on a Mac, which arrives as VK_CONTROL
        kShift  = 1 << 1,
        kAlt    = 1 << 2,
    };

    uint32_t            nVK = 0;
    uint32_t            nMods = 0;

    bool                operator==(const ZKeyChord&) const = default;

    static ZKeyChord    Pressed(uint32_t nVK);      // with the modifiers of the key message being handled
    static bool         Parse(const std::string& sText, ZKeyChord& chord);      // what Text() gives

    std::string         Text() const;           // "CTRL+SHIFT+[", the same on every platform: for saving. Empty for a key that can't be bound
    std::string         KeyText() const;        // the key alone, in this platform's words: "[", "DELETE" on a Mac
    std::string         DisplayText() const;    // in this platform's words: "CMD+SHIFT+[" on a Mac
    std::string         MenuText() const;       // the same as menus write it: "Ctrl+Shift+["
};

// What an app's keys do, which its user can change. The app gives the list of actions once, asks Find what a
// key means, and keeps what Save gives (only what was changed, by the actions' text ids, so an action can be
// added and a default changed later). Any thread may call any of it.
//
// A key means one thing in each context (a mode with keys of its own). Giving a key to an action takes it
// from whichever had it there.
class ZKeyBindings
{
public:
    static const int32_t kNone = -1;

    struct Action
    {
        int32_t                 nID = kNone;
        std::string             sID;            // a-z, 0-9 and _: for saving, and in text (Expand)
        std::string             sName;          // "Rotate left"
        std::vector<ZKeyChord>  defaults;
        int32_t                 nContext = 0;
    };

    void                    SetActions(std::vector<Action> actions);

    // The action's nID, or kNone. A key held with modifiers nothing is bound to means what it does without
    // them, if that is SHIFT alone or the key only moves (the arrows, PAGE UP, PAGE DOWN, HOME, END).
    int32_t                 Find(const ZKeyChord& chord, int32_t nContext = 0) const;

    // The same without that leniency: who has exactly this chord.
    int32_t                 UsedBy(const ZKeyChord& chord, int32_t nContext = 0) const;

    std::vector<ZKeyChord>  Chords(int32_t nID) const;
    std::string             Name(int32_t nID) const;
    std::string             MenuText(int32_t nID) const;    // of its first chord; empty when it has none
    bool                    Changed(int32_t nID) const;     // has other keys than it came with
    bool                    AnyChanged() const;

    void                    Assign(int32_t nID, const ZKeyChord& chord, int64_t nReplace = -1);     // in place of its chord nReplace, or one more
    void                    Remove(int32_t nID, const ZKeyChord& chord);
    void                    Reset(int32_t nID);     // its own keys again, from whichever has them now
    void                    ResetAll();

    nlohmann::json          Save() const;
    void                    Load(const nlohmann::json& saved);

    // "%crop%" in a text is the first of that action's keys, "CTRL+SHIFT+X". When it has none " (%crop%)"
    // goes, and anywhere else its name stands in. "%crop:all%" is for markdown's code marks, "`%crop:all%`":
    // every key it has, each in its own, or "not set". PlatformText does this to all it is given.
    std::string             Expand(const std::string& sText) const;

    uint32_t                Generation() const { return mnGeneration; }     // another number after each change

private:
    struct Entry
    {
        Action                  action;
        bool                    bCustom = false;
        std::vector<ZKeyChord>  custom;         // while bCustom
        std::vector<ZKeyChord>  chords;         // what is in force
    };

    // All under mMutex.
    const Entry*            Get(int32_t nID) const;
    Entry*                  Get(int32_t nID);
    int32_t                 Exact(const ZKeyChord& chord, int32_t nContext) const;
    void                    TakeFromOthers(const Entry& entry, const ZKeyChord& chord);
    void                    Customize(Entry& entry);
    void                    Update();

    mutable std::mutex      mMutex;
    std::vector<Entry>      mEntries;
    nlohmann::json          mUnknown = nlohmann::json::object();    // saved for actions this version doesn't have
    std::atomic<uint32_t>   mnGeneration = 1;
};

extern ZKeyBindings gKeyBindings;
