// Stages: Acid Bath's acid never sprays (the user, 2026-11-12: "make it so the acid pool stage never shoots acid").
//
// The stage's setup (arena 0's function, sub_00024FF0, from the arena table at 0x231750 +0x20) starts its process
// sub_000C8F20, which watches four spots: a table of 0x2C-byte records at 0x268B50 (+0x00 where the spray rises,
// +0x0C and +0x18 two points that set it off, +0x28 that spot's spray running), one in each corner. A fighter within
// 1.5 of a point fires the spray there (sub_000C9240: the spray's own process sub_000C93B0, its sounds, the running
// flags 0x42A93C and 0x42A938), and while it runs a fighter within 3 of it loses health every frame (sub_00117350 /
// sub_001173E0). The setup hook moves those points far off the stage, so nothing ever sets the spray off; the process
// still runs and does what it does with no spray (it keeps both fighters' "in the acid" state at 0), and the stage's
// other sounds and effects are as they are. Both games of a match do the same, so the simulation stays the same.
//
// Acid Bath's camera keeps its height near the corners (the user, 2026-12-07: "since we removed the acid from coming
// out could you also make it so that the camera doesn't go over the head").
//
// The fight camera (sub_00033120) sets its target beside the fighters at a height that depends only on how far back it
// is, then passes the target to the stage's camera zones (sub_0004A830): up to 20 records of 0x54 bytes at 0x2C6028,
// their count at 0x2C6020, each a sphere around a stage object (+0x00 centre, +0x0C radius, +0x40 the object) with
// what it does at +0x44: 0 lifts the target to the sphere's top wherever the target is inside it (the camera goes up
// over the fighters' heads and looks down on them until it leaves the sphere), 1 fades the object while the camera is
// in its sphere or the object stands between the camera and the fighters, 2 hides the object. +0x50 set turns a zone
// off (the game does that when an object breaks, on Lost Tomb and Moloch's Lair only). Acid Bath's setup is the only
// one that makes lifting zones: around the four acid pools in the corners, 1.5 times their size, each beside a fading
// zone 1.6 times its size. The setup hook turns the lifting zones off. The camera then stays at the height it has
// everywhere else, as on every other stage, and the pool's rim still fades when the camera is near it or it stands in
// the way. Only the camera's height changes: where it stands around the fighters (x, z), which way LEFT goes
// (sub_000543F0 measures it on the ground), and the fight are as they were.
//
// MK3D_TEST_ACID (development, offline): "1" keeps player 1 on spot 0's first trigger point during an Acid Bath fight
// and logs the acid's running flags once a second; "keep" does the same with the trigger points left where the game
// has them (the acid as it was), to compare. MK3D_TEST_CAMERA=keep (development, offline) leaves the lifting zones on.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "core/log.h"
#include "game/events.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/game.h"

X86_EXTERN_FUNC(__imp__sub_00024FF0);

namespace {

constexpr uint32_t kAcidSpots = 0x268B50, kSpotSize = 0x2C;
constexpr uint32_t kTriggerA = 0x0C, kTriggerB = 0x18;  // x, y, z floats each
constexpr int kSpotCount = 4;
constexpr float kFarAway = 1.0e7f;  // the reach the process checks is 1.5
constexpr uint32_t kAcidRunning = 0x42A93C, kAcidRunningToo = 0x42A938;
constexpr uint32_t kFightOn = 0x42C744;                   // the fight is on (fighters may block)
constexpr uint32_t kBody[2] = {0x2EA538, 0x2EA53C};       // what the acid process measures (+0x84 x, +0x8C z)
constexpr int kAcidBath = 0;

constexpr uint32_t kZoneCount = 0x2C6020, kZones = 0x2C6028, kZoneSize = 0x54, kZoneMax = 20;  // the camera zones
constexpr uint32_t kZoneDoes = 0x44, kZoneOff = 0x50;
constexpr uint32_t kLiftsCamera = 0;  // what a zone does: 0 lifts the camera, 1 fades the object, 2 hides it

const char* const g_test = std::getenv("MK3D_TEST_ACID");
const char* const g_test_camera = std::getenv("MK3D_TEST_CAMERA");
uint32_t g_trigger0[3];  // spot 0's first point as the game has it

uint32_t Bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}

const bool g_test_installed = [] {
    if (!g_test) return false;
    mk3d::OnFrameStart([](uint64_t frame) {
        if (int(kernel::R32(mkda::kArena)) != kAcidBath || !kernel::R32(kFightOn) || !g_trigger0[0]) return;
        const uint32_t body = kernel::R32(kBody[0]);
        if (!body) return;
        kernel::W32(body + 0x84, g_trigger0[0]);
        kernel::W32(body + 0x8C, g_trigger0[2]);
        if (frame % 60 == 0)
            LOGR("stages: test: player 1 on the acid's trigger, acid running %u %u", kernel::R32(kAcidRunning),
                 kernel::R32(kAcidRunningToo));
    });
    return true;
}();

// the camera zones the setup made that lift the camera: off (the zones that fade the pools stay)
void KeepCameraHeight() {
    if (g_test_camera && std::strcmp(g_test_camera, "keep") == 0) {
        LOGR("stages: test: Acid Bath's camera rises near the corners as the game has it");
        return;
    }
    const uint32_t count = std::min(kernel::R32(kZoneCount), kZoneMax);
    int off = 0;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t zone = kZones + kZoneSize * i;
        if (kernel::R32(zone + kZoneDoes) != kLiftsCamera || kernel::R32(zone + kZoneOff)) continue;
        kernel::W32(zone + kZoneOff, 1);
        off++;
    }
    LOGR_FIRST(1, "stages: Acid Bath's camera keeps its height near the corners (%d camera zones that lift it: off)",
               off);
}

}  // namespace

// Acid Bath's setup: the stage as the game makes it, then the camera kept at its height near the corners and the acid
// spots' triggers out of every fighter's reach
X86_FUNC(sub_00024FF0) {
    __imp__sub_00024FF0(ctx, base);
    KeepCameraHeight();
    if (!g_trigger0[0] && !g_trigger0[2])
        for (int k = 0; k < 3; k++) g_trigger0[k] = kernel::R32(kAcidSpots + kTriggerA + 4 * uint32_t(k));
    if (g_test && std::strcmp(g_test, "keep") == 0) {
        LOGR("stages: test: Acid Bath's acid as the game has it");
        return;
    }
    for (int i = 0; i < kSpotCount; i++)
        for (uint32_t point : {kTriggerA, kTriggerB}) {
            const uint32_t at = kAcidSpots + kSpotSize * uint32_t(i) + point;
            kernel::W32(at, Bits(kFarAway));      // x
            kernel::W32(at + 8, Bits(kFarAway));  // z
        }
    LOGR_FIRST(1, "stages: Acid Bath's acid spots are out of reach: the acid never sprays");
}
