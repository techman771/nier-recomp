// Updates: a check for a newer release when the game starts, and an offer to install it.
//
// The check (UpdateCheckStart, a thread of its own): one request to GitHub for this project's
// latest release (https://api.github.com/repos/<repository>/releases/latest), which names the
// version, the package (the release's zip), its size and its SHA-256. Nothing about the player or
// the machine is sent beyond what any web request carries. "Check for Updates" on the PC Settings
// page turns it off (settings.ini check_updates); NIER_UPDATE_FEED=<address or file> reads the
// answer from elsewhere (tests).
//
// The offer (UpdateOffer, after the shaders are prepared and before the game begins): a screen
// drawn by the game, worked with a controller, the keyboard or nothing else: update now, not now,
// or skip this version. Nothing is downloaded or changed unless the player says so.
//
// The update itself is done by the updater that came with the installed version, a copy of
// nier_gamefiles.exe (tools/gamefiles.cpp, "update"): it downloads the package, checks it against
// the SHA-256, unpacks it beside the installed files and hands over to the new version's own
// program, which builds the game's code if it has to, waits for the game to close, puts the new
// files in place and starts the game again. The game shows what it reports and closes when it
// says READY. Saves, settings and the player's copy of the game are not part of a package and
// are not touched.
//
// Under Proton (the Steam Deck) the Windows updater cannot do this (no tar, and the game's code
// is built there with Linux tools): the request is written to update\request.txt for
// deck-launch.sh, which runs deck_install.py and reports through update\status.txt in the same
// words.
#include <windows.h>
#include <winhttp.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "guest.h"
#include "input.h"
#include "renderer.h"
#include "settings.h"
#include "version.gen.h"

namespace
{
    const wchar_t* const kFeedHost = L"api.github.com";
    const wchar_t* const kFeedPath = L"/repos/techman771/nier-recomp/releases/latest";

    struct Release { std::string version, url, sha256; uint64_t size = 0; };
    std::mutex gMutex;
    Release gLatest;                       // set when the check found a release newer than this build
    std::atomic<int> gCheck{ 0 };          // 0 not started, 1 running, 2 done
    bool gJustUpdated = false;             // this start is the one an update ended with: no offer now

    int VersionNumber(const std::string& text)   // "0.7.1" or "v0.7.1" -> 7001; 0 when it is not a version
    {
        int a = 0, b = 0, c = 0;
        const char* s = text.c_str();
        if (*s == 'v' || *s == 'V') s++;
        if (sscanf(s, "%d.%d.%d", &a, &b, &c) != 3 || a < 0 || b < 0 || c < 0 || b > 999 || c > 999) return 0;
        return a * 1000000 + b * 1000 + c;
    }

    bool IsWine()
    {
        const HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        return ntdll && GetProcAddress(ntdll, "wine_get_version");
    }

    std::string InstallRoot()   // the folder that holds recomp\build\nier.exe, without a trailing slash
    {
        char path[MAX_PATH] = "";
        GetModuleFileNameA(nullptr, path, sizeof(path));
        std::string root = path;
        for (int up = 0; up < 3; up++)
        {
            const size_t slash = root.find_last_of("\\/");
            if (slash == std::string::npos) return "";
            root.resize(slash);
        }
        return root;
    }

    // --- the check ------------------------------------------------------------------------------
    bool HttpGet(const wchar_t* host, const wchar_t* path, std::string& body)
    {
        bool fine = false;
        const std::wstring agent = L"NieR-Gestalt-Recompiled/" + std::wstring(NIER_VERSION, NIER_VERSION + strlen(NIER_VERSION));
        const HINTERNET session = WinHttpOpen(agent.c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (!session) return false;
        WinHttpSetTimeouts(session, 4000, 4000, 4000, 6000);
        if (const HINTERNET connection = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0))
        {
            if (const HINTERNET request = WinHttpOpenRequest(connection, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE))
            {
                const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
                if (WinHttpSendRequest(request, headers, DWORD(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr))
                {
                    DWORD status = 0, size = sizeof(status);
                    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX);
                    char chunk[8192];
                    DWORD got = 0;
                    while (WinHttpReadData(request, chunk, sizeof(chunk), &got) && got > 0 && body.size() < (4u << 20)) body.append(chunk, got);
                    fine = status == 200;
                }
                WinHttpCloseHandle(request);
            }
            WinHttpCloseHandle(connection);
        }
        WinHttpCloseHandle(session);
        return fine;
    }

