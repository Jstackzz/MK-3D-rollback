// Where Mavado's crouching body in Hookswords can be hit (crouchbody.cpp).
#pragma once

#include <cstdint>

namespace mkda::crouchbody {

struct Spheres {
    uint32_t at, count;  // guest address, how many
};

// The attacker's strike of this frame, its spheres placed and not yet tested: whether the struck fighter is Mavado
// crouching in Hookswords and it touches his body as his other styles hold it. body: the struck fighter's, other: the
// attacker's.
bool Touches(uint32_t attacker, uint32_t fighter, const Spheres& strike, const Spheres& body, const Spheres& other);

bool BlocksInHookswords(uint32_t fighter);  // Mavado, crouch blocking there

}  // namespace mkda::crouchbody
