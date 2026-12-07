// Deadly Alliance's strings that are made to land whole (combos.cpp).
#pragma once

#include <cstdint>

#include "cpu/x86_ops.h"

namespace mkda::combos {

// a strike's hit test is about to run: sub_000547B0(kind, scale, reach), its arguments on the guest stack
void BeforeHitTest(X86Context& ctx);

// Bo' Rai Cho's Drunken Fist 3 reaches further (combos.cpp): made around a strike's hit test (sub_000547B0), for which
// the other fighter's body stands that much nearer, and then just as it was
class FartherReach {
public:
    FartherReach();
    ~FartherReach();
    FartherReach(const FartherReach&) = delete;
    FartherReach& operator=(const FartherReach&) = delete;

private:
    static constexpr uint32_t kMost = 64;  // a fighter's body has 20 spheres
    uint32_t array_ = 0, count_ = 0;       // the other fighter's body spheres moved in (none: 0)
    uint32_t saved_[kMost][2] = {};        // each one's x and z as they were, to the bit
};

}  // namespace mkda::combos
