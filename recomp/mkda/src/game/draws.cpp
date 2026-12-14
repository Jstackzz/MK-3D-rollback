// Deadly Alliance's drawn rounds online (the rule: recomp/common/src/mk3d/draws.h).
//
// The game's own way (versus, arcade): the round's result sub_00071D40, which the round loop asks every frame
// (sub_0006F3A0 keeps it in 0x2CE638: 0 under way, 1 P1, 2 P2, 3 nobody), settles a time-out on the healths: the one
// with less loses, equal healths go to a coin flip (the loser's health set to 0), and a round where nobody took
// anything gives 3. A knockout is P2's health at 0 first, so a double KO is P1's round. The round's end sub_0006F9A0
// counts a round for 1 or 2 and nothing for 3, and its first call, the idle rule sub_000702B0, sends a game whose
// fighters both still have all their health to the attract sequence (title, movies, demo fights): online that ended
// the match with no result for either player.
//
// Online (draws.h Online, in versus) a round that ends with both fighters on 0.0, or with the time out and both on the
// same health, is drawn: the round's result is 3 and the round's end counts it by the rule before the game's own end
// runs. The game shows a 3 as its own draw: both fighters fall (sub_000510E0 gives both the defeated fall,
// sub_000E4EB0), both round markers light from the round wins (sub_00117180), and the name over "WINS!" becomes
// "DRAW", without the name's voice or a FLAWLESS VICTORY. A drawn round that wins the leader the match is that
// player's round instead (1 or 2, the other's health 0 as at any time-out), so the game plays its own end of a won
// match (FINISH HIM, the winner's pose); the other player's round goes on their count all the same. A match nobody
// won ends as one whose winner is not a player (0x42C758 -1: no FINISH HIM, both fall), with both fighters' health 0
// so the fight task does not take the match for an idle one at its end (both at full health: attract), and returns
// to the select screen as any versus match does.
//
// The match's draw state (draws.h) is the word after .data (0x431C90..0x431CA0 are the free bytes before the DOLBY
// section; nothing of the game reads them), inside the range netplay checks and a rollback puts back.
#include <cstdint>
#include <cstring>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/draws.h"
#include "game/events.h"
#include "game/frame.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/draws.h"

X86_EXTERN_FUNC(__imp__sub_00071D40);
X86_EXTERN_FUNC(__imp__sub_0006F9A0);
X86_EXTERN_FUNC(__imp__sub_000702B0);
X86_EXTERN_FUNC(__imp__sub_00068A10);
X86_EXTERN_FUNC(__imp__sub_00123A20);
X86_EXTERN_FUNC(__imp__sub_00070B50);

