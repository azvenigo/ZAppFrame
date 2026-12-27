// The clipboard off Windows: SDL's, for ZInput.
//
// SDL's clipboard belongs to the main thread, and ours is asked for from a window's. So each call is
// handed to the main thread, and the caller waits for it, though not for ever: the main thread may be
// closing the app.

#ifndef _WIN32

#include "ZInput.h"
#include "ZBuffer.h"
#include "ZPNG.h"
#include <SDL3/SDL.h>
#include <chrono>
#include <functional>
#include <future>
#include <thread>

#ifdef __APPLE__
#include <ImageIO/ImageIO.h>
#include <objc/message.h>
#include <objc/runtime.h>
#endif

using namespace std;

namespace
{
    template <typename T> T OnMainThread(function<T()> work)
    {
        if (SDL_IsMainThread())
            return work();

        // Its own copy of everything, as it may still run after we have stopped waiting.
        auto pTask = make_unique<packaged_task<T()>>(std::move(work));
        future<T> result = pTask->get_future();
        const auto Run = [](void* p)
        {
            const unique_ptr<packaged_task<T()>> pRun((packaged_task<T()>*)p);
            (*pRun)();
        };
        if (!SDL_RunOnMainThread(Run, pTask.get(), false))
            return T();
        pTask.release();

        return result.wait_for(chrono::seconds(5)) == future_status::ready ? result.get() : T();
    }

    // Empty when the clipboard has nothing of that type.
    vector<uint8_t> Read(const char* pType)
    {
        size_t nSize = 0;
        void* pData = SDL_GetClipboardData(pType, &nSize);
        vector<uint8_t> data;
        if (pData && nSize > 0)
            data.assign((const uint8_t*)pData, (const uint8_t*)pData + nSize);
        SDL_free(pData);
        return data;
    }

    // Without reading it: SDL_HasClipboardData fetches the whole thing on X11.
    bool Has(const char* pType)
    {
#ifdef __APPLE__
        return SDL_HasClipboardData(pType);
#else
        size_t nCount = 0;
        char** ppTypes = SDL_GetClipboardMimeTypes(&nCount);
        bool bHas = false;
        for (size_t i = 0; ppTypes && i < nCount; i++)
            bHas = bHas || strcmp(ppTypes[i], pType) == 0;
        SDL_free(ppTypes);
        return bHas;
#endif
    }

    // In the order they are asked for. TIFF is what a Mac's own apps copy.
    const char* const kPictureTypes[] =
    {
        "image/png",
#ifdef __APPLE__
        "public.tiff",
#endif
        "image/bmp", "image/jpeg",
    };

    // A picture of ours on the clipboard. It is made into a PNG on a thread of its own, so that copying
    // a large photo takes no time; whoever pastes before that is done waits for it.
    struct Copied
    {
        tZBufferPtr                     pPicture;
        shared_future<vector<uint8_t>>  png;
    };
    shared_ptr<Copied> gpCopied;        // main thread only

    vector<uint8_t> ToPNG(const tZBufferPtr& pPicture)
    {
        const ZRect r(pPicture->GetArea());
        const uint32_t* pPixels = pPicture->GetPixels();
        const size_t nCount = (size_t)(r.Width() * r.Height());

        bool bAlpha = false;
        for (size_t i = 0; i < nCount && !bAlpha; i++)
            bAlpha = ARGB_A(pPixels[i]) != 0xff;

        ZPNG::Raw raw;
        raw.nWidth = (uint32_t)r.Width();
        raw.nHeight = (uint32_t)r.Height();
        raw.nBitDepth = 8;
        raw.nColorType = bAlpha ? 6 : 2;
        raw.pixels.resize((size_t)(raw.Stride() * raw.nHeight));
        uint8_t* pDst = raw.pixels.data();
        for (size_t i = 0; i < nCount; i++)
        {
            *pDst++ = (uint8_t)ARGB_R(pPixels[i]);
            *pDst++ = (uint8_t)ARGB_G(pPixels[i]);
            *pDst++ = (uint8_t)ARGB_B(pPixels[i]);
            if (bAlpha)
                *pDst++ = (uint8_t)ARGB_A(pPixels[i]);
        }

        vector<uint8_t> png;
        string sError;
        if (!ZPNG::Encode(raw, png, sError, ZPNG::kFastCompression))
            ZERROR("ERROR: Couldn't make a PNG for the clipboard: ", sError, "\n");
        return png;
    }

