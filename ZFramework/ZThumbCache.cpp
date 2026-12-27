#include "ZThumbCache.h"
#include "ZDebug.h"
#include "ZGuard.h"
#include "zhelpers/StringHelpers.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <thread>
#include <vector>

ZThumbCache gThumbCache;

namespace
{
    // FNV-1a: the same on every compiler and STL version, unlike std::hash<T>, which could invalidate the
    // cache on disk on a toolchain upgrade.
    std::string FNV1aHex(const std::string& s)
    {
        uint64_t h = 0xcbf29ce484222325ULL;
        for (unsigned char c : s)
        {
            h ^= c;
            h *= 0x100000001b3ULL;
        }

        char buf[17];
        snprintf(buf, sizeof(buf), "%016llx", (unsigned long long)h);
        return std::string(buf);
    }
}

bool ZThumbCache::Init(const std::filesystem::path& thumbCachePath)
{
    std::error_code ec;
    if (!std::filesystem::exists(thumbCachePath, ec))
    {
        ZERROR("Cannot initialize thumb cache, ", thumbCachePath, " doesn't exist.\n");
        return false;
    }

    mThumbCachePath = thumbCachePath;
    mbInitted = true;

    std::thread([thumbCachePath]() { ZGuarded("prune the thumbnail cache", [&]() { Prune(thumbCachePath); }); }).detach();
    return true;
}

void ZThumbCache::Prune(std::filesystem::path cacheDir)
{
    std::error_code ec;
    const auto now = std::filesystem::file_time_type::clock::now();
    std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> files;
    for (std::filesystem::directory_iterator it(cacheDir, ec), end; !ec && it != end; it.increment(ec))
    {
        std::error_code ecFile;
        const auto written = it->last_write_time(ecFile);
        if (ecFile || it->path().extension() != ".jpg")
            continue;
        // A write that quitting cut short.
        if (it->path().filename().string().find(".tmp") != std::string::npos && now - written > std::chrono::hours(1))
            std::filesystem::remove(it->path(), ecFile);
        else
            files.emplace_back(written, it->path());
    }

    if ((int64_t)files.size() <= kMaxThumbs)
        return;
    std::sort(files.begin(), files.end());
    const size_t nGone = files.size() - (size_t)(kMaxThumbs * 9 / 10);
    for (size_t i = 0; i < nGone; i++)
        std::filesystem::remove(files[i].second, ec);
}

// Basename, lowercased, plus file size. See the class comment for why not the full path.
std::string ZThumbCache::IdentityKey(const std::filesystem::path& imagePath, int64_t nFileSize)
{
    std::string sKey = imagePath.filename().string();
    SH::make_lower(sKey);
    sKey += "|";
    sKey += std::to_string(nFileSize);
    if (sKey.find(".psd|") != std::string::npos)
        sKey += "|2";       // the version of the PSD decoding: raise it when that changes, or thumbnails made before are kept
    return sKey;
}

// The identity key, not the path, is what is hashed into the filename, so moving a file between categories
// (which is what marking it does) doesn't orphan its thumbnail.
std::filesystem::path ZThumbCache::ThumbFilePath(const std::filesystem::path& cacheDir, const std::string& sKey)
{
    std::filesystem::path p(cacheDir);
    p.append(FNV1aHex(sKey) + ".jpg");
    return p;
}

void ZThumbCache::Touch(tKeyToThumbEntry::iterator it)
{
    it->second.lastUsedTick = ++mnTick;
}

// Caller holds mCacheMutex. The files stay.
void ZThumbCache::EvictIfOverCap()
{
    if ((int64_t)mKeyToThumbEntry.size() <= kMaxThumbsInMemory)
        return;

    std::vector<std::pair<uint64_t, std::string>> byAge;
    byAge.reserve(mKeyToThumbEntry.size());
    for (auto& kv : mKeyToThumbEntry)
        byAge.emplace_back(kv.second.lastUsedTick, kv.first);

    std::sort(byAge.begin(), byAge.end());   // oldest first

    const size_t nToEvict = mKeyToThumbEntry.size() - (size_t)(kMaxThumbsInMemory * 3 / 4);
    for (size_t i = 0; i < nToEvict; i++)
        mKeyToThumbEntry.erase(byAge[i].second);
}

bool ZThumbCache::Has(const std::filesystem::path& imagePath, int64_t nFileSize)
{
    const std::string sKey = IdentityKey(imagePath, nFileSize);
    {
        const std::lock_guard<std::recursive_mutex> lock(mCacheMutex);
        if (mKeyToThumbEntry.count(sKey))
            return true;
    }
    std::error_code ec;
    return std::filesystem::exists(ThumbFilePath(mThumbCachePath, sKey), ec);
}

void ZThumbCache::Seed(const std::filesystem::path& imagePath, int64_t nFileSize, tZBufferPtr image)
{
    if (!mbInitted || !image || image->GetArea().Height() < kThumbHeight)
        return;

    std::string sExt(imagePath.extension().string());
    SH::make_lower(sExt);
    for (const char* pExt : { ".svg", ".bmp", ".tga", ".pnm", ".ppm", ".pgm", ".hdr", ".pic" })
    {
        if (sExt == pExt)
            return;
    }

    if (sExt != ".jpg" && sExt != ".jpeg")
    {
        const uint32_t* pPixels = image->GetPixels();
        const int64_t nCount = image->GetArea().Width() * image->GetArea().Height();
        if (!pPixels || std::any_of(pPixels, pPixels + nCount, [](uint32_t c) { return (c >> 24) != 0xff; }))
            return;
    }

    Add(imagePath, nFileSize, image);
}

