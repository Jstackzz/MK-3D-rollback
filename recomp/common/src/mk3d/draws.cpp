// Drawn rounds online (draws.h).
#include "mk3d/draws.h"

#include "mk3d/netplay.h"
#include "mk3d/sparring.h"

namespace mk3d::draws {

Verdict Decide(uint32_t w1, uint32_t w2, uint32_t need, uint32_t state) {
    if ((state & kStateMask) == kDeciding) return Verdict::NoWinner;
    if (need == 0) need = 1;
    const bool p1 = w1 + 1 >= need, p2 = w2 + 1 >= need;  // one round from winning the match
    if (p1 && p2) return Verdict::Deciding;
    if (p1) return Verdict::P1Wins;
    if (p2) return Verdict::P2Wins;
    return Verdict::BothScore;
}

const char* Describe(Verdict v) {
    switch (v) {
    case Verdict::BothScore: return "both get the round";
    case Verdict::P1Wins: return "both get the round, which wins P1 the match";
    case Verdict::P2Wins: return "both get the round, which wins P2 the match";
    case Verdict::Deciding: return "both were one round from winning: nobody gets it, the next round decides the match";
    case Verdict::NoWinner: return "the deciding round was drawn too: nobody wins the match";
    }
    return "?";
}

bool Online() {
    const net::Status st = net::GetStatus();
    return (st == net::Status::Lockstep || st == net::Status::Rollback) && !sparring::On();
}

}  // namespace mk3d::draws