    // The value of "key" in the JSON text from `from` on, up to `until`: a string's contents or a number's digits.
    std::string JsonValue(const std::string& json, const char* key, size_t from, size_t until)
    {
        const std::string quoted = std::string("\"") + key + "\"";
        size_t at = json.find(quoted, from);
        if (at == std::string::npos || at >= until) return "";
        at = json.find(':', at + quoted.size());
        if (at == std::string::npos) return "";
        at = json.find_first_not_of(" \t\r\n", at + 1);
        if (at == std::string::npos) return "";
        if (json[at] == '"')
        {
            std::string value;
            for (size_t i = at + 1; i < json.size() && json[i] != '"'; i++)
            {
                if (json[i] == '\\' && i + 1 < json.size()) i++;
                value += json[i];
            }
            return value;
        }
        const size_t end = json.find_first_not_of("0123456789", at);
        return json.substr(at, end - at);
    }

    // What the release list's answer says: the version, and the package that is the release's zip.
    bool ParseFeed(const std::string& json, Release& out)
    {
        out.version = JsonValue(json, "tag_name", 0, json.size());
        if (!out.version.empty() && (out.version[0] == 'v' || out.version[0] == 'V')) out.version.erase(0, 1);
        if (!VersionNumber(out.version)) return false;
        const std::string wanted = "NieR-Gestalt-Recompiled-" + out.version + ".zip";
        // Each asset's fields end with its "browser_download_url"; its "name" is the first one after the asset before.
        size_t at = json.find("\"assets\"");
        if (at == std::string::npos) return false;
        for (size_t last; (last = json.find("\"browser_download_url\"", at)) != std::string::npos; at = last + 1)
        {
            if (JsonValue(json, "name", at, last) != wanted) continue;
            out.url = JsonValue(json, "browser_download_url", last, json.size());
            out.size = strtoull(JsonValue(json, "size", at, last).c_str(), nullptr, 10);
            out.sha256 = JsonValue(json, "digest", at, last);
            if (out.sha256.compare(0, 7, "sha256:") == 0) out.sha256.erase(0, 7);
            return !out.url.empty() && out.sha256.size() == 64;
        }
        return false;
    }

    void CheckThread()
    {
        std::string json;
        char feed[1024] = "";
        bool got = false;
        if (GetEnvironmentVariableA("NIER_UPDATE_FEED", feed, sizeof(feed)) > 0)
        {
            if (FILE* file = fopen(feed, "rb"))
            {
                char chunk[8192];
                for (size_t n; (n = fread(chunk, 1, sizeof(chunk), file)) > 0;) json.append(chunk, n);
                fclose(file);
                got = true;
            }
        }
        else got = HttpGet(kFeedHost, kFeedPath, json);
        Release found;
        if (!got) Log("[update] the check for a newer version got no answer\n");
        else if (!ParseFeed(json, found)) Log("[update] the answer to the check for a newer version was not understood\n");
        else if (VersionNumber(found.version) <= VersionNumber(NIER_VERSION)) Log("[update] this is version %s; the latest release is %s\n", NIER_VERSION, found.version.c_str());
        else
        {
            Log("[update] version %s is available (this is %s): %s, %llu bytes\n", found.version.c_str(), NIER_VERSION, found.url.c_str(), (unsigned long long)found.size);
            std::lock_guard lock(gMutex);
            gLatest = found;
        }
        gCheck = 2;
    }

    // --- the screens ----------------------------------------------------------------------------
    struct Keys { const wchar_t* yes; const wchar_t* no; const wchar_t* skip; };
    Keys KeysFor(InputStyle style)
    {
        switch (style)
        {
        case InputStyle::Keyboard: return { L"Enter", L"Esc", L"S" };
        case InputStyle::PS4: case InputStyle::PS5: return { L"Cross", L"Circle", L"Triangle" };
        case InputStyle::Nintendo: return { L"B", L"A", L"X" };   // the same places on the pad
        default: return { L"A", L"B", L"Y" };
        }
    }

