// Direct mouse camera: the mouse turns the game's follow camera by an angle per count of raw mouse
// movement, whatever the frame rate, in place of being turned into right-stick deflection (which
// has a dead zone, a top speed and an acceleration curve that a mouse should not have).
//
// The follow camera (the one behind the hero in play) keeps the angles it is asked for as two
// floats, yaw at +424 and pitch at +452, in radians. Its update (sub_821A4F10, r3 the camera, f1
// the time step) is where the right stick is added to them: angle -= stick * speed * time step.
// The update is reached through the indirect call table (it is the first entry of the camera's
// vtable, and the classes built on it call it through the table as well), so the table's entry is
// replaced here and no change to the recompiled code is needed. Before each update the movement of
// the mouse since the last one is added to the two angles, under the conditions the game sets for
// the stick; the update then limits the pitch and builds the view as it always does.
//
// The game also asks the camera whether it is being steered (sub_821A0B80, the vtable's entry at
// +64: "the right stick is off centre"), and lets the camera drift back behind the hero only while
// it is not. That entry is replaced too, and answers yes for a moment after the mouse has moved.
//
// Elsewhere (cameras that are not this one, places where the game steers by its own rules, the
// camera's slow nudging in fixed-view areas) the mouse is still given to the game as the right
// stick (input.cpp, ApplyMouseCamera), as before. NIER_MOUSE_STICK=1 does that everywhere.
#include <windows.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include "guest.h"
#include "input.h"
#include "settings.h"

namespace
{
    constexpr uint32_t kUpdate = 0x821A4F10, kSteered = 0x821A0B80;
    constexpr uint32_t kIsShown = 0x8219FDF0, kIsSettled = 0x8219FE98, kAreaRules = 0x821A5C90;
    constexpr uint32_t kCameras = 0x826B40A0;       // the camera manager (the area's steering rules are asked of it)
    constexpr uint32_t kOptions = 0x826DDC00;       // Game Settings: +55 the camera's horizontal direction reversed, +56 its vertical
    constexpr uint32_t kPadOwner = 0x827CD42C;      // +38: the pad is being listened to
    constexpr uint32_t kWorld = 0x84C01E80;         // +0x120C4..+0x120D0: state words; bit 0x400 of any stops the camera's stick
    constexpr uint32_t kYaw = 424, kPitch = 452;    // the angles asked for (+420 and +448 are the ones the view is built from)
    constexpr uint32_t kStickOff = 296, kAutoTurn = 720, kAutoTurnBroken = 721;
    constexpr float kTwoPi = 6.28318530718f;
    // Radians per count at Mouse Sensitivity 1; the setting multiplies it (5, the default: 0.001 rad,
    // 0.057 degrees a count, a full turn in about 6300 counts: 20 cm of an 800 dpi mouse).
    constexpr float kRadiansPerCount = 0.0002f;
    constexpr uint64_t kSteeredHoldMs = 200;        // how long after the mouse last moved the camera still counts as steered
    constexpr uint64_t kDirectHoldMs = 100;         // how long after the camera last took the mouse the stick is kept out of it

    PPCFunc* gUpdate = nullptr;
    PPCFunc* gSteered = nullptr;
    std::atomic<uint64_t> gDirectUntil{ 0 }, gSteeredUntil{ 0 };
    uint64_t gLastTake = 0;   // game thread only
    uint64_t gSteeredByMouse = 0;   // times the steering question was answered yes for the mouse (for the log)

    float RF(uint32_t address) { const uint32_t bits = R32(address); float value; memcpy(&value, &bits, 4); return value; }
    void WF(uint32_t address, float value) { uint32_t bits; memcpy(&bits, &value, 4); W32(address, bits); }

    // Calls one of the game's yes / no questions about the camera, leaving the registers as they were.
    bool Ask(PPCContext& ctx, uint32_t function, uint32_t camera)
    {
        const PPCContext saved = ctx;
        ctx.r3.u64 = camera;
        CallGuestFunction(ctx, function);
        const bool yes = ctx.r3.u8 != 0;
        ctx = saved;
        return yes;
    }

    // The area's steering rules (sub_821A5C90 returns the record; a non-zero word at +4 means the
    // stick does not set the angles here: the game nudges a fixed view with it instead).
    bool AreaLetsSteer(PPCContext& ctx)
    {
        const PPCContext saved = ctx;
        ctx.r3.u64 = kCameras;
        CallGuestFunction(ctx, kAreaRules);
        const uint32_t record = ctx.r3.u32;
        ctx = saved;
        return record && R32(record + 4) == 0;
    }

    // What the game checks before it reads the camera's stick (sub_8219FB30 / sub_8219FC18).
    bool StickIsRead(uint32_t camera)
    {
        if (R8(camera + kStickOff)) return false;
        if ((R32(kWorld + 0x120C4) | R32(kWorld + 0x120C8) | R32(kWorld + 0x120CC) | R32(kWorld + 0x120D0)) & 0x400) return false;
        return R8(kPadOwner + 38) != 0;
    }