namespace mkda::draws {
namespace {

using mk3d::draws::Verdict;

constexpr uint32_t kRoundResult = 0x2CE638;  // 0 under way, 1 P1, 2 P2, 3 nobody (sub_0006F3A0)
constexpr uint32_t kNoTimeLimit = 0x2CE628;  // the round has no timer (round time option below 20)
constexpr uint32_t kRoundLive = 0x42C744;    // the round loop runs (set as FIGHT is up, cleared after it)
constexpr uint32_t kDemoFight = 0x2CE62C;    // an attract sequence's demo fight
constexpr uint32_t kMatchOver = 0x42C748;
constexpr uint32_t kWinsText = 0x2CE588;     // "<NAME> WINS!" as sub_00070FB0 puts it together
// the calls in sub_00070FB0, by their return addresses: the WINS text, the winner's name spoken, FLAWLESS VICTORY's
// text and its voice
constexpr uint32_t kWinsTextCall = 0x710A5, kNameVoiceCall = 0x710E7, kFlawlessCall = 0x71242,
                   kFlawlessVoiceCall = 0x7124F;
constexpr uint32_t kBannerRounds = 5;  // the round banner's numbers (0x266A48: ROUND 1 to ROUND 5)

float Float(uint32_t va) {
    const uint32_t v = kernel::R32(va);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
float Health(int p) { return Float(kHealth[p]); }
// both fighters on the health they started the round with (sub_0006F7F0: 1.0 times 0x273578, 0x27357C)
bool Untouched() { return Health(0) == Float(0x273578) && Health(1) == Float(0x27357C); }

// guarded by the game's frame counter: a rollback's rerun of the frame does not log it again
void Log(const char* what, Verdict v) {
    static uint32_t logged = ~0u;
    const uint32_t at = kernel::R32(kGameCounter);
    if (at == logged) return;
    logged = at;
    LOGR("draws: round %u (wins %u-%u, %u to win) drawn by %s: %s", kernel::R32(kRound), kernel::R32(kRoundWins[0]),
         kernel::R32(kRoundWins[1]), kernel::R32(kRoundsToWin), what, mk3d::draws::Describe(v));
}

void Reset(X86Context&) { kernel::W32(kState, mk3d::draws::kNone); }
const bool g_reset = (BeforeFightSetup(&Reset), true);

// the round now ending was drawn under the rule
bool RoundDrawn() { return On() && (kernel::R32(kState) & mk3d::draws::kRoundDrawn) && kernel::R32(kRoundResult) != 0; }

}  // namespace

bool On() { return mk3d::draws::Online() && GameMode() == kModeVersus; }

uint32_t State() { return kernel::R32(kState); }

}  // namespace mkda::draws

// The round's result (above). A round this rule decided keeps its result for the later asks (the HUD's sub_0006A090,
// the versus records sub_00116830): the game's own would read the healths again and give a double KO to P1.
X86_FUNC(sub_00071D40) {
    using namespace mkda;
    using namespace mkda::draws;
    if (!On()) return __imp__sub_00071D40(ctx, base);
    uint32_t state = kernel::R32(kState);
    const uint32_t result = kernel::R32(kRoundResult);
    if (state & mk3d::draws::kRoundDrawn) {
        if (result != 0) {
            ctx.eax = result;
            ctx.esp += 4;  // ret
            return;
        }
        kernel::W32(kState, state &= ~mk3d::draws::kRoundDrawn);  // the next round is under way
    }
    if (result != 0 || kernel::R32(kRoundLive) == 0) return __imp__sub_00071D40(ctx, base);
    const float h1 = Health(0), h2 = Health(1);
    const bool time_out = kernel::R32(kNoTimeLimit) == 0 && kernel::R32(kRoundTime) == 0;
    const bool double_ko = h1 == 0.0f && h2 == 0.0f;
    if (!double_ko && !(time_out && h1 == h2)) return __imp__sub_00071D40(ctx, base);
    const char* how = double_ko    ? "a double KO"
                      : Untouched() ? "the time, nobody hurt"
                                    : "the time, both on the same health";
    const Verdict v = mk3d::draws::Decide(kernel::R32(kRoundWins[0]), kernel::R32(kRoundWins[1]),
                                          kernel::R32(kRoundsToWin), state);
    uint32_t verdict = 3;
    if (v == Verdict::P1Wins || v == Verdict::P2Wins) {
        verdict = v == Verdict::P1Wins ? 1 : 2;
        kernel::W32(kHealth[verdict == 1 ? 1 : 0], 0);  // the other's health, as at any time-out the game settles
    } else if (v == Verdict::NoWinner) {
        kernel::W32(kHealth[0], 0);  // both fall
        kernel::W32(kHealth[1], 0);
    }
    kernel::W32(kState, state | mk3d::draws::kRoundDrawn);
    Log(how, v);
    ctx.eax = verdict;
    ctx.esp += 4;  // ret
}

// The round's end: a drawn round counted by the rule, then the game's own end (above).
X86_FUNC(sub_0006F9A0) {
    using namespace mkda;
    using namespace mkda::draws;
    const uint32_t state = kernel::R32(kState);
    if (On() && (state & mk3d::draws::kRoundDrawn) && kernel::R32(kDemoFight) == 0) {
        const uint32_t w1 = kernel::R32(kRoundWins[0]), w2 = kernel::R32(kRoundWins[1]);
        switch (mk3d::draws::Decide(w1, w2, kernel::R32(kRoundsToWin), state)) {
        case Verdict::BothScore:
            kernel::W32(kRoundWins[0], w1 + 1);
            kernel::W32(kRoundWins[1], w2 + 1);
            break;
        case Verdict::P1Wins:  // the game counts P1's (result 1) and ends the match
            kernel::W32(kRoundWins[1], w2 + 1);
            break;
        case Verdict::P2Wins:
            kernel::W32(kRoundWins[0], w1 + 1);
            break;
        case Verdict::Deciding:
            kernel::W32(kState, (state & ~mk3d::draws::kStateMask) | mk3d::draws::kDeciding);
            break;
        case Verdict::NoWinner:  // over, the winner -1 as the fight setup left it
            kernel::W32(kState, (state & ~mk3d::draws::kStateMask) | mk3d::draws::kDrawn);
            kernel::W32(kMatchOver, 1);
            break;
        }
    }
    __imp__sub_0006F9A0(ctx, base);
}

// The idle rule: never online (a round nobody was hurt in is drawn there, above).
X86_FUNC(sub_000702B0) {
    if (mkda::draws::On()) {
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_000702B0(ctx, base);
}

// Text over the fight (cdecl: id, font, text, x, y). A drawn round's "WINS!" says DRAW; no FLAWLESS VICTORY for it.
X86_FUNC(sub_00068A10) {
    const uint32_t from = kernel::R32(ctx.esp);
    if ((from == mkda::draws::kWinsTextCall || from == mkda::draws::kFlawlessCall) && mkda::draws::RoundDrawn()) {
        if (from == mkda::draws::kFlawlessCall) {
            ctx.eax = 0;   // no text (the caller removes it only when there is one)
            ctx.esp += 4;  // ret
            return;
        }
        if (kernel::R32(mkda::draws::kRoundResult) == 3) {
            kernel::W32(mkda::draws::kWinsText, 0x57415244);  // "DRAW"
            kernel::W32(mkda::draws::kWinsText + 4, 0);
        }
    }
    __imp__sub_00068A10(ctx, base);
}

// A sound (cdecl: id). A drawn round names nobody, and has no FLAWLESS VICTORY.
X86_FUNC(sub_00123A20) {
    const uint32_t from = kernel::R32(ctx.esp);
    if (((from == mkda::draws::kNameVoiceCall && kernel::R32(mkda::draws::kRoundResult) == 3) ||
         from == mkda::draws::kFlawlessVoiceCall) &&
        mkda::draws::RoundDrawn()) {
        ctx.eax = 0;
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_00123A20(ctx, base);
}

// The round banner: its numbers stop at ROUND 5, which drawn rounds can pass with three rounds to win (the deciding
// round can be the sixth); online such a round starts without a banner.
X86_FUNC(sub_00070B50) {
    if (mkda::draws::On() && kernel::R32(mkda::kRound) > mkda::draws::kBannerRounds) {
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_00070B50(ctx, base);
}
