#pragma once
// Deception's drawn rounds online (the rule: recomp/common/src/mk3d/draws.h; draws.cpp).
#include <cstdint>

struct X86Context;

namespace mkd::draws {

// the match's draw state (mk3d/draws.h kNone, kDeciding, kDrawn, kRoundDrawn): the padding word between the .data
// section's end and XON_RD (0x640080), which nothing of the game reads, on a page a rollback puts back
constexpr uint32_t kState = 0x64007C;

// a Kombat match online (mk3d::draws::Online, in versus)
bool On();
uint32_t State();

// the round's result (the fight asks sub_00086370 for it every frame): true with ctx's result set and returned when
// the round is drawn under the rule (or was), false to let the game's own settle it
bool RoundResult(X86Context& ctx);

}  // namespace mkd::draws
