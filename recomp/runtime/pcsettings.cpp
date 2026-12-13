// PC settings: the settings file and the in-game "PC Settings" page.
//
// The page lives in the game's own Options menus. "Select Device" (no storage devices on PC) at the
// bottom of Game Settings, from the title and from the pause menu, is relabelled "PC Settings"; choosing
// it swaps the page's records for ours and lays the page out again, and Return / B swaps the Game
// Settings records back. All of it runs through mid-asm hooks (recomp/config/nier_hooks.toml):
//
//   menu object (sub_8241A188 builds its settings page, sub_8241C020 handles input):
//     +3556 current page kind (4-7 are settings pages)
//     +3572 first record in view, +3576 the cursor's row within the view
//     +3916 24 records of 56 bytes: +0 type, +1 value, +2 min, +3 max, +4 default, +5 flag,
//           +6 32-byte text buffer, +40 item id, +44 label text id, +48 help text id, +52 extra
//           types: 2 on/off, 4 three-way, 5 slider, 6 volume bars, 8 spacer, 9 page, 10 action
//     +5264 records in use
//   item ids 4-21 are copied into the game config by sub_82415C48 and 22-36 are actions (22 Return,
//   26 Restore Defaults, 27 Select Device); ours start at 60 so the game ignores them.
//   text ids go through sub_823CB8C8 (table, id) -> string; a record's value text through
//   sub_82416C20 (record) -> string.
#include <windows.h>
#include <cstdio>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include "guest.h"
#include "settings.h"
#include "renderer.h"
#include "input.h"
#include "glyphs.h"

bool RendererFsr4Available();   // renderer.h
bool RendererDlssAvailable();

extern "C" PPC_FUNC(__imp__sub_824197A8);
extern "C" PPC_FUNC(__imp__sub_824178D0);
extern "C" PPC_FUNC(__imp__sub_82416168);
extern "C" PPC_FUNC(__imp__sub_82419120);
extern "C" PPC_FUNC(__imp__sub_82416038);

namespace
{
    PcSettings gSettings;

    std::string SettingsPath()
    {
        char path[MAX_PATH];
        if (GetEnvironmentVariableA("NIER_SETTINGS_FILE", path, sizeof(path))) return path;
        GetModuleFileNameA(nullptr, path, sizeof(path));
        std::string text = path;
        return text.substr(0, text.find_last_of("\\/") + 1) + "settings.ini";
    }

    struct Field { const char* key; std::atomic<int>* value; int min, max; };
    std::vector<Field> Fields()
    {
        return {
            { "borderless", &gSettings.borderless, 0, 1 },
            { "frame_rate", &gSettings.frameRate60, 0, 7 },
            { "vsync", &gSettings.vsync, 0, 1 },
            { "output_resolution", &gSettings.outputResolution, 0, 7 },
            { "shadow_quality", &gSettings.shadowQuality, 0, 3 },
            { "upscaling", &gSettings.upscaling, 0, 4 },
            { "upscaling_quality", &gSettings.upscalingQuality, 0, 6 },
            { "save_page", &gSettings.savePage, 1, 10 },
            { "show_fps", &gSettings.showFps, 0, 1 },
            { "master_volume", &gSettings.masterVolume, 0, 10 },
            { "mute_in_background", &gSettings.muteInBackground, 0, 1 },
            { "mouse_sensitivity", &gSettings.mouseSensitivity, 0, 10 },
            { "button_icons", &gSettings.buttonIcons, 0, 5 },
            { "check_updates", &gSettings.checkUpdates, 0, 1 },
            { "skip_update", &gSettings.skipUpdate, 0, 999999999 },
        };
    }

