#include "zhelpers/StringHelpers.h"
#include "ZWinFileDialog.h"

#ifdef _WIN64        // for the file open dialog

#include <windows.h>
#include <shobjidl.h> 
#include <shlobj.h>

extern HWND ghWnd;     // owns every dialog: unowned, one could end up behind the window, which would look hung
#endif

using namespace std;

namespace ZWinFileDialog
{
    bool ShowLoadDialog(std::string fileTypeDescription, std::string fileTypes, std::string& sFilenameResult, std::string sDefaultFolder)
    {
        wstring sFileTypeDescription(SH::s2w(fileTypeDescription));
        wstring sFileTypes(SH::s2w(fileTypes));



        bool bSuccess = false;

        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr))
        {
            IFileOpenDialog* pFileOpen;

            hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL, IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen));

            if (SUCCEEDED(hr))
            {
                COMDLG_FILTERSPEC rgSpec[] =
                {
                                        { sFileTypeDescription.c_str(), sFileTypes.c_str() },
                                        { L"All Files", L"*.*" }
                };

                pFileOpen->SetFileTypes(2, rgSpec);

                DWORD dwOptions;
                hr = pFileOpen->GetOptions(&dwOptions);
                if (SUCCEEDED(hr))
                {
                    hr = pFileOpen->SetOptions(dwOptions | FOS_ALLOWMULTISELECT);
                }

                if (!sDefaultFolder.empty())
                {
                    wstring sDefaultFolderW(SH::s2w(sDefaultFolder));
                    IShellItem* pShellItem = nullptr;
                    SHCreateItemFromParsingName(sDefaultFolderW.c_str(), nullptr, IID_IShellItem, (void**)(&pShellItem));
                    if (pShellItem)
                    {
                        pFileOpen->SetFolder(pShellItem);
                        pShellItem->Release();
                    }
                }

                hr = pFileOpen->Show(ghWnd);

                if (SUCCEEDED(hr))
                {
                    IShellItem* pItem;
                    hr = pFileOpen->GetResult(&pItem);
                    if (SUCCEEDED(hr))
                    {
                        PWSTR pszFilePath = nullptr;
                        hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath);
                        if (SUCCEEDED(hr) && pszFilePath)
                        {
                            wstring wideFilename(pszFilePath);
                            sFilenameResult = SH::w2s(wideFilename);
                        }

                        pItem->Release();
                        bSuccess = true;
                    }
                }
                pFileOpen->Release();
            }
            CoUninitialize();
        }

        return bSuccess;
    }

    bool ShowMultiLoadDialog(std::string fileTypeDescription, std::string fileTypes, std::list<std::string>& resultFilenames, std::string sDefaultFolder)
    {
        wstring sFileTypeDescription(SH::s2w(fileTypeDescription));
        wstring sFileTypes(SH::s2w(fileTypes));

        bool bSuccess = false;

        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr))
        {
            IFileOpenDialog* pFileOpen;

            hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL, IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen));

            if (SUCCEEDED(hr))
            {
                COMDLG_FILTERSPEC rgSpec[] =
                {
                    { sFileTypeDescription.c_str(), sFileTypes.c_str() },
                    { L"All Files", L"*.*" }
                };

                pFileOpen->SetFileTypes(2, rgSpec);

                DWORD dwOptions;
                hr = pFileOpen->GetOptions(&dwOptions);

                if (SUCCEEDED(hr))
                {
                    hr = pFileOpen->SetOptions(dwOptions | FOS_ALLOWMULTISELECT);
                }

                if (!sDefaultFolder.empty())
                {
                    wstring sDefaultFolderW(SH::s2w(sDefaultFolder));
                    IShellItem* pShellItem = nullptr;
                    SHCreateItemFromParsingName(sDefaultFolderW.c_str(), nullptr, IID_IShellItem, (void**)(&pShellItem));
                    if (pShellItem)
                    {
                        pFileOpen->SetFolder(pShellItem);
                        pShellItem->Release();
                    }
                }

                hr = pFileOpen->Show(ghWnd);

                if (SUCCEEDED(hr))
                {
                    IShellItemArray* pItems;
                    hr = pFileOpen->GetResults(&pItems);
                    if (SUCCEEDED(hr))
                    {
                        DWORD nCount = 0;
                        pItems->GetCount(&nCount);
                        for (DWORD i = 0; i < nCount; i++)
                        {
                            IShellItem* pItem;
                            pItems->GetItemAt(i, &pItem);

                            PWSTR pszFilePath;
                            pItem->GetDisplayName(SIGDN_DESKTOPABSOLUTEPARSING, &pszFilePath);

                            if (SUCCEEDED(hr) && pszFilePath)
                            {
                                wstring wideFilename(pszFilePath);
                                resultFilenames.push_back(SH::w2s(wideFilename));
                            }
                            pItem->Release();
                            bSuccess = true;
                        }
                    }
                }
                pFileOpen->Release();
            }
            CoUninitialize();
        }

        return bSuccess;
    }

    namespace
    {
        const DWORD kUseThisFolderButtonID = 0x1001;

        // Watches the Open dialog for our extra push button. The Common Item Dialog can return a file or
        // (with FOS_PICKFOLDERS) a folder, never either, so the button asks the dialog which folder it is
        // currently showing, keeps that, and closes.
        class FolderPickHandler : public IFileDialogControlEvents, public IFileDialogEvents
        {
        public:
            FolderPickHandler() : mbFolderChosen(false), mnRefCount(1) {}

            // IUnknown
            IFACEMETHODIMP QueryInterface(REFIID riid, void** ppv)
            {
                if (!ppv)
                    return E_POINTER;

                if (riid == __uuidof(IUnknown) || riid == __uuidof(IFileDialogEvents))
                    *ppv = static_cast<IFileDialogEvents*>(this);
                else if (riid == __uuidof(IFileDialogControlEvents))
                    *ppv = static_cast<IFileDialogControlEvents*>(this);
                else
                {
                    *ppv = nullptr;
                    return E_NOINTERFACE;
                }

                AddRef();
                return S_OK;
            }

            IFACEMETHODIMP_(ULONG) AddRef() { return InterlockedIncrement(&mnRefCount); }
            IFACEMETHODIMP_(ULONG) Release()
            {
                LONG nRemaining = InterlockedDecrement(&mnRefCount);
                if (nRemaining == 0)
                    delete this;
                return nRemaining;
            }

            // IFileDialogEvents: unused, but the dialog requires the whole interface
            IFACEMETHODIMP OnFileOk(IFileDialog*) { return S_OK; }
            IFACEMETHODIMP OnFolderChanging(IFileDialog*, IShellItem*) { return S_OK; }
            IFACEMETHODIMP OnFolderChange(IFileDialog*) { return S_OK; }
            IFACEMETHODIMP OnSelectionChange(IFileDialog*) { return S_OK; }
            IFACEMETHODIMP OnShareViolation(IFileDialog*, IShellItem*, FDE_SHAREVIOLATION_RESPONSE*) { return S_OK; }
            IFACEMETHODIMP OnTypeChange(IFileDialog*) { return S_OK; }
            IFACEMETHODIMP OnOverwrite(IFileDialog*, IShellItem*, FDE_OVERWRITE_RESPONSE*) { return S_OK; }

            // IFileDialogControlEvents
            IFACEMETHODIMP OnItemSelected(IFileDialogCustomize*, DWORD, DWORD) { return S_OK; }
            IFACEMETHODIMP OnCheckButtonToggled(IFileDialogCustomize*, DWORD, BOOL) { return S_OK; }
            IFACEMETHODIMP OnControlActivating(IFileDialogCustomize*, DWORD) { return S_OK; }

            IFACEMETHODIMP OnButtonClicked(IFileDialogCustomize* pCustomize, DWORD dwIDCtl)
            {
                if (dwIDCtl != kUseThisFolderButtonID || !pCustomize)
                    return S_OK;

                IFileDialog* pDialog = nullptr;
                if (FAILED(pCustomize->QueryInterface(IID_PPV_ARGS(&pDialog))) || !pDialog)
                    return S_OK;

                IShellItem* pFolder = nullptr;
                if (SUCCEEDED(pDialog->GetFolder(&pFolder)) && pFolder)
                {
                    mbFolderChosen = GetName(pFolder, SIGDN_FILESYSPATH, msFolder);

                    // Gallery, Home and This PC are not folders on disk. A folder highlighted in one is
                    // the only thing that can be meant there.
                    IShellItem* pSelected = nullptr;
                    if (!mbFolderChosen && SUCCEEDED(pDialog->GetCurrentSelection(&pSelected)) && pSelected)
                    {
                        SFGAOF attributes = 0;      // a zip is a folder too, but one with a stream
                        if (SUCCEEDED(pSelected->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &attributes)) && (attributes & (SFGAO_FOLDER | SFGAO_STREAM)) == SFGAO_FOLDER)
                            mbFolderChosen = GetName(pSelected, SIGDN_FILESYSPATH, msFolder);
                        pSelected->Release();
                    }

                    if (!mbFolderChosen)
                        ExplainNoFolder(pDialog, pFolder);
                    pFolder->Release();
                }

                if (mbFolderChosen)
                    pDialog->Close(S_OK);

                pDialog->Release();
                return S_OK;
            }

            std::wstring    msFolder;
            bool            mbFolderChosen;

        private:
            ~FolderPickHandler() {}

            static bool GetName(IShellItem* pItem, SIGDN type, std::wstring& sName)
            {
                PWSTR pszName = nullptr;
                if (FAILED(pItem->GetDisplayName(type, &pszName)) || !pszName)
                    return false;

                sName = pszName;
                CoTaskMemFree(pszName);
                return !sName.empty();
            }

            static void ExplainNoFolder(IFileDialog* pDialog, IShellItem* pFolder)
            {
                std::wstring sName;
                if (!GetName(pFolder, SIGDN_NORMALDISPLAY, sName))
                    sName = L"This";

                HWND hDialog = NULL;
                IOleWindow* pWindow = nullptr;
                if (SUCCEEDED(pDialog->QueryInterface(IID_PPV_ARGS(&pWindow))) && pWindow)
                {
                    pWindow->GetWindow(&hDialog);
                    pWindow->Release();
                }

                const std::wstring sText(sName + L" isn't a folder on disk. Open the folder you want, then press the button again.");
                MessageBoxW(hDialog, sText.c_str(), L"No folder here", MB_OK | MB_ICONINFORMATION);
            }

            LONG mnRefCount;
        };
    }

    bool ShowLoadFileOrFolderDialog(std::string fileTypeDescription, std::string fileTypes, std::string& sResult, std::string sDefaultFolder, const std::string& sFolderButtonText)
    {
        wstring sFileTypeDescription(SH::s2w(fileTypeDescription));
        wstring sFileTypes(SH::s2w(fileTypes));
        wstring sButtonText(SH::s2w(sFolderButtonText));

        bool bSuccess = false;

        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr))
        {
            IFileOpenDialog* pFileOpen = nullptr;
            hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL, IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen));

            if (SUCCEEDED(hr))
            {
                COMDLG_FILTERSPEC rgSpec[] =
                {
                    { sFileTypeDescription.c_str(), sFileTypes.c_str() },
                    { L"All Files", L"*.*" }
                };

                pFileOpen->SetFileTypes(2, rgSpec);

                IShellItem* pShellItem = nullptr;
                if (!sDefaultFolder.empty())
                    SHCreateItemFromParsingName(SH::s2w(sDefaultFolder).c_str(), nullptr, IID_PPV_ARGS(&pShellItem));

                // Left to itself the dialog starts where it was last, and that can be Gallery or Home,
                // which the folder button can do nothing with.
                if (!pShellItem)
                    SHGetKnownFolderItem(FOLDERID_Pictures, KF_FLAG_DEFAULT, NULL, IID_PPV_ARGS(&pShellItem));

                if (pShellItem)
                {
                    pFileOpen->SetFolder(pShellItem);
                    pShellItem->Release();
                }

                FolderPickHandler* pHandler = new FolderPickHandler();
                DWORD dwCookie = 0;

                IFileDialogCustomize* pCustomize = nullptr;
                if (SUCCEEDED(pFileOpen->QueryInterface(IID_PPV_ARGS(&pCustomize))) && pCustomize)
                {
                    pCustomize->AddPushButton(kUseThisFolderButtonID, sButtonText.c_str());
                    pCustomize->Release();

                    pFileOpen->Advise(static_cast<IFileDialogEvents*>(pHandler), &dwCookie);
                }

                hr = pFileOpen->Show(ghWnd);

                if (dwCookie != 0)
                    pFileOpen->Unadvise(dwCookie);

                if (SUCCEEDED(hr))
                {
                    if (pHandler->mbFolderChosen)
                    {
                        // The button closed the dialog, so there is no selected item to ask for.
                        sResult = SH::w2s(pHandler->msFolder);
                        bSuccess = !sResult.empty();
                    }
                    else
                    {
                        IShellItem* pItem = nullptr;
                        if (SUCCEEDED(pFileOpen->GetResult(&pItem)) && pItem)
                        {
                            PWSTR pszFilePath = nullptr;
                            if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath)) && pszFilePath)
                            {
                                sResult = SH::w2s(wstring(pszFilePath));
                                CoTaskMemFree(pszFilePath);
                                bSuccess = true;
                            }

                            pItem->Release();
                        }
                    }
                }

                pHandler->Release();
                pFileOpen->Release();
            }

            CoUninitialize();
        }

        return bSuccess;
    }

    bool ShowSelectFolderDialog(std::string& sFilenameResult, std::string sDefaultFolder, const std::string& sTitle)
    {
        bool bSuccess = false;

        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr))
        {
            IFileOpenDialog* pFileOpen;

            hr = CoCreateInstance(CLSID_FileOpenDialog, NULL, CLSCTX_ALL, IID_IFileOpenDialog, reinterpret_cast<void**>(&pFileOpen));

            if (SUCCEEDED(hr))
            {
                COMDLG_FILTERSPEC rgSpec[] =
                {
                          { L"All Files", L"*.*" }
                };

                pFileOpen->SetFileTypes(1, rgSpec);
                if (!sTitle.empty())
                    pFileOpen->SetTitle(SH::s2w(sTitle).c_str());

                DWORD dwOptions;
                hr = pFileOpen->GetOptions(&dwOptions);
                if (SUCCEEDED(hr))
                {
                    hr = pFileOpen->SetOptions(dwOptions | FOS_PICKFOLDERS);
                }

                if (!sDefaultFolder.empty())
                {
                    wstring sDefaultFolderW(SH::s2w(sDefaultFolder));
                    IShellItem* pShellItem = nullptr;
                    SHCreateItemFromParsingName(sDefaultFolderW.c_str(), nullptr, IID_IShellItem, (void**)(&pShellItem));

                    if (pShellItem)
                    {
                        pFileOpen->SetFolder(pShellItem);
                        pShellItem->Release();
                    }
                }

                hr = pFileOpen->Show(ghWnd);

                if (SUCCEEDED(hr))
                {
                    IShellItem* pItem;
                    hr = pFileOpen->GetResult(&pItem);
                    if (SUCCEEDED(hr))
                    {
                        PWSTR pszFilePath;
                        hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath);

                        if (SUCCEEDED(hr) && pszFilePath)
                        {
                            wstring wideFilename(pszFilePath);
                            sFilenameResult = SH::w2s(wideFilename);
                        }

                        pItem->Release();
                        bSuccess = true;
                    }
                }
                pFileOpen->Release();
            }
            CoUninitialize();
        }

        return bSuccess;
    }



    bool ShowSaveDialog(std::string fileTypeDescription, std::string fileTypes, std::string& sFilenameResult, std::string sDefaultFolder)
    {
        wstring sPresetFilename(SH::s2w(sFilenameResult));
        wstring sFileTypeDescription(SH::s2w(fileTypeDescription));
        wstring sFileTypes(SH::s2w(fileTypes));

        bool bSuccess = false;
        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr))
        {
            IFileSaveDialog* pDialog;

            hr = CoCreateInstance(CLSID_FileSaveDialog, NULL, CLSCTX_ALL, IID_IFileSaveDialog, reinterpret_cast<void**>(&pDialog));

            if (SUCCEEDED(hr))
            {
                COMDLG_FILTERSPEC rgSpec[] =
                {
                    { sFileTypeDescription.c_str(), sFileTypes.c_str() },
                    { L"All Files", L"*.*" }
                };

                pDialog->SetFileTypes(2, rgSpec);
                if (!sPresetFilename.empty())
                    pDialog->SetFileName(sPresetFilename.c_str());


                if (!sDefaultFolder.empty())
                {
                    wstring sDefaultFolderW(SH::s2w(sDefaultFolder));
                    IShellItem* pShellItem = nullptr;
                    SHCreateItemFromParsingName(sDefaultFolderW.c_str(), nullptr, IID_IShellItem, (void**)(&pShellItem));
                    if (pShellItem)
                    {
                        pDialog->SetFolder(pShellItem);
                        pShellItem->Release();
                    }
                }

                hr = pDialog->Show(ghWnd);

                if (SUCCEEDED(hr))
                {
                    IShellItem* pItem;
                    hr = pDialog->GetResult(&pItem);
                    if (SUCCEEDED(hr))
                    {
                        PWSTR pszFilePath;
                        hr = pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath);

                        if (SUCCEEDED(hr) && pszFilePath)
                        {
                            wstring wideFilename(pszFilePath);
                            sFilenameResult = SH::w2s(wideFilename);
                        }

                        pItem->Release();
                        bSuccess = true;
                    }
                }
                pDialog->Release();
            }
            CoUninitialize();
        }

        return bSuccess;
    }

    bool ShowSaveAsDialog(const std::vector<FileType>& types, size_t nType, std::string& sFilenameResult, std::string sDefaultFolder)
    {
        if (types.empty())
            return false;

        // The filter specs point into these, so they have to outlive the dialog.
        std::vector<wstring> descriptions;
        std::vector<wstring> patterns;
        for (const FileType& type : types)
        {
            descriptions.push_back(SH::s2w(type.description));
            patterns.push_back(SH::s2w(type.pattern));
        }
        std::vector<COMDLG_FILTERSPEC> specs;
        for (size_t i = 0; i < types.size(); i++)
            specs.push_back({ descriptions[i].c_str(), patterns[i].c_str() });

        // "*.jpg;*.jpeg" -> "jpg"
        wstring sDefaultExt(patterns[std::min(nType, types.size() - 1)]);
        sDefaultExt = sDefaultExt.substr(0, sDefaultExt.find(L';'));
        const size_t nDot = sDefaultExt.find(L'.');
        if (nDot != wstring::npos)
            sDefaultExt = sDefaultExt.substr(nDot + 1);

        bool bSuccess = false;
        HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        if (SUCCEEDED(hr))
        {
            IFileSaveDialog* pDialog = nullptr;
            hr = CoCreateInstance(CLSID_FileSaveDialog, NULL, CLSCTX_ALL, IID_IFileSaveDialog, reinterpret_cast<void**>(&pDialog));
            if (SUCCEEDED(hr))
            {
                pDialog->SetFileTypes((UINT)specs.size(), specs.data());
                pDialog->SetFileTypeIndex((UINT)std::min(nType, types.size() - 1) + 1);     // 1-based

                // With a default extension set, the dialog swaps the name's extension when another
                // type is picked, and adds it to a name typed without one.
                pDialog->SetDefaultExtension(sDefaultExt.c_str());

                if (!sFilenameResult.empty())
                    pDialog->SetFileName(SH::s2w(sFilenameResult).c_str());

                if (!sDefaultFolder.empty())
                {
                    IShellItem* pShellItem = nullptr;
                    SHCreateItemFromParsingName(SH::s2w(sDefaultFolder).c_str(), nullptr, IID_IShellItem, (void**)(&pShellItem));
                    if (pShellItem)
                    {
                        pDialog->SetFolder(pShellItem);
                        pShellItem->Release();
                    }
                }

                if (SUCCEEDED(pDialog->Show(ghWnd)))
                {
                    IShellItem* pItem = nullptr;
                    if (SUCCEEDED(pDialog->GetResult(&pItem)))
                    {
                        PWSTR pszFilePath = nullptr;
                        if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszFilePath)) && pszFilePath)
                        {
                            sFilenameResult = SH::w2s(pszFilePath);
                            CoTaskMemFree(pszFilePath);
                            bSuccess = true;
                        }
                        pItem->Release();
                    }
                }
                pDialog->Release();
            }
            CoUninitialize();
        }

        return bSuccess;
    }
};
