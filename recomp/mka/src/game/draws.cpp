// Armageddon's drawn rounds online (the rule: recomp/common/src/mk3d/draws.h).
//
// The game's own way (versus), as Deception's (its draws.cpp): the round's result sub_0009C230, which the round loop
// asks every frame (sub_00098060 keeps it in 0x5B7D44: 0 under way, 1 P1, 2 P2, 3 nobody), settles a time-out on the
// healths: the one with less loses, equal healths go to a coin flip (its rand(2), the loser's health set to 0), and a
// round neither fighter took anything in gives 3 when no profile is in use (every launcher match). A double KO goes
// to the coin flip as well. The round's end sub_00098B50 first runs the idle rule sub_0009B2F0, which sends a game
// whose fighters both still have all their health to the attract sequence (online that ended the match with no result
// for either player), then counts a round for 1 or 2 and nothing for 3. Its "<NAME> WINS!" sub_00099B80 has a text for
// 3 (sub_001B02E0(1, 7)), but reads the winner's record before it chooses the text, and a 3 has none: a null record.
// So in a match in sync a 3 became a coin flip (netgame.cpp sub_0009C230), and offline the idle rule takes it first.
//
// Online (draws.h Online, in versus) a round that ends with both fighters on 0.0, or with the time out and both on the
// same health, is drawn: the round's result is 3, decided before the game's own coin flip, and the round's end counts
// it by the rule before the game's own end runs. The game shows a 3 as its own draw: TIE GAME! (its text for 3, P1's
// record lent for the time the text stays up, as the game times it by the winner's fighter), both round markers light
// from the round wins (sub_0020C630), no FLAWLESS VICTORY, and both fighters get the game's own after-round for a 3
// (sub_0009B3F0: both the loser's). A drawn round that wins the leader the match is that player's round instead (1 or
// 2, the other's health 0 as at any time-out), so the game plays its own end of a won match (FINISH HIM, the winner's
// pose); the other player's round goes on their count all the same. A match nobody won ends with the match won flag
// (0x831A40 bit 8) and no winner (0x830934 -1, as the fight setup left it: no FINISH HIM, sub_000992D0 returns at
// once), and both fighters go down as the loser of a won match does once FINISH HIM's time is over (0x830930 set:
// the dizzy loser sub_001C8930 falls, sub_001C8760, and a downed loser stays down, task_fn_81E50; without it
// a downed loser of a won match gets up for FINISH HIM). After a double KO both are down already; after a time-out
// both healths go to 0 and both fall (sub_001C8760, as the game gives the dizzy loser). It returns to the select
// screen as any versus match does (the fight task sub_00096FC0 sends a match whose fighters both still have
// all their health to the attract sequence).
#include "game/draws.h"

#include <cstdint>
#include <cstring>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/events.h"
#include "game/frame.h"
#include "kernel/kernel.h"
#include "mk3d/draws.h"

X86_EXTERN_FUNC(__imp__sub_00098B50);
X86_EXTERN_FUNC(__imp__sub_0009B2F0);
X86_EXTERN_FUNC(__imp__sub_00099B80);
X86_EXTERN_FUNC(__imp__sub_0025C730);
X86_EXTERN_FUNC(__imp__sub_00094010);
X86_EXTERN_FUNC(__imp__sub_0009D140);
X86_EXTERN_FUNC(__imp__sub_0023C150);
X86_EXTERN_FUNC(__imp__sub_0009C630);

namespace mka::draws {
namespace {

using mk3d::draws::Verdict;

constexpr uint32_t kRoundResult = 0x5B7D44;  // 0 under way, 1 P1, 2 P2, 3 nobody (sub_00098060)
constexpr uint32_t kNoTimeLimit = 0x54DFBC;  // the round has no timer (sub_0009CB20)
constexpr uint32_t kRoundsToWin = 0x723BC0;  // the options' rounds to win (linkgame.cpp); 2 with a profile
constexpr uint32_t kFightOn = 0x4;           // kFlags: the fight's round loop runs (the time can run out)
constexpr uint32_t kRoundEnding = 0x10;      // kFlags: the round is ending (no KO counts)
constexpr uint32_t kMatchWon = 0x100;        // kFlags: the match is over
constexpr uint32_t kProfiles = 0x831A44;     // bit 0: a profile is in use
constexpr uint32_t kFatality = 0x830928;     // a finisher was done
constexpr uint32_t kWins[2] = {kP1RoundWins, kP2RoundWins};
constexpr uint32_t kHealth[2] = {kP1Health, kP2Health};
constexpr uint32_t kStartHealth[2] = {kP1Record + kRecordStartHealth, kP2Record + kRecordStartHealth};
// in sub_00099B80, by their return addresses: its one call between reading the winner's record and choosing the text
// (sub_0025C730), FLAWLESS VICTORY's text (sub_00094010(6)), its bonus on the winner's side (sub_0009D140) and its
// voice (sub_0023C150(0x80016))
constexpr uint32_t kRecordCall = 0x99DF1, kFlawlessCall = 0x9A918, kFlawlessBonusCall = 0x9A982,
                   kFlawlessVoiceCall = 0x9A98F;
constexpr uint32_t kBlankText = 0x4D7DB0;  // " " (.rdata)
constexpr uint32_t kFinishOver = 0x830930;  // FINISH HIM's time is over: its loser falls, a downed loser stays down
constexpr uint32_t kFighters[2] = {0x831B1C, 0x831B64};   // the fighter objects
constexpr uint32_t kProcesses[2] = {0x831B28, 0x831B70};  // their processes
constexpr uint32_t kCollapse = 0x1C8760;                  // sub_001C8760: a loser's fall once FINISH HIM's time is over
// the game's own steps when it gives a fighter its after-round: sub_00258460(fighter) first (nonzero: leave it be),
// then sub_001F71F0(process, code)
constexpr uint32_t kBusy = 0x258460, kSetProcess = 0x1F71F0;
constexpr uint32_t kLent = 0x20;           // kState: P1's record lent to a drawn round's text (sub_00099B80)
constexpr uint32_t kBannerRounds = 5;      // the round banner's numbers (0x54E5BC: ROUND_1 to ROUND_5)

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
    const uint32_t at = kernel::R32(kGameCounter);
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

bool On() { return mk3d::draws::Online() && GameMode() == kModeVersus; }

uint32_t State() { return kernel::R32(kState); }

// A round this rule decided keeps its result for the later asks (sub_000945F0 once the match is over): the game's own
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
        kernel::R32(kNoTimeLimit) == 0 && (flags & kFightOn) && int32_t(kernel::R32(kRoundTimer)) < 1;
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
    }  // (a match nobody won: both go down as its text goes up, X86_FUNC(sub_00099B80) below)
    kernel::W32(kState, state | mk3d::draws::kRoundDrawn);
    Log(how, v);
    ctx.eax = result;
    ctx.esp += 4;  // ret
    return true;
}

}  // namespace mka::draws

