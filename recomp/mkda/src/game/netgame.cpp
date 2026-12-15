// Deadly Alliance's side of the shared netplay core (recomp/common/src/mk3d/netgame.h): where its controllers,
// counters and match state are (research/mkda-rev1/notes.md, "Engine map for netplay").
#include "mk3d/netgame.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/aio.h"
#include "game/draws.h"
#include "game/events.h"
#include "game/frame.h"
#include "game/netgame.h"
#include "game/rng.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/netplay.h"
#include "mk3d/sparring.h"

X86_EXTERN_FUNC(__imp__sub_001C60C4);

namespace mkda {
namespace {

constexpr uint32_t kNeutralSticks = 0x807F807F;  // both sticks centred, as the pad update packs them
constexpr uint32_t kSeedRandom = 0xEC810;        // the engine's random generator: seed (main calls it once at boot)
constexpr uint32_t kRandomWrapped = 0x2E8404;    // set by its draw 0xECA20 when the table index wraps
constexpr uint32_t kRandomIndex = 0x320A28, kRandomTable = 0x320A40;
// the per-player button configuration (17 actions of 12 bytes: the logical bits that make the action, its handler,
// a value the action's press records; sub_00142DD5 fills both from the defaults 0x266B50)
constexpr uint32_t kConfig[2] = {0x42C640, 0x42C560};
constexpr uint32_t kConfigActions = 17, kConfigStride = 12, kConfigWords = kConfigStride / 4;
constexpr uint32_t kConfigAll = kConfigWords * kConfigActions;
// Where a fight's configurations come from. The fight setup (sub_0006F680) ends with sub_0004F190, which loads both
// players' configurations again, each from this PC's own: in a fight (screen state 0x2D4C4C 5) and unless 0x321424 is
// set, player n's profile's buttons when that profile is in (0x320364 / 0x320158 == 1: the profile record 0x320380 /
// 0x320160, its buttons at +0x114, each handler given as an index into the defaults), else the copy the controller
// options keep when 0x42CAA8 / 0x42CAA4 is set (0x42C480 / 0x42C3A0), else the defaults 0x266B50 (sub_0004F260).
constexpr uint32_t kDefaultConfig = 0x266B50;
constexpr uint32_t kScreenState = 0x2D4C4C, kDefaultsOnly = 0x321424;
constexpr uint32_t kProfileIn[2] = {0x320364, 0x320158}, kProfile[2] = {0x320380, 0x320160}, kProfileButtons = 0x114;
constexpr uint32_t kSavedIn[2] = {0x42CAA8, 0x42CAA4}, kSaved[2] = {0x42C480, 0x42C3A0};

// the configuration sub_0004F190 gives player `player` in a fight on this PC, word by word as it would write it
void FightConfig(int player, uint32_t out[kConfigAll]) {
    const bool defaults = kernel::R32(kDefaultsOnly) != 0;
    const bool profile = !defaults && kernel::R32(kProfileIn[player]) == 1;
    const bool saved = !defaults && !profile && kernel::R32(kSavedIn[player]) != 0;
    const uint32_t from = profile ? kProfile[player] + kProfileButtons : saved ? kSaved[player] : kDefaultConfig;
    for (uint32_t i = 0; i < kConfigActions; i++) {
        const uint32_t e = from + i * kConfigStride;
        out[i * 3] = kernel::R32(e);
        out[i * 3 + 1] = profile ? kernel::R32(kDefaultConfig + 4 + kernel::R32(e + 4) * kConfigStride) : kernel::R32(e + 4);
        out[i * 3 + 2] = kernel::R32(e + 8);
    }
}

// the two players' configurations the match agreed on (Agree), which the fight setup's own load would replace
uint32_t g_agreed_config[2][kConfigAll] = {};
bool g_have_agreed_config = false;
// MKDA_TEST_BUTTONS_KEEP=1 (tests): each game fights with its own PC's configurations for both players, as up to 2.0.15
const bool g_keep_own_buttons = std::getenv("MKDA_TEST_BUTTONS_KEEP") != nullptr;

// MKDA_TEST_BUTTONS=1 (tests): this PC's controller options moved the style change (action 2, LT) to WHITE and the
// action WHITE had to LT, for both players, as a player who changed them in CONTROLLER options would have
void TestButtons() {
    static const bool on = std::getenv("MKDA_TEST_BUTTONS") != nullptr;
    if (!on) return;
    for (int p = 0; p < 2; p++) {
        for (uint32_t i = 0; i < kConfigAll; i++) kernel::W32(kSaved[p] + i * 4, kernel::R32(kDefaultConfig + i * 4));
        const uint32_t white = kernel::R32(kDefaultConfig), lt = kernel::R32(kDefaultConfig + 2 * kConfigStride);
        kernel::W32(kSaved[p], lt);
        kernel::W32(kSaved[p] + 2 * kConfigStride, white);
        kernel::W32(kSavedIn[p], 1);
    }
}

// the C runtime's per-thread data (_getptd, sub_001CA1EE): rand's state at +0x14
constexpr uint32_t kGetPtd = 0x1CA1EE, kRandState = 0x14;
// the two fighter objects come from a pool of two at 0x2E88D8 (sub_00100A80), 0xE2C bytes each
constexpr uint32_t kFighterBytes = 0xE2C;
constexpr uint32_t kMatchOver = 0x42C748;
// the button map the pad update reads (sub_00143030): 17 entries {analog, XInput button mask or analog index}, and the
// logical bit each one sets (0x266B50, 12 bytes an entry)
constexpr uint32_t kButtonMap = 0x281438, kLogicalBits = 0x266B50;

uint32_t g_match_mode = 0;  // the game mode of the match in sync

float GuestFloat(uint32_t va) {
    uint32_t v = kernel::R32(va);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

uint32_t Fnv(uint32_t h, uint32_t v) {
    for (int i = 0; i < 4; i++) h = (h ^ ((v >> (i * 8)) & 0xFF)) * 16777619u;
    return h;
}

// A word that may be a guest pointer: the image and heap (64 MB), the contiguous memory mapped at 0x80000000 (64 MB)
// and the device ranges from 0xD0000000. Every word from 0x80000000 counted until 2.0.0, which left every negative
// float out of the checks: a fighter's place was unseen wherever its coordinate was below zero.
bool Pointer(uint32_t v) {
    return (v >= 0x10000 && v < 0x4000000) || (v >= 0x80000000u && v < 0x84000000u) || v >= 0xD0000000u;
}

// A fighter keeps the handle of a sound in two words, which the game only hands back to the sound library to stop that
// sound: +0xE1C the groan of a slip in Bo's puddle (sub_00052B90), +0xE0 sound 0xBC (sub_000EA780). A handle is the sound
// slot's generation << 16 | its index (sub_00172A0D), the generation goes up each time the slot is freed, and sounds end
// at each PC's own time, so the two games' handles differ. Under generation 0x400 one looks like a pointer; in a game open
// for half an hour or so it no longer does, and every slip would then read as a desync.
constexpr uint32_t kSoundHandle[2] = {0xE0, 0xE1C};

// a fighter, pointers and set sound handles left out (the two games' heaps may lie differently); 0 with no fighter, the
// hash of nothing when its memory is not there
uint32_t FighterHash(int player) {
    const uint32_t obj = kernel::R32(kFighter[player]);
    if (!obj) return 0;
    uint32_t h = 2166136261u;
    if (!mem::IsCommitted(obj) || !mem::IsCommitted(obj + kFighterBytes - 1)) return h;
    for (uint32_t o = 0; o + 4 <= kFighterBytes; o += 4) {
        const uint32_t v = kernel::R32(obj + o);
        if (Pointer(v) || (v && (o == kSoundHandle[0] || o == kSoundHandle[1]))) continue;
        h = (h ^ v) * 16777619u;
    }
    return h;
}

// what a fighter does (+0x194: 0 stance, 0x12xx and 0x13xx attacks, 0x0Axx blocks, others reactions); 0 with no fighter
constexpr uint32_t kFighterState = 0x194;
uint32_t FighterState(int player) {
    const uint32_t obj = kernel::R32(kFighter[player]);
    return obj && mem::IsCommitted(obj + kFighterState) ? kernel::R32(obj + kFighterState) : 0;
}

// A fighter frozen by Frost's Ground Ice or Sub-Zero's freeze: the hit reaction 0x600 with 0xC000 on it, from the frame after the ice takes
// it until it thaws or is hit (about 140 frames). The game does nothing with a frozen fighter's controller, but its
// player mashes it, and every press the other game had not foreseen ran that game's last frames again (at 100 ms each
// way: six frames every other frame, the Frost player's game in slow motion while the ice held). In a match in sync a
// frozen fighter's player block therefore holds no input at all (WritePort, on both games and a spectator's), and the
// netplay core runs no frame again for it (mk3d::net::SetInputIgnored).
// MKDA_NET_TEST_FROZEN_INPUT=1 (tests, one game or both): the input goes in and is rolled back for, as before; with it
// in one game only, the two stay in sync as long as the game takes nothing from a frozen fighter's controller.
// Sub-Zero's freeze (down, forward + 1) leaves the same state for as long: his opponent's input stays out as well.
constexpr uint32_t kFrozenState = 0xC600, kFighterCharacter = 0x144, kFrost = 0x0B, kSubZero = 0x13;
const bool g_frozen_input = std::getenv("MKDA_NET_TEST_FROZEN_INPUT") != nullptr;

bool Frozen(int player) {
    if (g_frozen_input || FighterState(player) != kFrozenState) return false;
    const uint32_t other = kernel::R32(kFighter[1 - player]);
    if (!other || !mem::IsCommitted(other + kFighterCharacter)) return false;
    const uint32_t character = kernel::R32(other + kFighterCharacter);
    return character == kFrost || character == kSubZero;
}

const bool g_frozen_gate = (mk3d::net::SetInputIgnored([](int port) { return Frozen(port); }), true);

// the player the physical controller of this PC (port 0) plays as: its block, else the block of pads on no player
uint32_t LocalButtons() {
    for (int p = 0; p < 2; p++)
        if (kernel::R32(kPlayerPort[p]) == 0) return kPlayerBlock + uint32_t(p) * kPlayerStride + kPlayerCurrent;
    return kScratchCurrent;
}
uint32_t LocalSticks() {
    for (int p = 0; p < 2; p++)
        if (kernel::R32(kPlayerPort[p]) == 0) return kPlayerSticks + uint32_t(p) * 4;
    return kScratchSticks;
}
// the configuration of the player on port 0 (this PC's player's own, as its options set it)
uint32_t LocalConfig() {
    return kernel::R32(kPlayerPort[1]) == 0 && kernel::R32(kPlayerPort[0]) != 0 ? kConfig[1] : kConfig[0];
}

// READY words (ReadyWords / Agree)
enum ReadyWord {
    kWordMode,
    kWordP1,
    kWordP2,
    kWordFrames,
    kWordGameFrames,
    kWordArena,
    kWordRounds,
    kWordRoundTime,
    kWordFatalities,
    kWordBonusGames,
    kWordDifficulty,
    kWordCostumeP1,  // each player's costume (events.h kCostume): both games must have each player's own
    kWordCostumeP2,
    kWordConfig,  // this PC's player's configuration: 17 actions of 3 words
    kWordCount = kWordConfig + kConfigWords * kConfigActions
};
static_assert(kWordCount <= 64, "the core sends at most 64 READY words");

}  // namespace
}  // namespace mkda

namespace mk3d::net::game {

using namespace mkda;

uint32_t NeutralSticks() { return kNeutralSticks; }

// The logical bits the pad update sets for START and BACK (the button map's digital 0x10 and 0x20). They stay out of
// a match in sync: the pause menu would stop the other player's game as well. Online Practice lets START in (the
// pause sub_000CB1B0 takes either player's START, its menu either player's presses: both games pause in the same
// frame and run the menu alike).
uint32_t PauseBits() {
    static const uint32_t bits = [] {
        uint32_t out = 0;
        for (uint32_t i = 0; i < kConfigActions; i++) {
            uint32_t analog = kernel::R32(kButtonMap + i * 8), mask = kernel::R32(kButtonMap + 4 + i * 8);
            if (!analog && (mask == 0x10 || mask == 0x20)) out |= kernel::R32(kLogicalBits + i * 12);
        }
        LOGI("netplay: START and BACK are logical bits %08X, kept out of matches", out);
        return out;
    }();
    return bits;
}

// BACK's logical bits alone (the button map's digital 0x20)
uint32_t BackBits() {
    static const uint32_t bits = [] {
        uint32_t out = 0;
        for (uint32_t i = 0; i < kConfigActions; i++)
            if (!kernel::R32(kButtonMap + i * 8) && kernel::R32(kButtonMap + 4 + i * 8) == 0x20)
                out |= kernel::R32(kLogicalBits + i * 12);
        return out;
    }();
    return bits;
}

void ReadLocal(uint32_t& buttons, uint32_t& sticks, bool start) {
    buttons = kernel::R32(LocalButtons()) & ~(start ? BackBits() : PauseBits());
    sticks = kernel::R32(LocalSticks());
}

bool LocalBack() { return (kernel::R32(LocalButtons()) & BackBits()) != 0; }

// a port is a player here: the pad update keeps the logical buttons per player
void WritePort(int port, uint32_t buttons, uint32_t sticks, uint32_t prev) {
    if (Frozen(port)) {  // nothing of a frozen fighter's controller; the frame it thaws in has its real previous buttons
        buttons = prev = 0;
        sticks = kNeutralSticks;
    }
    uint32_t b = kPlayerBlock + uint32_t(port) * kPlayerStride;
    kernel::W32(b + kPlayerPrevious, prev);
    kernel::W32(b + kPlayerCurrent, buttons);
    kernel::W32(b + kPlayerPressed, (buttons ^ prev) & buttons);
    kernel::W32(kPlayerSticks + uint32_t(port) * 4, sticks);
}

// Deadly Alliance's pad update turns no stick into directions (pads.cpp presses the d-pad from the controller's own
// stick before the game reads it): nothing of the other player's reaches this player's buttons
void RestoreLocalSticks(uint32_t) {}

// both players' blocks and sticks in one range (the four slots' buttons, then their sticks)
uint32_t PortBlock(int, uint32_t& size) {
    size = kPlayerSticks + 0x10 - kPlayerBlock;
    return kPlayerBlock;
}

// a fight setup (sub_0006F680): the fight task's last loading frame, before the round loop and its timers. The
// attract sequence's demo fights (mode 8, both players on recorded input) are no match: two games do not meet there.
void OnMatchSetup(void (*hook)(X86Context& ctx)) {
    static std::vector<void (*)(X86Context&)> hooks;
    if (hooks.empty())
        BeforeFightSetup([](X86Context& ctx) {
            if (GameMode() == kModeFrontEnd) return;
            for (auto h : hooks) h(ctx);
        });
    hooks.push_back(hook);
}

void ReadyWords(std::vector<uint32_t>& out) {
    // MKDA_TEST_ROUND_TIME=<seconds> (tests): this player's own options have that round time, as if set in GAME OPTIONS
    static const char* const test_time = std::getenv("MKDA_TEST_ROUND_TIME");
    if (test_time) kernel::W32(kOptRoundTime, uint32_t(std::atoi(test_time)));
    // MKDA_TEST_BLOOD=<0 to 3> (tests): this player's own options have that fatalities (blood) level, with the copy the
    // fight reads, as if set in GAME OPTIONS; MKDA_TEST_BLOOD_KEEP=1 (tests): the copy stays this player's own, as
    // before 2.0.0
    static const char* const test_blood = std::getenv("MKDA_TEST_BLOOD");
    if (test_blood) {
        kernel::W32(kOptFatalities, uint32_t(std::atoi(test_blood)));
        kernel::W32(kBloodLevel, uint32_t(std::atoi(test_blood)));
    }
    out.assign(kWordCount, 0);
    out[kWordMode] = GameMode();
    out[kWordP1] = kernel::R32(kCharacter[0]);
    out[kWordP2] = kernel::R32(kCharacter[1]);
    out[kWordFrames] = kernel::R32(kFrameCounter);
    out[kWordGameFrames] = kernel::R32(kGameCounter);
    out[kWordArena] = kernel::R32(kArena);
    out[kWordRounds] = kernel::R32(kOptRounds);
    out[kWordRoundTime] = kernel::R32(kOptRoundTime);
    out[kWordFatalities] = kernel::R32(kOptFatalities);
    out[kWordBonusGames] = kernel::R32(kOptBonusGames);
    out[kWordDifficulty] = kernel::R32(kOptDifficulty);
    out[kWordCostumeP1] = kernel::R32(kernel::R32(kCostume[0]));
    out[kWordCostumeP2] = kernel::R32(kernel::R32(kCostume[1]));
    // this player's own configuration: the one this game's fight setup gives their side (FightConfig), as they would
    // play with it here alone. Up to 2.0.15 it was the configuration word block of the player on port 0 as it stood
    // (MKDA_TEST_BUTTONS_KEEP=1).
    TestButtons();
    const int side = mk3d::net::LocalSide();
    if (side == 0 || side == 1) {
        if (!g_keep_own_buttons) {
            FightConfig(side, &out[kWordConfig]);
            return;
        }
    }
    uint32_t config = LocalConfig();
    for (uint32_t i = 0; i < kConfigAll; i++) out[kWordConfig + i] = kernel::R32(config + i * 4);
}

std::string Describe() {
    char buf[96];
    std::snprintf(buf, sizeof buf, "mode %u, %u vs %u, arena %u", GameMode(), kernel::R32(kCharacter[0]),
                  kernel::R32(kCharacter[1]), kernel::R32(kArena));
    return buf;
}

// The frame counters a match starts from are kCounterLead past the larger of the two players' own, so that no game's
// counters go back at the meeting point, a spectator's included. The engine marks work done in a frame with the frame
// counter and skips it while the mark is the counter (an animation's update, sub_000D3C10 and sub_000D0C80 at +0x24,
// and about a hundred places more): a game whose counters went back meets this frame's marks again a frame or more
// later and skips that frame's work. A player's own counters are one of the two, a spectator's are not (its game takes
// the two players' words, netplay.cpp WatchMeet), and in King of the Hill the last match's loser watches the next one
// with counters within a frame of the king's (their games left that match together): one frame ahead of both players
// was enough for its fighters' animations to miss frame 0's update and stay a frame behind theirs from frame 5 on,
// "DESYNC at frame 30" (every such watch in the tests, and only those). 4096 keeps the counters' phase in any power of
// two up to 4096 as it was. Games before this one start from the larger counters alone: a match's two games and its
// spectators must agree in the same way.
constexpr uint32_t kCounterLead = 4096;

// Both games reach the meeting point after their own time in the menus: the main loop's frame counters differ (the
// engine's timers count on them), so both take the larger values and kCounterLead more. The match's options are the
// left player's (the round time is set inside the fight setup, after this; the difficulty goes into the match record
// sub_0001B700 keeps), and each player's button configuration is the one their own game gives them, so each plays with
// their own buttons on both games (kept: the fight setup's own load goes over it, sub_0004F190 below puts it back).
// The arena loaded already: both games got it from the launcher's seed (linkgame.cpp), here
// it is only checked.
void Agree(X86Context&, int side, const std::vector<uint32_t>& mine, const std::vector<uint32_t>& theirs_in, FILE* log) {
    std::vector<uint32_t> theirs = theirs_in;
    theirs.resize(kWordCount, 0);
    if (theirs[kWordMode] != mine[kWordMode] || theirs[kWordP1] != mine[kWordP1] || theirs[kWordP2] != mine[kWordP2])
        LOGE("netplay: match setups differ: theirs mode %u %u vs %u, ours mode %u %u vs %u", theirs[kWordMode],
             theirs[kWordP1], theirs[kWordP2], mine[kWordMode], mine[kWordP1], mine[kWordP2]);
    if (theirs[kWordArena] != mine[kWordArena])
        LOGE("netplay: the arenas differ (theirs %u, ours %u): the fight's arena loaded already, the games will part",
             theirs[kWordArena], mine[kWordArena]);
    if (theirs[kWordCostumeP1] != mine[kWordCostumeP1] || theirs[kWordCostumeP2] != mine[kWordCostumeP2])
        LOGE("netplay: the costumes differ (theirs %u and %u, ours %u and %u): the fighters loaded already",
             theirs[kWordCostumeP1], theirs[kWordCostumeP2], mine[kWordCostumeP1], mine[kWordCostumeP2]);
    else
        LOGR("netplay: arena %u, costumes %u and %u", mine[kWordArena], mine[kWordCostumeP1], mine[kWordCostumeP2]);
    const uint32_t frames = std::max(mine[kWordFrames], theirs[kWordFrames]) + kCounterLead;
    // Both counters start a match at the same number, as in a game fresh from power-on that was never paused. The
    // special button's wait (the BLACK command, sub_000EA4B0) is set on the unpaused counter and checked against the
    // other, so every frame a game was ever paused takes a frame off that wait, for good (the game's own, on the
    // Xbox too). Up to 1.0.22 a match's game was a fresh one and the counters met equal; since the player's one game
    // goes from its practice into the match (2.0.0), a pause in practice (its pause menu, PRACTICE OPTIONS) came
    // along: the owner's hands-on matches started 248 to 868 frames apart, the wait gone for both fighters. The
    // always counter is the larger of the two in any game, so neither goes back. MKDA_TEST_COUNTERS_APART=1 (tests):
    // each counter the larger of its own two, as before.
    const uint32_t game_frames = std::getenv("MKDA_TEST_COUNTERS_APART")
                                     ? std::max(mine[kWordGameFrames], theirs[kWordGameFrames]) + kCounterLead
                                     : frames;
    LOGI("netplay: frame counters %u and %u (ours were %u and %u)", frames, game_frames, mine[kWordFrames],
         mine[kWordGameFrames]);
    // only a spectator's game more than kCounterLead ahead of both players' still goes back: said, as a desync it brings
    // shows later, at the frame its marks come round again
    const uint32_t now = kernel::R32(kFrameCounter), now_game = kernel::R32(kGameCounter);
    if (now > frames || now_game > game_frames)
        LOGR("netplay: this game's frame counters go back from %u and %u to the match's %u and %u", now, now_game,
             frames, game_frames);
    kernel::W32(kFrameCounter, frames);
    kernel::W32(kGameCounter, game_frames);
    const std::vector<uint32_t>& left = side == 0 ? mine : theirs;
    const struct {
        uint32_t va;
        ReadyWord word;
        const char* name;
    } options[] = {{kOptRounds, kWordRounds, "rounds"},
                   {kOptRoundTime, kWordRoundTime, "round time"},
                   {kOptFatalities, kWordFatalities, "fatalities"},
                   {kOptBonusGames, kWordBonusGames, "bonus games"},
                   {kOptDifficulty, kWordDifficulty, "difficulty"}};
    for (const auto& o : options) {
        // every online fight has rounds of kOnlineRoundTime seconds, whatever either player's options say; Online
        // Practice keeps its own (no time limit, linkgame.cpp)
        const uint32_t value = o.va == kOptRoundTime && !mk3d::sparring::On() ? kOnlineRoundTime : left[o.word];
        if (kernel::R32(o.va) != value) {
            LOGI("netplay: %s %u (ours was %u)", o.name, value, kernel::R32(o.va));
            if (log) std::fprintf(log, "# %s %u (ours was %u)\n", o.name, value, kernel::R32(o.va));
        }
        kernel::W32(o.va, value);
    }
    // the copy of the fatalities option the fight reads (events.h kBloodLevel): each game kept its own player's, and
    // two players with different options then saw Quan Chi's skull move its victim in one game only (the victim's
    // place 0.05 to 0.13 apart from the frame after the hit: "DESYNC", fighter piece +0xA00)
    if (kernel::R32(kBloodLevel) != kernel::R32(kOptFatalities)) {
        LOGR("netplay: blood level %u (ours was %u)", kernel::R32(kOptFatalities), kernel::R32(kBloodLevel));
        if (log) std::fprintf(log, "# blood level %u (ours was %u)\n", kernel::R32(kOptFatalities), kernel::R32(kBloodLevel));
    }
    if (!std::getenv("MKDA_TEST_BLOOD_KEEP")) kernel::W32(kBloodLevel, kernel::R32(kOptFatalities));
    for (int player = 0; player < 2; player++) {
        const std::vector<uint32_t>& own = player == side ? mine : theirs;
        for (uint32_t i = 0; i < kConfigAll; i++) {
            g_agreed_config[player][i] = own[kWordConfig + i];
            kernel::W32(kConfig[player] + i * 4, own[kWordConfig + i]);
        }
    }
    g_have_agreed_config = true;
}

// the engine's random generator (a Mersenne Twister variant) drew differently in the two games' menus: both seed it
// again; its draws from here on come from the per-site streams (rng.h). The C runtime's rand (never seeded, so its
// state is how often this game called it) starts from the seed too.
void Reseed(X86Context& ctx, uint32_t seed) {
    kernel::CallGuest(ctx, kSeedRandom, {seed});
    kernel::W32(kRandomWrapped, 0);
    if (uint32_t ptd = kernel::CallGuest(ctx, kGetPtd, {})) kernel::W32(ptd + kRandState, seed);
    rng::BeginFrame(seed, 0xFFFFFFFFu);  // the setup's own draws
}

void MatchBegins() { g_match_mode = GameMode(); }

// the match in sync is over, as the top of this frame shows: the game left its mode, or it is in the front end again
// (a versus match returns to its select screen), or a round nobody touched sent it to the attract sequence
bool MatchOver() {
    return GameMode() != g_match_mode || InFrontEnd() || kernel::R32(kMainTask) == kAttractTask;
}

// the fighters' health, round wins and characters, the game mode, the round and its time, both fighter objects, the
// match's draw state
uint32_t StateHash() {
    uint32_t h = 2166136261u;
    for (int p = 0; p < 2; p++) {
        h = Fnv(h, kernel::R32(kHealth[p]));
        h = Fnv(h, kernel::R32(kRoundWins[p]));
        h = Fnv(h, kernel::R32(kCharacter[p]));
        h = Fnv(h, FighterHash(p));
    }
    h = Fnv(h, GameMode());
    h = Fnv(h, kernel::R32(kRound));
    h = Fnv(h, kernel::R32(kRoundTime));
    h = Fnv(h, kernel::R32(kMatchWinner));
    h = Fnv(h, draws::State());
    return h;
}

void Settle(Settled& s) {
    s.v[kSettledWins1] = kernel::R32(kRoundWins[0]);
    s.v[kSettledWins2] = kernel::R32(kRoundWins[1]);
    s.v[kSettledMode] = GameMode();
    s.v[kSettledWinner] = kernel::R32(kMatchWinner);
    s.v[kSettledTask] = kernel::R32(kMainTask);
    s.v[kSettledDraws] = draws::State();
}

uint32_t StateSwitches() { return mkda::StateSwitches(); }

bool LoaderSettle(X86Context& ctx, std::chrono::milliseconds timeout) { return aio::Settle(ctx, timeout); }

void RngFrame(uint32_t seed, uint32_t frame) { rng::BeginFrame(seed, frame); }
void RngEnd() { rng::End(); }

void LogState(FILE* f) {
    uint32_t index = kernel::R32(kRandomIndex);
    std::fprintf(f, "health %g %g counters %u %u fighters %08X %08X mt %u %08X wins %u %u round %u time %u task %08X over %u",
                 GuestFloat(kHealth[0]), GuestFloat(kHealth[1]), kernel::R32(kFrameCounter), kernel::R32(kGameCounter),
                 FighterHash(0), FighterHash(1), index, kernel::R32(kRandomTable + (index % 624) * 4),
                 kernel::R32(kRoundWins[0]), kernel::R32(kRoundWins[1]), kernel::R32(kRound), kernel::R32(kRoundTime),
                 kernel::R32(kMainTask), kernel::R32(kMatchOver));
    std::fprintf(f, " states %X %X draws %X", FighterState(0), FighterState(1), draws::State());
}

// the two fighter objects, the fight's globals (health, wins, round, timer: 0x42C700..0x42C800) and the players'
// select and fight state (0x2EA530..0x2EA560)
void CheckBlocks(std::vector<std::pair<uint32_t, uint32_t>>& out) {
    out.push_back({kernel::R32(kFighter[0]), kFighterBytes});
    out.push_back({kernel::R32(kFighter[1]), kFighterBytes});
    out.push_back({0x42C700, 0x100});
    out.push_back({0x2EA530, 0x30});
    // each fighter's control object (+0x28; its place at +0x84): no fighter word holds the place until the next
    // frame's body point (+0xA28), so a report with these names a place that parted a frame before the fighters did
    for (int p = 0; p < 2; p++) {
        const uint32_t f = kernel::R32(kFighter[p]);
        out.push_back({f && mem::IsCommitted(f + 0x2B) ? kernel::R32(f + 0x28) : 0, 0x200});
    }
}

// the .data section with its zero filled tail (0x24AFA0..0x431C90)
void DataRange(uint32_t& lo, uint32_t& hi) {
    lo = 0x24A000;
    hi = 0x432000;
}

void SideBlocks(std::vector<std::pair<uint32_t, uint32_t>>&) {}  // no side modes

// each fighter's character, the move script it runs (+0x9F0 the script's name), the command it is at in it (+0x9F8,
// from the name) and its state (+0x194): "P1 12 quanchi_zap+1A0 state 1200, P2 20 drunken_2+688 state 0601"
void DescribeFighters(char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    for (int p = 0; p < 2 && at + 1 < n; p++) {
        const uint32_t f = kernel::R32(kFighter[p]);
        int w;
        if (!f || !mem::IsCommitted(f) || !mem::IsCommitted(f + kFighterBytes - 1)) {
            w = std::snprintf(out + at, n - at, "%sP%d none", p ? ", " : "", p + 1);
        } else {
            const uint32_t script = kernel::R32(f + 0x9F0), next = kernel::R32(f + 0x9F8);
            char name[25] = "?";
            if (script && mem::IsCommitted(script) && mem::IsCommitted(script + 24)) {
                const char* s = static_cast<const char*>(kernel::HostPtr(script));
                size_t i = 0;
                while (i < 24 && s[i] >= 0x20 && s[i] <= 0x7E) {
                    name[i] = s[i];
                    i++;
                }
                name[i ? i : 1] = 0;
            }
            w = std::snprintf(out + at, n - at, "%sP%d %u %s+%X state %04X", p ? ", " : "", p + 1,
                              kernel::R32(f + 0x144), name, next - script, kernel::R32(f + 0x194));
        }
        if (w < 0) break;
        at = std::min(n - 1, at + size_t(w));
    }
}

}  // namespace mk3d::net::game

// The C runtime's rand (no srand is linked). In a match in sync a draw is keyed by the agreed seed, the frame, the
// call site and its count in the frame, as the engine's generator is (rng.cpp): an arena's ambient props draw 105 at a
// time as they start, which one game does before the two meet and the other a few frames into the match, and drawn
// from the one stream they moved every later draw ("DESYNC at frame 90" on the rand hash, arenas 4 and 14). Such
// draws no longer depend on what was drawn before, so they are not counted for the checks; outside a match the
// runtime's own rand, counted.
X86_FUNC(sub_001C60C4) {
    uint32_t v;
    if (mkda::rng::CrtDraw(kernel::R32(ctx.esp), v)) {
        ctx.eax = v & 0x7FFF;  // rand's range
        ctx.esp += 4;          // ret
        return;
    }
    __imp__sub_001C60C4(ctx, base);
    mk3d::net::CountRand(ctx.eax);
}

// The fight's button configurations (sub_0004F190, the last call of the fight setup sub_0006F680; the pause menu's
// exits too). It loads both players' from this PC's own profiles and controller options, over what the match agreed
// at its meeting point a moment before: up to 2.0.15 each game then fought with its own PC's configurations for both
// fighters, and a player who had moved a button in CONTROLLER options (the style change on WHITE) changed style in
// their own game only (DESYNC: fighter +0x8A0, its style, apart; 2026-12-08, six matches of one player). In a match
// the agreed configurations go back at once, so both games read each player's own buttons alike.
X86_EXTERN_FUNC(__imp__sub_0004F190);
X86_FUNC(sub_0004F190) {
    __imp__sub_0004F190(ctx, base);
    using mk3d::net::Status;
    const Status st = mk3d::net::GetStatus();
    if (!mkda::g_have_agreed_config || mkda::g_keep_own_buttons ||
        (st != Status::Barrier && st != Status::Lockstep && st != Status::Rollback))
        return;
    int differed = 0;
    for (int p = 0; p < 2; p++)
        for (uint32_t i = 0; i < mkda::kConfigAll; i++) {
            const uint32_t va = mkda::kConfig[p] + i * 4;
            if (kernel::R32(va) != mkda::g_agreed_config[p][i]) {
                differed |= 1 << p;
                kernel::W32(va, mkda::g_agreed_config[p][i]);
            }
        }
    if (differed)
        LOGR("netplay: the fight loaded this PC's own button configurations (screen %u); the match's put back (P1 %s, "
             "P2 %s)",
             kernel::R32(mkda::kScreenState), differed & 1 ? "differed" : "same", differed & 2 ? "differed" : "same");
}
