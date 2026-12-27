#pragma once
// Assets compiled into the exe, so an app can ship as a single file.
//
// EmbedResources.cmake turns a list of files into a table of ZEmbeddedFile at build time. The app registers
// that table against a folder, and a load of <root>/<name> is then served from the exe.
//
// The embedded copy wins over a file on disk, so an exe put over an older install doesn't pick up that
// install's stale res/ folder.

#include <cstddef>
#include <cstdint>
#include <string>

struct ZEmbeddedFile
{
    const char*     pName;      // lowercase filename, no path
    const uint8_t*  pData;
    size_t          nSize;
};

namespace ZEmbedded
{
    void    Register(const std::string& sRoot, const ZEmbeddedFile* pFiles, size_t nCount);

    // True, with the file's bytes, when sPath names an embedded file directly under the root.
    bool    Find(const std::string& sPath, const uint8_t*& pData, size_t& nSize);

    // A whole file as a string: the embedded copy if there is one, otherwise read from disk.
    bool    Read(const std::string& sPath, std::string& sData);
};