    const void* SDLCALL OnAsked(void* pData, const char* pType, size_t* pSize)
    {
        *pSize = 0;
        if (!pType || strcmp(pType, "image/png") != 0)
            return nullptr;
        const vector<uint8_t>& png = ((Copied*)pData)->png.get();
        *pSize = png.size();
        return png.empty() ? nullptr : png.data();
    }

    void SDLCALL OnReplaced(void* pData)
    {
        if (gpCopied.get() == pData)
            gpCopied.reset();
    }

#ifdef __APPLE__
    vector<uint8_t> TIFFToPNG(const vector<uint8_t>& tiff)
    {
        vector<uint8_t> png;
        CFDataRef in = CFDataCreate(nullptr, tiff.data(), (CFIndex)tiff.size());
        CFMutableDataRef out = CFDataCreateMutable(nullptr, 0);
        CGImageSourceRef source = CGImageSourceCreateWithData(in, nullptr);
        CGImageDestinationRef dest = CGImageDestinationCreateWithData(out, CFSTR("public.png"), 1, nullptr);
        if (source && dest && CGImageSourceGetCount(source) > 0)
        {
            CGImageDestinationAddImageFromSource(dest, source, 0, nullptr);
            if (CGImageDestinationFinalize(dest))
                png.assign(CFDataGetBytePtr(out), CFDataGetBytePtr(out) + CFDataGetLength(out));
        }
        if (dest)
            CFRelease(dest);
        if (source)
            CFRelease(source);
        CFRelease(out);
        CFRelease(in);
        return png;
    }
#endif

    // file:///home/me/a%20b.jpg -> /home/me/a b.jpg; empty for anything that isn't a file here.
    string PathOfURI(const string& sURI)
    {
        const string kFile("file://");
        if (sURI.rfind(kFile, 0) != 0)
            return {};
        const size_t nPath = sURI.find('/', kFile.length());        // past a host, which is this one
        if (nPath == string::npos)
            return {};

        string sPath;
        for (size_t i = nPath; i < sURI.length(); i++)
        {
            if (sURI[i] == '%' && i + 2 < sURI.length() && isxdigit((uint8_t)sURI[i + 1]) && isxdigit((uint8_t)sURI[i + 2]))
            {
                sPath += (char)stoi(sURI.substr(i + 1, 2), nullptr, 16);
                i += 2;
            }
            else
            {
                sPath += sURI[i];
            }
        }
        return sPath;
    }

    string ReadText()
    {
        char* pText = SDL_GetClipboardText();
        const string sText(pText ? pText : "");
        SDL_free(pText);
        return sText;
    }
}

string ZInput::GetClipboard()
{
    return OnMainThread<string>(ReadText);
}

bool ZInput::SetClipboard(const string& sText)
{
    return OnMainThread<bool>([sText]
    {
        if (SDL_SetClipboardText(sText.c_str()))
            return true;
        ZERROR("ERROR: Couldn't copy text: ", SDL_GetError(), "\n");
        return false;
    });
}

bool ZInput::SetClipboard(ZBuffer* pBuffer)
{
    if (!pBuffer || !pBuffer->GetPixels())
        return false;

    const shared_ptr<Copied> pCopied = make_shared<Copied>();
    pCopied->pPicture.reset(new ZBuffer());
    if (!pCopied->pPicture->Init(pBuffer->GetArea().Width(), pBuffer->GetArea().Height()))
        return false;
    memcpy(pCopied->pPicture->GetPixels(), pBuffer->GetPixels(), (size_t)(pBuffer->GetArea().Width() * pBuffer->GetArea().Height()) * 4);
    pCopied->pPicture->mbHasAlphaPixels = pBuffer->mbHasAlphaPixels;

    // Not std::async, whose future would hold up whoever drops it until the PNG is done.
    packaged_task<vector<uint8_t>()> encode([pPicture = pCopied->pPicture] { return ToPNG(pPicture); });
    pCopied->png = encode.get_future().share();
    thread(std::move(encode)).detach();

    return OnMainThread<bool>([pCopied]
    {
        const char* const kTypes[] = { "image/png" };
        if (!SDL_SetClipboardData(OnAsked, OnReplaced, pCopied.get(), kTypes, size(kTypes)))
        {
            ZERROR("ERROR: Couldn't copy a picture: ", SDL_GetError(), "\n");
            return false;
        }
        gpCopied = pCopied;     // after: SDL lets go of the last one in there
        return true;
    });
}