    // ---- text ---------------------------------------------------------------------------------
    // Our text ids sit far above the game's (which are below 0x02000000).
    constexpr uint32_t kTextBase = 0x7E000000;
    enum Text : uint32_t
    {
        T_PcSettings = kTextBase, T_PcSettingsHelp,
        T_DisplayMode, T_DisplayModeHelp, T_FrameRate, T_FrameRateHelp, T_VSync, T_VSyncHelp,
        T_MasterVolume, T_MasterVolumeHelp, T_MuteInBackground, T_MuteInBackgroundHelp, T_ReturnHelp,
        T_Windowed, T_Borderless, T_30fps, T_60fps, T_On, T_Off,
        T_QuitToDesktop,
        T_KeysButtons, T_KeysButtonsHelp, T_KeysMove, T_KeysMoveHelp, T_KeysDefaults, T_KeysDefaultsHelp, T_KeyHelp, T_KeysReturnHelp, T_PressKey,
        T_MouseSensitivity, T_MouseSensitivityHelp,
        T_Icons, T_IconsHelp, T_IconAuto, T_IconXbox, T_IconPs4, T_IconPs5, T_IconSteam, T_IconOriginal,
        T_Resolution, T_ResolutionHelp, T_Res360, T_Res480, T_Res540, T_Res720, T_Res900, T_Res1080, T_Res1440, T_Res1800, T_Res2160, T_Res2880,
        T_Shadows, T_ShadowsHelp, T_ShadowOriginal, T_ShadowHigh, T_ShadowVeryHigh, T_ShadowUltra,
        T_Upscaling, T_UpscalingHelp, T_UpscalingOff, T_UpscalingFsr1, T_UpscalingFsr3, T_UpscalingFsr4, T_UpscalingHelp4,
        T_Uncapped, T_90fps, T_120fps, T_144fps, T_240fps,
        T_FpsCounter, T_FpsCounterHelp,
        T_UpQuality, T_UpQualityHelp, T_UpCustom, T_UpUltraQuality, T_UpQualityMode, T_UpBalanced, T_UpPerformance, T_UpUltraPerformance, T_UpNative,
        T_40fps,
        T_OutputRes, T_OutputResHelp, T_OutScreen,
        T_UpscalingDlss, T_UpscalingHelpDlss,
        T_Updates, T_UpdatesHelp,
        T_Count
    };
    const char* kStrings[T_Count - kTextBase] = {
        "PC Settings", "Adjust display, frame rate and audio settings for PC.",
        "Display Mode", "Play in a window or in borderless fullscreen\n(also Alt+Enter).",
        "Frame Rate", "60 fps is well tested; higher rates are experimental.\nVSync also limits the game to the display's rate.",
        "VSync", "Synchronize frames with the display to prevent tearing.\nOn a Steam Deck the system does this itself.",
        "Master Volume", "Adjust the overall volume.",
        "Mute in Background", "Silence the game while its window isn't focused.",
        "Save PC settings and return to Game Settings.",
        "Windowed", "Borderless", "30 fps", "60 fps", "On", "Off",
        "Quit to Desktop",
        "Key Bindings: Actions", "Choose the keys and mouse buttons for attacks,\nabilities and menus.",
        "Key Bindings: Movement", "Choose the keyboard keys for movement and the camera.",
        "Restore Default Keys", "Put every key binding back to its default.",
        "Press Left or Right, then the new key or mouse button.\nBackspace cancels.",
        "Save the key bindings and return to PC Settings.",
        "Press a key...",
        "Mouse Sensitivity", "Adjust how fast the mouse turns the camera.\nThe lowest setting turns it off.",
        "Button Icons", "Choose the controller button icons.\nKeyboard and mouse always show their own.",
        "Auto", "Xbox Series", "PlayStation 4", "PlayStation 5", "Steam Deck", "Xbox 360",
        "Resolution", "Choose the resolution the game is drawn at.\nNot used while Upscaling is on with a Quality other than Custom.",
        "640 x 360", "854 x 480", "960 x 540", "1280 x 720", "1600 x 900", "1920 x 1080", "2560 x 1440", "3200 x 1800", "3840 x 2160", "5120 x 2880",
        "Shadow Quality", "Choose how detailed shadows are.\nOriginal is the game's own, with blocky edges.",
        "Original", "High", "Very High", "Ultra",
        "Upscaling", "Choose how a resolution below the screen's is enlarged.\nFSR 3.1 rebuilds detail over several frames.",
        "Off", "FSR 1", "FSR 3.1", "FSR 4",
        "Choose how a resolution below the screen's is enlarged.\nFSR 4 looks best and costs the most.",
        "Uncapped", "90 fps", "120 fps", "144 fps", "240 fps",
        "Frame Rate Counter", "Show the current frame rate in the top left corner.",
        "Upscaling Quality", "With Upscaling on: how much smaller than the output the game\nis drawn. Native: same size, FSR 3 anti-aliasing only.",
        "Custom", "Ultra Quality", "Quality", "Balanced", "Performance", "Ultra Performance", "Native",
        "40 fps",
        "Output Resolution", "The size of the picture. Screen's own fits the display;\na larger one is drawn bigger and scaled down to it.",
        "Screen's own",
        "DLSS", "Choose how a resolution below the screen's is enlarged.\nDLSS (NVIDIA RTX) rebuilds detail over several frames.",
        "Check for Updates", "Look for a newer version when the game starts\n(one request to GitHub). You are asked before updating.",
    };
    uint32_t gStrings[T_Count - kTextBase] = {};   // guest copies
    std::once_flag gStringsOnce;

    uint32_t GuestText(uint32_t id)
    {
        std::call_once(gStringsOnce, [] {
            for (uint32_t i = 0; i < T_Count - kTextBase; i++)
            {
                const size_t n = strlen(kStrings[i]) + 1;
                gStrings[i] = GuestAlloc(uint32_t(n), 4, Region::Heap);
                memcpy(g_base + gStrings[i], kStrings[i], n);
            }
        });
        return gStrings[id - kTextBase];
    }

    // Text that changes (key names): one guest buffer per slot, rewritten in place.
    constexpr uint32_t kKeyLabelText = kTextBase + 0x1000;   // + action index: the action's name
    uint32_t DynamicText(uint32_t slot, const std::string& text)
    {
        static uint32_t buffers[kKeyActions * 2] = {};
        static std::mutex mutex;
        std::lock_guard lock(mutex);
        if (!buffers[slot]) buffers[slot] = GuestAlloc(64, 4, Region::Heap);
        strncpy(reinterpret_cast<char*>(g_base + buffers[slot]), text.c_str(), 63);
        W8(buffers[slot] + 63, 0);
        return buffers[slot];
    }

    // ---- the page -----------------------------------------------------------------------------
    constexpr uint32_t kRecords = 3916, kRecordSize = 56, kRecordCount = 24, kRecordsInUse = 5264, kPageKind = 3556;
    constexpr uint32_t kScroll = 3572, kCursorRow = 3576;
    constexpr uint32_t kSelectDeviceLabel = 11100300, kReturnLabel = 6731000;
    constexpr uint32_t kItemReturn = 22, kItemSpacer = 37, kItemSelectDevice = 27;
    constexpr uint32_t kItemKeysButtons = 70, kItemKeysMove = 71, kItemKeysDefaults = 72, kItemKey = 100;   // kItemKey + action index
    constexpr int kKeysPerPage = 12;

