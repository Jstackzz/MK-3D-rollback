// Deception's drawn rounds online (the rule: recomp/common/src/mk3d/draws.h).
//
// The game's own way (versus): the round's result sub_00086370, which the fight asks every frame (sub_000832A0 keeps
// it in 0x46BE58: 0 under way, 1 P1, 2 P2, 3 nobody), settles a time-out on the healths: the one with less loses,
// equal healths go to a coin flip (its rand(2), the loser's health set to 0), and a round neither fighter took anything
// in gives 3 when no profile is in use (every launcher match). A double KO goes to the coin flip as well. The round's
// end sub_00083960 first runs the idle rule sub_00085790, which sends a game whose fighters both still have all their
// health to the attract sequence (both games froze there online), then counts a round for 1 or 2 and nothing for 3.
// Its "<NAME> WINS" sub_00084A90 has a text for 3 (string 0x10005), but reads the winner's record before it chooses
// the text, and a 3 has none: a null record, the crash at +0x1B3. So in a match in sync a 3 became a coin flip
// (netgame.cpp sub_00086370), and offline the idle rule takes it first.
//
// Online (draws.h Online, in versus) a round that ends with both fighters on 0.0, or with the time out and both on the
// same health, is drawn: the round's result is 3, decided before the game's own coin flip, and the round's end counts
// it by the rule before the game's own end runs. The game shows a 3 as its own draw: TIE GAME! (its text for 3, P1's
// record lent for the time the text stays up, as the game times it by the winner's fighter), both round markers light
// from the round wins (sub_0017E7D0), no FLAWLESS VICTORY, and both fighters get the game's own after-round for a 3
// (sub_00085870: both the loser's). A drawn round that wins the leader the match is that player's round instead (1 or
// 2, the other's health 0 as at any time-out), so the game plays its own end of a won match (FINISH HIM, the winner's
// pose); the other player's round goes on their count all the same. A match nobody won ends with the match won flag
// (0x620F20 bit 8) and no winner (0x620320 -1, as the fight setup left it: no FINISH HIM, sub_00083E60 returns at
// once), and both fighters go down as the loser of a won match does once FINISH HIM's time is over (0x620318 set:
// the dizzy loser sub_0013ED00 falls, sub_0013EB60, and a downed loser stays down, sub_0006FAF0; without it
// a downed loser of a won match gets up for FINISH HIM). After a double KO both are down already; after a time-out
// both healths go to 0 and both fall (sub_0013EB60, as the game gives the dizzy loser). It returns to the select
// screen as any versus match does (the fight task at 0x82781 sends a match whose fighters both still have
// all their health to the attract sequence).
#include "game/draws.h"

#include <cstdint>
#include <cstring>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/events.h"
#include "kernel/kernel.h"
#include "mk3d/draws.h"

X86_EXTERN_FUNC(__imp__sub_00083960);
X86_EXTERN_FUNC(__imp__sub_00085790);
X86_EXTERN_FUNC(__imp__sub_00084A90);
X86_EXTERN_FUNC(__imp__sub_001BE8A0);
X86_EXTERN_FUNC(__imp__sub_0007F4D0);
X86_EXTERN_FUNC(__imp__sub_001B6F70);
X86_EXTERN_FUNC(__imp__sub_00086810);

