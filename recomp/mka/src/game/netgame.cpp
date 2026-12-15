// Armageddon's side of the shared netplay core (recomp/common/src/mk3d/netgame.h): where its controllers, counters
// and match state are (research/mka/notes.md, engine map for netplay).
#include "mk3d/netgame.h"

#include <algorithm>
#include <cstdio>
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
#include "mk3d/game.h"
#include "mk3d/netplay.h"

X86_EXTERN_FUNC(__imp__sub_0007B650);
X86_EXTERN_FUNC(__imp__sub_0009C230);

namespace mka {
namespace {

constexpr uint32_t kNeutralSticks = 0x807F807F;  // both sticks centred, as the pad update packs them
constexpr uint32_t kRoundWins[2] = {kP1RoundWins, kP2RoundWins};
constexpr uint32_t kSeedRandom = 0x1D6070;       // the engine's random generator: seed (main calls it once at boot)
constexpr uint32_t kRandomIndex = 0x5BB0C8, kRandomState = 0x5BA708;
constexpr uint32_t kRandomDrawn = 0x5BB0CC;      // draws since its last regeneration; the seed leaves it as it was
constexpr uint32_t kFighterBytes = 0xC80;        // a fighter object reaches +0xC80 at least (its size is not known)
constexpr uint32_t kRaceBytes = 0x107C;          // the Motor Kombat race object [0x5B8334]
constexpr uint32_t kKartBytes = 0x4E8;           // a kart: the task data sub_000C2C30 makes for it
constexpr uint32_t kKartSlots = 8;
constexpr uint32_t kNextComputerKart = 0x5B8344, kKartsOnTheList = 10;
constexpr uint32_t kArenaCycle = 0x831A64;       // the next arena's place on the list (events.h, linkgame.cpp)
constexpr uint32_t kPhysicalButtons = 0x59C828;  // the pad update's 16 inputs: analog flag, digital mask or index
constexpr uint32_t kStateBlock = 0x830900, kStateBlockBytes = 0x1400;  // records, port blocks, fight state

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

bool Pointer(uint32_t v) { return (v >= 0x10000 && v < 0x4000000) || v >= 0x80000000u; }

// a block of guest memory, pointers left out (the two games' heaps may lie differently); nothing when it is not there
uint32_t HashBlock(uint32_t h, uint32_t va, uint32_t size) {
    if (!va || !mem::IsCommitted(va) || !mem::IsCommitted(va + size - 1)) return h;
    for (uint32_t o = 0; o + 4 <= size; o += 4) {
        uint32_t v = kernel::R32(va + o);
        if (Pointer(v)) continue;
        h = (h ^ v) * 16777619u;
    }
    return h;
}

// a fighter object's values (player record + 0x30), pointers left out
uint32_t FighterHash(uint32_t record) {
    uint32_t obj = kernel::R32(record + kRecordFighter);
    return obj ? HashBlock(2166136261u, obj, kFighterBytes) : 0;
}

uint32_t Race() { return GameMode() == kModeKart ? kernel::R32(kRace) : 0; }

// a handle the engine keeps as (object, the object's serial at +4): the object while it is alive, else 0
uint32_t Handle(uint32_t at) {
    uint32_t obj = kernel::R32(at);
    return obj && mem::IsCommitted(obj) && kernel::R32(obj + 4) == kernel::R32(at + 4) ? obj : 0;
}

// the kart in a slot of the race (handles at race + 0x24C + slot * 8; the players' slots first), 0 if none
uint32_t Kart(uint32_t race, uint32_t slot) { return race ? Handle(race + kKarts + slot * 8) : 0; }

// A kart's words that are the screen's, which differs between two players of one race, not the race's: +0x154 how far
// a marker on the HUD has faded (a byte, sub_000F48B0: it fades where it overlaps what is on this PC's screen) and
// +0x174 half this PC's viewport (320 or 360).
constexpr uint32_t kKartScreenWords[] = {0x154, 0x174};

uint32_t KartHash(uint32_t race, uint32_t slot) {
    uint32_t kart = Kart(race, slot);
    if (!kart) return 0;
    uint32_t h = 2166136261u, from = 0;
    for (uint32_t word : kKartScreenWords) {
        h = HashBlock(h, kart + from, word - from);
        from = word + 4;
    }
    return HashBlock(h, kart + from, kKartBytes - from);
}

// the race object and its karts
uint32_t RaceHash() {
    uint32_t race = Race();
    if (!race) return 0;
    uint32_t h = HashBlock(2166136261u, race, kRaceBytes);
    for (uint32_t slot = 0; slot < kKartSlots; slot++) h = Fnv(h, KartHash(race, slot));
    return h;
}

// Motor Kombat: a player's place (1..8) in the finish order the results wrote (race + 0x29C: kart slots, -1 empty; a
// kart's +0x20 is its slot = player number - 1), 0 while there is none
uint32_t KartPlace(uint32_t race, uint32_t player) {
    if (!race || !(kernel::R32(race) & 0x20000)) return 0;
    for (uint32_t place = 0; place < 8; place++) {
        int32_t slot = int32_t(kernel::R32(race + kKartOrder + place * 4));
        if (slot < 0 || slot >= 8) continue;
        uint32_t kart = Handle(race + kKarts + uint32_t(slot) * 8);
        if (kart && kernel::R32(kart + 0x20) == player) return place + 1;
    }
    return 0;
}

// whether a game mode belongs to the match that started in another
bool SameMatch(uint32_t start, uint32_t now) { return now == start; }

// READY words (ReadyWords / Agree)
enum ReadyWord {
    kWordMode, kWordP1, kWordP2, kWordFrames, kWordGameFrames, kWordArena, kWordKarts,
    kWordOptions = kWordKarts + 4,  // the options a launcher match sets (linkgame.cpp): round time, blood, death traps
    kWordCostumes = kWordOptions + 3,  // each player's costume bits (record + 0x14): both games must have each's own
    kWordCount = kWordCostumes + 2
};
constexpr uint32_t kOptions[3] = {0x723BC4, 0x723BC8, 0x723BCC};

// with netplay set up from the environment (tests on one PC), both games start the arena list at its first entry:
// the boot draws the place from the generator, which main seeds from the time stamp counter (a launcher match sets it
// from the match's seed, linkgame.cpp)
void FirstFrame(uint64_t frame) {
    if (frame != 1 || !mk3d::Env("NET_PEER")) return;
    kernel::W32(kArenaCycle, 0);
    LOGI("netplay: the arena list starts at its first entry (netplay from the environment)");
}

const bool g_registered = [] {
    OnFrameStart(&FirstFrame);
    return true;
}();

}  // namespace

uint32_t PauseBits() {
    static const uint32_t bits = [] {
        uint32_t out = 0;
        for (uint32_t i = 0; i < 16; i++) {
            uint32_t analog = kernel::R32(kPhysicalButtons + i * 8), mask = kernel::R32(kPhysicalButtons + 4 + i * 8);
            if (!analog && (mask == 0x10 || mask == 0x20)) out |= kernel::R32(kDefaultButtons + i * 12);
        }
        LOGI("netplay: START and BACK are logical bits %08X, kept out of matches", out);
        return out;
    }();
    return bits;
}

}  // namespace mka