    struct Item { uint32_t id; uint8_t type; std::atomic<int>* value; uint8_t max; Text label, help; Text values[10]; };   // types 2 and 4 name their values
    const Item kItems[] = {
        { 60, 2, &gSettings.borderless, 1, T_DisplayMode, T_DisplayModeHelp, { T_Windowed, T_Borderless } },
        { 61, 4, &gSettings.frameRate60, 6, T_FrameRate, T_FrameRateHelp, { T_30fps, T_40fps, T_60fps, T_120fps, T_144fps, T_240fps, T_Uncapped } },   // in menu order: see MenuValue
        { 62, 2, &gSettings.vsync, 1, T_VSync, T_VSyncHelp, { T_Off, T_On } },
        { 74, 2, &gSettings.showFps, 1, T_FpsCounter, T_FpsCounterHelp, { T_Off, T_On } },
        { 67, 4, &gSettings.outputResolution, 7, T_OutputRes, T_OutputResHelp, { T_OutScreen, T_Res720, T_Res900, T_Res1080, T_Res1440, T_Res1800, T_Res2160, T_Res2880 } },
        { 69, 4, &gSettings.upscaling, 4, T_Upscaling, T_UpscalingHelp, { T_UpscalingOff, T_UpscalingFsr1, T_UpscalingFsr3, T_UpscalingFsr4, T_UpscalingDlss } },   // by stored value: see UpscalingChoices
        { 75, 4, &gSettings.upscalingQuality, 5, T_UpQuality, T_UpQualityHelp, { T_UpNative, T_UpUltraQuality, T_UpQualityMode, T_UpBalanced, T_UpPerformance, T_UpUltraPerformance } },   // stored from 1: see MenuValue
        { 68, 4, &gSettings.shadowQuality, 3, T_Shadows, T_ShadowsHelp, { T_ShadowOriginal, T_ShadowHigh, T_ShadowVeryHigh, T_ShadowUltra } },
        { 63, 6, &gSettings.masterVolume, 10, T_MasterVolume, T_MasterVolumeHelp, {} },
        { 64, 2, &gSettings.muteInBackground, 1, T_MuteInBackground, T_MuteInBackgroundHelp, { T_Off, T_On } },
        { 65, 6, &gSettings.mouseSensitivity, 10, T_MouseSensitivity, T_MouseSensitivityHelp, {} },
        { 66, 4, &gSettings.buttonIcons, 5, T_Icons, T_IconsHelp, { T_IconAuto, T_IconXbox, T_IconPs4, T_IconPs5, T_IconSteam, T_IconOriginal } },
        { 76, 2, &gSettings.checkUpdates, 1, T_Updates, T_UpdatesHelp, { T_Off, T_On } },
    };
    // The Frame Rate row lists 30, 40, 60, 120, 144, 240 and Uncapped. Stored values are older than
    // that list: 40 fps was added later and is stored as 7, after the others, and 90 fps (stored as
    // 2) was taken off the list (it still works when set in settings.ini's place by
    // NIER_FRAME_RATE; a saved 90 is read as 120). The row's position for a stored value, and back.
    // The Upscaling Quality row starts at Native, stored as 1 (0 was "Custom", no longer offered).
    // The Upscaling row lists only what this system can do: Off, FSR 1, FSR 3.1, then FSR 4 (stored
    // as 3) where the driver has it and DLSS (stored as 4) on an NVIDIA RTX card with its files.
    // Fills `stored` with the stored value of each position and returns how many there are.
    int UpscalingChoices(int stored[5])
    {
        int count = 0;
        stored[count++] = 0; stored[count++] = 1; stored[count++] = 2;
        if (RendererFsr4Available()) stored[count++] = 3;
        if (RendererDlssAvailable()) stored[count++] = 4;
        return count;
    }
    // The Upscaling Quality row for an Upscaling setting (stored value): Native (stored as 1), Ultra
    // Quality (2) only with FSR 1 or with Upscaling off, then Quality to Ultra Performance (3-6).
    // The temporal upscalers (FSR 3.1, FSR 4, DLSS) are not offered Ultra Quality: DLSS has no such
    // mode, and the renderer counts a stored 2 as Quality for all three (UpscalingQuality).
    int QualityChoices(int upscaling, int stored[6])
    {
        int count = 0;
        stored[count++] = 1;
        if (upscaling < 2) stored[count++] = 2;
        for (int q = 3; q <= 6; q++) stored[count++] = q;
        return count;
    }
    int QualityPosition(int upscaling, int stored)
    {
        int choices[6];
        const int count = QualityChoices(upscaling, choices);
        stored = std::clamp(stored, 1, 6);
        for (int i = 0; i < count; i++) if (choices[i] == stored) return i;
        return 1;   // Ultra Quality saved, with a temporal upscaler: Quality
    }
    int MenuValue(const Item& item, int stored)
    {
        if (item.value == &gSettings.upscaling)
        {
            int choices[5];
            const int count = UpscalingChoices(choices);
            for (int i = 0; i < count; i++) if (choices[i] == stored) return i;
            return 2;   // FSR 4 or DLSS saved on a system without it: FSR 3.1 does the work
        }
        if (item.value == &gSettings.upscalingQuality) return QualityPosition(gSettings.upscaling.load(), stored);
        if (item.value != &gSettings.frameRate60) return stored;
        static const int kPosition[8] = { 0, 2, 3, 3, 4, 5, 6, 1 };
        return kPosition[std::clamp(stored, 0, 7)];
    }
    int StoredValue(const Item& item, int menu)
    {
        if (item.value == &gSettings.upscaling)
        {
            int choices[5];
            const int count = UpscalingChoices(choices);
            return choices[std::clamp(menu, 0, count - 1)];
        }
        if (item.value == &gSettings.upscalingQuality)
        {
            int choices[6];
            const int count = QualityChoices(gSettings.upscaling.load(), choices);
            return choices[std::clamp(menu, 0, count - 1)];
        }
        if (item.value != &gSettings.frameRate60) return menu;
        static const int kStored[7] = { 0, 7, 1, 3, 4, 5, 6 };
        return kStored[std::clamp(menu, 0, 6)];
    }

    // The number of the item's last value: Upscaling ends with FSR 4 only on a system that has it.
    // Output Resolution ends at the last size not more than twice the screen's height: beyond
    // that nothing is gained and a small device runs out of memory (5120x2880 on a Steam Deck).
    int ItemMax(const Item& item)
    {
        if (item.value == &gSettings.upscaling) { int choices[5]; return UpscalingChoices(choices) - 1; }
        if (item.value == &gSettings.upscalingQuality) { int choices[6]; return QualityChoices(gSettings.upscaling.load(), choices) - 1; }
        if (item.value == &gSettings.outputResolution)
        {
            static const int kHeights[8] = { 0, 720, 900, 1080, 1440, 1800, 2160, 2880 };
            const int limit = 2 * (std::min)(GetSystemMetrics(SM_CYSCREEN), GetSystemMetrics(SM_CXSCREEN) * 9 / 16);   // the height of a 16:9 picture on the screen, twice
            int last = 1;
            for (int i = 1; i < 8; i++) if (kHeights[i] <= limit) last = i;
            return last;
        }
        return item.max;
    }

    const Item* FindItem(uint32_t id)
    {
        for (const Item& item : kItems) if (item.id == id) return &item;
        return nullptr;
    }

