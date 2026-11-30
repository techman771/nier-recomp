// Game logic that counts frames, made to go by time so that it behaves at any frame rate as it
// did at the console's 30 frames a second. Mid-asm hooks (recomp/config/nier_hooks.toml).
#include <windows.h>
#include <cstring>
#include <algorithm>
#include <cmath>
#include <unordered_map>
#include "guest.h"

namespace
{
    // The game's time step for this frame, in seconds (stored by sub_82102C48 each frame).
    float GameStep()
    {
        const uint32_t bits = R32(0x827B8B34);
        float step;
        memcpy(&step, &bits, 4);
        return step > 0.0f && step < 0.25f ? step : 0.0f;
    }
}

namespace
{
    // In place of "the frame counter is a multiple of <frames>": true once every <frames>/30 s of
    // game time, counted separately for each object and place it is asked from. The game thread only.
    bool EveryFramesAt30(uint32_t object, uint32_t place, int frames)
    {
        static std::unordered_map<uint64_t, float> since;
        const float interval = float(frames) / 30.0f;
        float& elapsed = since[(uint64_t(place) << 32) | object];
        elapsed += GameStep();
        if (elapsed < interval) return false;
        elapsed -= interval;
        if (elapsed >= interval) elapsed = 0.0f;   // after a long frame: no burst
        return true;
    }

    bool KeepFrameCounts()   // NIER_FRAME_COUNTS=1: the game's own tests, for comparison
    {
        static const bool keep = GetEnvironmentVariableA("NIER_FRAME_COUNTS", nullptr, 0) > 0;
        return keep;
    }
}

// The trail a partner (Kaine, Emil) follows: sub_821F02C0 adds the player's position to a ring of
// 64 points when the game's frame counter is a multiple of 8, which at 30 fps is every 0.267 s. At
// 240 fps the points came eight times as often and the ring covered an eighth of the distance.
// r11: the frame counter about to be tested (its low three bits), r31: the partner.
// Hooked in all three partner classes' follow routines (sub_821F02C0 Kaine's, sub_8224D3F0 and
// sub_822536A0 the other two, Emil's among them: nier_hooks.toml).
// NIER_LOG_PARTNERS=1 (test runs) logs, for every five seconds of game time, how many trail points
// each partner was given: 3.75 a second at any frame rate.
void PartnerTrailCadence(PPCRegister& r11, PPCRegister& r31)
{
    const uint32_t counter = r11.u32;
    if (!KeepFrameCounts()) r11.u64 = EveryFramesAt30(r31.u32, 0x821F06FC, 8) ? 0 : 1;

    static const bool log = GetEnvironmentVariableA("NIER_LOG_PARTNERS", nullptr, 0) > 0;
    if (!log) return;
    struct Count { float time = 0.0f; uint32_t points = 0, wouldBe = 0, frames = 0; double x = 0.0, z = 0.0, path = 0.0, fastest = 0.0; bool placed = false; };
    static std::unordered_map<uint32_t, Count> counts;
    Count& c = counts[r31.u32];
    const float step = GameStep();
    c.time += step;
    c.frames++;
    if ((r11.u32 & 7) == 0) c.points++;
    if ((counter & 7) == 0) c.wouldBe++;
    // How fast the partner moves over the ground (position at +144): the average and the fastest frame.
    auto f32 = [](uint32_t address) { const uint32_t bits = R32(address); float value; memcpy(&value, &bits, 4); return double(value); };
    const double x = f32(r31.u32 + 144), z = f32(r31.u32 + 152);
    if (c.placed && step > 0.0f)
    {
        const double moved = sqrt((x - c.x) * (x - c.x) + (z - c.z) * (z - c.z));
        if (moved < 5.0) { c.path += moved; c.fastest = (std::max)(c.fastest, moved / step); }   // (a warp is not movement)
    }
    c.x = x; c.z = z; c.placed = true;
    if (c.time < 5.0f) return;
    Log("[partner] %08X (vtable %08X): %.2f trail points a second over %.1f s at %.0f fps (the game's own test: %.2f); moved %.2f a second, fastest frame %.2f a second\n",
        r31.u32, R32(r31.u32), c.points / c.time, c.time, c.frames / c.time, c.wouldBe / c.time, c.path / c.time, c.fastest);
    const Count kept = c;
    c = {};
    c.x = kept.x; c.z = kept.z; c.placed = true;
}

// Emil flying far too fast at high frame rates (the user, 2026-11-29; measured in the user's
// playtest with NIER_LOG_PARTNERS: 6 to 8 a second on average and 20 to 40 in his fastest frames
// at 240 fps, against 1.5 to 3.7 and 3 to 8.5 at 30, while Kaine moved the same at both).
// sub_822489E8 gives his step for one frame as direction x speed x 1/216 plus a weave from side
// to side, the same step whatever the frame's length. Both parts are scaled to the frame's
// share of a 30 fps frame.
// The register: the weave's size (f10) at one hook, the speed (f31) at the other.
void FlightStepShare(PPCRegister& value)
{
    const float step = GameStep();
    if (!KeepFrameCounts() && step > 0.0f) value.f64 *= double(step) * 30.0;
}

// Kaine warping to the player again and again at high frame rates (4 times in 20 seconds of a
// recorded run in the desert at 240 fps; none with this). While she follows (states 13 and 18 at +6556), her update
// (sub_82213DC0) puts her own position into a ring (+6912) when the frame counter is a multiple
// of 4; once the ring is full, if its oldest and newest points are closer than a threshold she
// counts as stuck and is warped to the player (vtable +944, sub_821E7C70). The ring spans about
// six seconds at 30 fps and under one at 240, where ordinary running no longer covered the
// distance. The test now passes once every 4/30 s of game time.
// r11: the frame counter about to be tested (its low two bits), r31: Kaine.
void PartnerStuckCadence(PPCRegister& r11, PPCRegister& r31)
{
    if (!KeepFrameCounts()) r11.u64 = EveryFramesAt30(r31.u32, 0x82214118, 4) ? 0 : 1;
}

