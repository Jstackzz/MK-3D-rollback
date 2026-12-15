#pragma once
// Drawn rounds online (the owner, 2026-12-14), the same rule in the three games' Kombat matches online: ranked, Kasual,
// lobby, King of the Hill and tournament matches, and what their spectators watch. Offline (arcade, versus, practice)
// and Online Practice a draw stays the game's own.
//
// A round is drawn when both fighters fall at once (a double KO) or the time runs out with both on the same health
// (none taken counts: both full). A drawn round counts as a round won by both players:
//   - neither player one round from winning the match: both get the round (0-0 becomes 1-1);
//   - one of them one round from it: both get the round, so that player wins the match (1-0 becomes 2-1);
//   - both one round from it (1-1): nobody gets it, and one more round decides the match (the owner's "fourth round");
//   - that deciding round drawn too: both fall, nobody wins the match, and it counts for nobody (the launcher reports
//     the outcome "draw"; the server moves no record, Elo or set, and the two go on to their rematch or character
//     select). A deciding round won is won as any other round.
// With more rounds to win the same holds: one round from winning is the rounds the match needs less one.
//
// Each game keeps the match's draw state (below) in guest memory, which a rollback puts back with the rest of the
// game, decides only from the game's own state, and hashes the state with its match, so two games and a spectator
// decide the same.
#include <cstdint>

namespace mk3d::draws {

// the draw state of a match (a word of the game's memory, zeroed by its fight setup)
constexpr uint32_t kNone = 0;      // as any match
constexpr uint32_t kDeciding = 1;  // both were one round from winning when a round was drawn: this round decides it
constexpr uint32_t kDrawn = 2;     // the deciding round was drawn too: nobody won the match
constexpr uint32_t kStateMask = 3;
// set with the state while the round now ending was drawn under this rule (cleared as the next round runs)
constexpr uint32_t kRoundDrawn = 0x10;

// What a drawn round does to a match whose players have won w1 and w2 rounds of the `need` it takes, the state as it
// stands before the round's end.
enum class Verdict {
    BothScore,  // both get the round
    P1Wins,     // both get the round, which wins P1 the match
    P2Wins,     // both get the round, which wins P2 the match
    Deciding,   // nobody gets it: the next round decides the match
    NoWinner,   // the deciding round drawn: nobody wins the match
};
Verdict Decide(uint32_t w1, uint32_t w2, uint32_t need, uint32_t state);
const char* Describe(Verdict v);

// a Kombat match in sync (a player's or a spectator's game) that is not Online Practice: where the rule holds. The
// caller adds its game's own test that the match is a Kombat (versus) fight.
bool Online();

}  // namespace mk3d::draws
