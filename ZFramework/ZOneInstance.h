#pragma once

#include <filesystem>
#include <string>

//////////////////////////////////////////////////////////////////////////////////////////////////
// ZOneInstance: an app that may run as one copy only. Starting it again brings the running one forward, with
// the file it was started on sent to it as a "drop_files" message, as if it had been dropped on its window.
//
// An app opts in with Init, from ZFrameworkApp::InitRegistry. Without that none of this does anything. Whether
// there is only one is the user's to say, and can be changed at any time: it is a small file in the app's own
// folder and not one of its prefs, which each running copy has of its own and writes as it closes.
//
// Only copies with the same data folder and the same version answer each other. On a Mac the system does all
// this by itself, and it is never on.
//////////////////////////////////////////////////////////////////////////////////////////////////
namespace ZOneInstance
{
    void    Init(const std::filesystem::path& appDataPath, const std::string& sVersion);
    bool    OnlyOne();
    void    SetOnlyOne(bool bOnlyOne);

    // For the platform's main. HandOver comes before the window is made, and true means another copy took it:
    // this one is done. Listen says whether this copy can take files: once everything is up, and no longer when
    // it is hidden or on its way out.
    bool    HandOver(int argc, char* argv[]);
    void    Listen(bool bListen);

#ifdef _WIN64
    bool    Received(void* hWnd, intptr_t lParam);      // a WM_COPYDATA: true if it was one of these
#endif
}
