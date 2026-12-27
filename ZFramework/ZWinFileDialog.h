#pragma once

#include <string>
#include <list>
#include <vector>

namespace ZWinFileDialog
{
    bool ShowLoadDialog(std::string fileTypeDescription, std::string fileTypes, std::string& sFilenameResult, std::string sDefaultFolder = "");
    bool ShowMultiLoadDialog(std::string fileTypeDescription, std::string fileTypes, std::list<std::string>& resultFilenames, std::string sDefaultFolder = "");

    bool ShowSelectFolderDialog(std::string& sFilenameResult, std::string sDefaultFolder = "", const std::string& sTitle = "");

    // A load dialog that can return either a file or a folder.
    //
    // Without FOS_PICKFOLDERS the shell's Open dialog only navigates into folders. This adds a push button
    // that takes whichever folder is being browsed, so one dialog serves "open this image" and "use
    // everything under here". Without a default folder it starts in the user's Pictures.
    //
    // Test the result with std::filesystem::is_directory to see which the user chose.
    bool ShowLoadFileOrFolderDialog(std::string fileTypeDescription, std::string fileTypes, std::string& sResult, std::string sDefaultFolder = "", const std::string& sFolderButtonText = "Use This Folder");

    bool ShowSaveDialog(std::string fileTypeDescription, std::string fileTypes, std::string& sFilenameResult, std::string sDefaultFolder = "");

    // One entry in a Save As dialog's list of types: "JPEG", "*.jpg;*.jpeg". The first extension in
    // the pattern is the one the name is given when that type is picked.
    struct FileType
    {
        std::string description;
        std::string pattern;
    };

    // A Save dialog with a list of types to save as, starting on types[nType]. Picking another type
    // changes the name's extension to match. sFilenameResult goes in as the name offered.
    bool ShowSaveAsDialog(const std::vector<FileType>& types, size_t nType, std::string& sFilenameResult, std::string sDefaultFolder = "");
};
