// The file dialogs off Windows: SDL's, which are the desktop's own (the xdg portal, or zenity).
//
// SDL's dialogs are asynchronous and have to be opened from the main thread, while ours block and
// are called from a window's thread. So each one is handed to the main thread, which goes on pumping
// events while the dialog is up, and the caller waits for the answer.

#ifndef _WIN32

#include "ZWinFileDialog.h"
#include <SDL3/SDL.h>
#include <condition_variable>
#include <filesystem>
#include <mutex>

using namespace std;

extern SDL_Window* PlatformWindow();

namespace
{
    struct Request
    {
        SDL_FileDialogType              type = SDL_FILEDIALOG_OPENFILE;
        string                          sTitle;
        string                          sLocation;
        bool                            bMany = false;

        // SDL keeps pointers into these until the answer comes.
        vector<string>                  names;
        vector<string>                  patterns;
        vector<SDL_DialogFileFilter>    filters;

        mutex                           m;
        condition_variable              cv;
        bool                            bDone = false;
        vector<string>                  results;
        int                             nFilter = -1;   // the type picked, where the dialog says
    };

    // "*.jpg;*.jpeg" -> "jpg;jpeg". Anything that isn't a plain extension pattern ("Photoshop.exe")
    // can't be said to SDL, and becomes "*".
    string SDLPattern(const string& sTypes)
    {
        string sOut;
        size_t nStart = 0;
        while (nStart <= sTypes.size())
        {
            size_t nEnd = sTypes.find(';', nStart);
            if (nEnd == string::npos)
                nEnd = sTypes.size();
            const string s = sTypes.substr(nStart, nEnd - nStart);
            nStart = nEnd + 1;

            if (s.empty())
                continue;
            if (s == "*" || s == "*.*" || s.rfind("*.", 0) != 0)
                return "*";
            sOut += (sOut.empty() ? "" : ";") + s.substr(2);
        }
        return sOut.empty() ? string("*") : sOut;
    }

    void AddFilter(Request& r, const string& sDescription, const string& sTypes)
    {
        r.names.push_back(sDescription);
        r.patterns.push_back(SDLPattern(sTypes));
    }

    void SDLCALL OnAnswer(void* pData, const char* const* ppFiles, int nFilter)
    {
        Request& r = *(Request*)pData;
        const lock_guard<mutex> lock(r.m);
        if (ppFiles)
        {
            for (; *ppFiles; ppFiles++)
                r.results.push_back(*ppFiles);
        }
        else
        {
            SDL_Log("File dialog: %s", SDL_GetError());
        }
        r.nFilter = nFilter;
        r.bDone = true;
        r.cv.notify_all();
    }

    void SDLCALL Open(void* pData)
    {
        Request& r = *(Request*)pData;

        const SDL_PropertiesID props = SDL_CreateProperties();
        if (!r.filters.empty())
        {
            SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, r.filters.data());
            SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, (Sint64)r.filters.size());
        }
        if (SDL_Window* pWindow = PlatformWindow())
            SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_WINDOW_POINTER, pWindow);
        if (!r.sLocation.empty())
            SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_LOCATION_STRING, r.sLocation.c_str());
        if (!r.sTitle.empty())
            SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, r.sTitle.c_str());
        SDL_SetBooleanProperty(props, SDL_PROP_FILE_DIALOG_MANY_BOOLEAN, r.bMany);

        SDL_ShowFileDialogWithProperties(r.type, OnAnswer, &r, props);
        SDL_DestroyProperties(props);
    }

    // The paths picked; empty if the dialog was cancelled or couldn't be shown.
    vector<string> Run(Request& r)
    {
        for (size_t i = 0; i < r.names.size(); i++)
            r.filters.push_back({ r.names[i].c_str(), r.patterns[i].c_str() });

        if (SDL_IsMainThread())
        {
            // Nothing else will pump events while we wait here, and the answer may come through them.
            Open(&r);
            for (;;)
            {
                {
                    const lock_guard<mutex> lock(r.m);
                    if (r.bDone)
                        break;
                }
                SDL_PumpEvents();
                SDL_Delay(10);
            }
        }
        else
        {
            if (!SDL_RunOnMainThread(Open, &r, false))
                return {};
            unique_lock<mutex> lock(r.m);
            r.cv.wait(lock, [&r] { return r.bDone; });
        }
        return r.results;
    }

    bool RunOne(Request& r, string& sResult)
    {
        const vector<string> results = Run(r);
        if (results.empty())
            return false;
        sResult = results.front();
        return true;
    }

    struct Question
    {
        string                          sText;
        bool                            bYes = false;
    };

    void SDLCALL Ask(void* pData)
    {
        Question& q = *(Question*)pData;
        const SDL_MessageBoxButtonData buttons[] =
        {
            { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 0, "Cancel" },
            { 0, 1, "Replace" },
        };
        SDL_MessageBoxData box = {};
        box.flags = SDL_MESSAGEBOX_WARNING;
        box.window = PlatformWindow();
        box.title = "Replace file?";
        box.message = q.sText.c_str();
        box.numbuttons = SDL_arraysize(buttons);
        box.buttons = buttons;

        int nButton = 0;
        if (!SDL_ShowMessageBox(&box, &nButton))
            SDL_Log("Message box: %s", SDL_GetError());
        q.bYes = (nButton == 1);
    }

    // No, if it couldn't be asked.
    bool AskReplace(const filesystem::path& file)
    {
        Question q;
        q.sText = "\"" + file.filename().string() + "\" is already there. Replace it?";
        return SDL_RunOnMainThread(Ask, &q, true) && q.bYes;
    }
}

