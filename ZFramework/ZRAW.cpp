#include "ZRAW.h"
#include <cmath>
#include <ctime>
#include <set>
#include "ZByteReader.h"
#include "zhelpers/StringHelpers.h"

using namespace std;

namespace
{
    const size_t kMaxPreviewBytes = 200 * 1024 * 1024;
    const size_t kMaxExifValue = 4096;

    // A JPEG somewhere in the file, once its header has been read.
    struct Candidate
    {
        uint64_t    nOffset = 0;
        uint64_t    nBytes = 0;
        int64_t     nWidth = 0;
        int64_t     nHeight = 0;
        uint64_t    nExif = 0;          // its Exif segment, from "Exif\0\0" on
        size_t      nExifBytes = 0;
    };

    struct Entry
    {
        uint32_t    nTag = 0;
        uint32_t    nType = 0;
        uint32_t    nCount = 0;
        uint64_t    nData = 0;          // where the values are, in the file
        uint64_t    nBytes = 0;
    };

    // One TIFF structure: offsets in it count from nBase.
    struct Tiff
    {
        ZByteReader&    file;
        uint64_t        nBase = 0;
        bool            bIntel = true;

        bool Open(uint64_t nAt)
        {
            uint8_t head[4] = {};
            if (!file.Read(nAt, head, 4))
                return false;
            nBase = nAt;
            bIntel = head[0] == 'I' && head[1] == 'I';
            if (!bIntel && !(head[0] == 'M' && head[1] == 'M'))
                return false;
            const uint32_t nMagic = file.U16(nAt + 2, bIntel);
            return nMagic == 0x2a || nMagic == 0x55 || nMagic == 0x4f52 || nMagic == 0x5352;    // TIFF, Panasonic, Olympus (two)
        }

        uint64_t First() { return file.U32(nBase + 4, bIntel); }

        // The entries at an offset from the base, and the offset of the next directory (0: none).
        bool Directory(uint64_t nOffset, vector<Entry>& entries, uint64_t& nNext)
        {
            static const uint32_t kTypeBytes[] = { 0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4 };

            entries.clear();
            nNext = 0;
            const uint64_t nAt = nBase + nOffset;
            const uint32_t nCount = file.U16(nAt, bIntel);
            if (nOffset == 0 || nCount == 0 || nCount > 1024)
                return false;

            for (uint32_t i = 0; i < nCount; i++)
            {
                const uint64_t nEntry = nAt + 2 + (uint64_t)i * 12;
                Entry e;
                e.nTag = file.U16(nEntry, bIntel);
                e.nType = file.U16(nEntry + 2, bIntel);
                e.nCount = file.U32(nEntry + 4, bIntel);
                if (e.nType == 0 || e.nType >= size(kTypeBytes))
                    continue;
                e.nBytes = (uint64_t)e.nCount * kTypeBytes[e.nType];
                e.nData = e.nBytes <= 4 ? nEntry + 8 : nBase + file.U32(nEntry + 8, bIntel);
                if (e.nBytes > file.Size() || e.nData > file.Size() - e.nBytes)
                    continue;
                entries.push_back(e);
            }
            nNext = file.U32(nAt + 2 + (uint64_t)nCount * 12, bIntel);
            return true;
        }

        uint32_t Value(const Entry& e, uint32_t n = 0)
        {
            if (n >= e.nCount)
                return 0;
            if (e.nType == 3)
                return file.U16(e.nData + n * 2, bIntel);
            if (e.nType == 4 || e.nType == 13)
                return file.U32(e.nData + (uint64_t)n * 4, bIntel);
            return 0;
        }
    };

    const Entry* Find(const vector<Entry>& entries, uint32_t nTag)
    {
        for (const Entry& e : entries)
        {
            if (e.nTag == nTag)
                return &e;
        }
        return nullptr;
    }