// The wind round a charging boar missing at high frame rates, and the boar no longer hitting
// enemies it charges into (the user, 2026-11-29). The player's update keeps a figure at +6180
// (sub_821B6408): the distance moved in the frame (the length of the vector at +336, measured
// to be just that: it matched the change in position at +144 on 30 frames out of 30), times the
// time scale, times the frame's length in 60ths of a second (the float at 0x85F08458: 2.0 at
// 30 fps, 0.25 at 240). Both factors shrink with the frame, so the figure goes by the square of
// the frame's length: riding, 1.4 at 30 fps and 2.7 in a charge, but 0.02 and 0.04 at 240. The
// update (sub_821B66F8) compares it with 0.25 to run sub_821B6538 (the checks made while moving
// fast, hitting enemies among them) and with 0.275, while riding, to ask for effect 590, the
// wind. The figure is made what it would be at 30 fps: the distance a 30 fps frame would have
// covered at this speed, times 2.0.
// f12: the distance moved this frame, f13: the frame's length in 60ths of a second, about to be
// multiplied together; r3: the player.
// NIER_LOG_MOVE=1 (test runs) logs the largest values of every two seconds of game time.
void MoveDistanceAt30(PPCRegister& f12, PPCRegister& f13, PPCRegister& r3)
{
    const double length = f13.f64, moved = f12.f64;
    if (!KeepFrameCounts() && length > 0.0 && length < 2.0)
    {
        f12.f64 = moved * 2.0 / length;
        f13.f64 = 2.0;
    }

    static const bool log = GetEnvironmentVariableA("NIER_LOG_MOVE", nullptr, 0) > 0;
    if (!log) return;
    static double time = 0.0, mostMoved = 0.0, mostResult = 0.0;
    time += GameStep();
    mostMoved = (std::max)(mostMoved, moved);
    mostResult = (std::max)(mostResult, f12.f64 * f13.f64);
    if (time < 2.0) return;
    Log("[move] %.1f s, frame length %.3f: moved up to %.4f a frame, figure given to the game up to %.4f (the game's own: %.4f)\n", time, length, mostMoved, mostResult, mostMoved * length);
    time = 0.0; mostMoved = mostResult = 0.0;
}

// The fishing camera turning far too fast at high frame rates. Its update (sub_821A5830) turns
// the camera's angles into degrees, adds the right stick times the sensitivity setting, and
// stores them back: a fixed number of degrees a frame, where the ordinary camera goes by time.
// f29, f30: the stick's turn for this frame, across and up/down, in degrees at 30 fps.
void FishingCameraTurn(PPCRegister& f29, PPCRegister& f30)
{
    if (KeepFrameCounts()) return;
    const double share = double(GameStep()) * 30.0;
    f29.f64 *= share;
    f30.f64 *= share;
}

// Wind blowing hair and cloth too hard at high frame rates (Kaine's hair and clothes at 240 fps).
// A character's update (sub_82205760) asks for the wind where it stands (sub_82347368) and gives
// it to each of its chains (sub_82186448) before the chain is simulated (sub_82187030, which does
// go by time): every link's velocity gets a push along the wind, the same push every frame
// whatever the frame's length. So the push came eight times as often at 240 fps as at the
// console's 30, and each one counted in full.
// f26: the push's strength for this link (the chain's wind factor times the wind's speed);
// r27: the chain, r30: the link's offset in the chain's array of links (+20, 64 bytes a link,
// velocity at +16).
// NIER_LOG_WIND=1 (test runs) logs, for every two seconds of game time, the pushes given and how
// fast the links were moving: the figures should not depend on the frame rate.
void ChainWindPush(PPCRegister& f26, PPCRegister& r27, PPCRegister& r30)
{
    const float step = GameStep();
    if (!KeepFrameCounts() && step > 0.0f) f26.f64 *= double(step) * 30.0;

    static const bool log = GetEnvironmentVariableA("NIER_LOG_WIND", nullptr, 0) > 0;
    if (!log) return;
    static double pushes = 0.0, speeds = 0.0, time = 0.0;
    static uint32_t links = 0, firstChain = 0, firstLink = 0;
    const uint32_t velocity = R32(r27.u32 + 20) + r30.u32 + 16;
    float v[3];
    for (int i = 0; i < 3; i++) { const uint32_t bits = R32(velocity + i * 4); memcpy(&v[i], &bits, 4); }
    pushes += f26.f64;
    speeds += sqrt(double(v[0]) * v[0] + double(v[1]) * v[1] + double(v[2]) * v[2]);
    links++;
    // time goes by the first link seen: it comes round once a frame
    if (!firstChain) { firstChain = r27.u32; firstLink = r30.u32; }
    if (r27.u32 != firstChain || r30.u32 != firstLink) return;
    time += step;
    if (time < 2.0) return;
    Log("[wind] %.2f s at %.0f fps: push %.5f a second for each link, links moving at %.5f on average (frame %llu)\n",
        time, step > 0.0f ? 1.0 / step : 0.0, pushes / time / (links / (time / step)), speeds / links, (unsigned long long)GpuFrameCount());
    pushes = speeds = time = 0.0;
    links = 0; firstChain = 0;
}