namespace ZWinFileDialog
{
    bool ShowLoadDialog(string fileTypeDescription, string fileTypes, string& sFilenameResult, string sDefaultFolder)
    {
        Request r;
        r.sLocation = sDefaultFolder;
        AddFilter(r, fileTypeDescription, fileTypes);
        return RunOne(r, sFilenameResult);
    }

    bool ShowMultiLoadDialog(string fileTypeDescription, string fileTypes, list<string>& resultFilenames, string sDefaultFolder)
    {
        Request r;
        r.sLocation = sDefaultFolder;
        r.bMany = true;
        AddFilter(r, fileTypeDescription, fileTypes);

        const vector<string> results = Run(r);
        resultFilenames.assign(results.begin(), results.end());
        return !results.empty();
    }

    bool ShowSelectFolderDialog(string& sFilenameResult, string sDefaultFolder, const string& sTitle)
    {
        Request r;
        r.type = SDL_FILEDIALOG_OPENFOLDER;
        r.sLocation = sDefaultFolder;
        r.sTitle = sTitle;
        return RunOne(r, sFilenameResult);
    }

    // The desktop's dialogs pick a file or a folder, never either, so this is a file dialog; the
    // folders view is the way to take a whole folder.
    bool ShowLoadFileOrFolderDialog(string fileTypeDescription, string fileTypes, string& sResult, string sDefaultFolder, const string&)
    {
        return ShowLoadDialog(fileTypeDescription, fileTypes, sResult, sDefaultFolder);
    }

    bool ShowSaveDialog(string fileTypeDescription, string fileTypes, string& sFilenameResult, string sDefaultFolder)
    {
        return ShowSaveAsDialog({ { fileTypeDescription, fileTypes } }, 0, sFilenameResult, sDefaultFolder);
    }

    bool ShowSaveAsDialog(const vector<FileType>& types, size_t nType, string& sFilenameResult, string sDefaultFolder)
    {
        if (types.empty())
            return false;
        if (nType >= types.size())
            nType = 0;

        // A location naming a file offers that name.
        const filesystem::path name = filesystem::path(sFilenameResult).filename();
        string sLocation = name.empty() ? sDefaultFolder : (filesystem::path(sDefaultFolder) / name).string();

        for (;;)
        {
            // The type offered first goes first: SDL has no way to start on another.
            Request r;
            r.type = SDL_FILEDIALOG_SAVEFILE;
            AddFilter(r, types[nType].description, types[nType].pattern);
            for (size_t i = 0; i < types.size(); i++)
            {
                if (i != nType)
                    AddFilter(r, types[i].description, types[i].pattern);
            }

            r.sLocation = sLocation;

            string sPicked;
            if (!RunOne(r, sPicked))
                return false;

            // The name has to end in one of the picked type's extensions, as it does on Windows, or it
            // gets the type's first. A dialog that doesn't say which type was picked means the first.
            const size_t nFilter = (r.nFilter >= 0 && r.nFilter < (int)r.patterns.size()) ? (size_t)r.nFilter : 0;
            const string sPattern = r.patterns[nFilter];
            filesystem::path picked(sPicked);
            if (sPattern != "*")
            {
                string sHave = picked.extension().string();
                if (!sHave.empty())
                    sHave.erase(0, 1);

                bool bMatches = false;
                size_t nStart = 0;
                while (!bMatches && nStart <= sPattern.size())
                {
                    size_t nEnd = sPattern.find(';', nStart);
                    if (nEnd == string::npos)
                        nEnd = sPattern.size();
                    bMatches = SDL_strcasecmp(sPattern.substr(nStart, nEnd - nStart).c_str(), sHave.c_str()) == 0;
                    nStart = nEnd + 1;
                }
                if (!bMatches)
                    picked.replace_extension("." + sPattern.substr(0, sPattern.find(';')));
            }

            // The desktop asked about replacing the name as it was picked. If that isn't the name any
            // more, it is asked here, and a no goes back to the dialog.
            error_code ec;
            if (picked != filesystem::path(sPicked) && filesystem::exists(picked, ec) && !AskReplace(picked))
            {
                sLocation = picked.string();
                continue;
            }

            sFilenameResult = picked.string();
            return true;
        }
    }
}

#endif