    // The screens are an overlay on a black picture: a frame goes to the presenter each time.
    void Present()
    {
        static uint64_t frame = 0;
        RendererFrame empty;
        empty.frame = frame++;
        RendererSubmitFrame(std::move(empty));
    }

    // `seconds`: how long the work has gone on, for Yonah's walk in the corner (-1: without her, for a
    // screen that waits for an answer). `save`: whether NIER_UPDATE_DUMP gets this picture.
    void Show(const std::wstring& title, const std::wstring& body, const std::wstring& footer, int progress, float seconds = -1.0f, bool save = true)
    {
        static std::vector<uint8_t> rgba;
        uint32_t width = 0, height = 0;
        if (!DrawMessageScreen(title, body, footer, progress, seconds, rgba, width, height)) return;
        RendererSetOverlay(rgba.data(), width, height);
        Present();
        if (!save) return;   // (a step of the walk: the picture is saved when its words change, not thirty times a second)
        // NIER_UPDATE_DUMP=<file> (tests): the screen as a PPM picture, each one over the last.
        char dump[MAX_PATH];
        if (GetEnvironmentVariableA("NIER_UPDATE_DUMP", dump, sizeof(dump)) > 0)
            if (FILE* file = fopen(dump, "wb"))
            {
                fprintf(file, "P6\n%u %u\n255\n", width, height);
                for (size_t i = 0; i < size_t(width) * height; i++) fwrite(&rgba[i * 4], 1, 3, file);
                fclose(file);
            }
    }