    // The header of a JPEG libjpeg can decode to a picture. RAW data is often a JPEG too, but a lossless
    // one (SOF3), and so is not taken.
    bool ReadHeader(ZByteReader& file, uint64_t nOffset, uint64_t nBytes, Candidate& c)
    {
        if (nOffset >= file.Size() || nBytes < 128)
            return false;
        nBytes = min(nBytes, file.Size() - nOffset);
        if (nBytes > kMaxPreviewBytes || file.U16(nOffset, false) != 0xffd8)
            return false;

        c.nOffset = nOffset;
        c.nBytes = nBytes;
        uint64_t nAt = 2;
        for (int nSegment = 0; nSegment < 256 && nAt + 4 <= nBytes; nSegment++)
        {
            const uint32_t nMarker = file.U16(nOffset + nAt, false);
            if (nMarker == 0xffff)
            {
                nAt++;                      // fill
                continue;
            }
            const uint32_t nLength = file.U16(nOffset + nAt + 2, false);
            if (nMarker < 0xffc0 || nMarker == 0xffda || nMarker == 0xffd9 || nLength < 2)
                return false;

            uint8_t head[8] = {};
            if (nMarker >= 0xffc0 && nMarker <= 0xffcf && nMarker != 0xffc4 && nMarker != 0xffc8 && nMarker != 0xffcc)
            {
                if (nMarker > 0xffc2 || !file.Read(nOffset + nAt + 4, head, 6))
                    return false;
                c.nHeight = (head[1] << 8) | head[2];
                c.nWidth = (head[3] << 8) | head[4];
                return head[0] == 8 && head[5] == 3 && c.nWidth > 0 && c.nHeight > 0;
            }
            if (nMarker == 0xffe1 && c.nExif == 0 && nLength > 16 && file.Read(nOffset + nAt + 4, head, 6) && memcmp(head, "Exif\0\0", 6) == 0)
            {
                c.nExif = nOffset + nAt + 4;
                c.nExifBytes = nLength - 2;
            }
            nAt += 2 + (uint64_t)nLength;
        }
        return false;
    }

    class Container
    {
    public:
        explicit Container(const filesystem::path& path) : mFile(path) {}

        bool Read()
        {
            uint8_t head[16] = {};
            if (!mFile.Read(0, head, sizeof(head)))
                return false;

            if (memcmp(head, "FUJIFILMCCD-RAW ", 16) == 0)
                AddJPEG(mFile.U32(84, false), mFile.U32(88, false));
            else if (memcmp(head + 6, "HEAPCCDR", 8) == 0)
                ReadCRW();
            else if (memcmp(head + 4, "ftypcrx ", 8) == 0)
                ReadCR3();
            else
                ReadTIFF();

            if (mJPEGs.empty() && !mbExif)
                return false;

            // What the RAW itself doesn't say the JPEG does: a RAF has no EXIF of its own.
            if (const Candidate* pLargest = Largest(true); pLargest && (!mbExif || mInfo.Model.empty() || mInfo.DateTimeOriginal.empty()))
            {
                vector<uint8_t> segment;
                easyexif::EXIFInfo info;
                if (mFile.Read(pLargest->nExif, segment, pLargest->nExifBytes) && info.parseFromEXIFSegment(segment.data(), (unsigned)segment.size()) == PARSE_EXIF_SUCCESS)
                {
                    if (mInfo.Orientation != 0)
                        info.Orientation = mInfo.Orientation;
                    if (info.Model.empty())
                    {
                        info.Make = mInfo.Make;
                        info.Model = mInfo.Model;
                    }
                    mInfo = info;
                    mbExif = true;
                }
            }
            return true;
        }

        const Candidate* Largest(bool bWithExif = false) const
        {
            const Candidate* pBest = nullptr;
            for (const Candidate& c : mJPEGs)
            {
                if ((!bWithExif || c.nExif != 0) && (!pBest || c.nWidth * c.nHeight > pBest->nWidth * pBest->nHeight))
                    pBest = &c;
            }
            return pBest;
        }

        // The smallest that fills the box (as encoded) and shows the same as the largest: the tiny ones
        // are often another shape, with bars.
        const Candidate* Filling(int64_t nFitWidth, int64_t nFitHeight) const
        {
            const Candidate* pLargest = Largest();
            if (!pLargest || nFitWidth <= 0 || nFitHeight <= 0)
                return pLargest;

            const double fAspect = (double)pLargest->nWidth / (double)pLargest->nHeight;
            const double fScale = min((double)nFitWidth / (double)pLargest->nWidth, (double)nFitHeight / (double)pLargest->nHeight);
            const Candidate* pBest = pLargest;
            for (const Candidate& c : mJPEGs)
            {
                if (fabs((double)c.nWidth / (double)c.nHeight / fAspect - 1.0) < 0.01 && (double)c.nWidth >= (double)pLargest->nWidth * fScale - 1.0 && c.nWidth < pBest->nWidth)
                    pBest = &c;
            }
            return pBest;
        }

        ZByteReader             mFile;
        easyexif::EXIFInfo      mInfo;
        bool                    mbExif = false;

