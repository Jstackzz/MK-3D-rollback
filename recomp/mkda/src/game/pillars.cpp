// Stages: no pillars on Lin Kuei Temple, Lost Tomb and Moloch's Lair, in every mode (the user, 2026-12-09: "take off
// the pillars on Moloch's Lair, Lost Tomb, Lin Kuei Temple, the Portal for all modes in DA"; then, of The Portal's tall
// stone columns, which stand outside its ring: "add back the pillars out of the stage"). These three are the only DA
// arenas with an obstacle table.
//
// What a pillar is to the game:
// - An entry of the arena's obstacle table (the arena record at 0x231750 + arena * 0x58, +0x4C; 0x18-byte entries:
//   +0x00 the stage object's id, +0x04 standing (1) or broken (0), +0x08 x, +0x0C z, +0x10 radius, +0x14 height; an
//   entry of zeros ends it). The load (sub_0004CC10, from sub_00024D80 before the arena's own setup) stands every entry
//   and keeps the table at 0x2CE180, the arena's hit handler (record +0x50) at 0x2CE184. Each frame sub_0004BA60 pushes
//   the fighters out of every standing pillar's circle and calls the handler (the bounce off it, its damage
//   sub_00020A30, the break on Lost Tomb, Moloch's Lair and Lin Kuei Temple), and sub_0004AF40 stops attacks' hit boxes
//   at them (sub_00048A80) and hands those to the handler too. The CPU player's moves (sub_0001EB00, from
//   sub_00020550) and the breaks that a blast on the ground sets off on Lost Tomb and Moloch's Lair (sub_00099370 /
//   sub_00099B50) read the table from the arena record.
// - Stage objects (the stage's list at 0x42D34C +0x68, found by id as sub_000D9E00 does), drawn while bit 4 of their
//   node's (+0x14) third byte is set (sub_000D8050 clears it, sub_000D8070 sets it).
// - On Lost Tomb and Moloch's Lair, a camera zone each (sub_0004A6B0 action 1) that fades the pillar while the camera
//   is near it or it stands between the camera and the fighters.
//
// So each of these arenas' setups, after the game's own: the arena's obstacle table is made empty (the record's +0x4C
// and the kept 0x2CE180 point at the table's own end, so nothing reads a pillar any more: no push, no bounce, no hit,
// no break, no CPU move toward one), the pillars' objects are hidden, and their camera zones are off. The rest of each
// arena is as it was. Both games of a match do the same at the arena's load, so the fight stays the same in both.
//
// MK3D_TEST_PILLARS=keep (development) leaves the pillars as the game has them, to compare.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "core/log.h"
#include "game/events.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

X86_EXTERN_FUNC(__imp__sub_00029730);
X86_EXTERN_FUNC(__imp__sub_0002B7C0);
X86_EXTERN_FUNC(__imp__sub_0002D5E0);

