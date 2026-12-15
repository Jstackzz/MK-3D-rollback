// Deception's side of the shared netplay core (recomp/common/src/mk3d/netgame.h): where its controllers, counters and
// match state are (research/mkd/notes.md rounds 4 to 7).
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
#include "game/agreed_width.h"
#include "game/rng.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/netplay.h"

X86_EXTERN_FUNC(__imp__sub_0029B8AC);
X86_EXTERN_FUNC(__imp__sub_00086370);
X86_EXTERN_FUNC(__imp__sub_0006A9A0);
X86_EXTERN_FUNC(__imp__sub_0006A6F0);

namespace mkd {
namespace {

constexpr uint32_t kNeutralSticks = 0x807F807F;   // both sticks centred, as the pad update packs them
constexpr uint32_t kRoundWins[2] = {kP1Record + 0x40, kP2Record + 0x40};
constexpr uint32_t kFrameCounter = 0x61C3F8;      // main loop iterations, the engine's timers count on it
constexpr uint32_t kGameFrameCounter = 0x61C418;  // the same while the game is not paused
constexpr uint32_t kSeedRandom = 0x14BDB0;        // the engine's random generator: seed (main calls it once at boot)
constexpr uint32_t kRandomWrapped = 0x46F970;     // set by its draw 0x14BFB0 when the table index wraps
constexpr uint32_t kChessGame = 0x46CEDC, kPuzzleGame = 0x46CE5C;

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

// The two fighter objects are 0x710 apart (0x470C78, 0x471388); past P2's lies the select screen's state (the cursors
// 0x471B18 / 0x471B1C and what each cursor did), which differs between the two games when a player picks there
// with their own controller while the other game's autopilot makes the same pick another way.
constexpr uint32_t kFighterBytes = 0x710;

// a fighter object's values (player record + 0x58), pointers left out
uint32_t FighterHash(uint32_t record) {
    uint32_t obj = kernel::R32(record + 0x58);
    return obj ? HashBlock(2166136261u, obj, kFighterBytes) : 0;
}

// what a side mode match is made of: Chess Kombat's game (0x46CEDC: 0x1BC bytes, its board +0x38 0x1454 bytes, each
// side's 17 pieces 0x90 bytes each through +0x3C / +0x40, from +8), Puzzle Kombat's (0x46CE5C: 0x148 bytes, the two
// wells +0x4C / +0x50 0x8C0 bytes each, the two players +0x54 / +0x58 0x554 bytes each, their next pieces +0x5C to
// +0x68 0x28 bytes each; all made by its setup sub_000F2BD0). Not the static range from 0x5FDEAC its players point
// to (+0x4C8): that is P1's profile (0x5FDF60, 0x5E0 bytes; P2's is 0x5FD980), loaded resources' handles and the
// engine's random generator, each PC's own (a profile from that PC's save), not the match's. Hashing it there made
// two games of the same match part at frame 0.
void SideModeBlocks(std::vector<std::pair<uint32_t, uint32_t>>& out) {
    uint32_t mode = GameMode();
    if (mode == kModeChess) {
        uint32_t game = kernel::R32(kChessGame);
        if (!game || !mem::IsCommitted(game)) return;
        out.push_back({game, 0x1BC});
        out.push_back({kernel::R32(game + 0x38), 0x1454});
        for (uint32_t side : {0x3Cu, 0x40u}) {
            uint32_t pieces = kernel::R32(game + side);
            if (!pieces || !mem::IsCommitted(pieces)) continue;
            for (uint32_t i = 0; i < 17; i++) out.push_back({kernel::R32(pieces + 8 + 4 * i), 0x90});
        }
    } else if (mode == kModePuzzle) {
        uint32_t game = kernel::R32(kPuzzleGame);
        if (!game || !mem::IsCommitted(game)) return;
        out.push_back({game, 0x148});
        out.push_back({kernel::R32(game + 0x4C), 0x8C0});
        out.push_back({kernel::R32(game + 0x50), 0x8C0});
        out.push_back({kernel::R32(game + 0x54), 0x554});
        out.push_back({kernel::R32(game + 0x58), 0x554});
        for (uint32_t next = 0x5C; next <= 0x68; next += 4) out.push_back({kernel::R32(game + next), 0x28});
    }
}

uint32_t SideModeHash() {
    std::vector<std::pair<uint32_t, uint32_t>> blocks;
    SideModeBlocks(blocks);
    uint32_t h = 2166136261u;
    for (auto [va, size] : blocks) h = HashBlock(h, va, size);
    return h;
}

// whether a game mode belongs to the match that started in another: Chess Kombat goes from its board (9) to battles
// (10) and back
bool SameMatch(uint32_t start, uint32_t now) {
    if (start == kModeChess || start == kModeChessBattle) return now == kModeChess || now == kModeChessBattle;
    return now == start;
}

// A player's button table (the port block's +4, 16 entries of 12 bytes: the logical bits of a pad button first) gives
// the bits each of the fighter's actions reads (sub_0008A210(port, action): the entry's bits all held). The pad
// update sets an analog button's (WHITE RT LT BLACK Y B A X) bits from the default table whatever the player's own
// says, so a player who moved an action reads it from another button through their own table. sub_0006A6F0(record)
// gives a player theirs (sub_0006A9A0(record, table) sets it on the record's port), each from this PC's own: the
// CONTROLLER options' copy (P1 0x621520, P2 0x621460) when set (0x6215E4, 0x6215E0), else the profile's (record
// 0x5FDF60 / 0x5FD980, its +0x108 the 16 entries' bits, sub_0006A7D0) when one is in use (0x5FDF48 / 0x5FD968), else
// the default one. Up to 2.0.16 each game gave both fighters its own PC's: a player who moved an action read it in
// their own game from a button the other game read as the default's, and the games parted at the first press.
constexpr uint32_t kButtonEntries = 16;
constexpr uint32_t kDefaultButtons = 0x3E95A0;
constexpr uint32_t kOptionsIn[2] = {0x6215E4, 0x6215E0}, kOptionsButtons[2] = {0x621520, 0x621460};
constexpr uint32_t kProfileIn[2] = {0x5FDF48, 0x5FD968}, kProfile[2] = {0x5FDF60, 0x5FD980}, kProfileButtons = 0x108;

// the bits of each entry of the button table this game's own setup gives a player (sub_0006A6F0); an entry's other two
// words are the default table's in every table the game makes (sub_0006A7D0, sub_0006A880)
void OwnButtons(int player, uint32_t out[kButtonEntries]) {
    const bool options = kernel::R32(kOptionsIn[player]) != 0;
    const bool profile = !options && kernel::R32(kProfileIn[player]) != 0;
    for (uint32_t i = 0; i < kButtonEntries; i++)
        out[i] = options ? kernel::R32(kOptionsButtons[player] + i * 12)
                 : profile ? kernel::R32(kProfile[player] + kProfileButtons + i * 4)
                           : kernel::R32(kDefaultButtons + i * 12);
}

// the two players' tables the match agreed on (Agree), in guest memory: every port of a player's record reads its
// owner's, in both games
uint32_t g_agreed_buttons = 0;  // P1's 16 entries, then P2's
bool g_have_agreed_buttons = false;

// MKD_TEST_BUTTONS=1 (tests): this PC's CONTROLLER options copy for P1 and P2 is the default table with WHITE's and
// LT's bits swapped (the style change on WHITE); MKD_TEST_BUTTONS_KEEP=1 (tests): each game gives both fighters its
// own PC's tables, as up to 2.0.16
const bool g_keep_own_buttons = std::getenv("MKD_TEST_BUTTONS_KEEP") != nullptr;
void TestButtons() {
    static bool done = false;
    if (done || !std::getenv("MKD_TEST_BUTTONS")) return;
    done = true;
    for (int p = 0; p < 2; p++) {
        for (uint32_t o = 0; o < kButtonEntries * 12; o += 4)
            kernel::W32(kOptionsButtons[p] + o, kernel::R32(kDefaultButtons + o));
        kernel::W32(kOptionsButtons[p] + 0 * 12, kernel::R32(kDefaultButtons + 2 * 12));
        kernel::W32(kOptionsButtons[p] + 2 * 12, kernel::R32(kDefaultButtons + 0 * 12));
        kernel::W32(kOptionsIn[p], 1);
    }
}

// READY words (ReadyWords / Agree)
enum ReadyWord {
    kWordMode, kWordP1, kWordP2, kWordFrames, kWordGameFrames, kWordArena, kWordTeams,
    kWordOptions = kWordTeams + 10,  // the options a launcher match sets (linkgame.cpp): round time, blood, death traps
    kWordCostumes = kWordOptions + 3,  // each player's costume flags (record + 0x14): both games must have each's own
    kWordWidth = kWordCostumes + 2,    // this PC's viewport width (agreed_width.cpp)
    kWordButtons,                      // this PC's player's button table's bits (OwnButtons), 16 words
    kWordCount = kWordButtons + kButtonEntries
};
static_assert(kWordCount <= 64, "the core sends at most 64 READY words");
constexpr uint32_t kOptions[3] = {0x5FC9AC, 0x5FC9B4, 0x5FC9B8};

// Puzzle Kombat's last variant: sub_000F52A0 draws one of three and draws again while it equals this, and nothing but
// that function ever writes it, so a game that has played Puzzle before could take another variant than a fresh one
// with the same seed. Each match in sync starts from the value it has at boot.
constexpr uint32_t kPuzzleLastVariant = 0x3EE904, kPuzzleLastVariantAtBoot = 0x2710;

}  // namespace
}  // namespace mkd

