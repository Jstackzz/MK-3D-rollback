// Deadly Alliance's strikes whose hit takes more off the bar than their script's number (damage.cpp).
#pragma once

#include <cstdint>

#include "cpu/x86_ops.h"

namespace mkda::damage {

// For the length of one call of the hit routine sub_0011B050(reaction, damage, level), its arguments on the guest
// stack: a strike in damage.cpp's table hits harder, and its block's chip stays the game's own. Put back however the
// call ends (a task switch leaves it by unwinding).
class HitScope {
public:
    explicit HitScope(const X86Context& ctx);
    ~HitScope();
    HitScope(const HitScope&) = delete;
    HitScope& operator=(const HitScope&) = delete;

private:
    uint32_t victim_ = 0;  // the fighter whose hit factor is changed, 0 none
    uint32_t kept_ = 0;    // its factor before (float bits)
    uint32_t set_ = 0;     // the factor written (float bits)
};

}  // namespace mkda::damage