namespace {

constexpr uint32_t kArenaRecord = 0x2C5DF0;   // the loaded arena's record (sub_00024D80)
constexpr uint32_t kRecordPillars = 0x4C;     // its obstacle table
constexpr uint32_t kLivePillars = 0x2CE180;   // the table the push and the hit test read (sub_0004CC10)
constexpr uint32_t kPillarSize = 0x18;
constexpr uint32_t kStage = 0x42D34C;         // the stage object: its objects listed at +0x68
constexpr uint32_t kStageObjects = 0x68;
constexpr uint32_t kObjectId = 0x10, kObjectNode = 0x14;  // id: the low byte
constexpr uint8_t kNodeDrawn = 4;             // bit of the node's third byte
constexpr uint32_t kZoneCount = 0x2C6020, kZones = 0x2C6028, kZoneSize = 0x54, kZoneMax = 20;  // the camera zones
constexpr uint32_t kZoneNode = 0x40, kZoneOff = 0x50;

constexpr int kLinKueiTemple = 6, kLostTomb = 9, kMolochsLair = 24;

const char* const g_test = std::getenv("MK3D_TEST_PILLARS");
bool Keep() { return g_test && std::strcmp(g_test, "keep") == 0; }

// the pillars' stage objects, by id
const std::initializer_list<int>& PillarObjects(int arena) {
    static const std::initializer_list<int> lin_kuei{0x15, 0x16, 0x17, 0x18, 0x19, 0x1A};
    static const std::initializer_list<int> lost_tomb{0x37, 0x41, 0x4B, 0x55};
    // each pillar three objects: the column (its table id), its base (+4) and the skull on top (+8), as its break
    // (sub_000AEE40) has them
    static const std::initializer_list<int> moloch{0x25, 0x26, 0x27, 0x28, 0x29, 0x2A, 0x2B, 0x2C,
                                                   0x2D, 0x2E, 0x2F, 0x30};
    static const std::initializer_list<int> none{};
    switch (arena) {
        case kLinKueiTemple: return lin_kuei;
        case kLostTomb: return lost_tomb;
        case kMolochsLair: return moloch;
        default: return none;
    }
}

bool IsPillar(int arena, uint32_t id) {
    for (int p : PillarObjects(arena))
        if (uint32_t(p) == id) return true;
    return false;
}

// hides the arena's pillar objects; with zones, also turns off the camera zones around them. Returns how many it hid.
int HidePillars(int arena, bool zones, int* zones_off = nullptr) {
    const uint32_t stage = kernel::R32(kStage);
    if (!stage) return 0;
    int hidden = 0;
    for (uint32_t link = kernel::R32(stage + kStageObjects), n = 0; link && n < 1024; link = kernel::R32(link + 4), n++) {
        const uint32_t obj = kernel::R32(link);
        if (!obj || kernel::R32(link + 0x10) != kernel::R32(obj + 4)) continue;  // a link to a freed object
        if (!IsPillar(arena, kernel::R32(obj + kObjectId) & 0xFF)) continue;
        const uint32_t node = kernel::R32(obj + kObjectNode);
        if (!node) continue;
        kernel::G<uint8_t>(node + 2) &= uint8_t(~kNodeDrawn);
        hidden++;
        if (!zones) continue;
        const uint32_t count = std::min(kernel::R32(kZoneCount), kZoneMax);
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t zone = kZones + kZoneSize * i;
            if (kernel::R32(zone + kZoneNode) != node || kernel::R32(zone + kZoneOff)) continue;
            kernel::W32(zone + kZoneOff, 1);
            if (zones_off) ++*zones_off;
        }
    }
    return hidden;
}

void TakeOffPillars(int arena, const char* name) {
    if (Keep()) {
        LOGR("pillars: test: %s's pillars as the game has them", name);
        return;
    }
    int entries = 0;
    const uint32_t record = kernel::R32(kArenaRecord);
    if (const uint32_t table = record ? kernel::R32(record + kRecordPillars) : 0) {
        uint32_t end = table;
        while (kernel::R32(end) != 0 && entries < 64) end += kPillarSize, entries++;
        kernel::W32(record + kRecordPillars, end);  // an empty table: its own end
        kernel::W32(kLivePillars, end);
    }
    int zones = 0;
    const int hidden = HidePillars(arena, true, &zones);
    LOGR("pillars: %s without its pillars (%d obstacles off, %d objects hidden, %d camera zones off)", name, entries,
         hidden, zones);
}

}  // namespace

X86_FUNC(sub_00029730) {
    __imp__sub_00029730(ctx, base);
    TakeOffPillars(kLinKueiTemple, "Lin Kuei Temple");
}

X86_FUNC(sub_0002B7C0) {
    __imp__sub_0002B7C0(ctx, base);
    TakeOffPillars(kLostTomb, "Lost Tomb");
}

X86_FUNC(sub_0002D5E0) {
    __imp__sub_0002D5E0(ctx, base);
    TakeOffPillars(kMolochsLair, "Moloch's Lair");
}