namespace mk3d::net::game {

using namespace mkd;

uint32_t NeutralSticks() { return kNeutralSticks; }

// The logical bits the pad update (sub_001C52F0) sets for START and BACK: it maps 16 physical inputs (0x453A48:
// {analog, XInput button mask or analog index}) through the port's table of logical bits (default 0x3E95A0, 12 bytes
// an entry). They stay out of a match in sync: the pause menu would stop the other player's game as well. Online
// Practice lets START in: both games pause in the same frame and run the pause menu alike (it takes only the presses
// of the player who paused).
uint32_t PauseBits() {
    static const uint32_t bits = [] {
        uint32_t out = 0;
        for (uint32_t i = 0; i < 16; i++) {
            uint32_t analog = kernel::R32(0x453A48 + i * 8), mask = kernel::R32(0x453A4C + i * 8);
            if (!analog && (mask == 0x10 || mask == 0x20)) out |= kernel::R32(0x3E95A0 + i * 12);
        }
        LOGI("netplay: START and BACK are logical bits %08X, kept out of matches", out);
        return out;
    }();
    return bits;
}

// BACK's logical bits alone (the physical map's digital 0x20)
uint32_t BackBits() {
    static const uint32_t bits = [] {
        uint32_t out = 0;
        for (uint32_t i = 0; i < 16; i++)
            if (!kernel::R32(0x453A48 + i * 8) && kernel::R32(0x453A4C + i * 8) == 0x20) out |= kernel::R32(0x3E95A0 + i * 12);
        return out;
    }();
    return bits;
}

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

// the pad update's sub_0006AC90 ORs the left stick's directions into the current buttons from the block's sticks,
// which the pad update only reads afresh after it
void RestoreLocalSticks(uint32_t sticks) { kernel::W32(kPortBlock + kPortSticks, sticks); }

uint32_t PortBlock(int port, uint32_t& size) {
    size = kPortStride;
    return kPortBlock + uint32_t(port) * kPortStride;
}

// a fight setup (sub_00083570) or a side mode's match task (Chess Kombat 0x11DD20, Puzzle Kombat 0xF2850)
void OnMatchSetup(void (*hook)(X86Context& ctx)) { BeforeFightSetup(hook); }

void ReadyWords(std::vector<uint32_t>& out) {
    out.assign(kWordCount, 0);
    out[kWordMode] = GameMode();
    out[kWordP1] = kernel::R32(kP1Character);
    out[kWordP2] = kernel::R32(kP2Character);
    out[kWordFrames] = kernel::R32(kFrameCounter);
    out[kWordGameFrames] = kernel::R32(kGameFrameCounter);
    out[kWordArena] = kernel::R32(kArena);
    for (uint32_t i = 0; i < 5; i++) {
        out[kWordTeams + i] = kernel::R32(kChessTeams + 4 * i);
        out[kWordTeams + 5 + i] = kernel::R32(kChessTeams + 0x1C + 4 * i);
    }
    for (uint32_t i = 0; i < 3; i++) out[kWordOptions + i] = kernel::R32(kOptions[i]);
    out[kWordCostumes] = kernel::R32(kP1Record + 0x14);
    out[kWordCostumes + 1] = kernel::R32(kP2Record + 0x14);
    out[kWordWidth] = width::ViewportWidth();
    TestButtons();
    const int side = mk3d::net::LocalSide();
    if (side == 0 || side == 1) OwnButtons(side, &out[kWordButtons]);
}

std::string Describe() {
    char buf[96];
    std::snprintf(buf, sizeof buf, "mode %u, %u vs %u", GameMode(), kernel::R32(kP1Character), kernel::R32(kP2Character));
    return buf;
}

// A match's frame counters start kCounterLead past the larger of the two players' own, so that no game's counters go
// back at the meeting point, a spectator's included (its game agrees from the two players' words alone, netplay.cpp
// WatchMeet). The engine marks work done in a frame with the frame counter: sub_0006EF40 waits a frame while an
// object's +0x24 is the counter, sub_000FB310 counts its calls in a frame by +0x24 and clears its sums when +0x68 is
// not the counter, and 26 places compare with it. A game whose counters went back meets this frame's marks again a
// frame or more later and does that frame's work wrong. In Deadly Alliance a King of the Hill spectator one frame ahead
// of both players went out of step at frame 30 (the last match's loser, whose game left that match together with the
// king's); this game agrees the same way. 4096 keeps the counters' phase in any power of two up to 4096 as it was.
// Games before this one start from the larger counters alone: a match's two games and its spectators must agree in
// the same way.
constexpr uint32_t kCounterLead = 4096;

// Both games reach the meeting point after their own time in the menus: the main loop's frame counters differ (the
// engine's timers count on them and some code reads them as they are), so both take the larger values and
// kCounterLead more. A side mode match's select screens ran apart: its arena is the left player's, and in Chess Kombat
// each team is the one its own player's game picked (the board builds its pieces from 0x60166C / 0x601688 once the
// match task runs).
void Agree(X86Context&, int side, const std::vector<uint32_t>& mine, const std::vector<uint32_t>& theirs_in, FILE* log) {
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
    const uint32_t now = kernel::R32(kFrameCounter), now_game = kernel::R32(kGameFrameCounter);
    if (now > frames || now_game > game_frames)
        LOGR("netplay: this game's frame counters go back from %u and %u to the match's %u and %u", now, now_game,
             frames, game_frames);
    kernel::W32(kFrameCounter, frames);
    kernel::W32(kGameFrameCounter, game_frames);
    LOGR("netplay: round time %u s, blood %u, death traps %s", mine[kWordOptions], mine[kWordOptions + 1],
         mine[kWordOptions + 2] ? "on" : "off");
    for (uint32_t i = 0; i < 3; i++)
        if (theirs[kWordOptions + i] != mine[kWordOptions + i])
            LOGE("netplay: the games' options differ (round time, blood, death traps: theirs %u %u %u)",
                 theirs[kWordOptions], theirs[kWordOptions + 1], theirs[kWordOptions + 2]);
    uint32_t mode = GameMode();
    if (mode != kModeChess && mode != kModePuzzle && theirs[kWordArena] != mine[kWordArena])
        LOGE("netplay: the arenas differ (theirs %u, ours %u): the fight's arena loaded already, the games will part",
             theirs[kWordArena], mine[kWordArena]);
    else if (mode != kModeChess && mode != kModePuzzle)
        LOGR("netplay: arena %u", mine[kWordArena]);
    if (theirs[kWordCostumes] != mine[kWordCostumes] || theirs[kWordCostumes + 1] != mine[kWordCostumes + 1])
        LOGE("netplay: the costumes differ (theirs %X and %X, ours %X and %X): the fighters loaded already",
             theirs[kWordCostumes], theirs[kWordCostumes + 1], mine[kWordCostumes], mine[kWordCostumes + 1]);
    else
        LOGR("netplay: costume flags %X and %X", mine[kWordCostumes], mine[kWordCostumes + 1]);
    if (mode == kModeChess || mode == kModePuzzle) {
        uint32_t arena = side == 0 ? mine[kWordArena] : theirs[kWordArena];
        if (arena != kernel::R32(kArena)) LOGI("netplay: arena %u (ours was %u)", arena, kernel::R32(kArena));
        kernel::W32(kArena, arena);
    }
    if (mode == kModePuzzle) {
        kernel::W32(kPuzzleLastVariant, kPuzzleLastVariantAtBoot);
    }
    if (mode == kModePuzzle || mode == kModeChess) width::AgreeWidth(mine[kWordWidth], theirs[kWordWidth]);
    if (mode == kModeChess) {
        for (uint32_t team = 0; team < 2; team++) {
            if (int(team) == side) continue;  // P1's from side 0, P2's from side 1
            for (uint32_t i = 0; i < 5; i++) {
                uint32_t va = kChessTeams + team * 0x1C + 4 * i, value = theirs[kWordTeams + team * 5 + i];
                if (kernel::R32(va) != value) {
                    LOGR("netplay: P%u's chess piece %u is %u (ours was %u)", team + 1, i, value, kernel::R32(va));
                    if (log) std::fprintf(log, "# P%u's chess piece %u is %u (ours was %u)\n", team + 1, i, value,
                                          kernel::R32(va));
                }
                kernel::W32(va, value);
            }
        }
    }
    // each player's button table: their own game's, in both games (OwnButtons); a game before this one sent none
    if (!g_keep_own_buttons) {
        if (!g_agreed_buttons) g_agreed_buttons = mem::AllocSystem(2 * kButtonEntries * 12);
        for (int player = 0; player < 2 && g_agreed_buttons; player++) {
            const std::vector<uint32_t>& own = player == side ? mine : theirs;
            bool sent = false;
            for (uint32_t i = 0; i < kButtonEntries; i++) sent |= own[kWordButtons + i] != 0;
            const uint32_t table = g_agreed_buttons + uint32_t(player) * kButtonEntries * 12;
            bool moved = false;
            for (uint32_t i = 0; i < kButtonEntries; i++) {
                const uint32_t def = kDefaultButtons + i * 12, bits = sent ? own[kWordButtons + i] : kernel::R32(def);
                kernel::W32(table + i * 12, bits);
                kernel::W32(table + i * 12 + 4, kernel::R32(def + 4));
                kernel::W32(table + i * 12 + 8, kernel::R32(def + 8));
                moved |= bits != kernel::R32(def);
            }
            const uint32_t port = kernel::R32(player == 0 ? kP1Record : kP2Record);
            if (port < 4) kernel::W32(kPortBlock + port * kPortStride + 4, table);
            if (moved) LOGR("netplay: P%d plays with their own button configuration", player + 1);
        }
        g_have_agreed_buttons = g_agreed_buttons != 0;
    }
    // which port drives which fighter (player record + 4, port block + 8): the netplay writes P1's input to port 0
    // and P2's to port 1
    const uint32_t p1_port = kernel::R32(kP1Record + 4), p2_port = kernel::R32(kP2Record + 4);
    const uint32_t port0 = kernel::R32(kPortBlock + 8), port1 = kernel::R32(kPortBlock + kPortStride + 8);
    LOGR("netplay: P1 plays from port %u, P2 from port %u (ports 0 and 1 drive %08X and %08X)", p1_port, p2_port,
         port0, port1);
    if (log) std::fprintf(log, "# P1 plays from port %u, P2 from port %u (ports 0 and 1 drive %08X and %08X)\n",
                          p1_port, p2_port, port0, port1);
    // The engine's input event rings, 30 events of 5 words each: P1's and P2's button presses (0x6200A0 and 0x61FE40,
    // writer's place 0x3EBB28 / 0x3EBB2C, reader's 0x3EBB38 / 0x3EBB3C) and their directions (0x61FBE0 and 0x61F980,
    // writer's place 0x3EBB30 / 0x3EBB34). Some of the fighters' states ask for a button press: sub_00070480 looks at
    // the event after the reader's place, while that is not the writer's, and as one is taken sub_001477E0 /
    // sub_001479B0 drop the events between it and the newest and move the newest up behind it. The places must be the
    // same in both games, not only the number of events unread: when the unread events run past the ring's end the
    // engine moves no event up (it puts the writer's place one past the reader's and leaves the older event there, and
    // at 30 when the reader's is 29), so a game whose rings lie at other places, from its own menus and practice, finds
    // another press next, or none: one fighter goes on with a string (+0x698 counts the presses taken) where the other
    // does not, the main Deception desync. Both games start the match with the rings as the game boots: every place
    // -1, every event cleared, and the press words a flush notes beside them (0x5FE9B4..0x5FE9C0, sub_001476E0) 0.
    struct Ring {
        uint32_t events, writer, reader;  // a direction ring has no reader's place (0)
    };
    constexpr Ring kRings[4] = {{0x6200A0, 0x3EBB28, 0x3EBB38}, {0x61FE40, 0x3EBB2C, 0x3EBB3C},
                                {0x61FBE0, 0x3EBB30, 0}, {0x61F980, 0x3EBB34, 0}};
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
    for (uint32_t va = 0x5FE9B4; va <= 0x5FE9C0; va += 4) kernel::W32(va, 0);
    LOGR("netplay: input events unread before the match: %u and %u, P1's and P2's press rings at %d and %d (now empty "
         "as at boot)", unread[0], unread[1], int(places[0]), int(places[1]));
}

// the engine's random generator (a Mersenne Twister variant, state 0x5FE9F4 + 0x5FEA00) drew differently in the two
// games' menus: both seed it again; its draws from here on come from the per-site streams (rng.h)
void Reseed(X86Context& ctx, uint32_t seed) {
    kernel::CallGuest(ctx, kSeedRandom, {seed});
    kernel::W32(kRandomWrapped, 0);
    rng::BeginFrame(seed, 0xFFFFFFFFu);  // the setup's own draws
}

void MatchBegins() { g_match_mode = GameMode(); }

// the match in sync is over, as the top of this frame shows: it left its modes (Chess Kombat's game over), or the
// game is in the front end again (a fight's or Puzzle Kombat's match returns to its select screen). The next fight
// of a match, and a chess battle, stay in sync.
bool MatchOver() { return !SameMatch(g_match_mode, GameMode()) || InFrontEnd(); }

// the fighters' health, round wins and characters, the game mode, both fighter objects, a side mode match's board, the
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
    h = Fnv(h, SideModeHash());
    h = Fnv(h, mkd::draws::State());
    return h;
}

