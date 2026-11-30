// nier_gamefiles.exe: brings the player's own copy of the game into an installed folder. The
// installer (tools\installer.iss) runs it; it can be run by hand too.
//
//   nier_gamefiles check <folder or .iso>            is this the game? (reads default.xex only)
//   nier_gamefiles game  <folder or .iso> <root>     copies the game into <root>\Nier
//   nier_gamefiles checkdlc <folder>                 is there NieR downloadable content in it?
//   nier_gamefiles dlc   <folder> <root>             copies it into <root>\dlc\535107E8\00000002
//   nier_gamefiles list  <.iso>                      lists a disc image's files
//   nier_gamefiles build <root> [--toolchain <folder>] [--jobs <n>] [--keep]
//                                                    builds <root>\recomp\build\nier_game.dll, the game's own
//                                                    code, from <root>\Nier\default.xex (see BuildGame)
//
// Exit codes: 0 fine, 1 failed (the reason is the last "ERROR:" line), 2 the game was found but its
// default.xex is not the one this build was made from. Progress goes to stdout as "PROGRESS <0-1000>",
// and what is being done as "STATUS <text>".
//
// A disc image is read as XDVDFS (the Xbox 360 game partition): "MICROSOFT*XBOX*MEDIA" at sector 32
// of the partition, then the root directory's sector and size; a directory is a binary tree of
// entries (left and right as offsets in 4-byte units, sector, size, attributes, name). The
// partition starts at 0 in a bare image and further in for full disc dumps.
//
// Downloadable content is taken either as the package a console stores (an STFS file: "LIVE",
// "PIRS" or "CON " magic, content type 2 at 0x344, title id at 0x360) or as a folder already
// unpacked from one (it holds media\DLC01.cpk); the game reads both (recomp\runtime\dlc.cpp).
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace
{
    // SHA-1 of the default.xex this build's recompiled code was made from (title id 535107E8).
    const char* const kXexSha1 = "3cfb27954693457fe1e37d51f15788ba90178d3e";
    const char* const kDlcFolder = "dlc\\535107E8\\00000002";
    constexpr uint32_t kTitleId = 0x535107E8;
    constexpr uint64_t kSector = 0x800;

    int Fail(const std::string& why) { printf("ERROR: %s\n", why.c_str()); fflush(stdout); return 1; }

    uint64_t gTotal = 0, gDone = 0;
    int gShown = -1;
    void Progress(uint64_t bytes)
    {
        gDone += bytes;
        const int now = gTotal ? int(gDone * 1000 / gTotal) : 0;
        if (now != gShown) { gShown = now; printf("PROGRESS %d\n", now); fflush(stdout); }
    }

    std::string Narrow(const fs::path& p)
    {
        const std::wstring w = p.wstring();
        std::string s(size_t(WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), nullptr, 0, nullptr, nullptr)), 0);
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), int(w.size()), s.data(), int(s.size()), nullptr, nullptr);
        return s;
    }

    struct Sha1
    {
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        Sha1() { BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA1_ALGORITHM, nullptr, 0); BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0); }
        void Add(const uint8_t* data, size_t size) { BCryptHashData(hash, (PUCHAR)data, ULONG(size), 0); }
        std::string Hex()
        {
            uint8_t digest[20];
            BCryptFinishHash(hash, digest, 20, 0);
            BCryptDestroyHash(hash);
            BCryptCloseAlgorithmProvider(algorithm, 0);
            char text[41];
            for (int i = 0; i < 20; i++) snprintf(text + i * 2, 3, "%02x", digest[i]);
            return text;
        }
    };

    // --- a disc image -----------------------------------------------------------------------
    struct IsoFile { std::string path; uint64_t offset; uint32_t size; };

    struct Iso
    {
        FILE* file = nullptr;
        uint64_t partition = 0;
        std::vector<IsoFile> files;
        std::string error;
        ~Iso() { if (file) fclose(file); }

        bool Read(uint64_t offset, void* out, size_t size)
        {
            return _fseeki64(file, int64_t(offset), SEEK_SET) == 0 && fread(out, 1, size, file) == size;
        }

        bool Open(const fs::path& path)
        {
            file = _wfopen(path.c_str(), L"rb");
            if (!file) { error = "the disc image could not be opened"; return false; }
            // A bare game partition, then the full-dump layouts (XGD2, XGD3, XGD1).
            const uint64_t starts[] = { 0, 0xFD90000, 0x2080000, 0x18300000 };
            uint8_t header[28];
            bool found = false;
            for (uint64_t start : starts)
                if (Read(start + 32 * kSector, header, sizeof(header)) && memcmp(header, "MICROSOFT*XBOX*MEDIA", 20) == 0) { partition = start; found = true; break; }
            if (!found) { error = "this is not an Xbox 360 disc image (no game partition was found in it)"; return false; }
            uint32_t rootSector, rootSize;
            memcpy(&rootSector, header + 20, 4);
            memcpy(&rootSize, header + 24, 4);
            return Directory(rootSector, rootSize, "", 0);
        }

        bool Directory(uint32_t sector, uint32_t size, const std::string& prefix, int depth)
        {
            if (size == 0) return true;
            if (depth > 16 || size > 16 * 1024 * 1024) { error = "the disc image's file table is damaged"; return false; }
            std::vector<uint8_t> table(size);
            if (!Read(partition + sector * kSector, table.data(), size)) { error = "the disc image is cut short"; return false; }
            std::vector<uint32_t> pending{ 0 };
            std::vector<bool> seen(size / 4 + 1);
            while (!pending.empty())
            {
                const uint32_t at = pending.back();
                pending.pop_back();
                if (at + 14 > size || seen[at / 4]) continue;
                seen[at / 4] = true;
                const uint8_t* e = &table[at];
                const uint16_t left = uint16_t(e[0] | e[1] << 8), right = uint16_t(e[2] | e[3] << 8);
                if (left == 0xFFFF && right == 0xFFFF) continue;   // unused space in the table
                uint32_t start, bytes;
                memcpy(&start, e + 4, 4);
                memcpy(&bytes, e + 8, 4);
                const uint8_t attributes = e[12], length = e[13];
                if (at + 14 + length > size) { error = "the disc image's file table is damaged"; return false; }
                const std::string name((const char*)e + 14, length);
                if (left && left != 0xFFFF) pending.push_back(uint32_t(left) * 4);
                if (right && right != 0xFFFF) pending.push_back(uint32_t(right) * 4);
                if (name.empty() || name.find_first_of("\\/:") != std::string::npos || name == "." || name == "..") continue;
                if (attributes & 0x10) { if (!Directory(start, bytes, prefix + name + "\\", depth + 1)) return false; }
                else files.push_back({ prefix + name, partition + start * kSector, bytes });
            }
            return true;
        }

        const IsoFile* Find(const char* name) const
        {
            for (const IsoFile& f : files) if (_stricmp(f.path.c_str(), name) == 0) return &f;
            return nullptr;
        }
    };

    bool IsImage(const fs::path& source) { std::error_code ec; return fs::is_regular_file(source, ec); }

    // The folder that holds default.xex: the one given, or one folder inside it.
    bool GameFolder(const fs::path& given, fs::path& folder)
    {
        std::error_code ec;
        if (fs::is_regular_file(given / "default.xex", ec)) { folder = given; return true; }
        for (const fs::directory_entry& d : fs::directory_iterator(given, fs::directory_options::skip_permission_denied, ec))
            if (d.is_directory(ec) && fs::is_regular_file(d.path() / "default.xex", ec)) { folder = d.path(); return true; }
        return false;
    }

    bool Skipped(const std::string& relative) { return _strnicmp(relative.c_str(), "$SystemUpdate", 13) == 0; }

    // --- "check": 0 the right game, 2 another default.xex, 1 not the game ------------------------
    int CheckGame(const fs::path& source)
    {
        Sha1 sha;
        std::vector<uint8_t> buffer(1 << 20);
        if (IsImage(source))
        {
            Iso iso;
            if (!iso.Open(source)) return Fail(iso.error);
            const IsoFile* xex = iso.Find("default.xex");
            if (!xex || !iso.Find("media\\layer1.cpk")) return Fail("this disc image is not NieR (default.xex and media\\layer1.cpk were not found in it)");
            for (uint32_t done = 0; done < xex->size;)
            {
                const uint32_t n = std::min<uint32_t>(uint32_t(buffer.size()), xex->size - done);
                if (!iso.Read(xex->offset + done, buffer.data(), n)) return Fail("the disc image is cut short");
                sha.Add(buffer.data(), n);
                done += n;
            }
        }
        else
        {
            fs::path folder;
            std::error_code ec;
            if (!fs::is_directory(source, ec)) return Fail("that folder or file does not exist");
            if (!GameFolder(source, folder)) return Fail("default.xex was not found in that folder");
            if (!fs::is_regular_file(folder / "media" / "layer1.cpk", ec)) return Fail("this folder is not NieR (media\\layer1.cpk was not found beside default.xex)");
            FILE* file = _wfopen((folder / "default.xex").c_str(), L"rb");
            if (!file) return Fail("default.xex could not be read");
            for (size_t n; (n = fread(buffer.data(), 1, buffer.size(), file)) > 0;) sha.Add(buffer.data(), n);
            fclose(file);
        }
        if (sha.Hex() != kXexSha1)
        {
            printf("ERROR: this is another release of the game: its default.xex is not the one this build was made from (NieR, Xbox 360, title id 535107E8)\n");
            return 2;
        }
        printf("OK\n");
        return 0;
    }

    bool WriteOpen(const fs::path& path, FILE*& out)
    {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        out = _wfopen(path.c_str(), L"wb");
        return out != nullptr;
    }

    // --- "game" ------------------------------------------------------------------------------
    int CopyGame(const fs::path& source, const fs::path& root)
    {
        const fs::path dest = root / "Nier";
        std::vector<uint8_t> buffer(4 << 20);
        if (IsImage(source))
        {
            Iso iso;
            if (!iso.Open(source)) return Fail(iso.error);
            if (!iso.Find("default.xex")) return Fail("default.xex was not found in the disc image");
            for (const IsoFile& f : iso.files) if (!Skipped(f.path)) gTotal += f.size;
            for (const IsoFile& f : iso.files)
            {
                if (Skipped(f.path)) continue;
                FILE* out;
                if (!WriteOpen(dest / f.path, out)) return Fail("could not write " + Narrow(dest / f.path));
                for (uint32_t done = 0; done < f.size;)
                {
                    const uint32_t n = std::min<uint32_t>(uint32_t(buffer.size()), f.size - done);
                    if (!iso.Read(f.offset + done, buffer.data(), n)) { fclose(out); return Fail("the disc image is cut short (" + f.path + ")"); }
                    if (fwrite(buffer.data(), 1, n, out) != n) { fclose(out); return Fail("the disk is full or could not be written (" + f.path + ")"); }
                    done += n;
                    Progress(n);
                }
                fclose(out);
            }
        }
        else
        {
            fs::path folder;
            if (!GameFolder(source, folder)) return Fail("default.xex was not found in that folder");
            std::error_code ec;
            if (fs::equivalent(folder, dest, ec)) { printf("PROGRESS 1000\nDONE\n"); return 0; }   // already in place
            std::vector<fs::path> files;
            for (const fs::directory_entry& e : fs::recursive_directory_iterator(folder, fs::directory_options::skip_permission_denied, ec))
            {
                if (!e.is_regular_file(ec)) continue;
                const fs::path relative = e.path().lexically_relative(folder);
                if (Skipped(Narrow(relative))) continue;
                files.push_back(relative);
                gTotal += e.file_size(ec);
            }
            for (const fs::path& relative : files)
            {
                FILE* in = _wfopen((folder / relative).c_str(), L"rb");
                if (!in) return Fail("could not read " + Narrow(folder / relative));
                FILE* out;
                if (!WriteOpen(dest / relative, out)) { fclose(in); return Fail("could not write " + Narrow(dest / relative)); }
                for (size_t n; (n = fread(buffer.data(), 1, buffer.size(), in)) > 0;)
                {
                    if (fwrite(buffer.data(), 1, n, out) != n) { fclose(in); fclose(out); return Fail("the disk is full or could not be written (" + Narrow(relative) + ")"); }
                    Progress(n);
                }
                fclose(in);
                fclose(out);
            }
        }
        printf("PROGRESS 1000\nDONE\n");
        return 0;
    }

    // --- downloadable content ------------------------------------------------------------------
    bool IsPackage(const fs::path& path)
    {
        FILE* file = _wfopen(path.c_str(), L"rb");
        if (!file) return false;
        uint8_t header[0x364] = {};
        const bool read = fread(header, 1, sizeof(header), file) == sizeof(header);
        fclose(file);
        if (!read || (memcmp(header, "LIVE", 4) && memcmp(header, "PIRS", 4) && memcmp(header, "CON ", 4))) return false;
        const uint32_t type = uint32_t(header[0x344]) << 24 | header[0x345] << 16 | header[0x346] << 8 | header[0x347];
        const uint32_t title = uint32_t(header[0x360]) << 24 | header[0x361] << 16 | header[0x362] << 8 | header[0x363];
        return type == 2 && title == kTitleId;
    }

    struct Dlc { std::vector<fs::path> packages, unpacked; };

    // Packages anywhere under the folder, and folders that hold media\DLC*.cpk (already unpacked).
    // An unpacked folder beside its own package ("<package>.d", as the game makes) is not counted twice.
    Dlc FindDlc(const fs::path& folder)
    {
        Dlc found;
        std::error_code ec;
        auto unpackedHere = [&](const fs::path& d) {
            for (const fs::directory_entry& e : fs::directory_iterator(d / "media", fs::directory_options::skip_permission_denied, ec))
            {
                const std::wstring name = e.path().filename().wstring();
                if (e.is_regular_file(ec) && name.size() > 7 && _wcsnicmp(name.c_str(), L"DLC", 3) == 0 && _wcsicmp(e.path().extension().c_str(), L".cpk") == 0) return true;
            }
            return false;
        };
        std::vector<fs::path> folders{ folder };
        int visited = 0;
        while (!folders.empty() && visited++ < 20000)
        {
            const fs::path d = folders.back();
            folders.pop_back();
            if (unpackedHere(d))
            {
                fs::path package = d;
                package.replace_extension();
                const bool besidePackage = d.extension() == ".d" && fs::is_regular_file(package, ec);
                if (!besidePackage) found.unpacked.push_back(d);
                continue;
            }
            for (const fs::directory_entry& e : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec))
            {
                if (e.is_directory(ec)) folders.push_back(e.path());
                else if (e.is_regular_file(ec) && e.file_size(ec) >= 0xB000 && IsPackage(e.path())) found.packages.push_back(e.path());
            }
        }
        return found;
    }

    int CheckDlc(const fs::path& folder)
    {
        std::error_code ec;
        if (!fs::is_directory(folder, ec)) return Fail("that folder does not exist");
        const Dlc found = FindDlc(folder);
        if (found.packages.empty() && found.unpacked.empty())
            return Fail("no NieR downloadable content was found in that folder (a content package for title 535107E8, or an unpacked one with media\\DLC01.cpk)");
        printf("OK %zu\n", found.packages.size() + found.unpacked.size());
        return 0;
    }

    bool CopyOne(const fs::path& from, const fs::path& to, std::vector<uint8_t>& buffer)
    {
        FILE* in = _wfopen(from.c_str(), L"rb");
        if (!in) return false;
        FILE* out;
        if (!WriteOpen(to, out)) { fclose(in); return false; }
        bool fine = true;
        for (size_t n; (n = fread(buffer.data(), 1, buffer.size(), in)) > 0;)
        {
            if (fwrite(buffer.data(), 1, n, out) != n) { fine = false; break; }
            Progress(n);
        }
        fclose(in);
        fclose(out);
        return fine;
    }

    int CopyDlc(const fs::path& folder, const fs::path& root)
    {
        const Dlc found = FindDlc(folder);
        if (found.packages.empty() && found.unpacked.empty()) return Fail("no NieR downloadable content was found in that folder");
        const fs::path dest = root / kDlcFolder;
        std::error_code ec;
        struct Job { fs::path from, to; };
        std::vector<Job> jobs;
        // The game knows a package by its file name, at most 42 characters (40 for an unpacked folder).
        auto shortName = [](std::wstring name) { for (wchar_t& c : name) if (c > 126 || c < 32) c = L'_'; return name; };
        for (const fs::path& p : found.packages) jobs.push_back({ p, dest / shortName(p.filename().wstring()).substr(0, 42) });
        int number = 0;
        for (const fs::path& d : found.unpacked)
        {
            std::wstring name = d.filename().wstring();
            if (d.extension() == ".d") name = d.stem().wstring();
            name = shortName(name).substr(0, 40);
            if (name.empty()) name = L"DLC" + std::to_wstring(++number);
            for (const fs::directory_entry& e : fs::recursive_directory_iterator(d, fs::directory_options::skip_permission_denied, ec))
                if (e.is_regular_file(ec)) jobs.push_back({ e.path(), dest / (name + L".d") / e.path().lexically_relative(d) });
        }
        for (const Job& j : jobs) gTotal += fs::file_size(j.from, ec);
        std::vector<uint8_t> buffer(4 << 20);
        for (const Job& j : jobs)
        {
            if (fs::equivalent(j.from, j.to, ec)) continue;
            if (!CopyOne(j.from, j.to, buffer)) return Fail("could not copy " + Narrow(j.from));
        }
        printf("PROGRESS 1000\nDONE\n");
        return 0;
    }

    // --- "build": makes recomp\build\nier_game.dll from the player's default.xex -------------------
    // The game's code is not distributed: it is recompiled here, on the player's machine, from their
    // own copy. Steps: jump tables and the recompiler's configuration (what tools\make_config.ps1 does
    // for a developer), XenonRecomp (PowerPC to C++), then a C++ compiler and linker. The compiler is
    // llvm-mingw, fetched from its GitHub releases unless --toolchain gives a copy already unpacked.
    const char* const kToolchainName = "llvm-mingw-20261117-ucrt-x86_64";
    const char* const kToolchainUrl = "https://github.com/mstorsjo/llvm-mingw/releases/download/20261117/llvm-mingw-20261117-ucrt-x86_64.zip";
    const char* const kToolchainSha256 = "4d002e330a0f703625aa5ccbc37e96f8f824413e163bfc7336774aabd2c3a412";
    constexpr uint64_t kToolchainBytes = 191ull * 1000 * 1000;   // roughly, for the progress bar
    // The same code generation as the build the port was tested with (tools\compile_ppc.ps1).
    const wchar_t* const kCompileFlags = L"-c -std=c++20 -O3 -march=haswell -mtune=generic -msse4.1 -ffp-contract=on -fno-strict-aliasing "
        L"-fno-exceptions -fno-rtti -ffunction-sections -fms-volatile -w";

    FILE* gBuildLog = nullptr;
    void Status(const std::string& text) { printf("STATUS %s\n", text.c_str()); fflush(stdout); if (gBuildLog) { fprintf(gBuildLog, "== %s\n", text.c_str()); fflush(gBuildLog); } }
    void Phase(int from, int to, double part) { const int now = from + int((to - from) * part); if (now != gShown) { gShown = now; printf("PROGRESS %d\n", now); fflush(stdout); } }

    std::wstring Q(const fs::path& p) { return L"\"" + p.wstring() + L"\""; }

    // Starts a program with no window, its output added to the build log. Returns the process, or null.
    HANDLE Start(const std::wstring& command, const fs::path& directory, const fs::path& logFile)
    {
        SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
        HANDLE log = CreateFileW(logFile.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);
        STARTUPINFOW si{ sizeof(si) };
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = nul;
        si.hStdOutput = log;
        si.hStdError = log;
        PROCESS_INFORMATION pi{};
        std::wstring line = command;
        const BOOL started = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, directory.c_str(), &si, &pi);
        if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
        if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
        if (!started) return nullptr;
        CloseHandle(pi.hThread);
        return pi.hProcess;
    }

    int Finish(HANDLE process)
    {
        if (!process) return -1;
        WaitForSingleObject(process, INFINITE);
        DWORD code = 1;
        GetExitCodeProcess(process, &code);
        CloseHandle(process);
        return int(code);
    }

    std::string FileSha256(const fs::path& path)
    {
        FILE* file = _wfopen(path.c_str(), L"rb");
        if (!file) return "";
        BCRYPT_ALG_HANDLE algorithm = nullptr;
        BCRYPT_HASH_HANDLE hash = nullptr;
        BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0);
        BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0);
        std::vector<uint8_t> buffer(1 << 20);
        for (size_t n; (n = fread(buffer.data(), 1, buffer.size(), file)) > 0;) BCryptHashData(hash, buffer.data(), ULONG(n), 0);
        fclose(file);
        uint8_t digest[32];
        BCryptFinishHash(hash, digest, 32, 0);
        BCryptDestroyHash(hash);
        BCryptCloseAlgorithmProvider(algorithm, 0);
        char text[65];
        for (int i = 0; i < 32; i++) snprintf(text + i * 2, 3, "%02x", digest[i]);
        return text;
    }

    std::vector<std::string> ReadLines(const fs::path& path)
    {
        std::vector<std::string> lines;
        FILE* file = _wfopen(path.c_str(), L"rb");
        if (!file) return lines;
        std::string all;
        char buffer[65536];
        for (size_t n; (n = fread(buffer, 1, sizeof(buffer), file)) > 0;) all.append(buffer, n);
        fclose(file);
        size_t at = 0;
        while (at < all.size())
        {
            size_t end = all.find('\n', at);
            if (end == std::string::npos) end = all.size();
            std::string line = all.substr(at, end - at);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            lines.push_back(line);
            at = end + 1;
        }
        return lines;
    }

    bool StartsWithKey(const std::string& line, const char* key)   // "key = [" with any spacing
    {
        size_t i = line.find_first_not_of(" \t");
        if (i == std::string::npos || line.compare(i, strlen(key), key) != 0) return false;
        i = line.find_first_not_of(" \t", i + strlen(key));
        if (i == std::string::npos || line[i] != '=') return false;
        i = line.find_first_not_of(" \t", i + 1);
        return i != std::string::npos && line[i] == '[';
    }

    // The compiler: the folder that holds bin\clang++.exe. Fetched and unpacked when it is not there.
    bool Toolchain(const fs::path& work, fs::path& toolchain, std::string& error)
    {
        std::error_code ec;
        if (!toolchain.empty())
        {
            if (fs::is_regular_file(toolchain / "bin" / "clang++.exe", ec)) return true;
            error = "no compiler was found in " + Narrow(toolchain) + " (bin\\clang++.exe)";
            return false;
        }
        toolchain = work / "toolchain" / kToolchainName;
        if (fs::is_regular_file(toolchain / "bin" / "clang++.exe", ec) && fs::is_regular_file(work / "toolchain" / "unpacked", ec)) { Phase(0, 400, 1); return true; }
        fs::create_directories(work / "toolchain", ec);
        const fs::path zip = work / "toolchain" / "llvm-mingw.zip";
        wchar_t system[MAX_PATH];
        GetSystemDirectoryW(system, MAX_PATH);
        if (FileSha256(zip) != kToolchainSha256)
        {
            Status("Downloading the compiler (llvm-mingw, 191 MB)");
            fs::remove(zip, ec);
            HANDLE curl = Start(Q(fs::path(system) / "curl.exe") + L" -L --fail --silent --show-error --retry 3 -o " + Q(zip) + L" " + std::wstring(kToolchainUrl, kToolchainUrl + strlen(kToolchainUrl)),
                work, work / "build.log");
            if (!curl) { error = "curl.exe could not be started (it is part of Windows 10 version 1803 and later)"; return false; }
            while (WaitForSingleObject(curl, 250) == WAIT_TIMEOUT)
            {
                const uint64_t size = fs::file_size(zip, ec);
                if (!ec) Phase(0, 300, std::min(1.0, double(size) / double(kToolchainBytes)));
            }
            if (Finish(curl) != 0) { error = "the compiler could not be downloaded (see recomp\\gamebuild\\build.log); check the internet connection and try again"; return false; }
            if (FileSha256(zip) != kToolchainSha256) { fs::remove(zip, ec); error = "the downloaded compiler is not the expected file (its checksum differs); it was deleted"; return false; }
        }
        Phase(0, 300, 1);
        Status("Unpacking the compiler");
        const std::wstring name(kToolchainName, kToolchainName + strlen(kToolchainName));
        std::wstring command = Q(fs::path(system) / "tar.exe") + L" -xf " + Q(zip);
        for (const wchar_t* part : { L"bin", L"lib", L"include", L"x86_64-w64-mingw32" }) command += L" " + name + L"/" + part;
        if (Finish(Start(command, work / "toolchain", work / "build.log")) != 0 || !fs::is_regular_file(toolchain / "bin" / "clang++.exe", ec))
        {
            error = "the compiler could not be unpacked (see recomp\\gamebuild\\build.log)";
            return false;
        }
        if (FILE* done = _wfopen((work / "toolchain" / "unpacked").c_str(), L"wb")) fclose(done);
        fs::remove(zip, ec);
        Phase(300, 400, 1);
        return true;
    }

    int BuildGame(const fs::path& rootGiven, fs::path toolchain, bool keep, unsigned jobs)
    {
        std::error_code ec;
        const fs::path root = fs::absolute(rootGiven, ec);
        const fs::path work = root / "recomp" / "gamebuild", config = root / "recomp" / "config", out = root / "recomp" / "out";
        const fs::path objects = work / "obj", target = root / "recomp" / "build" / "nier_game.dll";
        for (const char* needed : { "jumptables.exe", "XenonRecomp.exe", "gamelink_dll.cpp", "include\\ppc_context.h" })
            if (!fs::is_regular_file(work / needed, ec)) return Fail(std::string("a part of this program is missing: recomp\\gamebuild\\") + needed);
        if (!fs::is_regular_file(root / "Nier" / "default.xex", ec)) return Fail("the game is not installed yet (Nier\\default.xex)");
        if (const int checked = CheckGame(root / "Nier"); checked != 0)
            return checked == 2 ? Fail("this is another release of the game: its default.xex is not the one this port is made for (NieR, Xbox 360, title id 535107E8), so its code cannot be built") : 1;
        fs::remove(work / "build.log", ec);
        gBuildLog = _wfopen((work / "build.log").c_str(), L"a");
        gShown = -1;

        std::string error;
        if (!Toolchain(work, toolchain, error)) return Fail(error);
        Phase(0, 400, 1);

        // 1. Jump tables and function bounds, read from default.xex; then the recompiler's configuration.
        Status("Reading the game's code");
        if (Finish(Start(Q(work / "jumptables.exe") + L" " + Q(root / "Nier" / "default.xex") + L" " + Q(config / "nier_switch_tables.toml") + L" " + Q(config / "nier_functions.snippet.toml"),
                work, work / "build.log")) != 0)
            return Fail("the game's jump tables could not be read (see recomp\\gamebuild\\build.log)");
        {
            std::vector<std::string> manual;
            for (const std::string& line : ReadLines(config / "nier_functions.manual.toml"))
                if (const size_t i = line.find_first_not_of(" \t"); i != std::string::npos && line[i] == '{') manual.push_back(line);
            FILE* toml = _wfopen((config / "nier.toml").c_str(), L"wb");
            if (!toml) return Fail("could not write recomp\\config\\nier.toml");
            for (const std::string& line : ReadLines(config / "nier.base.toml")) fprintf(toml, "%s\r\n", line.c_str());
            for (const std::string& line : ReadLines(config / "nier_functions.snippet.toml"))
            {
                fprintf(toml, "%s\r\n", line.c_str());
                if (StartsWithKey(line, "functions")) for (const std::string& m : manual) fprintf(toml, "%s\r\n", m.c_str());
            }
            for (const std::string& line : ReadLines(config / "nier_hooks.toml")) fprintf(toml, "%s\r\n", line.c_str());
            fclose(toml);
        }
        Phase(400, 430, 1);

        // 2. PowerPC to C++.
        Status("Recompiling the game's code");
        fs::remove_all(out, ec);
        fs::create_directories(out, ec);
        if (Finish(Start(Q(work / "XenonRecomp.exe") + L" " + Q(config / "nier.toml") + L" " + Q(work / "include" / "ppc_context.h"), config, work / "recomp.log")) != 0
            || !fs::is_regular_file(out / "ppc_func_mapping.cpp", ec))
            return Fail("the game's code could not be recompiled (see recomp\\gamebuild\\recomp.log)");
        Phase(430, 500, 1);

        // 3. Compile, several files at a time.
        std::vector<fs::path> sources;
        for (const fs::directory_entry& e : fs::directory_iterator(out, ec))
            if (e.path().extension() == ".cpp") sources.push_back(e.path());
        sources.push_back(work / "gamelink_dll.cpp");
        fs::remove_all(objects, ec);
        fs::create_directories(objects, ec);
        if (jobs == 0)
        {
            SYSTEM_INFO info;
            GetSystemInfo(&info);
            MEMORYSTATUSEX memory{ sizeof(memory) };
            GlobalMemoryStatusEx(&memory);
            jobs = std::max<unsigned>(1, std::min<unsigned>(info.dwNumberOfProcessors, unsigned(memory.ullAvailPhys / (1500ull << 20))));
            jobs = std::min<unsigned>(jobs, 32);
        }
        Status("Compiling the game's code (" + std::to_string(sources.size()) + " files, " + std::to_string(jobs) + " at a time)");
        const std::wstring compiler = Q(toolchain / "bin" / "clang++.exe") + L" " + kCompileFlags + L" -I " + Q(work / "include" / "simde") + L" -I " + Q(work / "include") + L" -I " + Q(out);
        struct Job { HANDLE process; fs::path source; };
        std::vector<Job> running;
        std::vector<fs::path> objectFiles;
        size_t next = 0, finished = 0;
        std::string failed;
        while ((next < sources.size() && failed.empty()) || !running.empty())
        {
            while (failed.empty() && next < sources.size() && running.size() < jobs)
            {
                const fs::path& source = sources[next++];
                const fs::path object = objects / (source.filename().wstring() + L".o");
                objectFiles.push_back(object);
                HANDLE process = Start(compiler + L" " + Q(source) + L" -o " + Q(object), work, work / "build.log");
                if (!process) { failed = "the compiler could not be started"; break; }
                running.push_back({ process, source });
            }
            if (running.empty()) break;
            std::vector<HANDLE> handles;
            for (const Job& j : running) handles.push_back(j.process);
            const DWORD which = WaitForMultipleObjects(DWORD(handles.size()), handles.data(), FALSE, INFINITE) - WAIT_OBJECT_0;
            if (which >= running.size()) { failed = "waiting for the compiler failed"; break; }
            const Job job = running[which];
            running.erase(running.begin() + which);
            if (Finish(job.process) != 0 && failed.empty()) failed = "compiling " + Narrow(job.source.filename()) + " failed (see recomp\\gamebuild\\build.log)";
            Phase(500, 970, double(++finished) / double(sources.size()));
        }
        for (const Job& j : running) Finish(j.process);
        if (!failed.empty()) return Fail(failed);

        // 4. Link.
        Status("Linking nier_game.dll");
        {
            FILE* list = _wfopen((objects / "objects.rsp").c_str(), L"wb");
            if (!list) return Fail("could not write the list of object files");
            for (const fs::path& o : objectFiles)
            {
                std::string name = Narrow(o);
                for (char& c : name) if (c == '\\') c = '/';
                fprintf(list, "\"%s\"\n", name.c_str());
            }
            fclose(list);
        }
        fs::create_directories(target.parent_path(), ec);
        const fs::path fresh = objects / "nier_game.dll";
        if (Finish(Start(Q(toolchain / "bin" / "clang++.exe") + L" -shared -static -Wl,--gc-sections -Wl,--no-insert-timestamp -o " + Q(fresh) + L" @" + Q(objects / "objects.rsp"),
                work, work / "build.log")) != 0 || !fs::is_regular_file(fresh, ec))
            return Fail("linking nier_game.dll failed (see recomp\\gamebuild\\build.log)");
        fs::remove(target, ec);
        fs::rename(fresh, target, ec);
        if (ec) return Fail("nier_game.dll could not be put beside nier.exe (is the game running?)");

        // 5. What was made on the way holds the game's code as text and is not needed again.
        if (!keep)
        {
            fs::remove_all(out, ec);
            fs::remove_all(objects, ec);
            fs::remove_all(work / "toolchain", ec);
            for (const char* made : { "nier.toml", "nier_switch_tables.toml", "nier_functions.snippet.toml" }) fs::remove(config / made, ec);
        }
        printf("PROGRESS 1000\nDONE\n");
        return 0;
    }
}

