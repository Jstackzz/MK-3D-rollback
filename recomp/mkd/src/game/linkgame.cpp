// Deception's side of the shared launcher link (recomp/common/src/mk3d/linkgame.h): the autopilot drives its front
// end, and a match's result comes from what both games agreed on (netgame.h).
#include "mk3d/linkgame.h"
#include "mk3d/link.h"

#include <cstdlib>
#include <string>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/autopilot.h"
#include "game/colours.h"
#include "game/events.h"
#include "game/netgame.h"
#include "kernel/kernel.h"
#include "mk3d/draws.h"
#include "mk3d/game.h"
#include "mk3d/netgame.h"
#include "mk3d/netplay.h"
#include "mk3d/practice.h"
#include "mk3d/sparring.h"
#include "mk3d/volume.h"

namespace mkd {
namespace {

// The launcher's sound levels (mk3d/volume.h) over the game's own sound categories: music, environment, announcer,
// effects, fighter voices, the options block's first five floats (0.75 each by default, 0x3FBE38: sub_001B3EA0)
const bool g_volume_installed = (mk3d::volume::Install(0x5FC980, 0.75f), true);

constexpr uint32_t kStateSwitch = 0xE0190;  // sub_000E0190(priority, task)

autopilot::Request g_request;
uint32_t g_puzzle_base = 0;  // Puzzle Kombat matches finished before this one

// The arena of a versus or puzzle match comes from sub_00040640, which takes the next open one (sub_000406F0) of a list
// (0x3E4D30, -1 at the end) from a cycle index (0x620F44) that moves on every match: two players who played a
// different number of matches since they started their games would load different arenas. Both set the index from
// the match's seed instead (or to the stage the launcher names, an arena id on the list); every arena is open in a
// launcher match (the autopilot's Unlock), so that is the arena.
constexpr uint32_t kArenaList = 0x3E4D30, kArenaCycle = 0x620F44;

// The versus select screen also has an arena choice of its own: a player who opens it (sub_0017BF70, then
// sub_0017BFD0 per entry of the list 0x3F9000) leaves their arena in 0x62031C, which the fight's arena setup
// (sub_000834C0, the versus fight task's first step) takes over the cycle's. Online each game had only its own
// player's choice, so the two loaded different arenas and parted at the match's first check ("the arenas differ" at
// the meeting point: one game had the seed's arena, the other its player's). The screen raises its chooser only in an
// Xbox Live match (the events 0x92828 / 0x92829 of its handler sub_0014DC20; no button of a launcher match does), but
// whatever it holds when a player picks goes with the pick, and both games fight on what the two choices give
// (AgreeOnTheFight).
constexpr uint32_t kArenaChoice = 0x62031C;
bool g_online_match = false;  // the launcher match now is online, or watched
uint32_t g_seed = 0;          // the match's seed (the launcher's start line)
int64_t g_fight_costumes[2] = {-1, -1};  // both players' costume flags as the fight was set up (-1 not yet)

// The arena both games fight on from their players' choices on the select screen (-1 none): both chose, the match's
// seed picks between them (bit 7 set: P2's, else P1's); one chose, that one; neither, -1: the match's own (the cycle's,
// from the seed: PickArena). Armageddon and Deadly Alliance go by the same rule, with the same pick words.
// A choice counts only when it is an arena of the versus list: both games take the same choices the same way, so an
// arena word that names no arena (only another program could send one, and its load would end both games) leaves the
// match's own.
bool Choosable(int id) {
    if (id < 0) return false;
    for (uint32_t i = 0; i < 64; i++) {
        const int32_t listed = int32_t(kernel::R32(kArenaList + 4 * i));
        if (listed < 0) break;
        if (listed == id) return true;
    }
    return false;
}

int AgreedArena(int p1, int p2, uint32_t seed) {
    if (!Choosable(p1)) p1 = -1;
    if (!Choosable(p2)) p2 = -1;
    if (p1 >= 0 && p2 >= 0) return (seed & 0x80) ? p2 : p1;
    return p1 >= 0 ? p1 : p2;
}

// Online and watched, at the versus fight task's first step, before the fighters load: the picks both games agreed on
// over the player records (the autopilot sends what its player picked, the character the record has under the cursor:
// a game set up otherwise would part from the other at once), and the arena the players' choices give over the select
// screen's own choice (a spectator's game: both players' as they came)
void AgreeOnTheFight() {
    constexpr uint32_t kRecords[2] = {kP1Record, kP2Record};
    constexpr uint32_t kRecordCharacter = 0x54, kRecordCostume = 0x14;
    int character[2] = {-1, -1}, arena[2] = {-1, -1};
    uint32_t costume[2] = {};
    for (int s = 0; s < 2; s++) {
        if (!autopilot::AgreedPick(s, character[s], costume[s], arena[s])) continue;
        const uint32_t was = kernel::R32(kRecords[s] + kRecordCharacter);
        if (was != uint32_t(character[s]))
            LOGR("link: P%d is character %u in this game, the match's pick is %d: that one", s + 1, was, character[s]);
        kernel::W32(kRecords[s] + kRecordCharacter, uint32_t(character[s]));
        kernel::W32(kRecords[s] + kRecordCostume, costume[s]);
    }
    colours::SelectEnds();  // P2 the other colours in a mirror of costume and colours (colours.h)
    for (int s = 0; s < 2; s++) g_fight_costumes[s] = kernel::R32(kRecords[s] + kRecordCostume);
    const int own = int32_t(kernel::R32(kArenaChoice));
    const int agreed = AgreedArena(arena[0], arena[1], g_seed);
    if (agreed >= 0 || own >= 0)
        LOGR("link: arena choices P1 %d, P2 %d (this game's select screen %d): %s %d", arena[0], arena[1], own,
             agreed >= 0 ? "the match is on arena" : "the match's own arena, the cycle's place",
             agreed >= 0 ? agreed : int(kernel::R32(kArenaCycle)));
    kernel::W32(kArenaChoice, agreed >= 0 ? uint32_t(agreed) : 0xFFFFFFFFu);
}

// A fight's round end (sub_00083960) ends the match once the round's winner has as many round wins as 0x5FC9A4 (the
// options' rounds, 2 by default) when no profile is in use (0x620F24 bit 0, as in a launcher match; a profile makes
// it 2): the launcher's best of N.
constexpr uint32_t kRoundsToWin = 0x5FC9A4;

// The game options' other settings a fight plays with (sub_001B4640 sets the defaults, sub_001B4430 sets one by its
// menu item): the round time (item 0x3331, seconds, 60 by default), the blood level (0x3333, 0 to 3, 3) and the death
// traps (0x3332, on). Each PC keeps its own options, so a launcher match sets them: the defaults for the round time
// and the blood (two players whose options differ would play two different fights), the launcher's death traps. The
// front end sets the options again on its way to the match: choosing a mode makes the profile's options the game's
// (sub_001B3E30 copies its 0x78-byte block over 0x5FC980 with sub_001B3DC0: the death traps were back on by the
// select screen), so the match's go back whenever the block or an option is set (the hooks below). sub_001BF070,
// which the arenas' scripts ask (their natives table 0x6597E8) and the fight code, gives no death traps when the option
// is off or the blood is; in a launcher match it gives the match's.
constexpr uint32_t kOptionsBlock = 0x5FC980;
constexpr uint32_t kRoundTime = 0x5FC9AC, kBloodLevel = 0x5FC9B4, kDeathTraps = 0x5FC9B8;

struct MatchOptions {
    bool set = false;  // a launcher match was started: these hold from then on
    int wins_needed = 2;
    bool death_traps = true;
    bool sparring = false;  // Online Practice: no time limit (the round time 95, which the round's timer setup
                            // sub_00083860 turns into the no time limit flag 0x3EB144, as the practice mode's)
};
MatchOptions g_options;

void ApplyOptions() {
    if (!g_options.set) return;
    if (g_options.wins_needed > 0) kernel::W32(kRoundsToWin, uint32_t(g_options.wins_needed));
    kernel::W32(kRoundTime, g_options.sparring ? 95 : 60);
    kernel::W32(kBloodLevel, 3);
    kernel::W32(kDeathTraps, g_options.death_traps ? 1 : 0);
}

void SetOptions(const mk3d::link::game::Start& start) {
    g_options.set = true;
    g_options.wins_needed = start.wins_needed;
    g_options.death_traps = start.death_traps;
    g_options.sparring = start.mode == "sparring";
    ApplyOptions();
    LOGR("link: round time %s, blood 3, death traps %s", g_options.sparring ? "none" : "60 s",
         start.death_traps ? "on" : "off");
}

// Online Practice's fight: the fighters' health kept up (sparring.h) while a round can be under way
const bool g_sparring_hook = (mk3d::OnFrameStart([](uint64_t) {
                                  // ... or a practice fight with the options menu's health on REFILL
                                  if (!mk3d::sparring::On() && !mk3d::practice::RefillHealth()) return;
                                  const uint32_t health[2] = {kP1Health, kP2Health};
                                  mk3d::sparring::KeepHealth(health, !InFrontEnd(), (kernel::R32(kFlags) >> 13) & 1);
                              }),
                              true);

int g_arena_place = -1;  // the match's place on the arena list (PickArena), -1 before any

void PickArena(uint32_t seed, const std::string& stage) {
    uint32_t n = 0;
    while (n < 64 && int32_t(kernel::R32(kArenaList + 4 * n)) != -1) n++;
    if (!n) return;
    uint32_t index = seed % n;
    if (!stage.empty()) {
        uint32_t id = uint32_t(std::strtoul(stage.c_str(), nullptr, 10));
        for (uint32_t i = 0; i < n; i++)
            if (kernel::R32(kArenaList + 4 * i) == id) index = i;
    }
    kernel::W32(kArenaCycle, index);
    // The cycle's place is taken by the next select screen or fight that asks, whichever comes first: a game left at
    // its hold point long enough runs its attract demo, whose fights ask too. A start that came during one found the
    // place moved on by the time its own select screen asked, and the two games loaded different arenas ("the arenas
    // differ", a desync at the match's first check). So the place is set again at the menu confirmation that leads
    // to the match's select screen (events.cpp).
    g_arena_place = int(index);
    LOGR("link: arena %u (place %u of %u on the list)", kernel::R32(kArenaList + 4 * index), index, n);
}

const bool g_arena_again = [] {
    mkd::OnRedirectedAction([] {
        if (g_arena_place >= 0) kernel::W32(kArenaCycle, uint32_t(g_arena_place));
    });
    return true;
}();

}  // namespace
}  // namespace mkd