    // One menu at a time can be showing the PC page; its Game Settings records wait here.
    // Pages: PC Settings sits on Game Settings; the two Key Bindings pages sit on PC Settings.
    enum class Page { Pc, Keys };
    std::mutex gPageMutex;
    uint32_t gPcMenu = 0;
    Page gPage = Page::Pc;
    int gKeysFirst = 0;                 // first action on the open Key Bindings page
    uint32_t gPcCursorRow = 0;          // where the cursor was on PC Settings
    int gCaptureAction = -1;            // action waiting for a key, or -1
    uint32_t gCaptureRow = 0;
    std::vector<uint8_t> gSavedRecords;
    uint32_t gSavedCount = 0, gSavedScroll = 0, gSavedCursorRow = 0;
    // Upscaling went to or from Off while the PC page was open: the page's rows are written again
    // (the Upscaling Quality row is there only with Upscaling on). Done by PcSettingsTick.
    std::atomic<bool> gRefillPc{ false };

    void WriteRecord(uint32_t record, uint8_t type, uint8_t value, uint8_t min, uint8_t max, uint8_t flag, uint32_t item, uint32_t label, uint32_t help)
    {
        memset(g_base + record, 0, kRecordSize);
        W8(record + 0, type); W8(record + 1, value); W8(record + 2, min); W8(record + 3, max); W8(record + 4, value); W8(record + 5, flag);
        W32(record + 40, item); W32(record + 44, label); W32(record + 48, help); W32(record + 52, 0xFFFFFFFF);
    }

    void ClearRecord(uint32_t record)
    {
        memset(g_base + record, 0, kRecordSize);
        W32(record + 40, 0xFFFFFFFF);
        W32(record + 52, 0xFFFFFFFF);
    }

    uint32_t FillPcRecords(uint32_t menu)
    {
        const uint32_t first = menu + kRecords;
        uint32_t n = 0;
        for (const Item& item : kItems)
        {
            if (item.value == &gSettings.upscalingQuality && gSettings.upscaling.load() == 0) continue;   // nothing to choose with Upscaling off
            const int max = ItemMax(item);
            const Text help = item.value != &gSettings.upscaling ? item.help : RendererDlssAvailable() ? Text(T_UpscalingHelpDlss) : RendererFsr4Available() ? Text(T_UpscalingHelp4) : item.help;
            WriteRecord(first + n++ * kRecordSize, item.type, uint8_t((std::min)(MenuValue(item, item.value->load()), max)), 0, uint8_t(max), (item.type == 2 || item.type == 4) ? 1 : 0, item.id, item.label, help);
        }
        WriteRecord(first + n++ * kRecordSize, 10, 0, 0, 0, 0, kItemKeysButtons, T_KeysButtons, T_KeysButtonsHelp);
        WriteRecord(first + n++ * kRecordSize, 10, 0, 0, 0, 0, kItemKeysMove, T_KeysMove, T_KeysMoveHelp);
        WriteRecord(first + n++ * kRecordSize, 8, 0, 0, 0, 0, kItemSpacer, 0xFFFFFFFF, 0xFFFFFFFF);
        WriteRecord(first + n++ * kRecordSize, 10, 0, 0, 0, 0, kItemReturn, kReturnLabel, T_ReturnHelp);
        for (uint32_t i = n; i < kRecordCount; i++) ClearRecord(first + i * kRecordSize);
        return n;
    }

    // A Key Bindings page: one two-way row per action (changing it starts the key capture; its value
    // text is the key's name), Restore Default Keys and Return.
    uint32_t FillKeyRecords(uint32_t menu, int firstAction)
    {
        const uint32_t first = menu + kRecords;
        uint32_t n = 0;
        // Actions: the buttons (the left stick click, 10, does nothing in this game) and the D-pad's
        // menus; Movement: the two sticks.
        static const int kActionsPage[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11, 20, 21, 22, 23 };
        static const int kMovementPage[] = { 12, 13, 14, 15, 16, 17, 18, 19 };
        const int* list = firstAction ? kMovementPage : kActionsPage;
        const int count = firstAction ? int(std::size(kMovementPage)) : int(std::size(kActionsPage));
        for (int i = 0; i < count; i++)
            WriteRecord(first + n++ * kRecordSize, 2, 0, 0, 1, 1, kItemKey + list[i], kKeyLabelText + list[i], T_KeyHelp);
        WriteRecord(first + n++ * kRecordSize, 8, 0, 0, 0, 0, kItemSpacer, 0xFFFFFFFF, 0xFFFFFFFF);
        WriteRecord(first + n++ * kRecordSize, 10, 0, 0, 0, 0, kItemKeysDefaults, T_KeysDefaults, T_KeysDefaultsHelp);
        WriteRecord(first + n++ * kRecordSize, 10, 0, 0, 0, 0, kItemReturn, kReturnLabel, T_KeysReturnHelp);
        for (uint32_t i = n; i < kRecordCount; i++) ClearRecord(first + i * kRecordSize);
        return n;
    }

    void EndCapture()
    {
        gCaptureAction = -1;
        InputSetCapture(false);
    }

    // Copies the page's values into the settings. Display Mode waits for Return (live, the window
    // would switch while scrolling past it); the rest apply as they change.
    void ReadPcRecords(uint32_t menu, bool includeDisplayMode)
    {
        const int upscalingBefore = gSettings.upscaling.load();
        uint32_t qualityRecord = 0;
        for (uint32_t i = 0; i < kRecordCount; i++)
        {
            const uint32_t record = menu + kRecords + i * kRecordSize;
            const Item* item = FindItem(R32(record + 40));
            if (!item || (!includeDisplayMode && item->value == &gSettings.borderless)) continue;
            if (item->value == &gSettings.upscalingQuality) { qualityRecord = record; continue; }
            item->value->store(StoredValue(*item, std::clamp(int(int8_t(R8(record + 1))), 0, ItemMax(*item))));
        }
        if (qualityRecord)
        {
            // The Upscaling Quality row's list depends on the Upscaling row (QualityChoices): its
            // position is read by the list it was shown with, and when Upscaling has just changed
            // the row's record is given the new list's position and length.
            int choices[6];
            const int count = QualityChoices(upscalingBefore, choices);
            const int stored = choices[std::clamp(int(int8_t(R8(qualityRecord + 1))), 0, count - 1)];
            const int upscaling = gSettings.upscaling.load();
            const int position = QualityPosition(upscaling, stored), max = QualityChoices(upscaling, choices) - 1;
            gSettings.upscalingQuality.store(choices[position]);
            if (R8(qualityRecord + 1) != position) { W8(qualityRecord + 1, uint8_t(position)); W8(qualityRecord + 4, uint8_t(position)); }
            if (R8(qualityRecord + 3) != max) W8(qualityRecord + 3, uint8_t(max));
        }
        if ((upscalingBefore == 0) != (gSettings.upscaling.load() == 0)) gRefillPc = true;
    }