    private:
        void AddJPEG(uint64_t nOffset, uint64_t nBytes)
        {
            for (const Candidate& have : mJPEGs)
            {
                if (have.nOffset == nOffset)
                    return;
            }
            Candidate c;
            if (ReadHeader(mFile, nOffset, nBytes, c))
                mJPEGs.push_back(c);
        }

        // The JPEG in a box that starts with a few numbers.
        void AddJPEGWithin(uint64_t nFrom, uint64_t nTo)
        {
            for (uint64_t n = nFrom; n < nFrom + 64 && n + 128 < nTo; n++)
            {
                if (mFile.U16(n, false) == 0xffd8)
                {
                    AddJPEG(n, nTo - n);
                    return;
                }
            }
        }

        // easyexif reads an Exif segment, not a RAW file, so the directories it knows are put together
        // into one: small, whatever the RAW's own magic number, and with the offsets made good.
        void ParseExif(Tiff& main, const vector<Entry>& ifd0, Tiff& exif, const vector<Entry>& exifIFD, Tiff& gps, const vector<Entry>& gpsIFD)
        {
            const bool bIntel = main.bIntel;
            vector<uint8_t> out = { 'E', 'x', 'i', 'f', 0, 0, (uint8_t)(bIntel ? 'I' : 'M'), (uint8_t)(bIntel ? 'I' : 'M') };
            const size_t kStart = 6;

            auto Put16 = [&](uint32_t n)
            {
                out.push_back((uint8_t)(bIntel ? n : n >> 8));
                out.push_back((uint8_t)(bIntel ? n >> 8 : n));
            };
            auto Set32 = [&](size_t nAt, uint32_t n)
            {
                for (int i = 0; i < 4; i++)
                    out[nAt + i] = (uint8_t)(n >> (bIntel ? i * 8 : 24 - i * 8));
            };
            auto Put32 = [&](uint32_t n)
            {
                out.resize(out.size() + 4);
                Set32(out.size() - 4, n);
            };

            // pLinks: the tags whose offsets are filled in later
            auto PutDirectory = [&](Tiff& from, const vector<Entry>& entries, const vector<uint32_t>& links, size_t* pLinks)
            {
                vector<Entry> keep;
                for (const Entry& e : entries)
                {
                    const bool bLarge = e.nBytes > kMaxExifValue || e.nTag == 0x927c;      // the maker's own notes
                    if (from.bIntel == bIntel && !bLarge && e.nTag != 0x8769 && e.nTag != 0x8825 && e.nTag != 0x014a && e.nTag != 0xa005)
                        keep.push_back(e);
                }

                Put16((uint32_t)(keep.size() + links.size()));
                const size_t nEntries = out.size();
                out.resize(nEntries + (keep.size() + links.size()) * 12 + 4);
                size_t nAt = nEntries;
                for (const Entry& e : keep)
                {
                    vector<uint8_t> value;
                    if (e.nBytes > 0)
                        mFile.Read(e.nData, value, (size_t)e.nBytes);

                    const uint32_t head = bIntel ? e.nTag | (e.nType << 16) : (e.nTag << 16) | e.nType;
                    Set32(nAt, head);
                    Set32(nAt + 4, e.nCount);
                    if (value.size() <= 4)
                        copy(value.begin(), value.end(), out.begin() + nAt + 8);
                    else
                    {
                        Set32(nAt + 8, (uint32_t)(out.size() - kStart));
                        out.insert(out.end(), value.begin(), value.end());
                        if (out.size() & 1)
                            out.push_back(0);
                    }
                    nAt += 12;
                }
                for (size_t i = 0; i < links.size(); i++, nAt += 12)
                {
                    Set32(nAt, bIntel ? links[i] | (4u << 16) : (links[i] << 16) | 4u);
                    Set32(nAt + 4, 1);
                    pLinks[i] = nAt + 8;
                }
            };

            Put16(0x2a);
            Put32(8);

            vector<uint32_t> links;
            if (!exifIFD.empty())
                links.push_back(0x8769);
            if (!gpsIFD.empty())
                links.push_back(0x8825);
            size_t link[2] = {};
            PutDirectory(main, ifd0, links, link);
            size_t nLink = 0;
            if (!exifIFD.empty())
            {
                Set32(link[nLink++], (uint32_t)(out.size() - kStart));
                PutDirectory(exif, exifIFD, {}, nullptr);
            }
            if (!gpsIFD.empty())
            {
                Set32(link[nLink], (uint32_t)(out.size() - kStart));
                PutDirectory(gps, gpsIFD, {}, nullptr);
            }

            easyexif::EXIFInfo info;
            if (info.parseFromEXIFSegment(out.data(), (unsigned)out.size()) == PARSE_EXIF_SUCCESS)
            {
                mInfo = info;
                mbExif = true;
            }
        }

