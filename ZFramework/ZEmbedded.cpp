#include "ZEmbedded.h"
#include "zhelpers/StringHelpers.h"
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace std;

namespace
{
    const ZEmbeddedFile*    gpEmbeddedFiles = nullptr;
    size_t                  gnEmbeddedFiles = 0;
    string                  gsEmbeddedRoot;

    // Callers build the same folder as "C:\App/res", "C:\App\res/" and so on.
    string NormalizedFolder(std::filesystem::path folder)
    {
        folder = folder.lexically_normal();
        if (!folder.has_filename())     // a trailing separator leaves an empty last element
            folder = folder.parent_path();

        string sFolder = folder.string();
        SH::make_lower(sFolder);
        return sFolder;
    }
}

void ZEmbedded::Register(const string& sRoot, const ZEmbeddedFile* pFiles, size_t nCount)
{
    gsEmbeddedRoot = NormalizedFolder(sRoot);
    gpEmbeddedFiles = pFiles;
    gnEmbeddedFiles = nCount;
}

bool ZEmbedded::Find(const string& sPath, const uint8_t*& pData, size_t& nSize)
{
    if (!gpEmbeddedFiles)
        return false;

    std::filesystem::path path(sPath);
    string sName = path.filename().string();
    SH::make_lower(sName);

    // Name first: it is the cheap test, and this sits in front of every image load.
    for (size_t i = 0; i < gnEmbeddedFiles; i++)
    {
        if (sName == gpEmbeddedFiles[i].pName)
        {
            if (NormalizedFolder(path.parent_path()) != gsEmbeddedRoot)
                return false;

            pData = gpEmbeddedFiles[i].pData;
            nSize = gpEmbeddedFiles[i].nSize;
            return true;
        }
    }

    return false;
}

bool ZEmbedded::Read(const string& sPath, string& sData)
{
    const uint8_t* pData = nullptr;
    size_t nSize = 0;
    if (Find(sPath, pData, nSize))
    {
        sData.assign((const char*)pData, nSize);
        return true;
    }

    std::ifstream in(sPath, std::ios::binary);
    if (!in)
        return false;

    sData.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return true;
}
