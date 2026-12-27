// Deadly Alliance's strings whose later hits follow a first hit that landed (combos.cpp).
#pragma once

#include "cpu/x86_ops.h"

namespace mkda::combos {

// a strike's hit test is about to run: sub_000547B0(kind, scale, reach), its arguments on the guest stack
void BeforeHitTest(X86Context& ctx);

}  // namespace mkda::combos