    bool Focused()
    {
        DWORD process = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), &process);
        return process == GetCurrentProcessId();
    }

    // Waits for one of the three answers: 1 yes, 0 no, 2 skip (only when `skip`).
    int Ask(const std::wstring& title, const std::wstring& body, bool skip)
    {
        InputStyle shown = InputStyle(-1);
        // NIER_UPDATE_ANSWER=<1 yes, 0 no, 2 skip> (tests): answers by itself after a moment.
        char scripted[8];
        const int given = GetEnvironmentVariableA("NIER_UPDATE_ANSWER", scripted, sizeof(scripted)) > 0 ? atoi(scripted) : -1;
        const ULONGLONG opened = GetTickCount64();
        uint16_t last = 0xFFFF;   // whatever is held as it opens doesn't count
        bool lastKeys[3] = { true, true, true };
        for (;;)
        {
            const InputStyle style = InputLastStyle();
            if (style != shown)
            {
                shown = style;
                const Keys keys = KeysFor(style);
                std::wstring footer = std::wstring(keys.yes) + L"   Update now          " + keys.no + L"   Not now";
                if (skip) footer += std::wstring(L"          ") + keys.skip + L"   Skip this version";
                else footer = std::wstring(keys.yes) + L"   Continue";
                Show(title, body, footer, -1);
            }
            uint16_t buttons = 0;
            int16_t lx = 0, ly = 0;
            InputOverlayRead(buttons, lx, ly);
            const uint16_t pressed = buttons & ~last;
            last = buttons;
            const bool focused = Focused();
            const bool keys[3] = { focused && (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0, focused && (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0, focused && (GetAsyncKeyState('S') & 0x8000) != 0 };
            int answer = -1;
            if ((pressed & 0x1000) || (keys[0] && !lastKeys[0])) answer = 1;                    // A
            else if (skip && ((pressed & 0x2000) || (keys[1] && !lastKeys[1]))) answer = 0;     // B
            else if (skip && ((pressed & 0x8000) || (keys[2] && !lastKeys[2]))) answer = 2;     // Y
            for (int i = 0; i < 3; i++) lastKeys[i] = keys[i];
            Present();
            if (given >= 0 && GetTickCount64() - opened > 1500) answer = skip ? given : 1;
            if (answer >= 0) return answer;
            Sleep(16);
        }
    }

    std::wstring Wide(const std::string& text) { return std::wstring(text.begin(), text.end()); }

    // --- the update -----------------------------------------------------------------------------
    // Runs the updater and shows what it reports. True when the game should close for it to finish;
    // otherwise `error` says why not.
    bool RunUpdater(const Release& release, const std::string& root, std::string& error)
    {
        const std::string folder = root + "\\update";
        CreateDirectoryA(folder.c_str(), nullptr);
        const std::wstring title = L"Updating to version " + Wide(release.version);
        HANDLE read = nullptr;
        PROCESS_INFORMATION process{};
        FILE* status = nullptr;
        const std::string statusPath = folder + "\\status.txt";
        if (IsWine())
        {
            // deck-launch.sh watches for the request and has deck_install.py do the work.
            DeleteFileA(statusPath.c_str());
            FILE* request = fopen((folder + "\\request.txt").c_str(), "wb");
            if (!request) { error = "the update folder could not be written"; return false; }
            fprintf(request, "%s\n%s\n%s\n%llu\n%lu\n", release.version.c_str(), release.url.c_str(), release.sha256.c_str(), (unsigned long long)release.size, GetCurrentProcessId());
            fclose(request);
        }
        else
        {
            // A copy of the installed updater, so that the package's own can replace the original.
            const std::string updater = folder + "\\nier_update.exe";
            if (!CopyFileA((root + "\\nier_gamefiles.exe").c_str(), updater.c_str(), FALSE)) { error = "nier_gamefiles.exe was not found in the install folder"; return false; }
            SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
            HANDLE write = nullptr;
            if (!CreatePipe(&read, &write, &inherit, 0)) { error = "the updater could not be started"; return false; }
            SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
            STARTUPINFOA startup{ sizeof(startup) };
            startup.dwFlags = STARTF_USESTDHANDLES;
            startup.hStdOutput = write;
            startup.hStdError = write;
            std::string command = "\"" + updater + "\" update \"" + root + "\" \"" + release.url + "\" " + release.sha256 + " " + std::to_string(GetCurrentProcessId());
            const BOOL started = CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, root.c_str(), &startup, &process);
            CloseHandle(write);
            if (!started) { CloseHandle(read); error = "the updater could not be started"; return false; }
            CloseHandle(process.hThread);
        }

        std::string what = "Starting", pending;
        int progress = 0;
        bool ready = false;
        const ULONGLONG begun = GetTickCount64();
        size_t statusRead = 0;
        const std::wstring foot = L"The game restarts by itself when the update is ready.";
        Show(title, L"Starting...", foot, 0, 0.0f);
        for (bool open = true; open && !ready && error.empty();)
        {
            char chunk[1024];
            DWORD got = 0;
            if (read)
            {
                DWORD waiting = 0;
                if (!PeekNamedPipe(read, nullptr, 0, nullptr, &waiting, nullptr)) open = false;
                else if (waiting == 0) { Sleep(33); if (WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0 && !PeekNamedPipe(read, nullptr, 0, nullptr, &waiting, nullptr)) open = false; }
                else if (!ReadFile(read, chunk, sizeof(chunk), &got, nullptr)) open = false;
            }
            else
            {
                // The status file grows by a line at a time.
                if (!status) status = fopen(statusPath.c_str(), "rb");
                if (status) { fseek(status, long(statusRead), SEEK_SET); got = DWORD(fread(chunk, 1, sizeof(chunk), status)); statusRead += got; }
                if (!status && GetTickCount64() - begun > 15000)
                    error = "nothing answered the request. In Desktop Mode, run   bash deck-install.sh --update   in the game's folder";
                // Nothing new for twelve minutes: the updater is stuck (its own limits are shorter and say why).
                static ULONGLONG heardAt = 0;
                if (got > 0 || !heardAt) heardAt = GetTickCount64();
                else if (status && GetTickCount64() - heardAt > 720000) error = "the updater stopped answering (see recomp\\update.log)";
                if (got == 0) Sleep(33);
            }
            pending.append(chunk, got);
            bool changed = false;
            for (size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1))
            {
                std::string line = pending.substr(0, end);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.compare(0, 9, "PROGRESS ") == 0) { progress = atoi(line.c_str() + 9); changed = true; }
                else if (line.compare(0, 7, "STATUS ") == 0) { what = line.substr(7); changed = true; Log("[update] %s\n", what.c_str()); }
                else if (line.compare(0, 7, "ERROR: ") == 0) error = line.substr(7);
                else if (line == "READY") ready = true;
            }
            // Every pass: Yonah walks in the corner, as on the game's loading screens.
            Show(title, Wide(what) + L"...", foot, progress, float(GetTickCount64() - begun) / 1000.0f, changed);
        }
        if (status) fclose(status);
        if (read) CloseHandle(read);
        if (process.hProcess) CloseHandle(process.hProcess);
        if (!ready && error.empty()) error = "the updater stopped before it was done (see recomp\\update.log)";
        return ready;
    }
}

