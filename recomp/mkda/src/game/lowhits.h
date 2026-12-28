// Mid strikes that connect with a crouching fighter wherever they connect with a standing one (lowhits.cpp).
#pragma once

#include "cpu/x86_ops.h"

namespace mkda::lowhits {

// The attacker's strike of this frame, its spheres placed and not yet tested (the game's own test is sub_00048A80,
// after this): whether it is one of lowhits.cpp's on a crouching fighter and touches it as it would stand there.
bool TouchesStanding();

// The same for Mavado's crouching body in Hookswords (crouchbody.cpp).
bool TouchesCrouching();

void Turn(float turn, float& sine, float& cosine);  // the same bits on every PC

}  // namespace mkda::lowhits