    // Whether the stick would set this camera's angles in this update (the conditions of
    // sub_821A4F10 and of the steering question, without "the stick is off centre").
    bool TakesSteering(PPCContext& ctx, uint32_t camera)
    {
        if (R8(camera + kAutoTurn) && !R8(camera + kAutoTurnBroken)) return false;   // the game is turning the camera itself
        return StickIsRead(camera) && Ask(ctx, kIsShown, camera) && Ask(ctx, kIsSettled, camera) && AreaLetsSteer(ctx);
    }

    bool Enabled()
    {
        // NIER_MOUSE_STICK=1: the mouse is always given to the game as the right stick, as it was
        // before the direct camera (to compare the two).
        static const bool stickOnly = GetEnvironmentVariableA("NIER_MOUSE_STICK", nullptr, 0) > 0;
        return !stickOnly && Settings().mouseSensitivity > 0 && !InputPointerMode();
    }

    // NIER_LOG_CAMERA=<first frame>,<last frame>: logs the follow camera's angles at each update
    // between those frames (asked for and in use, in radians), with the time step, whether the
    // mouse may steer it, the counts it was given, the right stick the game has, and how many times
    // so far the camera was reported as steered on the mouse's account.
    void LogCamera(const PPCContext& ctx, uint32_t camera, bool steering, int dx, int dy)
    {
        static const struct Range { uint64_t first = ~0ull, last = 0; } range = [] {
            Range r; char value[64];
            if (GetEnvironmentVariableA("NIER_LOG_CAMERA", value, sizeof(value))) sscanf(value, "%llu,%llu", &r.first, &r.last);
            return r;
        }();
        const uint64_t frame = GpuFrameCount();
        if (frame < range.first || frame > range.last) return;
        // The right stick as the game has it after its dead zone (the pad's record, +112 and +116).
        const uint32_t pad = R32(kPadOwner + 48 + 36) + R32(kPadOwner + 44) * 552;
        Log("[camera] frame %llu camera %08X class %08X step %.5f yaw %.5f (used %.5f) pitch %.5f (used %.5f) steer %d mouse %d %d stick %.3f %.3f held %llu\n",
            (unsigned long long)frame, camera, R32(camera), ctx.f1.f64,
            RF(camera + kYaw), RF(camera + 420), RF(camera + kPitch), RF(camera + 448), steering ? 1 : 0, dx, dy, RF(pad + 112), RF(pad + 116), (unsigned long long)gSteeredByMouse);
    }

    PPC_FUNC(CameraUpdate)
    {
        const uint32_t camera = ctx.r3.u32;
        bool steering = false;
        int dx = 0, dy = 0;
        if (Enabled() && (steering = TakesSteering(ctx, camera)))
        {
            const uint64_t now = GetTickCount64();
            PresenterTakeMouseMotion(dx, dy);
            // Movement nobody took for a while (a menu was open, the game was elsewhere) is not a turn
            // the player is making now.
            if (now - gLastTake > 250) dx = dy = 0;
            gLastTake = now;
            gDirectUntil = now + kDirectHoldMs;
            if (dx || dy)
            {
                // The same directions as the stick the mouse used to be: right turns right, away
                // looks the way the stick pushed up does, and the Game Settings' two camera
                // direction options reverse them as they reverse the stick.
                const float perCount = kRadiansPerCount * float(Settings().mouseSensitivity.load());
                const float x = float(dx) * (R8(kOptions + 55) ? -1.0f : 1.0f);
                const float y = float(-dy) * (R8(kOptions + 56) ? -1.0f : 1.0f);
                float yaw = RF(camera + kYaw) - x * perCount;
                yaw -= kTwoPi * std::round(yaw / kTwoPi);   // kept within half a turn of zero, as the game keeps it
                WF(camera + kYaw, yaw);
                WF(camera + kPitch, RF(camera + kPitch) - y * perCount);   // the update limits the pitch
                gSteeredUntil = now + kSteeredHoldMs;
            }
        }
        LogCamera(ctx, camera, steering, dx, dy);
        gUpdate(ctx, base);
    }

    // "Is the player steering the camera?": yes while the mouse is, where the stick's yes would count.
    PPC_FUNC(CameraSteered)
    {
        const uint32_t camera = ctx.r3.u32;
        gSteered(ctx, base);
        if (ctx.r3.u8 || GetTickCount64() >= gSteeredUntil.load() || !Enabled()) return;
        if (TakesSteering(ctx, camera)) { ctx.r3.u64 = 1; gSteeredByMouse++; }
    }
}

// True while the follow camera is taking the mouse's movement itself: the mouse is then not turned
// into right-stick deflection as well.
bool MouseCameraDirect() { return GetTickCount64() < gDirectUntil.load(); }
// ... and the mouse has just turned it (the keyboard and mouse icons are then the ones to show).
bool MouseCameraSteering() { return GetTickCount64() < gSteeredUntil.load(); }

void MouseCameraInstallHooks()
{
    gUpdate = PPC_LOOKUP_FUNC(g_base, kUpdate);
    gSteered = PPC_LOOKUP_FUNC(g_base, kSteered);
    if (!gUpdate || !gSteered) return;
    PPC_LOOKUP_FUNC(g_base, kUpdate) = CameraUpdate;
    PPC_LOOKUP_FUNC(g_base, kSteered) = CameraSteered;
}