namespace mk3d::link::game {

using namespace mkd;

void WaitForRequest() { autopilot::WaitForRequest(); }
bool AtHoldPoint() { return autopilot::AtHoldPoint(); }
bool ModeKnown(const std::string& mode) { return autopilot::ActionForMode(mode) >= 0; }

namespace {

// the launcher's start as the autopilot's request (Begin from the main menu, BeginFromSelect from the select screen)
autopilot::Request RequestFor(const Start& start) {
    autopilot::Request req;
    req.action = autopilot::ActionForMode(start.mode);
    req.names[0] = start.picks[0];
    req.names[1] = start.picks[1];
    req.unlock_all = true;
    req.handover = start.handover;
    // online, a side the launcher left without a character: that player picks on the select screen (Kombat's and
    // Puzzle Kombat's fighter, Chess Kombat's team; a spectator's game takes both players' picks from their games)
    req.local_side = start.online && !start.watch ? start.side : -1;
    req.watch = start.watch;
    const bool fight = start.mode == "kombat" || start.mode == "sparring";  // Online Practice picks as Kombat does
    const bool picks = fight || start.mode == "puzzle" || start.mode == "chess";
    for (int i = 0; i < 2; i++) {
        req.by_player[i] = start.online && picks && start.picks[i].empty();
        req.costumes[i] = start.online && fight ? start.costumes[i] : -1;
    }
    return req;
}

// the match's own settings, before its fight is set up
void Prepare(const Start& start, const autopilot::Request& req) {
    g_fight_costumes[0] = g_fight_costumes[1] = -1;
    g_request = req;
    g_online_match = start.online;
    g_seed = start.seed;
    PickArena(start.seed, start.stage);
    SetOptions(start);
}

// Between two online Kombat matches the game waits on the select screen its versus fight returns to, and the next
// match starts from there (mk3d/link.h SelectHold): the same request and the same match settings as from the main
// menu, without the walk through it
const bool g_select_hold_installed = [] {
    mk3d::link::InstallSelectHold({
        .expect = [](const std::string& mode) { return mode == "kombat" && autopilot::ExpectSelect(); },
        .at = [] { return autopilot::AtSelectHold(); },
        .up = [] { return autopilot::SelectScreenUp(); },
        .begin =
            [](const Start& start) {
                if (start.mode != "kombat") return false;
                const autopilot::Request req = RequestFor(start);
                Prepare(start, req);
                return autopilot::BeginFromSelect(req);
            },
    });
    return true;
}();

}  // namespace

bool Begin(const Start& start) {
    const autopilot::Request req = RequestFor(start);
    Prepare(start, req);
    return autopilot::Begin(req);
}

// Versus and Puzzle Kombat return to their select screen after a match, a chess game to the main menu
void Rematch(const Start& start) {
    g_seed = start.seed;
    g_fight_costumes[0] = g_fight_costumes[1] = -1;
    PickArena(start.seed, start.stage);
    SetOptions(start);
    if (start.mode == "chess") autopilot::Restart(g_request);
    else autopilot::Rematch();
}

void ExpectMenu() { autopilot::ExpectMenu(); }

// the game's own state switch to the main menu task; it leaves through the engine's longjmp to the main loop. A game
// at the main menu already stays there (Online Practice: its pause menu's QUIT GAME, 1.0.14).
void Park(X86Context& ctx) {
    if (kernel::R32(kMainTask) == kMainMenuTask) {
        LOGR("link: the game is at the main menu already");
        autopilot::MenuIsUp();
        return;
    }
    kernel::CallGuest(ctx, kStateSwitch, {6, kMainMenuTask});
}

// Once the main menu has taken an item (VERSUS for a match's start) its task stays the main menu's for about 0.6 s while
// the next screen loads: a park then took the game for being at the main menu already, and the select screen came
// anyway (2026-12-03). The park waits for that screen and goes back from there.
const char* ParkWaits() {
    return MainMenuLeaving() ? "the main menu is on its way to its next screen" : nullptr;
}

bool AutopilotActive() { return autopilot::Active(); }

bool AtMainMenu() { return kernel::R32(kMainTask) == kMainMenuTask; }

uint64_t MatchesStarted() { return uint64_t(FightSetups()) + MatchStarts(); }

void MatchBegins(const std::string&) { g_puzzle_base = kernel::R32(kPuzzleMatches); }

void SettleNow(net::Settled& s) { net::game::Settle(s); }

// Fights: a player has won the rounds the match needs (player record + 0x40, zeroed by the fight setup), or nobody won
// it (winner 0: its deciding round drawn online, mk3d/draws.h). Chess Kombat's game over screen (mode 12) and Puzzle
// Kombat's match end (its matches counter moved) name their winner, reported as 1-0.
bool Outcome(const std::string& mode, const net::Settled& s, int wins_needed, int& winner, uint32_t& r1, uint32_t& r2) {
    winner = 0;
    if (mode == "chess") {
        if (s.v[kSettledMode] == kModeChessOver) winner = s.v[kSettledChessWinner] == 0 ? 1 : 2;
    } else if (mode == "puzzle") {
        uint32_t w = s.v[kSettledPuzzleWinner];
        if (s.v[kSettledPuzzleMatches] != g_puzzle_base && (w == 1 || w == 2)) winner = int(w);
    } else {
        r1 = s.v[kSettledWins1];
        r2 = s.v[kSettledWins2];
        if ((s.v[kSettledDraws] & mk3d::draws::kStateMask) == mk3d::draws::kDrawn) return true;
        if (int(r1) >= wins_needed || int(r2) >= wins_needed) winner = int(r1) >= wins_needed ? 1 : 2;
        return winner != 0;
    }
    r1 = winner == 1 ? 1 : 0;
    r2 = winner == 2 ? 1 : 0;
    return winner != 0;
}

// a fight's two characters (the side modes' teams and wells are picked again), and their costume flags as an online
// fight was set up
bool Fighters(const std::string& mode, int out[2], int64_t costumes[2]) {
    if (mode == "chess" || mode == "puzzle") return false;
    out[0] = int(kernel::R32(kP1Character));
    out[1] = int(kernel::R32(kP2Character));
    costumes[0] = g_fight_costumes[0];
    costumes[1] = g_fight_costumes[1];
    return out[0] >= 0 && out[0] < 40 && out[1] >= 0 && out[1] < 40;
}

}  // namespace mk3d::link::game