void ZThumbCache::Forget()
{
    const std::lock_guard<std::recursive_mutex> lock(mCacheMutex);
    mKeyToThumbEntry.clear();
}

tZBufferPtr ZThumbCache::Add(const std::filesystem::path& imagePath, int64_t nFileSize, tZBufferPtr image)
{
    if (!mbInitted || !image)
        return nullptr;

    const ZRect rSrc(image->GetArea());
    if (rSrc.Width() <= 0 || rSrc.Height() <= 0)
        return nullptr;

    // kThumbHeight tall, aspect kept. Past 3:1 it is kThumbHeight * 3 wide and shorter, so a panorama can't
    // run unbounded.
    int64_t nWidth = std::max<int64_t>(1, kThumbHeight * rSrc.Width() / rSrc.Height());
    int64_t nHeight = kThumbHeight;
    if (nWidth > kThumbHeight * 3)
    {
        nWidth = kThumbHeight * 3;
        nHeight = std::max<int64_t>(1, nWidth * rSrc.Height() / rSrc.Width());
    }

    tZBufferPtr thumb(new ZBuffer());
    if (!thumb->Init(nWidth, nHeight) || !thumb->BltScaledFast(image.get()))
        return nullptr;

    const std::string sKey = IdentityKey(imagePath, nFileSize);
    const std::filesystem::path finalPath = ThumbFilePath(mThumbCachePath, sKey);

    // Written to a temp file in the same directory, then renamed into place, which is atomic on one volume
    // (MoveFileExW + MOVEFILE_REPLACE_EXISTING on Windows). A direct write could be caught part way by
    // TerminateProcess and leave a truncated JPEG (see the class comment).
    static std::atomic<uint64_t> snTempCounter{ 0 };
    std::filesystem::path tempPath(mThumbCachePath);
    tempPath.append(FNV1aHex(sKey) + ".tmp" + std::to_string(snTempCounter.fetch_add(1, std::memory_order_relaxed)) + ".jpg");

    std::error_code ec;
    if (!thumb->SaveBuffer(tempPath.string()))
    {
        std::filesystem::remove(tempPath, ec);
        return nullptr;
    }

    std::filesystem::rename(tempPath, finalPath, ec);
    if (ec)
    {
        ZERROR("ZThumbCache: rename failed for ", finalPath.string(), ": ", ec.message(), "\n");
        std::filesystem::remove(tempPath, ec);
        return nullptr;
    }

    const std::lock_guard<std::recursive_mutex> lock(mCacheMutex);
    ZThumbEntry& entry = mKeyToThumbEntry[sKey];
    entry.thumb = thumb;
    entry.writeTime = std::filesystem::last_write_time(finalPath, ec);
    entry.lastUsedTick = ++mnTick;

    EvictIfOverCap();

    ZDEBUG_OUT("Wrote thumb ", finalPath, " for image:", imagePath, "\n");

    return thumb;
}

tZBufferPtr ZThumbCache::GetThumb(const std::filesystem::path& imagePath, int64_t nFileSize, bool bGenerateIfMissing)
{
    const std::string sKey = IdentityKey(imagePath, nFileSize);

    {
        const std::lock_guard<std::recursive_mutex> lock(mCacheMutex);
        auto findIt = mKeyToThumbEntry.find(sKey);
        if (findIt != mKeyToThumbEntry.end())
        {
            Touch(findIt);
            return findIt->second.thumb;
        }
    }

    // Not in memory, so see if it is on disk. Read outside the lock, which a window thread may want.
    std::filesystem::path thumbPath(ThumbFilePath(mThumbCachePath, sKey));
    std::error_code ecThere;
    if (mbInitted && std::filesystem::exists(thumbPath, ecThere))
    {
        tZBufferPtr thumb(new ZBuffer());
        if (thumb->LoadBuffer(thumbPath.string()))
        {
            ZDEBUG_OUT("Loaded thumb for image:", imagePath, "\n");
            std::error_code ec;
            const auto written = std::filesystem::last_write_time(thumbPath, ec);
            const std::lock_guard<std::recursive_mutex> lock(mCacheMutex);
            ZThumbEntry& entry = mKeyToThumbEntry[sKey];
            entry.thumb = thumb;
            entry.writeTime = written;
            entry.lastUsedTick = ++mnTick;
            EvictIfOverCap();
            return thumb;
        }

        // A file that exists but won't load is corrupt. Removed so that it isn't tried again forever and
        // doesn't block a new one.
        std::error_code ec;
        std::filesystem::remove(thumbPath, ec);
    }

    if (bGenerateIfMissing)
    {
        // Only kThumbHeight rows are needed, so a JPEG is decoded at a reduced DCT scale: no less than
        // kThumbHeight tall, width unconstrained.
        tZBufferPtr original(new ZBuffer());
        if (original->LoadBuffer(imagePath.string(), 1LL << 20, kThumbHeight))
            return Add(imagePath, nFileSize, original);
    }

    return nullptr;
}