        // Olympus keeps the JPEG where only its maker notes say. Newer notes count offsets from their
        // own start, older ones from the file's.
        void ReadOlympusNotes(Tiff& tiff, const Entry& notes)
        {
            uint8_t head[16] = {};
            if (!mFile.Read(notes.nData, head, sizeof(head)))
                return;

            Tiff maker{ mFile, notes.nData, tiff.bIntel };
            uint64_t nFirst = 0;
            if (memcmp(head, "OLYMPUS\0", 8) == 0)
                nFirst = 12;
            else if (memcmp(head, "OM SYSTEM\0", 10) == 0)
                nFirst = 16;
            else if (memcmp(head, "OLYMP\0", 6) == 0)
            {
                maker.nBase = tiff.nBase;
                nFirst = notes.nData - tiff.nBase + 8;
            }
            else
                return;

            vector<Entry> entries;
            uint64_t nNext = 0;
            if (!maker.Directory(nFirst, entries, nNext))
                return;
            const Entry* pSettings = Find(entries, 0x2020);
            if (!pSettings)
                return;
            const uint64_t nSettings = pSettings->nBytes > 4 ? pSettings->nData - maker.nBase : mFile.U32(pSettings->nData, maker.bIntel);
            if (!maker.Directory(nSettings, entries, nNext))
                return;
            const Entry* pStart = Find(entries, 0x0101);
            const Entry* pLength = Find(entries, 0x0102);
            if (pStart && pLength)
                AddJPEG(maker.nBase + maker.Value(*pStart), maker.Value(*pLength));
        }

        void ReadTIFF()
        {
            Tiff tiff{ mFile };
            if (!tiff.Open(0))
                return;

            vector<uint64_t> todo{ tiff.First() };
            set<uint64_t> seen;
            vector<Entry> ifd0;
            vector<Entry> entries;
            while (!todo.empty() && seen.size() < 64)
            {
                const uint64_t nOffset = todo.back();
                todo.pop_back();
                uint64_t nNext = 0;
                if (!seen.insert(nOffset).second || !tiff.Directory(nOffset, entries, nNext))
                    continue;
                if (ifd0.empty())
                    ifd0 = entries;
                if (nNext != 0)
                    todo.push_back(nNext);

                if (const Entry* pSubs = Find(entries, 0x014a))
                {
                    for (uint32_t i = 0; i < min(pSubs->nCount, 16u); i++)
                        todo.push_back(tiff.Value(*pSubs, i));
                }

                const Entry* pStart = Find(entries, 0x0201);
                const Entry* pLength = Find(entries, 0x0202);
                if (pStart && pLength)
                    AddJPEG(tiff.nBase + tiff.Value(*pStart), tiff.Value(*pLength));

                const Entry* pCompression = Find(entries, 0x0103);
                pStart = Find(entries, 0x0111);
                pLength = Find(entries, 0x0117);
                if (pStart && pLength && pStart->nCount == 1 && pCompression && (tiff.Value(*pCompression) == 6 || tiff.Value(*pCompression) == 7))
                    AddJPEG(tiff.nBase + tiff.Value(*pStart), tiff.Value(*pLength));

                if (const Entry* pPanasonic = Find(entries, 0x002e))
                    AddJPEG(pPanasonic->nData, pPanasonic->nBytes);
            }

            uint64_t nNext = 0;
            vector<Entry> exif;
            vector<Entry> gps;
            if (const Entry* pExif = Find(ifd0, 0x8769))
                tiff.Directory(tiff.Value(*pExif), exif, nNext);
            if (const Entry* pGPS = Find(ifd0, 0x8825))
                tiff.Directory(tiff.Value(*pGPS), gps, nNext);
            if (const Entry* pNotes = Find(exif, 0x927c))
                ReadOlympusNotes(tiff, *pNotes);
            ParseExif(tiff, ifd0, tiff, exif, tiff, gps);
        }

