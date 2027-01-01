#include "ZOneInstance.h"

#include "ZMessageSystem.h"
#include "zhelpers/FileLogger.h"
#include "ZDebug.h"

#include <chrono>
#include <format>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#ifdef _WIN64
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
extern HWND ghWnd;
#elif !defined(__APPLE__)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

extern ZMessageSystem gMessageSystem;

using namespace std;

namespace
{
    namespace fs = std::filesystem;

    const char* const kSwitchFile = "oneinstance";
    const auto kStartupWait = chrono::seconds(10);      // for a copy that is starting just now

    fs::path    gFolder;        // empty: the app didn't opt in
    string      gsKey;          // the same for copies that answer each other

    string KeyFor(const string& s)
    {
        uint64_t n = 14695981039346656037ull;       // FNV-1a
        for (const char c : s)
            n = (n ^ (uint8_t)c) * 1099511628211ull;
        return std::format("ZOneInstance-{:016x}", n);
    }

    // What this copy was started on, whole, or empty if nothing. False if it was started with options, which
    // are for it alone.
    bool StartedOn(int argc, char* argv[], string& sPath)
    {
        for (int i = 1; i < argc; i++)
        {
            const string sArg(argv[i]);
            if (sArg.starts_with("-"))
                return false;
            if (sPath.empty() && !sArg.empty())
            {
                error_code ec;
                const fs::path whole(fs::absolute(fs::path(sArg), ec));
                sPath = ec ? sArg : whole.string();
            }
        }
        return true;
    }

    void Open(const string& sPath)
    {
        if (!sPath.empty())
            gMessageSystem.Post(ZMessage("drop_files", "path", sPath));
    }
}

void ZOneInstance::Init(const fs::path& appDataPath, const string& sVersion)
{
    error_code ec;
    gFolder = fs::weakly_canonical(appDataPath, ec);
    if (ec)
        gFolder = appDataPath;
    gsKey = KeyFor(gFolder.string() + "|" + sVersion);
}

bool ZOneInstance::OnlyOne()
{
#ifdef __APPLE__
    return false;
#else
    error_code ec;
    return !gFolder.empty() && fs::exists(gFolder / kSwitchFile, ec);
#endif
}

void ZOneInstance::SetOnlyOne(bool bOnlyOne)
{
    if (gFolder.empty())
        return;
    error_code ec;
    if (!bOnlyOne)
        fs::remove(gFolder / kSwitchFile, ec);
    else if (!ofstream(gFolder / kSwitchFile))
        ZERROR("Couldn't write ", (gFolder / kSwitchFile).string(), "\n");
}

#ifdef _WIN64

namespace
{
    const ULONG_PTR kCopyDataID = 0x5A4F4E45;
    HANDLE ghStarting = nullptr;        // held from before the window is made until it listens

    // Running as administrator was asked for, and a copy that isn't can't stand in for it. Marked on the window.
    bool IsElevated()
    {
        HANDLE hToken = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken))
            return false;
        TOKEN_ELEVATION elevation = {};
        DWORD nSize = 0;
        const bool bElevated = GetTokenInformation(hToken, TokenElevation, &elevation, sizeof(elevation), &nSize) && elevation.TokenIsElevated;
        CloseHandle(hToken);
        return bElevated;
    }

    wstring WideKey() { return wstring(gsKey.begin(), gsKey.end()); }

    void DoneStarting()
    {
        if (!ghStarting)
            return;
        ReleaseMutex(ghStarting);
        CloseHandle(ghStarting);
        ghStarting = nullptr;
    }
}