void Settle(Settled& s) {
    s.v[kSettledWins1] = kernel::R32(kRoundWins[0]);
    s.v[kSettledWins2] = kernel::R32(kRoundWins[1]);
    s.v[kSettledMode] = GameMode();
    s.v[kSettledChessWinner] = kernel::R32(kChessWinner);
    s.v[kSettledPuzzleMatches] = kernel::R32(kPuzzleMatches);
    s.v[kSettledPuzzleWinner] = kernel::R32(kPuzzleWinner);
    s.v[kSettledDraws] = mkd::draws::State();
}

uint32_t StateSwitches() { return mkd::StateSwitches(); }

bool LoaderSettle(X86Context& ctx, std::chrono::milliseconds timeout) { return aio::Settle(ctx, timeout); }

void RngFrame(uint32_t seed, uint32_t frame) { rng::BeginFrame(seed, frame); }
void RngEnd() { rng::End(); }

void LogState(FILE* f) {
    std::fprintf(f,
                 "health %g %g counters %u %u fighters %08X %08X mt %u %08X wins %u %u task %08X side %08X puzzle %u %u "
                 "%u %u draws %X",
                 GuestFloat(kP1Health), GuestFloat(kP2Health), kernel::R32(kFrameCounter), kernel::R32(kGameFrameCounter),
                 FighterHash(kP1Record), FighterHash(kP2Record), kernel::R32(0x5FE9F4),
                 kernel::R32(0x5FEA00 + (kernel::R32(0x5FE9F4) % 624) * 4), kernel::R32(kRoundWins[0]),
                 kernel::R32(kRoundWins[1]), kernel::R32(kMainTask), SideModeHash(), kernel::R32(kPuzzleMatches),
                 kernel::R32(kPuzzleWinner), kernel::R32(kPuzzleStreak[0]), kernel::R32(kPuzzleStreak[1]),
                 mkd::draws::State());
}