    // Writes the PC page's rows again after Upscaling went to or from Off (the caller lays the page
    // out). The Display Mode row keeps the value shown (it is applied only on Return), and the
    // cursor stays on its row.
    void RefillPcRecords(uint32_t menu)
    {
        auto displayMode = [&]() -> uint32_t {
            for (uint32_t i = 0; i < kRecordCount; i++)
            {
                const uint32_t record = menu + kRecords + i * kRecordSize;
                const Item* item = FindItem(R32(record + 40));
                if (item && item->value == &gSettings.borderless) return record;
            }
            return 0;
        };
        uint32_t record = displayMode();
        const int shown = record ? R8(record + 1) : -1;
        const uint32_t count = FillPcRecords(menu);
        W32(menu + kRecordsInUse, count);
        record = displayMode();
        if (record && shown >= 0) W8(record + 1, uint8_t(shown));
        constexpr uint32_t kVisibleRows = 9;
        const uint32_t row = R32(menu + kScroll) + R32(menu + kCursorRow);
        const uint32_t scroll = (std::min)(R32(menu + kScroll), count > kVisibleRows ? count - kVisibleRows : 0u);
        W32(menu + kScroll, scroll);
        W32(menu + kCursorRow, (std::min)(row, count - 1) - scroll);
    }

    // Lays the page out again from its records: the calls the builder makes after filling them
    // (without its copy of the game config into the menu, so pending Game Settings changes stay).
    void LayOutPage(uint32_t menu)
    {
        PPCContext& ctx = *CurrentContext();
        const PPCContext saved = ctx;
        const uint32_t kind = R32(menu + kPageKind);
        using Function = void (*)(PPCContext&, uint8_t*);
        for (Function f : { __imp__sub_824197A8, __imp__sub_824178D0, __imp__sub_82416168, __imp__sub_82419120, __imp__sub_82416038 })
        {
            ctx.r3.u64 = menu;
            ctx.r4.u64 = kind;
            f(ctx, g_base);
        }
        ctx = saved;
    }

    void ApplySettings()
    {
        PresenterSetFullscreen(gSettings.borderless != 0);
    }
}

PcSettings& Settings() { return gSettings; }

void SettingsLoad()
{
    const std::string path = SettingsPath();
    if (FILE* file = fopen(path.c_str(), "r"))
    {
        char line[256];
        int oldResolution = -1;      // resolution_scale, the setting Output Resolution replaced
        bool hasOutput = false;
        int fileQuality = 0;         // upscaling_quality as the file has it (absent, as in older files: 0, "Custom")
        while (fgets(line, sizeof(line), file))
        {
            char key[64];
            int value;
            if (sscanf(line, " %63[^= ] = %d", key, &value) != 2) continue;
            if (strcmp(key, "resolution_scale") == 0) oldResolution = std::clamp(value, 0, 9);
            if (strcmp(key, "output_resolution") == 0) hasOutput = true;
            if (strcmp(key, "upscaling_quality") == 0) fileQuality = value;
            for (const Field& field : Fields())
                if (strcmp(field.key, key) == 0) field.value->store(std::clamp(value, field.min, field.max));
            // The setting's name before it had more than three values (0 30 fps, 1 60 fps, 2 and up uncapped).
            if (strcmp(key, "frame_rate_60") == 0) gSettings.frameRate60 = value <= 0 ? 0 : value == 1 ? 1 : 6;
            if (strcmp(key, "frame_rate") == 0 && value == 2) gSettings.frameRate60 = 3;   // 90 fps is no longer offered: 120
            if (strncmp(key, "key_", 4) == 0) InputSetKeyById(key + 4, std::clamp(value, 0, 254));
        }
        fclose(file);
        // A file from before Output Resolution: what it asked for, as nearly as the new settings say it.
        // Its Resolution only counted with Upscaling off or on "Custom" (a quality mode replaced it).
        if (!hasOutput && oldResolution >= 0 && (gSettings.upscaling.load() == 0 || fileQuality == 0))
        {
            if (oldResolution >= 4) gSettings.outputResolution = oldResolution - 2;   // 900p and up: that picture size
            else if (oldResolution < 3)
            {
                // Below 720p: drawn small and enlarged. Now the upscaler's job, at the nearest factor.
                if (gSettings.upscaling.load() == 0) gSettings.upscaling = 1;
                gSettings.upscalingQuality = oldResolution == 2 ? 2 : oldResolution == 1 ? 3 : 5;
            }
        }
        if (gSettings.upscalingQuality.load() == 0) gSettings.upscalingQuality = 1;
        Log("[settings] loaded %s\n", path.c_str());
    }
    // Environment overrides (test runs).
    char value[16];
    if (GetEnvironmentVariableA("NIER_FULLSCREEN", value, sizeof(value))) gSettings.borderless = value[0] == '1';
    if (GetEnvironmentVariableA("NIER_60FPS", value, sizeof(value))) gSettings.frameRate60 = value[0] != '0';
    if (GetEnvironmentVariableA("NIER_30FPS", value, sizeof(value))) gSettings.frameRate60 = 0;
    if (GetEnvironmentVariableA("NIER_VSYNC", value, sizeof(value))) gSettings.vsync = value[0] != '0';
    if (GetEnvironmentVariableA("NIER_FRAME_RATE", value, sizeof(value))) gSettings.frameRate60 = std::clamp(atoi(value), 0, 7);   // the setting's index
}