bool ZOneInstance::HandOver(int argc, char* argv[])
{
    string sPath;
    if (!OnlyOne() || !StartedOn(argc, argv, sPath))
        return false;

    // One at a time: several photos opened at once start as many copies.
    ghStarting = CreateMutexW(nullptr, FALSE, (L"Local\\" + WideKey()).c_str());
    if (ghStarting)
    {
        const DWORD nWait = WaitForSingleObject(ghStarting, (DWORD)chrono::milliseconds(kStartupWait).count());
        if (nWait != WAIT_OBJECT_0 && nWait != WAIT_ABANDONED)
        {
            CloseHandle(ghStarting);
            ghStarting = nullptr;
        }
    }

    // The frontmost first, if there are several.
    struct Search { wstring sKey; bool bElevated; vector<HWND> found; } search{ WideKey(), IsElevated(), {} };
    EnumWindows([](HWND hWnd, LPARAM lParam) -> BOOL
    {
        Search& s = *(Search*)lParam;
        const INT_PTR nMark = (INT_PTR)GetPropW(hWnd, s.sKey.c_str());
        if (nMark == 2 || (nMark == 1 && !s.bElevated))
            s.found.push_back(hWnd);
        return TRUE;
    }, (LPARAM)&search);

    for (HWND hWnd : search.found)
    {
        DWORD nProcess = 0;
        GetWindowThreadProcessId(hWnd, &nProcess);
        AllowSetForegroundWindow(nProcess);

        COPYDATASTRUCT data = { kCopyDataID, (DWORD)sPath.size(), sPath.data() };
        DWORD_PTR nTaken = 0;
        if (SendMessageTimeoutW(hWnd, WM_COPYDATA, 0, (LPARAM)&data, SMTO_ABORTIFHUNG, 5000, &nTaken) && nTaken == TRUE)
        {
            DoneStarting();
            return true;
        }
    }
    return false;
}

void ZOneInstance::Listen(bool bListen)
{
    if (gFolder.empty() || !ghWnd)
        return;
    if (bListen)
        SetPropW(ghWnd, WideKey().c_str(), (HANDLE)(INT_PTR)(IsElevated() ? 2 : 1));
    else
        RemovePropW(ghWnd, WideKey().c_str());
    DoneStarting();
}

bool ZOneInstance::Received(void* hWnd, intptr_t lParam)
{
    const COPYDATASTRUCT* pData = (const COPYDATASTRUCT*)lParam;
    if (gFolder.empty() || !pData || pData->dwData != kCopyDataID || !GetPropW((HWND)hWnd, WideKey().c_str()))
        return false;

    Open(pData->lpData ? string((const char*)pData->lpData, pData->cbData) : string());
    if (IsIconic((HWND)hWnd))
        ShowWindow((HWND)hWnd, SW_RESTORE);
    SetForegroundWindow((HWND)hWnd);
    return true;
}

#elif defined(__APPLE__)

bool ZOneInstance::HandOver(int, char*[]) { return false; }
void ZOneInstance::Listen(bool) {}

#else

// A folder only this user can look in, with a socket for each running copy, and a lock that the one starting holds.
namespace
{
    int         gnStarting = -1;
    std::mutex  gListenMutex;
    int         gnListen = -1;
    fs::path    gListenPath;

    fs::path SocketFolder()
    {
        const char* pRuntime = getenv("XDG_RUNTIME_DIR");
        fs::path folder((pRuntime && *pRuntime ? fs::path(pRuntime) : gFolder) / gsKey);
        mkdir(folder.c_str(), 0700);
        struct stat info = {};
        if (lstat(folder.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) || info.st_uid != getuid() || (info.st_mode & 077) != 0)
            return {};
        return folder;
    }

    bool Address(const fs::path& path, sockaddr_un& address)
    {
        address = {};
        address.sun_family = AF_UNIX;
        const string s(path.string());
        if (s.size() >= sizeof(address.sun_path))
            return false;
        memcpy(address.sun_path, s.c_str(), s.size() + 1);
        return true;
    }

    void SetTimeouts(int nSocket, int nSeconds)
    {
        const timeval wait = { nSeconds, 0 };
        setsockopt(nSocket, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof(wait));
        setsockopt(nSocket, SOL_SOCKET, SO_SNDTIMEO, &wait, sizeof(wait));
    }