// the two fighter objects, the game state block 0x620000..0x622000 and a side mode match's board
void CheckBlocks(std::vector<std::pair<uint32_t, uint32_t>>& out) {
    out.push_back({kernel::R32(kP1Record + 0x58), kFighterBytes});
    out.push_back({kernel::R32(kP2Record + 0x58), kFighterBytes});
    out.push_back({0x620000, 0x2000});
    SideModeBlocks(out);
}

// the .data section (0x3E3580..0x64007C)
void DataRange(uint32_t& lo, uint32_t& hi) {
    lo = 0x3E3000;
    hi = 0x641000;
}

void SideBlocks(std::vector<std::pair<uint32_t, uint32_t>>& out) { SideModeBlocks(out); }

// each fighter's character, its state (+0x214: 0 stance, 0x1200 an attack, 0x60x a hit reaction...), its attack's
// phase (+0x20C: 1 startup, 2 hit window, 3 recovery) and the routine its task runs (the task +0x20, its function +0x30)
void DescribeFighters(char* out, size_t n) {
    if (!n) return;
    out[0] = 0;
    size_t at = 0;
    for (int p = 0; p < 2 && at + 1 < n; p++) {
        const uint32_t record = p ? kP2Record : kP1Record, obj = kernel::R32(record + 0x58);
        int w;
        if (!obj || !mem::IsCommitted(obj) || !mem::IsCommitted(obj + kFighterBytes - 1)) {
            w = std::snprintf(out + at, n - at, "%sP%d none", p ? ", " : "", p + 1);
        } else {
            const uint32_t task = kernel::R32(obj + 0x20);
            const uint32_t routine = task && mem::IsCommitted(task) && mem::IsCommitted(task + 0x33) &&
                                             kernel::R32(task + 4) == kernel::R32(obj + 0x24)
                                         ? kernel::R32(task + 0x30)
                                         : 0;
            w = std::snprintf(out + at, n - at, "%sP%d %u state %04X phase %u routine %08X", p ? ", " : "", p + 1,
                              kernel::R32(p ? kP2Character : kP1Character), kernel::R32(obj + 0x214),
                              kernel::R32(obj + 0x20C), routine);
        }
        if (w < 0) break;
        at = std::min(n - 1, at + size_t(w));
    }
}

}  // namespace mk3d::net::game