namespace mk3d::net::game {

using namespace mka;

uint32_t NeutralSticks() { return kNeutralSticks; }

// BACK's logical bits alone (the physical map's digital 0x20)
uint32_t BackBits() {
    static const uint32_t bits = [] {
        uint32_t out = 0;
        for (uint32_t i = 0; i < 16; i++)
            if (!kernel::R32(kPhysicalButtons + i * 8) && kernel::R32(kPhysicalButtons + 4 + i * 8) == 0x20)
                out |= kernel::R32(kDefaultButtons + i * 12);
        return out;
    }();
    return bits;
}

// Online Practice (`start`) lets START in: both games pause in the same frame and run the pause menu alike (it takes
// only the presses of the player who paused)
void ReadLocal(uint32_t& buttons, uint32_t& sticks, bool start) {
    // the physical controller of this PC is port 0
    buttons = kernel::R32(kPortBlock + kPortCurrent) & ~(start ? BackBits() : PauseBits());
    sticks = kernel::R32(kPortBlock + kPortSticks);
}

bool LocalBack() { return (kernel::R32(kPortBlock + kPortCurrent) & BackBits()) != 0; }

void WritePort(int port, uint32_t buttons, uint32_t sticks, uint32_t prev) {
    uint32_t b = kPortBlock + uint32_t(port) * kPortStride;
    kernel::W32(b + kPortFlags, kernel::R32(b + kPortFlags) | 2);
    kernel::W32(b + kPortPrevious, prev);
    kernel::W32(b + kPortCurrent, buttons);
    kernel::W32(b + kPortPressed, (buttons ^ prev) & buttons);
    kernel::W32(b + kPortSticks, sticks);
}

// the pad update's sub_0007B9F0 ORs the left stick's directions into the current buttons from the block's sticks,
// which the pad update only reads afresh after it
void RestoreLocalSticks(uint32_t sticks) { kernel::W32(kPortBlock + kPortSticks, sticks); }

uint32_t PortBlock(int port, uint32_t& size) {
    size = kPortStride;
    return kPortBlock + uint32_t(port) * kPortStride;
}

// a fight setup (sub_000983A0) or the start of a Motor Kombat race load (events.cpp, kRaceLoadMode)
void OnMatchSetup(void (*hook)(X86Context& ctx)) { BeforeFightSetup(hook); }

void ReadyWords(std::vector<uint32_t>& out) {
    out.assign(kWordCount, 0);
    out[kWordMode] = GameMode();
    out[kWordP1] = kernel::R32(kP1Character);
    out[kWordP2] = kernel::R32(kP2Character);
    out[kWordFrames] = kernel::R32(kFrameCounter);
    out[kWordGameFrames] = kernel::R32(kGameCounter);
    out[kWordArena] = kernel::R32(GameMode() == kModeKart ? kTrackChoice : kArena);
    for (uint32_t i = 0; i < 4; i++) out[kWordKarts + i] = kernel::R32(kKartChoice + i * 0xC);
    for (uint32_t i = 0; i < 3; i++) out[kWordOptions + i] = kernel::R32(kOptions[i]);
    out[kWordCostumes] = kernel::R32(kP1Record + kRecordCostume);
    out[kWordCostumes + 1] = kernel::R32(kP2Record + kRecordCostume);
}

std::string Describe() {
    char buf[96];
    if (GameMode() == kModeKart)
        std::snprintf(buf, sizeof buf, "mode %u, karts %u vs %u, track %u", GameMode(), kernel::R32(kKartChoice),
                      kernel::R32(kKartChoice + 0xC), kernel::R32(kTrackChoice));
    else
        std::snprintf(buf, sizeof buf, "mode %u, %u vs %u, arena %u", GameMode(), kernel::R32(kP1Character),
                      kernel::R32(kP2Character), kernel::R32(kArena));
    return buf;
}

// A match's frame counters start kCounterLead past the larger of the two players' own, so that no game's counters go
// back at the meeting point, a spectator's included (its game agrees from the two players' words alone, netplay.cpp
// WatchMeet). The engine marks work done in a frame with the frame counter: sub_00081070 waits a frame while
// [0x5BD928] +0x2C is the counter, sub_001A51F0 counts its calls in a frame by +0x2C, and 24 places compare with it. A
// game whose counters went back meets this frame's marks again a frame or more later and does that frame's work wrong.
// In Deadly Alliance a King of the Hill spectator one frame ahead of both players went out of step at frame 30 (the
// last match's loser, whose game left that match together with the king's); this game agrees the same way. 4096 keeps
// the counters' phase in any power of two up to 4096 as it was. Games before this one start from the larger counters
// alone: a match's two games and its spectators must agree in the same way.
constexpr uint32_t kCounterLead = 4096;

// Both games reach the meeting point after their own time in the menus: the main loop's frame counters differ (the
// engine's timers count on them: the round timer starts from 0x709E6C), so both take the larger values and
// kCounterLead more. A fight's
// arena and picks loaded already, a race's track and karts are chosen (it loads after this point): they must have
// been the same (the launcher's seed picks the arena or the track, linkgame.cpp).
// Every port's button table is the default one from here on (sub_0007B650 below), so a logical bit means the same
// in both games.
void Agree(X86Context&, int, const std::vector<uint32_t>& mine, const std::vector<uint32_t>& theirs_in, FILE* log) {
    std::vector<uint32_t> theirs = theirs_in;
    theirs.resize(kWordCount, 0);
    if (theirs[kWordMode] != mine[kWordMode] || theirs[kWordP1] != mine[kWordP1] || theirs[kWordP2] != mine[kWordP2])
        LOGE("netplay: match setups differ: theirs mode %u %u vs %u, ours mode %u %u vs %u", theirs[kWordMode],
             theirs[kWordP1], theirs[kWordP2], mine[kWordMode], mine[kWordP1], mine[kWordP2]);
    const uint32_t frames = std::max(mine[kWordFrames], theirs[kWordFrames]) + kCounterLead;
    const uint32_t game_frames = std::max(mine[kWordGameFrames], theirs[kWordGameFrames]) + kCounterLead;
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
    if (mine[kWordMode] != kModeKart) {
        LOGR("netplay: round time %u s, blood %u, death traps %s", mine[kWordOptions], mine[kWordOptions + 1],
             mine[kWordOptions + 2] ? "on" : "off");
        if (theirs[kWordArena] != mine[kWordArena])
            LOGE("netplay: the arenas differ (theirs %u, ours %u): the fight's arena loaded already, the games will "
                 "part", theirs[kWordArena], mine[kWordArena]);
        if (theirs[kWordCostumes] != mine[kWordCostumes] || theirs[kWordCostumes + 1] != mine[kWordCostumes + 1])
            LOGE("netplay: the costumes differ (theirs %X and %X, ours %X and %X): the fighters loaded already",
                 theirs[kWordCostumes], theirs[kWordCostumes + 1], mine[kWordCostumes], mine[kWordCostumes + 1]);
        else
            LOGR("netplay: arena %u, costume bits %X and %X", mine[kWordArena], mine[kWordCostumes],
                 mine[kWordCostumes + 1]);
        for (uint32_t i = 0; i < 3; i++)
            if (theirs[kWordOptions + i] != mine[kWordOptions + i])
                LOGE("netplay: the games' options differ (round time, blood, death traps: theirs %u %u %u)",
                     theirs[kWordOptions], theirs[kWordOptions + 1], theirs[kWordOptions + 2]);
    }
    if (theirs[kWordArena] != mine[kWordArena]) {
        LOGE("netplay: the arenas or tracks differ (theirs %u, ours %u): the games will part", theirs[kWordArena],
             mine[kWordArena]);
        if (log) std::fprintf(log, "# arenas differ: theirs %u, ours %u\n", theirs[kWordArena], mine[kWordArena]);
    }
    if (mine[kWordMode] == kModeKart)
        for (uint32_t i = 0; i < 4; i++)
            if (theirs[kWordKarts + i] != mine[kWordKarts + i])
                LOGE("netplay: player %u's kart differs (theirs %u, ours %u)", i + 1, theirs[kWordKarts + i],
                     mine[kWordKarts + i]);
    for (uint32_t port = 0; port < 4; port++)
        if (kernel::R32(kPortBlock + port * kPortStride + kPortButtonMap))
            kernel::W32(kPortBlock + port * kPortStride + kPortButtonMap, kDefaultButtons);
    // The engine's input event rings, 30 events of 5 words each, as in Deception: P1's and P2's button presses
    // (0x8306A0 and 0x830440, writer's place 0x54E5F0 / 0x54E5F4, reader's 0x54E600 / 0x54E604) and their directions
    // (0x8301E0 and 0x82FF80, writer's place 0x54E5F8 / 0x54E5FC). Some of the fighters' states ask for a button
    // press, and sub_001CDFC0 / sub_001CE1B0, as one is taken, drop the events after it but the few sub_001CE190 keeps
    // and move the newest up behind those; when the unread events run past the ring's end they move no event up (the
    // writer's place goes past the reader's and the older events stay, the place past 29 when the reader's is near the
    // end). A game whose rings lie at other places, from its own menus and practice, then finds another press next, or
    // none, and the two games part mid-string. Both games start the match with the rings as the game boots: every
    // place -1, every event cleared, and the last press taken (0x734FC4..0x734FD0, written by the takes) 0.
    struct Ring {
        uint32_t events, writer, reader;  // a direction ring has no reader's place (0)
    };
    constexpr Ring kRings[4] = {{0x8306A0, 0x54E5F0, 0x54E600}, {0x830440, 0x54E5F4, 0x54E604},
                                {0x8301E0, 0x54E5F8, 0}, {0x82FF80, 0x54E5FC, 0}};
    constexpr uint32_t kRingEvents = 30, kEventBytes = 0x14;
    uint32_t unread[2], places[2];
    for (int i = 0; i < 2; i++) {  // the press rings
        const uint32_t w = kernel::R32(kRings[i].writer), r = kernel::R32(kRings[i].reader);
        unread[i] = w < kRingEvents && r < kRingEvents ? (w + kRingEvents - r) % kRingEvents : 0;
        places[i] = w;
    }
    for (const Ring& ring : kRings) {
        kernel::W32(ring.writer, 0xFFFFFFFFu);
        if (ring.reader) kernel::W32(ring.reader, 0xFFFFFFFFu);
        for (uint32_t o = 0; o < kRingEvents * kEventBytes; o += 4) kernel::W32(ring.events + o, 0);
    }
    for (uint32_t va = 0x734FC4; va <= 0x734FD0; va += 4) kernel::W32(va, 0);
    LOGR("netplay: input events unread before the match: %u and %u, P1's and P2's press rings at %d and %d (now empty "
         "as at boot)", unread[0], unread[1], int(places[0]), int(places[1]));
}

// the engine's random generator drew differently in the two games' menus (and main seeds it from the time stamp
// counter): both seed it again; its draws from here on come from the per-site streams (rng.h)
void Reseed(X86Context& ctx, uint32_t seed) {
    kernel::CallGuest(ctx, kSeedRandom, {seed});
    kernel::W32(kRandomDrawn, 0);
    // the next kart a computer racer takes (sub_00105040) goes on from the last race and nothing resets it, so a game
    // that has raced before would field other computer racers than a fresh one: the match's seed picks the place
    if (GameMode() == kModeKart) kernel::W32(kNextComputerKart, seed % kKartsOnTheList);
    rng::BeginFrame(seed, 0xFFFFFFFFu);  // the setup's own draws
}

void MatchBegins() { g_match_mode = GameMode(); }

// the match in sync is over, as the top of this frame shows: it left its mode (Motor Kombat's results set the front
// end mode), or the game is in the front end again (a versus match returns to its select screen). The next round of a
// fight stays in sync.
bool MatchOver() { return !SameMatch(g_match_mode, GameMode()) || InFrontEnd(); }

// the fighters' health, round wins and characters, the game mode, both fighter objects, a race and its karts, the
// match's draw state
uint32_t StateHash() {
    uint32_t h = 2166136261u;
    h = Fnv(h, kernel::R32(kP1Health));
    h = Fnv(h, kernel::R32(kP2Health));
    h = Fnv(h, kernel::R32(kRoundWins[0]));
    h = Fnv(h, kernel::R32(kRoundWins[1]));
    h = Fnv(h, kernel::R32(kP1Character));
    h = Fnv(h, kernel::R32(kP2Character));
    h = Fnv(h, GameMode());
    h = Fnv(h, FighterHash(kP1Record));
    h = Fnv(h, FighterHash(kP2Record));
    h = Fnv(h, RaceHash());
    h = Fnv(h, mka::draws::State());
    return h;
}

void Settle(Settled& s) {
    s.v[kSettledWins1] = kernel::R32(kRoundWins[0]);
    s.v[kSettledWins2] = kernel::R32(kRoundWins[1]);
    s.v[kSettledMode] = GameMode();
    s.v[kSettledMatchWinner] = kernel::R32(kMatchWinner);
    uint32_t race = Race();
    s.v[kSettledRaceOver] = race && (kernel::R32(race) & 0x20000) ? 1 : 0;
    s.v[kSettledKartPlace1] = KartPlace(race, 0);
    s.v[kSettledKartPlace2] = KartPlace(race, 1);
    s.v[kSettledDraws] = mka::draws::State();
}

uint32_t StateSwitches() { return mka::StateSwitches(); }

bool LoaderSettle(X86Context& ctx, std::chrono::milliseconds timeout) { return aio::Settle(ctx, timeout); }

void RngFrame(uint32_t seed, uint32_t frame) { rng::BeginFrame(seed, frame); }
void RngEnd() { rng::End(); }

void LogState(FILE* f) {
    uint32_t index = kernel::R32(kRandomIndex);
    std::fprintf(f,
                 "health %g %g counters %u %u fighters %08X %08X mt %u %08X wins %u %u task %08X race %08X %u %u "
                 "draws %X",
                 GuestFloat(kP1Health), GuestFloat(kP2Health), kernel::R32(kFrameCounter), kernel::R32(kGameCounter),
                 FighterHash(kP1Record), FighterHash(kP2Record), index, kernel::R32(kRandomState + (index % 624) * 4),
                 kernel::R32(kRoundWins[0]), kernel::R32(kRoundWins[1]), kernel::R32(kMainTask), RaceHash(),
                 KartPlace(Race(), 0), KartPlace(Race(), 1), mka::draws::State());
    if (uint32_t race = Race()) {
        std::fprintf(f, " karts");
        for (uint32_t slot = 0; slot < kKartSlots; slot++) std::fprintf(f, " %08X", KartHash(race, slot));
    }
}

// the two fighter objects, the fight state block and a race with its karts
void CheckBlocks(std::vector<std::pair<uint32_t, uint32_t>>& out) {
    out.push_back({kernel::R32(kP1Record + kRecordFighter), kFighterBytes});
    out.push_back({kernel::R32(kP2Record + kRecordFighter), kFighterBytes});
    out.push_back({kStateBlock, kStateBlockBytes});
    if (uint32_t race = Race()) {
        out.push_back({race, kRaceBytes});
        for (uint32_t slot = 0; slot < kKartSlots; slot++) out.push_back({Kart(race, slot), kKartBytes});
    }
}

// the .data section and its bss (0x547880..0x945104)
void DataRange(uint32_t& lo, uint32_t& hi) {
    lo = 0x547000;
    hi = 0x946000;
}

void SideBlocks(std::vector<std::pair<uint32_t, uint32_t>>& out) {
    if (uint32_t race = Race()) out.push_back({race, kRaceBytes});
}

// each fighter's character (record +0x2C), its state (+0x388: 0 stance, 0x1200 an attack, 0x60x a hit reaction...),
// its attack's phase (+0x380: 1 startup, 2 hit window, 3 recovery) and the routine its task runs (record +0x3C, the
// task's function +0x30)
void DescribeFighters(char* out, size_t n) {
    constexpr uint32_t kRecordTask = 0x3C;
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    for (int p = 0; p < 2 && at + 1 < n; p++) {
        const uint32_t record = p ? kP2Record : kP1Record, obj = kernel::R32(record + kRecordFighter);
        int w;
        if (!obj || !mem::IsCommitted(obj) || !mem::IsCommitted(obj + kFighterBytes - 1)) {
            w = std::snprintf(out + at, n - at, "%sP%d none", p ? ", " : "", p + 1);
        } else {
            const uint32_t task = kernel::R32(record + kRecordTask);
            const uint32_t routine = task && mem::IsCommitted(task) && mem::IsCommitted(task + 0x33)
                                         ? kernel::R32(task + 0x30)
                                         : 0;
            w = std::snprintf(out + at, n - at, "%sP%d %u state %04X phase %u routine %08X", p ? ", " : "", p + 1,
                              kernel::R32(record + kRecordCharacter), kernel::R32(obj + 0x388),
                              kernel::R32(obj + 0x380), routine);
        }
        if (w < 0) break;
        at = std::min(n - 1, at + size_t(w));
    }
}

}  // namespace mk3d::net::game

