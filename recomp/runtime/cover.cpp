// Function coverage (debugging; only a coverage build of the game's code reports, see
// cover_prologue.h, tools/cover_dll.cpp and tools/build_cover.ps1: run with
// NIER_GAME_DLL=nier_game_cover.dll).
// NIER_COVER=<first frame>,<last frame>: over those frames, notes for every guest function that
// runs the first and last frame it ran in and how many frames it ran in; the list is logged after
// the last frame. A function that ran in one or two frames out of hundreds is what happened then.
// F8 in the game (CoverRequest) does the same for the next two seconds, as often as it is pressed:
// press it once while something shows and once while it does not, and compare the two lists.
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include "guest.h"

// The switch the game's code looks at: in a coverage build of nier_game.dll (asked for through its
// NierCoverLink), otherwise this byte, which nothing reads.
static unsigned char gCoverOff = 0;
static unsigned char* gCoverSwitch = &gCoverOff;
#define gCoverOn (*gCoverSwitch)

namespace
{
    struct Seen { uint64_t first, last; uint32_t frames; uint64_t list[10]; };   // list: the first frames it ran in
    std::mutex gCoverMutex;
    std::unordered_map<const char*, Seen> gCovered;
    uint64_t gCoverFirst = ~0ull, gCoverLast = 0;
    std::atomic<bool> gCoverAsked{ false };
    ULONGLONG gCoverUntilMs = 0;   // a window asked for with F8 ends at this time
    int gCoverWindow = 0;
}

void CoverRequest() { gCoverAsked = true; }

static void CoverHit(const char* name)
{
    const uint64_t frame = GpuFrameCount();
    std::lock_guard lock(gCoverMutex);
    auto [entry, added] = gCovered.try_emplace(name, Seen{ frame, frame, 1, { frame } });
    if (!added && entry->second.last != frame)
    {
        Seen& seen = entry->second;
        if (seen.frames < 10) seen.list[seen.frames] = frame;
        seen.last = frame;
        seen.frames++;
    }
}

// Called once a frame (from the frame counter's owner).
void CoverTick(uint64_t frame)
{
    static const bool wanted = [] {
        char value[64];
        if (!GetEnvironmentVariableA("NIER_COVER", value, sizeof(value))) return false;
        return sscanf(value, "%llu,%llu", &gCoverFirst, &gCoverLast) == 2;
    }();
    const bool asked = gCoverAsked.exchange(false);
    if (!wanted && !asked && !gCoverUntilMs) return;
    static const bool linked = [] {
        typedef unsigned char* Link(void (*report)(const char*));
        for (const char* dll : { "nier_game_cover.dll", "nier_game.dll" })
            if (HMODULE module = GetModuleHandleA(dll))
                if (Link* link = reinterpret_cast<Link*>(GetProcAddress(module, "NierCoverLink"))) { gCoverSwitch = link(&CoverHit); return true; }
        Log("[cover] NIER_COVER needs a coverage build of the game's code (tools\\build_cover.ps1, NIER_GAME_DLL=nier_game_cover.dll)\n");
        return false;
    }();
    if (!linked) return;
    if (asked && !gCoverUntilMs)
    {
        std::lock_guard lock(gCoverMutex);
        gCovered.clear();
        gCoverFirst = frame;
        gCoverUntilMs = GetTickCount64() + 2000;
        gCoverOn = 1;
        Log("[cover] window %d begins at frame %llu (F8)\n", ++gCoverWindow, (unsigned long long)frame);
        return;
    }
    if (gCoverUntilMs)
    {
        if (GetTickCount64() < gCoverUntilMs) return;
        gCoverUntilMs = 0;
        gCoverLast = frame;
    }
    else
    {
        if (frame >= gCoverFirst && frame <= gCoverLast) { gCoverOn = 1; return; }
        if (!gCoverOn) return;
    }
    gCoverOn = 0;
    std::lock_guard lock(gCoverMutex);
    Log("[cover] %zu functions ran in frames %llu-%llu (window %d)\n", gCovered.size(), gCoverFirst, gCoverLast, gCoverWindow);
    for (const auto& [name, seen] : gCovered)
    {
        char frames[160] = "";
        if (seen.frames <= 10)
            for (uint32_t i = 0; i < seen.frames; i++) snprintf(frames + strlen(frames), sizeof(frames) - strlen(frames), " %llu", seen.list[i]);
        Log("[cover] %s first %llu last %llu frames %u%s%s\n", name, seen.first, seen.last, seen.frames, *frames ? ":" : "", frames);
    }
}