void SettingsSave()
{
    const std::string path = SettingsPath();
    FILE* file = fopen(path.c_str(), "w");
    if (!file) { Log("[settings] couldn't write %s\n", path.c_str()); return; }
    fprintf(file, "; NieR (recompiled) PC settings. Edited from Options > Game Settings > PC Settings.\n");
    for (const Field& field : Fields()) fprintf(file, "%s = %d\n", field.key, field.value->load());
    fprintf(file, "; Keyboard bindings (Windows virtual-key codes), from PC Settings > Key Bindings.\n");
    for (int i = 0; i < kKeyActions; i++) fprintf(file, "key_%s = %d\n", InputKeyAction(i).id, InputGetKey(i));
    fclose(file);
    Log("[settings] saved %s\n", path.c_str());
}

// Called often (each audio frame): while the PC page is open its values apply as they change.
void SettingsPollPage()
{
    std::unique_lock lock(gPageMutex, std::try_to_lock);
    if (lock && gPcMenu && gPage == Page::Pc) ReadPcRecords(gPcMenu, false);
}

// ---- mid-asm hooks (nier_hooks.toml) -------------------------------------------------------------

// sub_823CB8C8 (text table, id): our ids return our strings.
// The game's texts that name the START button follow the device in use. Text ids are those of the
// game's text table (the same in every language; ours are English).
//   1112500  "Press the START Button", 1500400 "Press the START button": reworded ("Press the
//            OPTIONS Button", "Press the Esc Key"); where the game shows them isn't known.
//   11202000 "Press START to Skip" (cutscenes): the Start icon inline. <ICON=n> draws cell n of the
//            button atlas (13 is Start), so it follows the icon set like every other icon.
static bool StartPromptText(PPCRegister& r3, PPCRegister& r4)
{
    constexpr uint32_t kTitle = 1112500, kInstall = 1500400, kSkip = 11202000;
    if (r4.u32 != kTitle && r4.u32 != kInstall && r4.u32 != kSkip) return false;
    if (GlyphSetInUse() < 0) return false;   // the game's own icons: its own wording
    const std::string text = r4.u32 == kSkip ? "Press <ICON=13> to Skip" : StartPromptWording(r4.u32 == kTitle);
    static uint32_t buffers[3] = {};
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    uint32_t& buffer = buffers[r4.u32 == kTitle ? 0 : r4.u32 == kInstall ? 1 : 2];
    if (!buffer) buffer = GuestAlloc(64, 4, Region::Heap);
    strncpy(reinterpret_cast<char*>(g_base + buffer), text.c_str(), 63);
    W8(buffer + 63, 0);
    r3.u64 = buffer;
    return true;
}

// The save messages say "Please don't turn off your console." (saving, loading and erasing game data,
// creating and loading system data, checking the storage device): "your PC" here. They are not in
// the text table but in the window system's string pool (64 KB at 0x85800818, bytes in use in the
// word after it; the object at 0x857E7120 that sub_823C50C8 fills from the window files whenever
// a scene loads, each string added by sub_823C3CC0, which hands out its address). So the pool is
// looked over whenever it has grown or been refilled, and the words are changed where they lie:
// the string ends sooner and nothing moves. Called from the text lookup and before a save message
// is shown. NIER_STORAGE_MESSAGES=1 keeps the game's own wording.
void SaveTextsSayPc()
{
    constexpr uint32_t kPool = 0x85800818, kPoolSize = 0x10000;
    static constexpr char kOld[] = "your console.", kNew[] = "your PC.";
    static const bool keep = GetEnvironmentVariableA("NIER_STORAGE_MESSAGES", nullptr, 0) > 0;
    if (keep) return;
    // A refill can end at the size it had before, so one changed string is remembered too: while
    // it still reads "your PC." and the size is the same, the pool is as it was left.
    static std::atomic<uint32_t> seen{ 0 }, mark{ 0 };
    const uint32_t used = R32(kPool + kPoolSize);
    if (used > kPoolSize) return;
    const uint32_t marked = mark.load(std::memory_order_relaxed);
    if (used == seen.load(std::memory_order_relaxed) && (!marked || memcmp(g_base + kPool + marked, kNew, sizeof(kNew)) == 0)) return;
    static std::mutex mutex;
    std::lock_guard lock(mutex);
    char* pool = reinterpret_cast<char*>(g_base + kPool);
    int changed = 0;
    for (uint32_t at = 0; at + sizeof(kOld) <= used; at++)
    {
        if (pool[at] != 'y' || memcmp(pool + at, kOld, sizeof(kOld)) != 0) continue;   // with its end: a whole string's tail
        memcpy(pool + at, kNew, sizeof(kNew));
        mark = at;
        changed++;
    }
    seen = used;
    static std::atomic<int> logged{ 0 };
    if (changed && logged++ < 4) Log("[settings] save messages: \"your console\" is now \"your PC\" in %d texts\n", changed);
}

bool PcSettingsText(PPCRegister& r3, PPCRegister& r4)
{
    SaveTextsSayPc();
    if (StartPromptText(r3, r4)) return true;
    if (r4.u32 >= kKeyLabelText && r4.u32 < kKeyLabelText + kKeyActions)
    {
        r3.u64 = DynamicText(r4.u32 - kKeyLabelText, InputKeyAction(int(r4.u32 - kKeyLabelText)).label);
        return true;
    }
    if (r4.u32 < kTextBase || r4.u32 >= T_Count) return false;
    r3.u64 = GuestText(r4.u32);
    return true;
}

// sub_82416C20 (record): the value text of our choices.
bool PcSettingsValueText(PPCRegister& r3)
{
    const uint32_t id = R32(r3.u32 + 40);
    if (id >= kItemKey && id < kItemKey + kKeyActions)
    {
        // A key row: the game asks for its text when it changes the row (Left / Right), which is
        // the request to rebind it; PcSettingsTick takes the key.
        const int action = int(id - kItemKey);
        std::lock_guard lock(gPageMutex);
        if (R8(r3.u32 + 1) != 0 && gCaptureAction < 0 && gPcMenu && gPage == Page::Keys)
        {
            gCaptureAction = action;
            gCaptureRow = R32(gPcMenu + kScroll) + R32(gPcMenu + kCursorRow);
            InputSetCapture(true);
        }
        if (gCaptureAction == action) r3.u64 = GuestText(T_PressKey);
        else r3.u64 = DynamicText(kKeyActions + action, InputKeyName(InputGetKey(action)));
        return true;
    }
    const Item* item = FindItem(id);
    if (!item || (item->type != 2 && item->type != 4)) return false;
    const int value = std::clamp(int(int8_t(R8(r3.u32 + 1))), 0, ItemMax(*item));
    r3.u64 = GuestText(item->values[item->value == &gSettings.upscaling ? StoredValue(*item, value) : item->value == &gSettings.upscalingQuality ? StoredValue(*item, value) - 1 : value]);
    return true;
}

