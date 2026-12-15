#pragma once
// Deadly Alliance's drawn rounds online (draws.cpp; the rule: recomp/common/src/mk3d/draws.h).
#include <cstdint>

namespace mkda::draws {

// the match's draw state (mk3d/draws.h kNone, kDeciding, kDrawn; kRoundDrawn while a drawn round ends): the free word
// after the game's .data, zeroed by every fight setup
constexpr uint32_t kState = 0x431C90;

// the rule holds: a versus match in sync (mk3d::draws::Online)
bool On();
uint32_t State();

}  // namespace mkda::draws