int wmain(int argc, wchar_t** argv)
{
    SetConsoleOutputCP(CP_UTF8);
    const std::wstring mode = argc > 1 ? argv[1] : L"";
    try
    {
        if (mode == L"list" && argc == 3)
        {
            Iso iso;
            if (!iso.Open(argv[2])) return Fail(iso.error);
            printf("partition at 0x%llX, %zu files\n", (unsigned long long)iso.partition, iso.files.size());
            for (const IsoFile& f : iso.files) printf("%10u  %s\n", f.size, f.path.c_str());
            return 0;
        }
        if (mode == L"check" && argc == 3) return CheckGame(argv[2]);
        if (mode == L"game" && argc == 4) return CopyGame(argv[2], argv[3]);
        if (mode == L"checkdlc" && argc == 3) return CheckDlc(argv[2]);
        if (mode == L"dlc" && argc == 4) return CopyDlc(argv[2], argv[3]);
        if (mode == L"build" && argc >= 3)
        {
            fs::path toolchain;
            bool keep = false;
            unsigned jobs = 0;
            for (int i = 3; i < argc; i++)
            {
                const std::wstring option = argv[i];
                if (option == L"--toolchain" && i + 1 < argc) toolchain = argv[++i];
                else if (option == L"--jobs" && i + 1 < argc) jobs = unsigned(_wtoi(argv[++i]));
                else if (option == L"--keep") keep = true;
                else return Fail("unknown option");
            }
            return BuildGame(argv[2], toolchain, keep, jobs);
        }
    }
    catch (const std::exception& e) { return Fail(e.what()); }
    printf("nier_gamefiles check <folder or .iso> | game <folder or .iso> <root> | checkdlc <folder> | dlc <folder> <root> | build <root> [--toolchain <folder>] [--jobs <n>] [--keep]\n");
    return 1;
}