// sub_8241A188 after filling the records (r31 the menu): a fresh page is never the PC page, and
// "Select Device" becomes "PC Settings".
void PcSettingsPageBuilt(PPCRegister& r31)
{
    {
        std::lock_guard lock(gPageMutex);
        if (gPcMenu == r31.u32) gPcMenu = 0;
    }
    if (GetEnvironmentVariableA("NIER_STORAGE_MESSAGES", nullptr, 0) > 0) return;
    for (uint32_t i = 0; i < kRecordCount; i++)
    {
        const uint32_t record = r31.u32 + kRecords + i * kRecordSize;
        if (R32(record + 40) != kItemSelectDevice || R32(record + 44) != kSelectDeviceLabel) continue;
        W32(record + 44, T_PcSettings);
        W32(record + 48, T_PcSettingsHelp);
    }
}

// sub_8241C020, action item 27 (r31 the menu): open the PC page instead of the device selector.
// Quit to Desktop on the title menu (see nier_hooks.toml). NIER_TITLE_DLC=1 keeps the game's
// "Downloadable Content" entry.
static bool KeepTitleDlc() { static const bool keep = GetEnvironmentVariableA("NIER_TITLE_DLC", nullptr, 0) > 0; return keep; }

void TitleEnableQuit(PPCRegister& r4)
{
    if (!KeepTitleDlc()) r4.u64 = 1;   // the fourth entry can be chosen
}

void TitleInitQuit(PPCRegister& r31)
{
    if (!KeepTitleDlc()) W8(r31.u32 + 3043, 1);   // enabled from the start, not only after the game re-checks its DLC
}

void TitleKeepQuitEnabled(PPCRegister& r11)
{
    if (!KeepTitleDlc()) r11.u64 = 0;   // "no DLC": the entry isn't greyed out again
}

void TitleQuitToDesktop(PPCRegister& r31)
{
    if (KeepTitleDlc()) return;
    Log("[settings] Quit to Desktop chosen on the title menu\n");
    SettingsSave();
    fflush(stdout);
    TerminateProcess(GetCurrentProcess(), 0);   // as closing the window does
}

// At 60 the game's frames follow a fixed vblank, 60 times a second, when that vblank is the
// display's own (VSync on, a display that refreshes at a multiple of 60: every frame then gets its
// whole refreshes). Otherwise (VSync off, or a display whose refreshes are no clock: a variable
// refresh rate, a misreported rate) the vblank was a timer's, and a frame that missed a tick by a
// millisecond waited for the next one: 33 ms instead of 17.7, a hitch the rates above 60 never
// showed, because those are paced by a limiter (a vblank when the frame is ready, no sooner than
// the limit allows). So there 60 is a limit like the others. NIER_FIXED_60=1: the timer, as before.
bool SettingsVsync()
{
    static const bool gamescope = [] {
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        const bool found = ntdll && GetProcAddress(ntdll, "wine_get_version") && GetEnvironmentVariableA("GAMESCOPE_WAYLAND_DISPLAY", nullptr, 0) > 0 &&
            GetEnvironmentVariableA("NIER_GAMESCOPE_VSYNC", nullptr, 0) == 0;
        if (found) Log("[settings] running under gamescope: VSync counts as off (the compositor paces the frames)\n");
        return found;
    }();
    return gSettings.vsync.load() != 0 && !gamescope;
}

static bool LimiterAt60()
{
    static const bool fixed = GetEnvironmentVariableA("NIER_FIXED_60", nullptr, 0) > 0;
    return !fixed && (!SettingsVsync() || RendererDisplayTicksOff());
}

int GuestRefreshHz()
{
    static const int forced = [] { char v[16]; return GetEnvironmentVariableA("NIER_GUEST_HZ", v, sizeof(v)) ? atoi(v) : 0; }();
    if (forced >= 30) return forced;
    if (forced < 0) return 0;   // NIER_GUEST_HZ=-1: unlocked
    const int rate = gSettings.frameRate60.load();
    if (rate == 1 && LimiterAt60()) return 0;
    return rate >= 2 ? 0 : 60;   // above 60: no fixed vblank (a limiter, FrameRateCap)
}

int FrameRateCap()
{
    switch (gSettings.frameRate60.load())
    {
    case 1: return LimiterAt60() ? 60 : 0;
    case 2: return 90;
    case 3: return 120;
    case 4: return 144;
    case 5: return 240;
    case 7: return 40;
    default: return 0;
    }
}

bool PcSettingsOpen(PPCRegister& r31)
{
    if (GetEnvironmentVariableA("NIER_STORAGE_MESSAGES", nullptr, 0) > 0) return false;
    const uint32_t menu = r31.u32;
    {
        std::lock_guard lock(gPageMutex);
        gSavedRecords.assign(g_base + menu + kRecords, g_base + menu + kRecords + kRecordCount * kRecordSize);
        gSavedCount = R32(menu + kRecordsInUse);
        gSavedScroll = R32(menu + kScroll);
        gSavedCursorRow = R32(menu + kCursorRow);
        gPcMenu = menu;
        gPage = Page::Pc;
        EndCapture();
    }
    W32(menu + kRecordsInUse, FillPcRecords(menu));
    W32(menu + kScroll, 0);
    W32(menu + kCursorRow, 0);
    LayOutPage(menu);
    Log("[settings] PC Settings page opened\n");
    return true;
}