namespace mkd::draws {
namespace {

using mk3d::draws::Verdict;

constexpr uint32_t kVersus = 1;              // GameMode() of a versus fight (the launcher's Kombat matches)
constexpr uint32_t kRoundResult = 0x46BE58;  // 0 under way, 1 P1, 2 P2, 3 nobody (sub_000832A0)
constexpr uint32_t kTimeLeft = 0x62115C;     // the round's seconds left
constexpr uint32_t kNoTimeLimit = 0x3EB144;  // the round has no timer (sub_00086CA0)
constexpr uint32_t kRound = 0x62114C;        // the round, from 1
constexpr uint32_t kRoundsToWin = 0x5FC9A4;  // the options' rounds to win (linkgame.cpp); 2 with a profile
constexpr uint32_t kProfiles = 0x620F24;     // bit 0: a profile is in use
constexpr uint32_t kFightOn = 0x4;           // kFlags: the fight's round loop runs (the time can run out)
constexpr uint32_t kRoundEnding = 0x10;      // kFlags: the round is ending (no KO counts)
constexpr uint32_t kMatchWon = 0x100;        // kFlags: the match is over
constexpr uint32_t kFatality = 0x620310;     // a finisher was done
constexpr uint32_t kWins[2] = {kP1Record + 0x40, kP2Record + 0x40};
constexpr uint32_t kHealth[2] = {kP1Health, kP2Health};
constexpr uint32_t kStartHealth[2] = {kP1Health + 4, kP2Health + 4};
// in sub_00084A90, by their return addresses: its one call before it chooses the text (sub_001BE8A0), FLAWLESS
// VICTORY's text (sub_0007F4D0(6)) and its voice (sub_001B6F70(0x16))
constexpr uint32_t kRecordCall = 0x84C22, kFlawlessCall = 0x85260, kFlawlessVoiceCall = 0x8529F;
constexpr uint32_t kBlankText = 0x381174;  // " ": a read-only dword 0x20 (.rdata)
constexpr uint32_t kFinishOver = 0x620318;  // FINISH HIM's time is over: its loser falls, a downed loser stays down
constexpr uint32_t kFighters[2] = {0x62101C, 0x621088};   // the fighter objects
constexpr uint32_t kProcesses[2] = {0x621028, 0x621094};  // their processes
constexpr uint32_t kCollapse = 0x13EB60;                  // sub_0013EB60: a loser's fall once FINISH HIM's time is over
// the game's own steps when it gives a fighter its after-round: sub_001BB960(fighter) first (nonzero: leave it be),
// then sub_0016E540(process, code)
constexpr uint32_t kBusy = 0x1BB960, kSetProcess = 0x16E540;
constexpr uint32_t kLent = 0x20;           // kState: P1's record lent to a drawn round's text (sub_00084A90)
constexpr uint32_t kBannerRounds = 5;      // the round banner's numbers (0x3EBB00: ROUND 1 to ROUND 5)
constexpr uint32_t kGameFrames = 0x61C418;

float Float(uint32_t va) {
    const uint32_t v = kernel::R32(va);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}
float Health(int p) { return Float(kHealth[p]); }
bool Untouched() { return Health(0) == Float(kStartHealth[0]) && Health(1) == Float(kStartHealth[1]); }
uint32_t RoundsToWin() { return (kernel::R32(kProfiles) & 1) ? 2 : kernel::R32(kRoundsToWin); }

// guarded by the game's frame counter: a rollback's rerun of the frame does not log it again
void Log(const char* what, Verdict v) {
    static uint32_t logged = ~0u;
    const uint32_t at = kernel::R32(kGameFrames);
    if (at == logged) return;
    logged = at;
    LOGR("draws: round %u (wins %u-%u, %u to win) drawn by %s: %s", kernel::R32(kRound), kernel::R32(kWins[0]),
         kernel::R32(kWins[1]), RoundsToWin(), what, mk3d::draws::Describe(v));
}

void Reset(X86Context&) { kernel::W32(kState, mk3d::draws::kNone); }
const bool g_reset = (BeforeFightSetup(&Reset), true);

// A match nobody won: both fighters go down and stay down (above).
void BothDown(X86Context& ctx) {
    kernel::W32(kFinishOver, 1);
    if (Health(0) == 0.0f && Health(1) == 0.0f) return;  // a double KO: down already
    for (int p = 0; p < 2; p++) {
        kernel::W32(kHealth[p], 0);
        if (kernel::CallGuest(ctx, kBusy, {kernel::R32(kFighters[p])}) == 0)
            kernel::CallGuest(ctx, kSetProcess, {kernel::R32(kProcesses[p]), kCollapse});
    }
}

// the round now ending was drawn under the rule
bool RoundDrawn() { return On() && (kernel::R32(kState) & mk3d::draws::kRoundDrawn) && kernel::R32(kRoundResult) != 0; }

}  // namespace

bool On() { return mk3d::draws::Online() && GameMode() == kVersus; }

uint32_t State() { return kernel::R32(kState); }

// A round this rule decided keeps its result for the later asks (sub_0017D5E0 at the match's end): the game's own
// would read the healths again and flip its coin.
bool RoundResult(X86Context& ctx) {
    if (!On()) return false;
    uint32_t state = kernel::R32(kState);
    const uint32_t kept = kernel::R32(kRoundResult);
    if (state & mk3d::draws::kRoundDrawn) {
        if (kept != 0) {
            ctx.eax = kept;
            ctx.esp += 4;  // ret
            return true;
        }
        kernel::W32(kState, state &= ~mk3d::draws::kRoundDrawn);  // the next round is under way
    }
    const uint32_t flags = kernel::R32(kFlags);
    const float h1 = Health(0), h2 = Health(1);
    const bool time_out =
        kernel::R32(kNoTimeLimit) == 0 && (flags & kFightOn) && int32_t(kernel::R32(kTimeLeft)) < 1;
    const bool double_ko = !time_out && !(flags & kRoundEnding) && h1 == 0.0f && h2 == 0.0f;
    if (!double_ko && !(time_out && h1 == h2)) return false;
    const char* how = double_ko    ? "a double KO"
                      : Untouched() ? "the time, nobody hurt"
                                    : "the time, both on the same health";
    const Verdict v = mk3d::draws::Decide(kernel::R32(kWins[0]), kernel::R32(kWins[1]), RoundsToWin(), state);
    uint32_t result = 3;
    if (v == Verdict::P1Wins || v == Verdict::P2Wins) {
        result = v == Verdict::P1Wins ? 1 : 2;
        kernel::W32(kHealth[result == 1 ? 1 : 0], 0);  // the other's health, as at any time-out the game settles
    }  // (a match nobody won: both go down as its text goes up, X86_FUNC(sub_00084A90) below)
    kernel::W32(kState, state | mk3d::draws::kRoundDrawn);
    Log(how, v);
    ctx.eax = result;
    ctx.esp += 4;  // ret
    return true;
}

}  // namespace mkd::draws