        // Canon's newer RAW is a media file: a track per picture, the first a full-size JPEG, with the EXIF
        // as a TIFF per directory.
        void ReadCR3()
        {
            Tiff cmt[3] = { { mFile }, { mFile }, { mFile } };
            vector<Entry> entries[3];
            auto ReadCMT = [&](int n, const ZMediaBox& box)
            {
                uint64_t nNext = 0;
                if (cmt[n].Open(box.nFrom))
                    cmt[n].Directory(cmt[n].First(), entries[n], nNext);
            };

            ZForEachBox(mFile, 0, mFile.Size(), [&](const ZMediaBox& box)
            {
                if (box.nType == ZBoxType("uuid"))
                {
                    // the 1620 x 1080 one, in a box of its own after eight bytes
                    ZForEachBox(mFile, box.nFrom + 16 + 8, box.nTo, [&](const ZMediaBox& inner)
                    {
                        if (inner.nType == ZBoxType("PRVW"))
                            AddJPEGWithin(inner.nFrom, inner.nTo);
                        return inner.nType == ZBoxType("PRVW");
                    });
                }
                else if (box.nType == ZBoxType("moov"))
                {
                    ZForEachBox(mFile, box.nFrom, box.nTo, [&](const ZMediaBox& inner)
                    {
                        if (inner.nType == ZBoxType("uuid"))
                        {
                            ZForEachBox(mFile, inner.nFrom + 16, inner.nTo, [&](const ZMediaBox& canon)
                            {
                                if (canon.nType == ZBoxType("CMT1"))
                                    ReadCMT(0, canon);
                                else if (canon.nType == ZBoxType("CMT2"))
                                    ReadCMT(1, canon);
                                else if (canon.nType == ZBoxType("CMT4"))
                                    ReadCMT(2, canon);
                                else if (canon.nType == ZBoxType("THMB"))
                                    AddJPEGWithin(canon.nFrom, canon.nTo);
                                return true;
                            });
                        }
                        else if (inner.nType == ZBoxType("trak"))
                            ReadTrack(inner);
                        return true;
                    });
                }
                return true;
            });

            if (!entries[0].empty())
                ParseExif(cmt[0], entries[0], cmt[1], entries[1], cmt[2], entries[2]);
        }

        void ReadTrack(const ZMediaBox& track)
        {
            uint64_t nOffset = 0;
            uint64_t nBytes = 0;
            int nDepth = 0;
            function<bool(const ZMediaBox&)> onBox = [&](const ZMediaBox& box)
            {
                if (box.nType == ZBoxType("mdia") || box.nType == ZBoxType("minf") || box.nType == ZBoxType("stbl"))
                {
                    if (++nDepth < 8)
                        ZForEachBox(mFile, box.nFrom, box.nTo, onBox);
                    nDepth--;
                }
                else if (box.nType == ZBoxType("stsz"))
                {
                    nBytes = mFile.U32(box.nFrom + 4, false);       // one size for all, or a list
                    if (nBytes == 0)
                        nBytes = mFile.U32(box.nFrom + 12, false);
                }
                else if (box.nType == ZBoxType("co64"))
                    nOffset = mFile.BE64(box.nFrom + 8);
                else if (box.nType == ZBoxType("stco"))
                    nOffset = mFile.U32(box.nFrom + 8, false);
                return true;
            };
            ZForEachBox(mFile, track.nFrom, track.nTo, onBox);
            if (nOffset != 0 && nBytes != 0)
                AddJPEG(nOffset, nBytes);
        }

        // Canon's oldest, nested heaps with their directory at the end. It has no EXIF: the camera, the time
        // and the exposure are records of their own.
        void ReadCRW()
        {
            const bool bIntel = mFile.U16(0, false) == 0x4949;
            ReadHeap(mFile.U32(2, bIntel), mFile.Size(), bIntel, 0);
            mbExif = !mInfo.Model.empty();
        }