// sub_8241BB60 (r3 the menu), Return or B: on the PC page, keep the values and go back to Game Settings.
bool PcSettingsReturn(PPCRegister& r3)
{
    const uint32_t menu = r3.u32;
    bool backToPc = false;
    {
        std::lock_guard lock(gPageMutex);
        if (gPcMenu != menu || gSavedRecords.size() != kRecordCount * kRecordSize) return false;
        if (gPage == Page::Keys)
        {
            // Back from Key Bindings to PC Settings.
            EndCapture();
            gPage = Page::Pc;
            W32(menu + kRecordsInUse, FillPcRecords(menu));
            W32(menu + kScroll, 0);
            W32(menu + kCursorRow, gPcCursorRow);
            backToPc = true;
        }
        else
        {
        ReadPcRecords(menu, true);
        memcpy(g_base + menu + kRecords, gSavedRecords.data(), gSavedRecords.size());
        W32(menu + kRecordsInUse, gSavedCount);
        W32(menu + kScroll, gSavedScroll);
        W32(menu + kCursorRow, gSavedCursorRow);
        gPcMenu = 0;
        }
    }
    SettingsSave();
    if (backToPc) { LayOutPage(menu); return true; }
    ApplySettings();
    LayOutPage(menu);
    Log("[settings] PC Settings page closed\n");
    return true;
}

// sub_8241C020, an action row was chosen (r4 its item id, r31 the menu): our own actions.
bool PcSettingsAction(PPCRegister& r4, PPCRegister& r31)
{
    const uint32_t item = r4.u32, menu = r31.u32;
    if (item != kItemKeysButtons && item != kItemKeysMove && item != kItemKeysDefaults) return false;
    {
        std::lock_guard lock(gPageMutex);
        if (gPcMenu != menu) return false;
        EndCapture();
        if (item == kItemKeysDefaults) InputResetKeys();
        else
        {
            ReadPcRecords(menu, true);
            gPcCursorRow = R32(menu + kScroll) + R32(menu + kCursorRow);
            gPage = Page::Keys;
            gKeysFirst = item == kItemKeysMove ? kKeysPerPage : 0;
            W32(menu + kRecordsInUse, FillKeyRecords(menu, gKeysFirst));
            W32(menu + kScroll, 0);
            W32(menu + kCursorRow, 0);
        }
    }
    if (item == kItemKeysDefaults) SettingsSave();
    LayOutPage(menu);
    return true;
}

// The mouse as a pointer on a settings page (any of them: Game Settings, PC Settings, Key Bindings).
// Rows are 38 pixels apart from y = 172 in the game's 1280x720 space, nine to a screen, between
// x = 240 and 905; values sit around x = 755. Hovering moves the game's cursor (its row within
// the view, +3576); a left click confirms an action row or steps a value down / up depending on
// which side of the value was clicked; a right click goes back; the wheel moves the cursor.
static void MenuPointer(uint32_t menu)
{
    constexpr float kTop = 172, kRowHeight = 38, kLeft = 240, kRight = 905, kValueCentre = 755;
    constexpr uint32_t kVisibleRows = 9;
    const uint32_t kind = R32(menu + kPageKind);
    if (kind < 4 || kind > 7) return;
    InputKeepPointerMode();
    MenuMouse mouse;
    if (!PresenterTakeMenuMouse(mouse)) return;
    if (mouse.rightClicks) { InputInject(0x2000); return; }                     // B: back
    if (mouse.wheel) { InputInject(mouse.wheel > 0 ? 0x0001 : 0x0002); return; }   // d-pad up / down
    if (mouse.x < kLeft || mouse.x > kRight || mouse.y < kTop) return;
    const uint32_t row = uint32_t((mouse.y - kTop) / kRowHeight), scroll = R32(menu + kScroll), count = R32(menu + kRecordsInUse);
    if (row >= kVisibleRows || scroll + row >= count || scroll + row >= kRecordCount) return;
    const uint32_t record = menu + kRecords + (scroll + row) * kRecordSize;
    const uint8_t type = R8(record);
    if (type == 0 || type == 8) return;   // unused, spacer
    if ((mouse.moved || mouse.leftClicks) && R32(menu + kCursorRow) != row)
    {
        W32(menu + kCursorRow, row);
        LayOutPage(menu);
    }
    if (mouse.leftClicks)
    {
        if (type == 9 || type == 10) InputInject(0x1000);                        // A: open / confirm
        else InputInject(mouse.x < kValueCentre ? 0x0004 : 0x0008);              // d-pad left / right: adjust
    }
}

// sub_8241C020 entry, every frame a settings page is open (r3 the menu): the menu pointer, and
// finishing a key capture.
void PcSettingsTick(PPCRegister& r3)
{
    const uint32_t menu = r3.u32;
    {
        bool capturing;
        { std::lock_guard lock(gPageMutex); capturing = gCaptureAction >= 0; }
        // The mouse pointer on the settings pages is switched off (2026-11-21: it did not work as
        // it should in play); NIER_MENU_MOUSE=1 brings it back for work on it. Without it the
        // mouse is what it is in the game's other menus: no cursor, its buttons their bindings.
        static const bool pointer = GetEnvironmentVariableA("NIER_MENU_MOUSE", nullptr, 0) > 0;
        if (!pointer) {}
        else if (!capturing) MenuPointer(menu);
        else InputKeepPointerMode();
    }
    {
        bool refilled = false;
        {
            std::lock_guard lock(gPageMutex);
            if (gPcMenu == menu && gPage == Page::Pc && gRefillPc.exchange(false)) { RefillPcRecords(menu); refilled = true; }
        }
        if (refilled) LayOutPage(menu);
    }
    bool changed = false;
    {
        std::lock_guard lock(gPageMutex);
        if (gPcMenu != menu || gPage != Page::Keys || gCaptureAction < 0) return;
        uint32_t record = menu + kRecords;
        for (uint32_t i = 0; i < kRecordCount; i++)
            if (R32(menu + kRecords + i * kRecordSize + 40) == kItemKey + uint32_t(gCaptureAction)) record = menu + kRecords + i * kRecordSize;
        const bool moved = R32(menu + kScroll) + R32(menu + kCursorRow) != gCaptureRow;
        const int key = moved ? VK_BACK : InputPollNewKey();   // Backspace cancels (Esc can be bound)
        if (!key) return;
        if (key != VK_BACK)
        {
            InputSetKey(gCaptureAction, key);
            Log("[settings] %s bound to %s\n", InputKeyAction(gCaptureAction).label, InputKeyName(key).c_str());
            changed = true;
        }
        W8(record + 1, 0);
        EndCapture();
    }
    if (changed) SettingsSave();
    LayOutPage(menu);
}