// a player's button table (sub_0007B650(record, table): the record's port's +4): the default one while a match is in
// sync, whatever the player's profile says, so both games read a logical bit the same way
X86_FUNC(sub_0007B650) {
    mk3d::net::Status st = mk3d::net::GetStatus();
    if (st == mk3d::net::Status::Barrier || st == mk3d::net::Status::Lockstep || st == mk3d::net::Status::Rollback)
        kernel::W32(ctx.esp + 8, mka::kDefaultButtons);
    __imp__sub_0007B650(ctx, base);
}

// The round's result, as Deception's sub_00086370 (its netgame.cpp): 0 while the round goes on, 1 or 2 for its winner,
// 3 for none. A round that times out with neither fighter hurt while no profile is in use (0x831A44 bit 0, clear in
// every launcher match) has no winner, and the round end (sub_0009B2F0, from 0x98BD5) then resets both fighters and
// sends the game to its attract sequence (task 0x27BE0) after a 45-tick wait, as an unattended console does. Online,
// MatchOver then ended the match for both players with no winner (where Deception's two games stood still for good).
// In a match in sync (the players' games and a spectator's) such a round gets the coin flip the game gives any other
// drawn time-out, and the match goes on. The draw is keyed by the match (rng.cpp), so every game in the match picks
// the same winner. A Kombat match online settles its drawn rounds by the draw rule instead, before the game's own coin
// flips (draws.cpp).
X86_FUNC(sub_0009C230) {
    if (mka::draws::RoundResult(ctx)) return;
    __imp__sub_0009C230(ctx, base);
    if (ctx.eax != 3) return;
    const mk3d::net::Status st = mk3d::net::GetStatus();
    if (st != mk3d::net::Status::Lockstep && st != mk3d::net::Status::Rollback) return;
    const uint32_t coin = kernel::CallGuest(ctx, 0x2591D0, {2}) & 0xFFFF;  // the game's rand(2), read as the game does
    kernel::W32(coin == 0 ? mka::kP2Health : mka::kP1Health, 0);            // the loser's health: 0.0
    ctx.eax = coin == 0 ? 1 : 2;
    static uint32_t logged = ~0u;  // a frame run again after a rollback is not logged again
    const uint32_t frame = kernel::R32(mka::kGameCounter);
    if (frame != logged) {
        logged = frame;
        LOGR("netplay: a round nobody was hurt in timed out: the coin flip gives it to P%u", ctx.eax);
    }
}
