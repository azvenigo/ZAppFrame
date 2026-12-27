#pragma once

#include <map>
#include <filesystem>
#include "ZBuffer.h"
#include "ZTypes.h"

// Height of a cached thumbnail; width follows the source's aspect ratio. A square bound would make a wide
// source shorter than the 148-192px its callers draw it at, and it would have to be upscaled.
const int64_t kThumbHeight = 256;

// The most kept on disk, about 2GB of them. Every picture seen gets one, so the oldest go once there
// are more (see Prune).
const int64_t kMaxThumbs = 100000;

// The most kept in memory, some 400MB. The rest are a read of a small file away.
const int64_t kMaxThumbsInMemory = 1024;

class ZThumbEntry
{
public:
    std::filesystem::file_time_type writeTime;      // when this thumb was generated; not compared
                                                      // against the source, see GetThumb
    tZBufferPtr                     thumb;
    uint64_t                        lastUsedTick = 0;
};

typedef std::map<std::string, ZThumbEntry> tKeyToThumbEntry;


// A cache on disk of small previews, addressed by image identity and not path (see IdentityKey). Every
// write goes through a temp file and an atomic rename (see Add), because quitting is a TerminateProcess
// (ZFrameworkApp::Shutdown) with no chance to finish a write in flight.
class ZThumbCache
{
public:
    ZThumbCache() : mbInitted(false), mnTick(0)
    {
    }

    bool        Init(const std::filesystem::path& thumbCachePath);

    // nFileSize is part of the thumbnail's identity (see IdentityKey); passed in as callers have it, so the
    // source file isn't touched. Returns the thumbnail that ended up cached, or null on failure.
    tZBufferPtr Add(const std::filesystem::path& imagePath, int64_t nFileSize, tZBufferPtr image);

    // Add for a picture that happened to be decoded, on a worker thread: only if a small JPEG does it
    // justice and saves work. Not one smaller than a thumbnail, or see-through, or of a kind where two
    // pictures of the same name and size are likely (uncompressed ones).
    void        Seed(const std::filesystem::path& imagePath, int64_t nFileSize, tZBufferPtr image);

    // In memory or on disk; doesn't read the file.
    bool        Has(const std::filesystem::path& imagePath, int64_t nFileSize);

    // bGenerateIfMissing decodes the full source image on the calling thread when nothing is cached: for
    // background callers only, never a window thread.
    tZBufferPtr GetThumb(const std::filesystem::path& imagePath, int64_t nFileSize, bool bGenerateIfMissing = false);

    // Drops those in memory; the caller is deleting the files.
    void        Forget();

protected:
    // Basename + file size, lowercased, and not the full path: marking a favorite moves the file into a
    // subfolder, and each such move would orphan a thumb keyed by path.
    static std::string           IdentityKey(const std::filesystem::path& imagePath, int64_t nFileSize);
    static std::filesystem::path ThumbFilePath(const std::filesystem::path& cacheDir, const std::string& sKey);

    void        Touch(tKeyToThumbEntry::iterator it);   // caller holds mCacheMutex
    void        EvictIfOverCap();                        // from memory only; caller holds mCacheMutex
    static void Prune(std::filesystem::path cacheDir);   // the files over kMaxThumbs, oldest first; on its own thread

    bool                    mbInitted;
    tKeyToThumbEntry        mKeyToThumbEntry;
    std::recursive_mutex    mCacheMutex;
    uint64_t                mnTick;

    std::filesystem::path   mThumbCachePath;
};

extern ZThumbCache gThumbCache;
