// Keeps the captures folder within a size limit (see framecapture.h).
//
// After a capture or recording is saved, the newest ones are kept up to NIER_CAPTURE_MAX_GB
// (default 10, 0 = no limit) and everything older is deleted with the files that belong to it.
// Captures named in captures/keep.txt, one a line (seq_f49124), are never deleted and don't count.
// Only frame_f<N>.nfrm and seq_f<N>.nseq and their companions are touched, nothing else in the folder.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "framecapture.h"

void Log(const char* format, ...);

namespace
{
    namespace fs = std::filesystem;

    struct Saved
    {
        fs::path file;
        std::string name, number;   // "seq_f49124", "49124"
        bool sequence;
        uint64_t size;
        fs::file_time_type when;
    };

    // "frame_f<N>.nfrm" or "seq_f<N>.nseq".
    bool Parse(const fs::path& file, Saved& out)
    {
        const std::string extension = file.extension().string();
        out.sequence = extension == ".nseq";
        if (!out.sequence && extension != ".nfrm") return false;
        out.name = file.stem().string();
        const std::string prefix = out.sequence ? "seq_f" : "frame_f";
        if (out.name.compare(0, prefix.size(), prefix) != 0) return false;
        out.number = out.name.substr(prefix.size());
        return !out.number.empty() && out.number.find_first_not_of("0123456789") == std::string::npos;
    }

    std::set<std::string> Protected(const fs::path& folder)
    {
        std::set<std::string> names;
        std::ifstream file(folder / "keep.txt");
        for (std::string line; std::getline(file, line);)
        {
            if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);   // saved by Notepad
            const size_t first = line.find_first_not_of(" \t\r"), last = line.find_last_not_of(" \t\r");
            if (first != std::string::npos) names.insert(line.substr(first, last - first + 1));
        }
        return names;
    }
}

int CaptureTrim(const std::string& folderName, double maxBytes, const std::string& justSaved)
{
    static std::mutex one;
    std::lock_guard lock(one);
    std::error_code error;
    const fs::path folder(folderName);
    // keep.txt there but unreadable: delete nothing rather than something protected.
    if (fs::exists(folder / "keep.txt", error) && !std::ifstream(folder / "keep.txt")) return 0;
    const std::set<std::string> keep = Protected(folder);
    const std::string latest = fs::path(justSaved).stem().string();
    std::vector<Saved> saved;
    double total = 0;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
    {
        Saved s;
        if (!Parse(it->path(), s) || keep.count(s.name) || keep.count(it->path().filename().string())) continue;
        std::error_code sizeError, timeError;
        s.file = it->path();
        s.size = it->file_size(sizeError);
        s.when = it->last_write_time(timeError);
        if (sizeError || timeError) continue;
        if (s.name == latest) total += double(s.size);   // always kept
        else saved.push_back(std::move(s));
    }
    if (error) return 0;
    std::sort(saved.begin(), saved.end(), [](const Saved& a, const Saved& b) { return a.when > b.when; });

    int deleted = 0;
    uint64_t freed = 0;
    bool full = false;
    for (const Saved& s : saved)
    {
        full = full || total + double(s.size) > maxBytes;
        if (!full) { total += double(s.size); continue; }
        std::error_code failed;
        if (!fs::remove(s.file, failed) || failed) continue;   // in use (a replay): next time
        for (const std::string& name : { s.name + ".txt", s.name + ".png", s.sequence ? std::string() : "capture_f" + s.number + ".log" })
            if (!name.empty()) fs::remove(folder / name, failed);
        fs::remove_all(folder / (s.name + "_frames"), failed);
        deleted++;
        freed += s.size;
    }
    if (deleted) Log("[capture] over the %.0f GB limit: deleted the %d oldest captures, %.0f MB\n", maxBytes / 1e9, deleted, freed / 1e6);
    return deleted;
}

void CaptureTrimLater(const std::string& path)
{
    static const double maxBytes = [] { const char* v = getenv("NIER_CAPTURE_MAX_GB"); return (v && *v ? atof(v) : 10.0) * 1e9; }();
    if (maxBytes <= 0) return;
    const std::string folder = fs::path(path).parent_path().string();
    if (folder.empty()) return;
    // On a thread of its own: deleting gigabytes must not hold up a frame.
    std::thread([folder, path] { CaptureTrim(folder, maxBytes, path); }).detach();
}