bool ZInput::HasClipboardImage()
{
    return OnMainThread<bool>([]
    {
        for (const char* pType : kPictureTypes)
        {
            if (Has(pType))
                return true;
        }
        return false;
    });
}

bool ZInput::GetClipboardImage(ZBuffer& image)
{
    struct Found
    {
        shared_ptr<Copied>  pOurs;
        vector<uint8_t>     data;
        bool                bTIFF = false;
    };
    Found found = OnMainThread<Found>([]
    {
        Found f;
        f.pOurs = gpCopied;
        for (const char* pType : kPictureTypes)
        {
            if (f.pOurs || !f.data.empty())
                break;
            if (!Has(pType))
                continue;
            f.data = Read(pType);
            f.bTIFF = strcmp(pType, "public.tiff") == 0;
        }
        return f;
    });

    if (found.pOurs)
    {
        ZBuffer* pOurs = found.pOurs->pPicture.get();
        const ZRect r(pOurs->GetArea());
        if (!image.Init(r.Width(), r.Height()))
            return false;
        memcpy(image.GetPixels(), pOurs->GetPixels(), (size_t)(r.Width() * r.Height()) * 4);
        image.mbHasAlphaPixels = pOurs->mbHasAlphaPixels;
        return true;
    }

#ifdef __APPLE__
    if (found.bTIFF)
        found.data = TIFFToPNG(found.data);
#endif
    return !found.data.empty() && image.LoadFromData(found.data.data(), found.data.size());
}

vector<filesystem::path> ZInput::GetClipboardPaths()
{
    struct Found
    {
        string sURIs;
        string sText;
    };
    const Found found = OnMainThread<Found>([]
    {
        Found f;
        if (Has("text/uri-list"))
        {
            const vector<uint8_t> data = Read("text/uri-list");
            f.sURIs.assign(data.begin(), data.end());
        }
        if (f.sURIs.empty())
            f.sText = ReadText();
        return f;
    });

    vector<filesystem::path> paths;
    error_code ec;
    for (size_t nStart = 0; nStart < found.sURIs.length();)
    {
        size_t nEnd = found.sURIs.find_first_of(string("\r\n\0", 3), nStart);
        if (nEnd == string::npos)
            nEnd = found.sURIs.length();
        const string sPath = PathOfURI(found.sURIs.substr(nStart, nEnd - nStart));
        if (!sPath.empty())
            paths.push_back(sPath);
        nStart = nEnd + 1;
    }
    if (!paths.empty())
        return paths;

    const char* const kAround = " \t\r\n\"'";
    const size_t nFirst = found.sText.find_first_not_of(kAround);
    const size_t nLast = found.sText.find_last_not_of(kAround);
    if (nFirst == string::npos || found.sText.find_first_of("\r\n", nFirst) <= nLast)      // one line only
        return paths;

    string sPath = found.sText.substr(nFirst, nLast - nFirst + 1);
    if (sPath.rfind("file://", 0) == 0)
        sPath = PathOfURI(sPath);
    const filesystem::path path(sPath);
    if (path.is_absolute() && filesystem::exists(path, ec))
        paths.push_back(path);
    return paths;
}

uint32_t ZInput::ClipboardChange()
{
#ifdef __APPLE__
    // Asked of the system: SDL only looks when the window comes to the front.
    return OnMainThread<uint32_t>([]
    {
        const id pasteboard = ((id(*)(Class, SEL))objc_msgSend)(objc_getClass("NSPasteboard"), sel_registerName("generalPasteboard"));
        return (uint32_t)((long(*)(id, SEL))objc_msgSend)(pasteboard, sel_registerName("changeCount"));
    });
#else
    return mnClipboardChange;
#endif
}

#endif