// The round's end: a drawn round counted by the rule, then the game's own end (above).
X86_FUNC(sub_00098B50) {
    using namespace mka;
    using namespace mka::draws;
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
        case Verdict::NoWinner:  // over, with no winner (0x830934 -1)
            kernel::W32(kState, (state & ~mk3d::draws::kStateMask) | mk3d::draws::kDrawn);
            kernel::W32(kFlags, kernel::R32(kFlags) | kMatchWon);
            break;
        }
    }
    __imp__sub_00098B50(ctx, base);
}

// The idle rule: never online (a round nobody was hurt in is drawn there, above).
X86_FUNC(sub_0009B2F0) {
    if (mka::draws::On()) {
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_0009B2F0(ctx, base);
}

// "<NAME> WINS!" (above): for a drawn round the game's own text for a 3, with P1's record lent until the text is chosen
// (sub_0025C730 below gives the 3 back before then, with no frame in between).
X86_FUNC(sub_00099B80) {
    using namespace mka::draws;
    if (RoundDrawn() && kernel::R32(kRoundResult) == 3) {
        if ((kernel::R32(kState) & mk3d::draws::kStateMask) == mk3d::draws::kDrawn) BothDown(ctx);  // nobody won it
        if (kernel::R32(kFatality) != 0) {  // (a round nobody won has no finisher) the call before the text is not made
            ctx.esp += 4;                   // ret: no text rather than the game's crash
            return;
        }
        kernel::W32(kRoundResult, 1);
        kernel::W32(kState, kernel::R32(kState) | kLent);
        __imp__sub_00099B80(ctx, base);
        kernel::W32(kState, kernel::R32(kState) & ~kLent);
        kernel::W32(kRoundResult, 3);
        return;
    }
    __imp__sub_00099B80(ctx, base);
}

// (no arguments) In sub_00099B80 it comes once the winner's record is read and before the text is chosen: a lent
// record goes back there.
X86_FUNC(sub_0025C730) {
    using namespace mka::draws;
    if (kernel::R32(ctx.esp) == kRecordCall && (kernel::R32(kState) & kLent)) {
        kernel::W32(kState, kernel::R32(kState) & ~kLent);
        kernel::W32(kRoundResult, 3);
    }
    __imp__sub_0025C730(ctx, base);
}

// A text from the game's table (cdecl: index). No FLAWLESS VICTORY for a drawn round: a blank text in its place, which
// the caller shows and takes down as its own.
X86_FUNC(sub_00094010) {
    if (kernel::R32(ctx.esp) == mka::draws::kFlawlessCall && mka::draws::RoundDrawn()) {
        ctx.eax = mka::draws::kBlankText;
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_00094010(ctx, base);
}

// A bonus shown on a side (cdecl: side, amount, flag): nor FLAWLESS VICTORY's, which would go to the lent record's P1.
X86_FUNC(sub_0009D140) {
    if (kernel::R32(ctx.esp) == mka::draws::kFlawlessBonusCall && mka::draws::RoundDrawn()) {
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_0009D140(ctx, base);
}

// A sound (cdecl: id): nor FLAWLESS VICTORY's voice.
X86_FUNC(sub_0023C150) {
    if (kernel::R32(ctx.esp) == mka::draws::kFlawlessVoiceCall && mka::draws::RoundDrawn()) {
        ctx.eax = 0;
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_0023C150(ctx, base);
}

// The round banner (ROUND n, FIGHT): its numbers stop at ROUND_5 (0x54E5BC; the sixth entry is no name), which drawn
// rounds can pass with three rounds to win (the deciding round can be the sixth); online such a round starts without
// a banner.
X86_FUNC(sub_0009C630) {
    if (mka::draws::On() && kernel::R32(mka::kRound) > mka::draws::kBannerRounds) {
        ctx.esp += 4;  // ret
        return;
    }
    __imp__sub_0009C630(ctx, base);
}