// The C runtime's rand. In a fight in sync a draw is keyed by the agreed seed, the frame, the call site and its count
// in the frame, as the engine's generator is (rng.cpp), so a stage object that starts drawing before the two games
// meet in one and after it in the other moves nothing else (as Deadly Alliance's arena props did); those draws are not
// counted for the checks. Outside a fight the runtime's own rand, counted.
X86_FUNC(sub_0029B8AC) {
    uint32_t v;
    if (mkd::rng::CrtDraw(kernel::R32(ctx.esp), v)) {
        ctx.eax = v & 0x7FFF;  // rand's range
        ctx.esp += 4;          // ret
        return;
    }
    __imp__sub_0029B8AC(ctx, base);
    mk3d::net::CountRand(ctx.eax);
}

// The round's result, which the fight asks for every frame (sub_000832A0 keeps it in 0x46BE58): 0 while the round goes
// on, 1 or 2 for its winner, 3 for none. At a time-out with equal health the game flips a coin (its rand(2)) and drops
// the loser's health to 0, but not after a round neither fighter lost any health in while no profile is in use
// (0x620F24 bit 0, clear in every launcher match): that round has no winner, and the round end (sub_00085790) resets
// both fighters and sends the game to its attract sequence after a 45-tick wait, as an unattended console does. That
// sequence's first frame plays a movie to its end inside the frame, which never comes under rollback (aio.cpp): both
// games stood still for good at the round's end. In a match in sync (the players' games and a spectator's) such a round
// gets the coin flip, as this function gives it in a chess battle. The draw is keyed by the match (rng.cpp), so every
// game in the match picks the same winner. A Kombat match online settles its drawn rounds by the draw rule instead,
// before the game's own coin flips (draws.cpp).
X86_FUNC(sub_00086370) {
    if (mkd::draws::RoundResult(ctx)) return;
    __imp__sub_00086370(ctx, base);
    if (ctx.eax != 3) return;
    const mk3d::net::Status st = mk3d::net::GetStatus();
    if (st != mk3d::net::Status::Lockstep && st != mk3d::net::Status::Rollback) return;
    const uint32_t coin = kernel::CallGuest(ctx, 0x1BC1A0, {2}) & 0xFFFF;  // the game's rand(2), read as the game does
    kernel::W32(coin == 0 ? mkd::kP2Health : mkd::kP1Health, 0);            // the loser's health: 0.0
    ctx.eax = coin == 0 ? 1 : 2;
    static uint32_t logged = ~0u;  // a frame run again after a rollback is not logged again
    const uint32_t frame = kernel::R32(mkd::kGameFrameCounter);
    if (frame != logged) {
        logged = frame;
        LOGR("netplay: a round nobody was hurt in timed out: the coin flip gives it to P%u", ctx.eax);
    }
}

