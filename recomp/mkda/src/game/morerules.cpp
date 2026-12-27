// Two rules of their own (both were in MK3D Online before, taken out in 2.0.35, back now):
//
// Scorpion's Hellfire (down, back + 2) remembers where the opponent stands (sub_00051AE0, 3 frames after the press) and
// about 18 frames later hits if the opponent is still within 0.5 of that spot (sub_00051B20, the game's: squared,
// 0.25). A fighter getting up slides about half a unit, up to 0.53 after Scorpion's 4, so pressed 17 to 13 frames
// before the fighter stood it missed, and it hit a few frames either side. Here it reaches 0.6. Someone walking off
// still gets out, a few frames later. Between 0.5 and 0.6 the game's own check is shown the opponent on the spot, so
// all it does on a hit is its own; the spot is put back after.
//
// A fighter slipping in Bo' Rai Cho's Puke Puddle cannot block (MK3D Online 0.1.24). The slip (state 0x4207, the
// scripted reaction 0x11AE80) sets the slipping fighter's +0x15C, which keeps a hit from being blocked, until it
// stands again. The end of the other fighter's move (sub_000558E0, the recovery 0x55AC0) or of its reaction's script
// (command sub_0011DBA0) clears it through sub_00057DA0. When Bo is hit as the puke leaves him (a trade), his reaction
// ends after the slip began, and the slipping fighter blocked his follow-up. Here the slip keeps it.
//
// Game state only, so a rollback puts it back and two games online decide the same.
#include <cstdint>
#include <cstring>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

X86_EXTERN_FUNC(__imp__sub_00051B20);
X86_EXTERN_FUNC(__imp__sub_00057DA0);

namespace mkda::morerules {
namespace {

constexpr uint32_t kSelf = 0x320A18;            // the fighter whose task runs
constexpr uint32_t kOpponent = 0x320A0C;        // the other one, while it runs
constexpr uint32_t kOpponentObject = 0x320A10;  // the object of the other fighter, while a task runs
constexpr uint32_t kCharacterId = 0x144, kState = 0x194;
constexpr uint32_t kObjectPlace = 0x84;    // an object's x, height, z
constexpr uint32_t kScorpion = 0x00;
constexpr uint32_t kHellfireSpot = 0x200;  // the fighter's: the x and, 4 on, the z it remembers
constexpr float kHellfireGame = 0.5f, kHellfireReach = 0.6f;
constexpr uint32_t kPuddleSlip = 0x4207;   // slipping in Bo' Rai Cho's puddle

float AsFloat(uint32_t word) {
    float v;
    std::memcpy(&v, &word, sizeof v);
    return v;
}

}  // namespace
}  // namespace mkda::morerules

X86_FUNC(sub_00051B20) {
    using namespace mkda::morerules;
    const uint32_t self = kernel::R32(kSelf), o = kernel::R32(kOpponentObject);
    if (self && o && kernel::R32(self + kCharacterId) == kScorpion) {
        const uint32_t sx = kernel::R32(self + kHellfireSpot), sz = kernel::R32(self + kHellfireSpot + 4);
        const uint32_t ox = kernel::R32(o + kObjectPlace), oz = kernel::R32(o + kObjectPlace + 8);
        const float dx = AsFloat(ox) - AsFloat(sx), dz = AsFloat(oz) - AsFloat(sz);
        const float d = dx * dx + dz * dz;
        if (d >= kHellfireGame * kHellfireGame && d < kHellfireReach * kHellfireReach) {
            LOGR_FIRST(8, "rules: Scorpion's Hellfire reaches a fighter who slid off the spot");
            kernel::W32(self + kHellfireSpot, ox);
            kernel::W32(self + kHellfireSpot + 4, oz);
            __imp__sub_00051B20(ctx, base);
            kernel::W32(self + kHellfireSpot, sx);
            kernel::W32(self + kHellfireSpot + 4, sz);
            return;
        }
    }
    __imp__sub_00051B20(ctx, base);
}

// the fighter whose task runs lets the other one block again: not while the other one slips in the puddle
X86_FUNC(sub_00057DA0) {
    using namespace mkda::morerules;
    const uint32_t opp = kernel::R32(kOpponent);
    if (opp && kernel::R32(opp + kState) == kPuddleSlip) {
        LOGR_FIRST(8, "rules: the opponent slips in the puddle: it still cannot block");
        ctx.eax = opp;  // as the game's own leaves it
        ctx.esp += 4;   // ret
        return;
    }
    __imp__sub_00057DA0(ctx, base);
}