// The round's end: a drawn round counted by the rule, then the game's own end (above).
X86_FUNC(sub_00083960) {
    using namespace mkd;
    using namespace mkd::draws;
    const uint32_t state = kernel::R32(kState);
    if (On() && (state & mk3d::draws::kRoundDrawn) && kernel::R32(kRoundResult) != 0) {
        const uint32_t w1 = kernel::R32(kWins[0]), w2 = kernel::R32(kWins[1]);
        switch (mk3d::draws::Decide(w1, w2, RoundsToWin(), state)) {
        case Verdict::BothScore:
            kernel::W32(kWins[0], w1 + 1);
            kernel::W32(kWins[1], w2 + 1);
            break;
        case Verdict::P1Wins:  // the game counts P1's (result 1) and ends the match
            kernel::W32(kWins[1], w2 + 1);
            break;
        case Verdict::P2Wins:
            kernel::W32(kWins[0], w1 + 1);
            break;
        case Verdict::Deciding:
            kernel::W32(kState, (state & ~mk3d::draws::kStateMask) | mk3d::draws::kDeciding);
            break;
        case Verdict::NoWinner:  // over, with no winner (0x620320 -1)
            kernel::W32(kState, (state & ~mk3d::draws::kStateMask) | mk3d::draws::kDrawn);
            kernel::W32(kFlags, kernel::R32(kFlags) | kMatchWon);
            break;
        }
    }
    __imp__sub_00083960(ctx, base);
}

// The idle rule: never online (a round nobody was hurt in is drawn there, above).
X86_FUNC(sub_00085790) {
    if (mkd::draws::On()) {
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_00085790(ctx, base);
}

// "<NAME> WINS" (above): for a drawn round the game's own text for a 3, with P1's record lent until the text is chosen
// (sub_001BE8A0 below gives the 3 back before then, with no frame in between).
X86_FUNC(sub_00084A90) {
    using namespace mkd::draws;
    if (RoundDrawn() && kernel::R32(kRoundResult) == 3) {
        if ((kernel::R32(kState) & mk3d::draws::kStateMask) == mk3d::draws::kDrawn) BothDown(ctx);  // nobody won it
        if (kernel::R32(kFatality) != 0) {  // (a round nobody won has no finisher) the call before the text is not made
            ctx.esp += 4;                   // ret: no text rather than the game's crash
            return;
        }
        kernel::W32(kRoundResult, 1);
        kernel::W32(kState, kernel::R32(kState) | kLent);
        __imp__sub_00084A90(ctx, base);
        kernel::W32(kState, kernel::R32(kState) & ~kLent);
        kernel::W32(kRoundResult, 3);
        return;
    }
    __imp__sub_00084A90(ctx, base);
}

// The round's "the fighters are back in their places" flag (0x620F20 bit 5). In sub_00084A90 it comes once the
// winner's record is read and before the text is chosen: a lent record goes back there.
X86_FUNC(sub_001BE8A0) {
    using namespace mkd::draws;
    if (kernel::R32(ctx.esp) == kRecordCall && (kernel::R32(kState) & kLent)) {
        kernel::W32(kState, kernel::R32(kState) & ~kLent);
        kernel::W32(kRoundResult, 3);
    }
    __imp__sub_001BE8A0(ctx, base);
}

// A text from the game's table (cdecl: index). No FLAWLESS VICTORY for a drawn round: a blank text in its place, which
// the caller shows and takes down as its own.
X86_FUNC(sub_0007F4D0) {
    if (kernel::R32(ctx.esp) == mkd::draws::kFlawlessCall && mkd::draws::RoundDrawn()) {
        ctx.eax = mkd::draws::kBlankText;
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_0007F4D0(ctx, base);
}

// A sound (cdecl: id): nor FLAWLESS VICTORY's voice.
X86_FUNC(sub_001B6F70) {
    if (kernel::R32(ctx.esp) == mkd::draws::kFlawlessVoiceCall && mkd::draws::RoundDrawn()) {
        ctx.eax = 0;
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_001B6F70(ctx, base);
}

// The round banner (ROUND n, FIGHT): its numbers stop at ROUND 5 (0x3EBB00), which drawn rounds can pass with three
// rounds to win (the deciding round can be the sixth); online such a round starts without a banner.
X86_FUNC(sub_00086810) {
    if (mkd::draws::On() && kernel::R32(mkd::draws::kRound) > mkd::draws::kBannerRounds) {
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_00086810(ctx, base);
}