// A player's button table set on their record's port (sub_0006A9A0(record, table)): while a match is in sync, the one
// the match agreed on (Agree), whatever this PC's own setup gives that player, so both games read each player's actions
// from the same bits
X86_FUNC(sub_0006A9A0) {
    using mk3d::net::Status;
    const Status st = mk3d::net::GetStatus();
    const uint32_t record = kernel::R32(ctx.esp + 4);
    const int player = record == mkd::kP1Record ? 0 : record == mkd::kP2Record ? 1 : -1;
    if (player >= 0 && mkd::g_have_agreed_buttons &&
        (st == Status::Barrier || st == Status::Lockstep || st == Status::Rollback)) {
        const uint32_t table = mkd::g_agreed_buttons + uint32_t(player) * mkd::kButtonEntries * 12;
        if (kernel::R32(ctx.esp + 8) != table) {
            static uint32_t logged[2] = {};
            if (logged[player] != kernel::R32(ctx.esp + 8))
                LOGR("netplay: P%d's button table from this PC's setup (%08X) is the match's", player + 1,
                     kernel::R32(ctx.esp + 8));
            logged[player] = kernel::R32(ctx.esp + 8);
            kernel::W32(ctx.esp + 8, table);
        }
    }
    __imp__sub_0006A9A0(ctx, base);
}

// a player's own button table from this PC's options or profile (sub_0006A6F0(record), above)
X86_FUNC(sub_0006A6F0) {
    mkd::TestButtons();
    __imp__sub_0006A6F0(ctx, base);
}