    // The path and a zero, answered with a byte.
    bool Send(const fs::path& to, const string& sPath)
    {
        sockaddr_un address;
        const int nSocket = Address(to, address) ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
        if (nSocket < 0)
            return false;
        SetTimeouts(nSocket, 5);

        bool bTaken = false;
        if (connect(nSocket, (const sockaddr*)&address, sizeof(address)) == 0)
        {
            size_t nSent = 0;
            const size_t nAll = sPath.size() + 1;
            while (nSent < nAll)
            {
                const ssize_t n = send(nSocket, sPath.c_str() + nSent, nAll - nSent, MSG_NOSIGNAL);
                if (n <= 0)
                    break;
                nSent += (size_t)n;
            }
            char c = 0;
            bTaken = nSent == nAll && recv(nSocket, &c, 1, 0) == 1 && c == 1;
        }
        else if (errno == ECONNREFUSED)
        {
            unlink(to.c_str());         // left by one that ended without closing
        }
        close(nSocket);
        return bTaken;
    }

    void DoneStarting()
    {
        if (gnStarting >= 0)
            close(gnStarting);
        gnStarting = -1;
    }

    void Answer(int nListen)
    {
        while (true)
        {
            const int nSocket = accept4(nListen, nullptr, nullptr, SOCK_CLOEXEC);
            if (nSocket < 0)
            {
                if (errno == EINTR || errno == ECONNABORTED)
                    continue;
                break;                  // no longer listening
            }
            SetTimeouts(nSocket, 2);

            string sPath;
            char buffer[4096];
            bool bWhole = false;
            while (!bWhole && sPath.size() < 64 * 1024)
            {
                const ssize_t n = recv(nSocket, buffer, sizeof(buffer), 0);
                if (n <= 0)
                    break;
                sPath.append(buffer, (size_t)n);
                bWhole = sPath.back() == '\0';
            }
            if (bWhole)
            {
                sPath.pop_back();
                const char c = 1;
                send(nSocket, &c, 1, MSG_NOSIGNAL);
                Open(sPath);
                gMessageSystem.Post(ZMessage("raise_app"));
            }
            close(nSocket);
        }
        close(nListen);
    }
}

bool ZOneInstance::HandOver(int argc, char* argv[])
{
    string sPath;
    if (!OnlyOne() || !StartedOn(argc, argv, sPath))
        return false;
    const fs::path folder(SocketFolder());
    if (folder.empty())
        return false;

    // One at a time: several photos opened at once start as many copies.
    gnStarting = open((folder / "starting").c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    const auto until = chrono::steady_clock::now() + kStartupWait;
    while (gnStarting >= 0 && flock(gnStarting, LOCK_EX | LOCK_NB) != 0)
    {
        if (chrono::steady_clock::now() > until)
            DoneStarting();
        else
            this_thread::sleep_for(chrono::milliseconds(20));
    }

    vector<pair<fs::file_time_type, fs::path>> running;
    error_code ec;
    for (fs::directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
    {
        error_code ecEntry;
        if (it->is_socket(ecEntry))
            running.push_back({ it->last_write_time(ecEntry), it->path() });
    }
    sort(running.rbegin(), running.rend());         // the newest first
    for (const auto& [time, path] : running)
    {
        if (Send(path, sPath))
        {
            DoneStarting();
            return true;
        }
    }
    return false;
}

void ZOneInstance::Listen(bool bListen)
{
    if (gFolder.empty())
        return;

    const lock_guard<std::mutex> lock(gListenMutex);
    if (!bListen && gnListen >= 0)
    {
        unlink(gListenPath.c_str());
        shutdown(gnListen, SHUT_RDWR);      // Answer's accept returns, and it closes it
        gnListen = -1;
    }
    else if (bListen && gnListen < 0)
    {
        const fs::path folder(SocketFolder());
        sockaddr_un address;
        gListenPath = folder / to_string(getpid());
        const int nSocket = !folder.empty() && Address(gListenPath, address) ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
        if (nSocket >= 0)
        {
            unlink(gListenPath.c_str());    // an earlier process with this number
            if (bind(nSocket, (const sockaddr*)&address, sizeof(address)) == 0 && listen(nSocket, 16) == 0)
            {
                gnListen = nSocket;
                thread(Answer, nSocket).detach();
            }
            else
            {
                ZERROR("Couldn't listen at ", gListenPath.string(), "\n");
                close(nSocket);
            }
        }
    }
    DoneStarting();
}

#endif