void UpdateCheckStart()
{
    if (!Settings().checkUpdates.load() || GetEnvironmentVariableA("NIER_NO_UPDATE_CHECK", nullptr, 0) > 0) { gCheck = 2; return; }
    // What an update left behind: the updater's own copy and its folder (it cannot delete itself).
    const std::string root = InstallRoot();
    if (!root.empty() && GetFileAttributesA((root + "\\update\\request.txt").c_str()) == INVALID_FILE_ATTRIBUTES)
    {
        DeleteFileA((root + "\\update\\nier_update.exe").c_str());
        gJustUpdated = GetFileAttributesA((root + "\\update\\nier_finish.exe").c_str()) != INVALID_FILE_ATTRIBUTES
            || GetFileAttributesA((root + "\\update\\applied.txt").c_str()) != INVALID_FILE_ATTRIBUTES;
        if (gJustUpdated) Log("[update] started after an update: this is version %s\n", NIER_VERSION);
        for (int tries = 0; tries < 20 && !DeleteFileA((root + "\\update\\nier_finish.exe").c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND; tries++) Sleep(100);   // it may still be closing
        DeleteFileA((root + "\\update\\applied.txt").c_str());
        DeleteFileA((root + "\\update\\status.txt").c_str());
        RemoveDirectoryA((root + "\\update").c_str());
    }
    gCheck = 1;
    std::thread(CheckThread).detach();
}

// After the shaders are prepared: if a newer version was found, asks, and updates when told to.
void UpdateOffer()
{
    // The check has had the time the shaders took; a little more, then the game goes on without it.
    for (int waited = 0; gCheck.load() == 1 && waited < 1500; waited += 50) Sleep(50);
    Release release;
    { std::lock_guard lock(gMutex); release = gLatest; }
    if (release.version.empty() || !RendererReady() || gJustUpdated) return;
    if (VersionNumber(release.version) == Settings().skipUpdate.load()) { Log("[update] version %s was skipped by the player\n", release.version.c_str()); return; }
    const std::string root = InstallRoot();
    if (root.empty()) return;

    InputSetOverlay(true);
    wchar_t megabytes[32];
    swprintf(megabytes, 32, L"%.0f MB", double(release.size) / 1e6);
    const std::wstring body = L"You have version " + Wide(NIER_VERSION) + L".\n\nUpdating downloads " + megabytes +
        L", rebuilds the game's code if it has changed,\nand starts the game again. It takes a few minutes.\nYour saves, settings and copy of the game are kept.";
    const int answer = Ask(L"Version " + Wide(release.version) + L" is available", body, true);
    Log("[update] the player chose %s\n", answer == 1 ? "to update" : answer == 2 ? "to skip this version" : "not now");
    if (answer == 2) { Settings().skipUpdate = VersionNumber(release.version); SettingsSave(); }
    if (answer == 1)
    {
        std::string error;
        if (RunUpdater(release, root, error))
        {
            Show(L"Updating to version " + Wide(release.version), L"Restarting...", L"", 1000);
            Log("[update] closing for the updater to finish\n");
            SettingsSave();
            fflush(stdout);
            Sleep(300);
            TerminateProcess(GetCurrentProcess(), 0);
        }
        Log("[update] not updated: %s\n", error.c_str());
        DeleteFileA((root + "\\update\\request.txt").c_str());
        Ask(L"The update did not go through", Wide(error) + L".\n\nThe game continues with version " + Wide(NIER_VERSION) + L".", false);
    }
    RendererSetOverlay(nullptr, 0, 0);
    InputSetOverlay(false);
}