X86_EXTERN_FUNC(__imp__sub_001B4640);
X86_EXTERN_FUNC(__imp__sub_001B4430);
X86_EXTERN_FUNC(__imp__sub_001B3DC0);
X86_EXTERN_FUNC(__imp__sub_001BF070);
X86_EXTERN_FUNC(__imp__sub_000834C0);

// the front end sets the game options (their defaults, or one menu item): a launcher match's go back over them
X86_FUNC(sub_001B4640) {
    __imp__sub_001B4640(ctx, base);
    mkd::ApplyOptions();
}
X86_FUNC(sub_001B4430) {
    __imp__sub_001B4430(ctx, base);
    mkd::ApplyOptions();
}
// sub_001B3DC0(dst, src): an options block copied whole (a profile's made the game's, the options screen's backup)
X86_FUNC(sub_001B3DC0) {
    const uint32_t dst = kernel::R32(ctx.esp + 4);
    __imp__sub_001B3DC0(ctx, base);
    if (dst == mkd::kOptionsBlock) mkd::ApplyOptions();
}

// whether the arenas' death traps work (fastcall, no arguments on the stack): in a launcher match, the match's
X86_FUNC(sub_001BF070) {
    if (!mkd::g_options.set) return __imp__sub_001BF070(ctx, base);
    ctx.eax = mkd::g_options.death_traps ? 1u : 0u;
    ctx.esp += 4;  // ret
}

// the versus fight's arena setup (no arguments): online and watched, the arena and picks both games agreed on
X86_FUNC(sub_000834C0) {
    if (mkd::g_online_match) mkd::AgreeOnTheFight();
    else mkd::colours::SelectEnds();
    __imp__sub_000834C0(ctx, base);
}