        void ReadHeap(uint64_t nFrom, uint64_t nTo, bool bIntel, int nDepth)
        {
            if (nDepth > 8 || ++mnHeaps > 256 || nTo > mFile.Size() || nFrom + 4 > nTo)
                return;
            const uint64_t nDirectory = nFrom + mFile.U32(nTo - 4, bIntel);
            const uint32_t nCount = mFile.U16(nDirectory, bIntel);
            if (nDirectory >= nTo || nCount > 512)
                return;

            for (uint32_t i = 0; i < nCount; i++)
            {
                const uint64_t nEntry = nDirectory + 2 + (uint64_t)i * 10;
                const uint32_t nTag = mFile.U16(nEntry, bIntel);
                const bool bInline = (nTag & 0xc000) == 0x4000;
                const uint64_t nBytes = bInline ? 8 : mFile.U32(nEntry + 2, bIntel);
                const uint64_t nData = bInline ? nEntry + 2 : nFrom + mFile.U32(nEntry + 6, bIntel);
                if (nData > nTo || nBytes > nTo - nData)
                    continue;

                const uint32_t nKind = nTag & 0x3fff;
                if (!bInline && ((nTag & 0x3800) == 0x2800 || (nTag & 0x3800) == 0x3000))
                    ReadHeap(nData, nData + nBytes, bIntel, nDepth + 1);
                else if (nKind == 0x2007)
                    AddJPEG(nData, nBytes);
                else if (nKind == 0x080a)
                {
                    vector<uint8_t> names;                      // the maker, then the model, each to its own zero
                    if (nBytes > 0 && nBytes < 256 && mFile.Read(nData, names, (size_t)nBytes))
                    {
                        names.push_back(0);
                        names.push_back(0);
                        mInfo.Make = (const char*)names.data();
                        if (mInfo.Make.size() + 1 < names.size())
                            mInfo.Model = (const char*)names.data() + mInfo.Make.size() + 1;
                    }
                }
                else if (nKind == 0x180e)
                {
                    const time_t nTime = (time_t)mFile.U32(nData, bIntel);      // the camera's clock, as if it were UTC
                    tm t = {};
#ifdef _WIN32
                    const bool bTime = gmtime_s(&t, &nTime) == 0;
#else
                    const bool bTime = gmtime_r(&nTime, &t) != nullptr;
#endif
                    char s[32] = {};
                    if (nTime != 0 && bTime && strftime(s, sizeof(s), "%Y:%m:%d %H:%M:%S", &t) > 0)
                    {
                        mInfo.DateTime = s;
                        mInfo.DateTimeOriginal = s;
                        mInfo.DateTimeDigitized = s;
                    }
                }
                else if (nKind == 0x1810 && nBytes >= 16)
                {
                    const uint32_t nDegrees = mFile.U32(nData + 12, bIntel);
                    mInfo.Orientation = nDegrees == 90 ? 6 : nDegrees == 180 ? 3 : nDegrees == 270 ? 8 : 1;
                }
                else if (nKind == 0x1818 && nBytes >= 12)
                {
                    float shutter = 0.0f;                       // both in APEX units
                    float aperture = 0.0f;
                    const uint32_t nShutter = mFile.U32(nData + 4, bIntel);
                    const uint32_t nAperture = mFile.U32(nData + 8, bIntel);
                    memcpy(&shutter, &nShutter, 4);
                    memcpy(&aperture, &nAperture, 4);
                    if (isfinite(shutter) && fabs(shutter) < 20.0f)
                        mInfo.ExposureTime = pow(2.0, -(double)shutter);
                    if (isfinite(aperture) && aperture > 0.0f && aperture < 16.0f)
                        mInfo.FNumber = pow(2.0, (double)aperture / 2.0);
                }
            }
        }

        vector<Candidate>       mJPEGs;
        int                     mnHeaps = 0;    // read so far: a damaged file can hold one inside itself
    };
}

bool ZRAW::IsRAW(const std::string& sFilename)
{
    static const char* const kExtensions[] = { ".cr3", ".cr2", ".crw", ".dng", ".nef", ".arw", ".raf", ".orf", ".rw2", ".pef", ".srw" };
    string sExt(filesystem::path(sFilename).extension().string());
    SH::make_lower(sExt);
    return any_of(begin(kExtensions), end(kExtensions), [&](const char* s) { return sExt == s; });
}

bool ZRAW::ReadPreview(const std::string& sFilename, Preview& preview, easyexif::EXIFInfo& info, int64_t nFitWidth, int64_t nFitHeight)
{
    Container container{ filesystem::path(sFilename) };
    if (!container.Read())
        return false;
    info = container.mInfo;

    if (info.Orientation >= 5 && info.Orientation <= 8)
        swap(nFitWidth, nFitHeight);
    const Candidate* pLargest = container.Largest();
    const Candidate* pChosen = container.Filling(nFitWidth, nFitHeight);
    if (!pLargest || !pChosen || !container.mFile.Read(pChosen->nOffset, preview.jpeg, (size_t)pChosen->nBytes))
        return false;
    preview.nWidth = pLargest->nWidth;
    preview.nHeight = pLargest->nHeight;
    return true;
}

bool ZRAW::ReadEXIF(const std::string& sFilename, easyexif::EXIFInfo& info)
{
    Container container{ filesystem::path(sFilename) };
    if (!container.Read() || !container.mbExif)
        return false;
    info = container.mInfo;
    return true;
}
