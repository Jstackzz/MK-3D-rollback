// Strings whose later hits always follow a first hit that landed: Kano's and Blaze's Xing Yi 1, 1, 2 and Johnny Cage's
// Nunchaku 1, 1, 3, 3, 1, 1, 2, back 2 and 1, 1, 1, 1, begun with 1 or with up 1. Their earlier hits push the opponent
// back, and a later one came out short.
//
// A strike tests its attack in each frame of its window with sub_000547B0(kind, scale, reach): sub_000483D0 puts
// spheres along the striking limb, their radii times scale, and they are tested against the other fighter. A fighter's
// move runs a script from a block of its style's moves (+0x9F0, the block's name), and +0x9F8 is the command after the
// one it is at, the same through a strike's whole window. A string's strikes all run from the block of its first move.
//
// A strike of a string in kStrings after its first gets its last test with larger spheres when every strike of the
// string before it landed and the opponent still reels from them (0x06xx, in a combo): a hit that lands by itself lands
// when it always did, and one that would have missed lands on the strike's last frame. Johnny Cage's last hits never
// landed by themselves, and their swing is on its way back by the last test, so theirs are larger in all of them
// (`every`). Blocked, or out of the reaction, the strikes test as the game made them, but for the last strikes of Johnny
// Cage's 1, 1, 3, 3 and 1, 1, 2, back 2 (`blocked`). The blocks before push the opponent back too, and these came out
// short of it: against one that blocks standing (0x0Axx) they get their last test with larger spheres once the string's
// first strike made contact, hit or blocked, and are blocked as well. A strike between that missed does not matter.
// Only while the game's own rule would block them: the state outlasts the button by a few frames, and a strike that
// reached then would hit. A crouching block (0x09xx) does not block these high strikes, so there they stay the game's own
// too. The breakable columns some stages have still meet the strike at its own size (sub_0004AF40 below): one that
// breaks hits the fighter beside it for 0.05, blocking or not, and the larger spheres broke columns the strike never
// reached. It is all game state and guest memory, so a rollback restores it and two games online decide the same.
#include "game/combos.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include "core/log.h"
#include "game/events.h"
#include "game/frame.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace mkda::combos {
namespace {

constexpr uint32_t kSelf = 0x320A18, kOpponent = 0x320A0C;  // the fighter whose task runs, the other one
constexpr uint32_t kCharacterId = 0x144, kSideOf = 0x148, kState = 0x194, kComboHits = 0x1A0;
constexpr uint32_t kContact = 0x154;                 // a fighter's strike's contact: 0 none, 1 hit, 2 blocked
constexpr uint32_t kStandingBlock = 0x0A00;          // a fighter's state (its high byte) while it blocks standing
constexpr uint32_t kWouldBlock = 0x57F30;            // the game's rule whether the opponent blocks a hit landing now
constexpr uint32_t kBlock = 0x9F0, kCommand = 0x9F8;  // its move's script block, the command after the one it is at
constexpr uint32_t kAnimation = 0x3209FC, kAnimationFrame = 0x34;  // the running fighter's animation, its frame
constexpr uint32_t kStrikeCommand = 0x0107008A;  // 0x8A: top byte 1, 7 argument words, the first its end frame
constexpr uint32_t kStrikeSize = 0x20;
// each side's spheres: the strike's at +8 (their count at +0x1C), 0x84 bytes each
constexpr uint32_t kShape[2] = {0x25B210, 0x25B248}, kSphereSize = 0x84;
constexpr uint32_t kSphereTest = 0x48AFC;  // where sub_00048A80 goes on after testing the stage's columns
constexpr uint32_t kJohnnyCage = 0x0E, kKano = 0x15, kBlaze = 0x16;
constexpr uint32_t kShangTsung = 0x02, kKenshi = 0x05, kMokap = 0x17;

struct Strike {
    uint32_t after;  // the command after it, counted from the block's name; 0: none
    float grow;      // its last test's spheres, times (1: the game's own)
    bool every = false;  // every test's, not only the last one's: for a strike that never lands by itself
    float blocked = 0.0f;  // its last test's spheres against a standing block, times (0: the game's own there)
};
constexpr int kMostStrikes = 6;
struct String {
    uint32_t character;
    const char* block;  // the block's first name
    Strike strikes[kMostStrikes];
    bool on_feet = false;  // only against an opponent on its feet (see OffFeet below)
};
constexpr String kStrings[] = {
    {kKano, "xiangyi_1", {{0x340, 1.0f}, {0x404, 8.0f}, {0x878, 8.0f}}},
    {kBlaze, "xiangyi_1", {{0x340, 1.0f}, {0x404, 8.0f}, {0x878, 8.0f}}},
    {kJohnnyCage, "nunchaku_1", {{0x2C8, 1.0f}, {0x394, 9.0f}, {0x59C, 9.0f}, {0x670, 10.0f, true, 12.0f}}},
    {kJohnnyCage, "nunchaku_1", {{0x2C8, 1.0f}, {0x394, 9.0f}, {0x6F0, 9.0f}, {0x7D0, 10.0f, true, 16.0f}}},
    // his 1, 1, 1, 1
    {kJohnnyCage, "nunchaku_1", {{0x2C8, 1.0f}, {0x394, 9.0f}, {0x478, 9.0f}, {0x51C, 9.0f}}, true},
    // the same three begun with up 1: a block of its own, whose first hit leaves the opponent further off
    {kJohnnyCage, "nunchaku_1_up", {{0x7BC, 1.0f}, {0x270, 9.0f}, {0x478, 9.0f}, {0x54C, 10.0f, true, 12.0f}}, true},
    {kJohnnyCage, "nunchaku_1_up", {{0x7BC, 1.0f}, {0x270, 9.0f}, {0x5CC, 9.0f}, {0x6AC, 10.0f, true, 16.0f}}, true},
    {kJohnnyCage, "nunchaku_1_up", {{0x7BC, 1.0f}, {0x270, 9.0f}, {0x354, 9.0f}, {0x3F8, 9.0f}}, true},
    // Kenshi's Tai Chi 2, 2, 2
    {kKenshi, "taichi_2", {{0x684, 1.0f}, {0x758, 5.0f}, {0x820, 5.0f}}},
    // Mokap's, the same script
    {kMokap, "taichi_2", {{0x684, 1.0f}, {0x758, 5.0f}, {0x820, 5.0f}}},
    // Kenshi's San Shou 2, 1: on top of kKenshiHits' size below, for the farthest the 2 reaches (Scorpion from 3.0)
    {kKenshi, "sanshu_2", {{0x4C0, 1.0f}, {0x5AC, 3.0f}}},
    // Shang Tsung's Straight Sword 4 (two strikes), 2 (two), 3, back 3
    {kShangTsung, "ssword_attack4",
     {{0x89C, 1.0f}, {0x8D8, 10.0f}, {0x97C, 10.0f}, {0x9B8, 10.0f}, {0x6F4, 10.0f}, {0x79C, 10.0f}}},
};
// MKDA_TEST_STRING_GROW=<times> (tests): that size for every strike after a string's first instead
const float g_test_grow = [] {
    const char* v = std::getenv("MKDA_TEST_STRING_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// MKDA_TEST_BLOCK_GROW=<times> (tests): that size for the strikes made larger against a standing block instead
const float g_test_block = [] {
    const char* v = std::getenv("MKDA_TEST_BLOCK_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// guest memory, per side: the low byte how many of the string's strikes in a row have landed, the next one the number
// of the strike the fighter was last seen in (from 1); 0 out of a string
uint32_t g_landed = 0;
// guest memory, per side: 1 once the string's first strike made contact, landed or blocked; 0 out of a string
uint32_t g_touched = 0;
// guest memory: how many times larger the running test's spheres are against a standing block, in Frost's juggles or in
// a follow-up with `columns` (a float, 0: not)
uint32_t g_grown = 0;

bool BlockIs(uint32_t block, const char* name) {
    const uint32_t n = uint32_t(std::strlen(name)) + 1;  // with its zero
    return mem::IsCommitted(block) && mem::IsCommitted(block + n - 1) &&
           std::memcmp(kernel::HostPtr(block), name, n) == 0;
}

// whether the fighter attacks from a string's block; its strike's number there (0: between strikes, or another of the
// block's) and how much that one grows
bool InString(uint32_t fighter, uint32_t& number, float& grow, bool* every = nullptr, bool* on_feet = nullptr,
              float* blocked = nullptr) {
    number = 0;
    grow = 1.0f;
    const uint32_t character = kernel::R32(fighter + kCharacterId), kind = kernel::R32(fighter + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return false;
    const uint32_t block = kernel::R32(fighter + kBlock), at = kernel::R32(fighter + kCommand) - block;
    bool in = false;
    for (const String& s : kStrings) {
        if (s.character != character || !BlockIs(block, s.block)) continue;
        in = true;
        for (uint32_t i = 0; i < kMostStrikes; i++) {
            if (!s.strikes[i].after || at != s.strikes[i].after) continue;
            number = i + 1;
            grow = s.strikes[i].grow;
            if (every) *every = s.strikes[i].every;
            if (on_feet) *on_feet = s.on_feet;
            if (blocked) *blocked = s.strikes[i].blocked;
            return true;
        }
    }
    return in;
}

void LandedAtTop(uint64_t) {
    if (!g_landed) {  // at the first frame after boot, the same moment in both games of a match
        g_landed = mem::AllocContiguous(8, 0, 0xFFFFFFFF, 16);
        if (!g_landed) return;
        kernel::W32(g_landed, 0);
        kernel::W32(g_landed + 4, 0);
    }
    if (!g_touched) {
        g_touched = mem::AllocContiguous(8, 0, 0xFFFFFFFF, 16);
        if (!g_touched) return;
        kernel::W32(g_touched, 0);
        kernel::W32(g_touched + 4, 0);
    }
    if (!g_grown) {
        g_grown = mem::AllocContiguous(4, 0, 0xFFFFFFFF, 16);
        if (!g_grown) return;
        kernel::W32(g_grown, 0);
    }
    for (uint32_t side = 0; side < 2; side++) {
        const uint32_t f = kernel::R32(kFighter[side]);
        if (!f || !mem::IsCommitted(f)) continue;
        const uint32_t word = g_landed + side * 4, was = kernel::R32(word);
        const uint32_t touch_word = g_touched + side * 4, touch_was = kernel::R32(touch_word);
        uint32_t number = 0, now = 0, touch_now = 0;
        float grow;
        if (InString(f, number, grow)) {
            // a strike clears the contact as it starts, and what it does is still there until the next one
            uint32_t landed = was & 0xFF, last = was >> 8;
            const uint32_t contact = kernel::R32(f + kContact);
            if (number && number != last) {
                last = number;
                if (number == 1) landed = 0;
            }
            if (last && contact == 1 && landed + 1 == last) landed = last;
            now = landed | last << 8;
            // the first strike's contact, seen until the second one starts and clears it
            touch_now = last != 1 ? touch_was : contact == 1 || contact == 2 ? 1 : number == 1 ? 0 : touch_was;
        }
        if (now != was) kernel::W32(word, now);
        if (touch_now != touch_was) kernel::W32(touch_word, touch_now);
    }
}
const bool g_registered = (OnFrameStart(&LandedAtTop), true);

// Shang Tsung's Straight Sword 4, 2: the 2's second strike starts in the frame its first one ends in, and clears the
// contact before LandedAtTop sees it. A first strike that landed on its last test shows in the opponent's combo count
// instead (one more than at the last frame's top, without the second strike's own hit). Guest memory, per side: the word
// of g_landed and that count at the last frame's top.
uint32_t g_last_top = 0;

void SameFrameAtTop(uint64_t) {
    if (!g_last_top) {
        g_last_top = mem::AllocContiguous(16, 0, 0xFFFFFFFF, 16);
        if (!g_last_top) return;
        for (uint32_t i = 0; i < 16; i += 4) kernel::W32(g_last_top + i, 0);
    }
    if (!g_landed) return;
    for (uint32_t side = 0; side < 2; side++) {
        const uint32_t f = kernel::R32(kFighter[side]), opp = kernel::R32(kFighter[1 - side]);
        if (!f || !opp || !mem::IsCommitted(f) || !mem::IsCommitted(opp)) continue;
        uint32_t word = 0, hits = 0;
        if (kernel::R32(f + kCharacterId) == kShangTsung) {
            word = kernel::R32(g_landed + side * 4);
            hits = kernel::R32(opp + kComboHits);
            const uint32_t was = kernel::R32(g_last_top + side * 8), were = kernel::R32(g_last_top + side * 8 + 4);
            const uint32_t last = word >> 8, before = last - 1, own = kernel::R32(f + kContact) == 1 ? 1 : 0;
            if (last >= 2 && was == ((before - 1) | before << 8) && (word & 0xFF) == before - 1 && hits > were + own) {
                word = before | last << 8;
                kernel::W32(g_landed + side * 4, word);
            }
        }
        if (kernel::R32(g_last_top + side * 8) != word) kernel::W32(g_last_top + side * 8, word);
        if (kernel::R32(g_last_top + side * 8 + 4) != hits) kernel::W32(g_last_top + side * 8 + 4, hits);
    }
}
const bool g_same_frame_registered = (OnFrameStart(&SameFrameAtTop), true);

// ---- Strings with larger spheres through a strike's whole window, and a move's second strike ----
//
// Bo' Rai Cho's string 2, 2, 1, 1, style change (Mi Zong into Drunken Fist): each hit pushes the opponent back, and started
// from the first hit's longer reaches the later hits came out short (of Scorpion, Mavado and others): the string stopped at
// 2 to 4 hits. Its hits 2 to 5 test with their spheres larger while the opponent still reels from the string's last hit (a
// hit reaction, 0x06xx, in a combo); blocked, or out of the reaction, they test as the game made them. (A reach adds one
// more sphere past the limb's end along its last bone, which for this string's upright palm strikes points up, not at the
// opponent.)
//
// Frost's string 1, 1, 2, 2, style change, 4, 1 and the 1s after it (Tong Bei into Yuan Yang, 8 hits): the same. Its second
// hit fell short of Mavado, Hsu Hao and Kung Lao from further off, its seventh of Li Mei and its eighth of Kenshi, Moloch,
// Quan Chi, Mavado and Drahmin from one side of the arena or the other.
//
// Her Yuan Yang string 4, 4, 1, 1, style change and the 1s after it (into the ice daggers, 8 hits): the same. Its third hit,
// the first 1, reaches about 1.24: a start a few hundredths further off and it missed, the opponent stood up and the rest
// began a new combo (against Li Mei: 2 hits, then 5).
//
// Hers are the same against an opponent in the air. A juggle at the edge of the arena is to land whole, and there these
// sizes were not enough: with the opponent's back to the edge each hit pushes her back instead, up to 3.8 away, and one hit
// high above her comes down on her other side. So once an opponent that was knocked off its feet has been at the edge, her
// strikes test with the rows' `edge` sizes until it moves on its own again (see OffFeet and AtEdge below). Away from the
// edge a juggle still drops where it did. The breakable columns some stages have meet all of these larger spheres against a
// juggled opponent at their own size, as on block (OwnSize below).
//
// It is all the game's own state, so two games online decide the same.
constexpr uint32_t kBoRaiCho = 0x14, kFrost = 0x0B, kKitana = 0x0F, kMavado = 0x0D, kNitara = 0x11;

struct Hit {
    const char* block;  // the block's first name
    uint32_t command;   // the strike's command in it
    int number;         // its hit in the string
    float grow;         // its spheres' radii, times (the hand's 0.125 at 2.5 becomes about 0.31)
    float last = 0.0f;  // on the strike's last test only, times this instead (0: the same)
    float edge = 0.0f;  // in every test on an opponent juggled at the arena's edge, times this instead (0: the same)
};
constexpr Hit kHits[] = {{"drunken_2", 0x688, 2, 2.5f, 4.0f},
                         {"drunken_2", 0x76C, 3, 2.5f, 4.0f},
                         {"drunken_2", 0x810, 4, 2.5f, 4.0f},
                         {"mizong_entry_2center", 0x1D4, 5, 2.5f, 4.0f}};
constexpr Hit kFrostHits[] = {{"tongbei_1", 0x2C8, 2, 2.5f, 6.0f, 14.0f},
                              {"tongbei_1", 0x498, 3, 2.5f, 0.0f, 14.0f},
                              {"tongbei_1", 0x550, 4, 2.5f, 0.0f, 14.0f},
                              {"yuanyang_entry_4", 0x20C, 5, 2.5f, 0.0f, 14.0f},
                              {"yuanyang_entry_4", 0xAB4, 6, 2.5f, 0.0f, 14.0f},
                              {"yuanyang_entry_4", 0x3B4, 7, 2.5f, 0.0f, 14.0f},
                              {"yuanyang_entry_4", 0x47C, 8, 3.5f, 0.0f, 16.0f},
                              // Yuan Yang's 4, 4, 1, 1 into the daggers
                              {"yuanyang_4", 0x9A4, 2, 2.5f, 0.0f, 14.0f},
                              {"yuanyang_4", 0x2A4, 3, 2.5f, 0.0f, 14.0f},
                              {"yuanyang_4", 0x36C, 4, 2.5f, 0.0f, 14.0f},
                              {"double_entry_1", 0x208, 5, 2.5f, 0.0f, 18.0f},
                              {"double_entry_1", 0x380, 6, 2.5f, 0.0f, 18.0f},
                              {"double_entry_1", 0x428, 7, 2.5f, 0.0f, 20.0f},
                              {"double_entry_1", 0x4C8, 8, 2.5f, 0.0f, 22.0f}};

// Kitana's string 1, 4, 4, style change (Eagle Claw into Ba Gua): the style change's own strike, the string's fourth hit
constexpr Hit kKitanaHits[] = {{"eagleclaw_1", 0x9EC, 2, 1.0f, 4.0f},
                               {"eagleclaw_1", 0xAE4, 3, 1.0f, 4.0f},
                               {"bagua_entry_1", 0x1A0, 4, 1.75f}};

// Kenshi's San Shou 2, 1: the 1, the string's second hit (2026-12-02). It landed in only one of his two mirror
// orientations: bit 17 of his control object's flags (fighter +0x28, +8) turns after every combo, and with it set the 1
// missed 8 of 24 opponents (Li Mei, Mavado, Scorpion, Shang Tsung, Johnny Cage, Cyrax, Sub-Zero, Mokap) from every
// distance the 2 lands at, so the string hit twice every other time. 1.25 still left Li Mei and Mavado, 1.4 Li Mei,
// 1.5 none: 1.75 for a margin, as Kitana's.
constexpr Hit kKenshiHits[] = {{"sanshu_2", 0x5AC, 2, 1.75f}};

// Nitara's string 1, 1, 1, style change and on (Leopard into Fu Jow Pai: 1, 1, 3, 3 or 1, 1, 3, style change or 1, 2): the
// 1 after the style change, the string's fifth hit. From some stance pairings it passed beside the reeling body of Jax, Hsu
// Hao and others at any distance; it takes up to about 2.2 times its spheres. Only on an opponent on its feet.
constexpr Hit kNitaraHits[] = {{"fujowpai_entry_1", 0x350, 5, 1.0f, 2.5f}};
// MKDA_TEST_BRANCH_GROW=<times> (tests): that size for all of these rows instead
const float g_test_branch = [] {
    const char* v = std::getenv("MKDA_TEST_BRANCH_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();
// MKDA_TEST_LAST_GROW=<times> (tests): that size on the last test of the rows that have one
const float g_test_last = [] {
    const char* v = std::getenv("MKDA_TEST_LAST_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// MKDA_TEST_EDGE_GROW=<times> (tests): that size for every `edge` one instead
const float g_test_edge = [] {
    const char* v = std::getenv("MKDA_TEST_EDGE_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// MKDA_TEST_JUGGLES=1 (tests): the strings and Nitara's hit for an opponent on its feet only on a launched one too
const bool g_test_juggles = [] {
    const char* v = std::getenv("MKDA_TEST_JUGGLES");
    return v && std::atoi(v) != 0;
}();

// whether the running strike is at its last test: sub_00054900 tests until the animation passes the strike's end frame,
// and clamps it there
bool LastTest(uint32_t self) {
    const uint32_t strike = kernel::R32(self + kCommand) - kStrikeSize, animation = kernel::R32(kAnimation);
    if (kernel::R32(strike) != kStrikeCommand || !animation || !mem::IsCommitted(animation + kAnimationFrame + 3)) return false;
    float frame, end;
    std::memcpy(&frame, kernel::HostPtr(animation + kAnimationFrame), sizeof frame);
    std::memcpy(&end, kernel::HostPtr(strike + 4), sizeof end);
    return frame >= end;
}

// Follow-up strikes: a strike in a block, made larger for its last test once the strike before it in the same block
// made contact (kept per side at each frame's top in guest memory, as a strike clears +0x154 when it starts) and the
// opponent still reels from it (the reel, in a combo) or, for one made larger on block too, still blocks (0x0Axx
// standing; 0x09xx crouching only for a strike blocked there too, so the larger spheres never reach a crouching
// fighter a standing-only strike passes over).
// All game state: a rollback restores it and both games of a match decide the same.
struct FollowUp {
    uint32_t character;    // whose
    const char* block;     // the block's first name
    uint32_t strike;       // the strike's command
    uint32_t after;        // the command after it (+0x9F8 through the strike)
    uint32_t reel;         // the reel the strike before it leaves a standing opponent in
    uint32_t hits;         // the strikes before it that must have made contact (on hit: the combo's hits, at least)
    bool on_block;         // larger after a blocked strike too
    bool crouch_block;     // blocked crouching too
    float grow;            // its last test's spheres, times
    uint32_t wall = 0;     // the state of an opponent the strike before it threw against a wall: larger there too (0: not)
    bool columns = false;  // the stage's columns meet the larger spheres at their own size (OwnSize below)
};
constexpr FollowUp kFollowUps[] = {
    // Bo' Rai Cho's Jojutsu 2, 4: the 4's first strike, after a 2 that hit. The 2 pushes the opponent back, and from its
    // longest reaches the 4 came out short of every fighter (it takes up to about 4.7 times its spheres), also of one the
    // 2 threw against a wall. Blocked, the game's own.
    {kBoRaiCho, "jojutsu_2", 0x548, 0x568, 0x0602, 1, false, false, 7.5f, 0x0601, true},
    {kMavado, "hooksword_3", 0x5B4, 0x5D4, 0x0600, 1, true, false, 7.5f},
};
// MKDA_TEST_FOLLOW_GROW=<times> (tests): that size instead
const float g_test_follow = [] {
    const char* v = std::getenv("MKDA_TEST_FOLLOW_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// guest memory, per side: bits 0-1 the contact of the strike before the follow-up, 2-3 of the one before that, 4 set
// while in a follow-up's strike
uint32_t g_first_contact = 0;
constexpr uint32_t kInStrike = 0x10;

// the follow-up the fighter strikes with (its script at the command after that strike), else none; `in_block`:
// attacking from a block that has one
const FollowUp* InFollowUp(uint32_t fighter, bool& in_block) {
    in_block = false;
    const uint32_t character = kernel::R32(fighter + kCharacterId);
    if (character != kBoRaiCho && character != kMavado) return nullptr;
    const uint32_t kind = kernel::R32(fighter + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return nullptr;
    const uint32_t block = kernel::R32(fighter + kBlock), at = kernel::R32(fighter + kCommand) - block;
    for (const FollowUp& f : kFollowUps) {
        if (f.character != character || !BlockIs(block, f.block)) continue;
        in_block = true;
        if (at == f.after) return &f;
    }
    return nullptr;
}

void FirstContactAtTop(uint64_t) {
    if (!g_first_contact) {  // at the first frame after boot, the same moment in both games of a match
        g_first_contact = mem::AllocContiguous(8, 0, 0xFFFFFFFF, 16);
        if (!g_first_contact) return;
        kernel::W32(g_first_contact, 0);
        kernel::W32(g_first_contact + 4, 0);
    }
    for (uint32_t fighter_at : kFighter) {
        const uint32_t f = kernel::R32(fighter_at);
        if (!f || !mem::IsCommitted(f)) continue;
        const uint32_t side = kernel::R32(f + kSideOf), word = g_first_contact + side * 4;
        if (side > 1) continue;
        bool in_block = false;
        const uint32_t was = kernel::R32(word);
        const FollowUp* s = InFollowUp(f, in_block);
        // a strike starting clears the contact, and with it the one before
        const uint32_t live = kernel::R32(f + kContact) & 3;
        const uint32_t earlier = !live ? 0 : was & kInStrike ? was & 3 : (was >> 2) & 3;
        const uint32_t now = !in_block ? 0 : s ? was | kInStrike : live | earlier << 2;
        if (now != was) kernel::W32(word, now);
    }
}
const bool g_first_contact_registered = (OnFrameStart(&FirstContactAtTop), true);

// whether this strike is a follow-up (then handled here)
bool FollowUpReach(X86Context& ctx, uint32_t self, uint32_t opp) {
    bool in_block = false;
    const FollowUp* s = InFollowUp(self, in_block);
    if (!s) return false;
    const uint32_t side = kernel::R32(self + kSideOf);
    const uint32_t word = g_first_contact && side <= 1 ? kernel::R32(g_first_contact + side * 4) : 0;
    const uint32_t contact = word & 3;
    if (s->hits >= 2 && !((word >> 2) & 3)) return true;
    const uint32_t state = kernel::R32(opp + kState);
    if (!(contact == 1 && (state == s->reel || (s->wall && state == s->wall)) && kernel::R32(opp + kComboHits) >= s->hits) &&
        !(contact == 2 && s->on_block &&
          ((state & 0xFF00) == 0x0A00 || (s->crouch_block && (state & 0xFF00) == 0x0900))))
        return true;
    // its last test: sub_00054900 tests until the animation passes the strike's end frame, and clamps it there
    const uint32_t block = kernel::R32(self + kBlock), animation = kernel::R32(kAnimation);
    if (kernel::R32(block + s->strike) != kStrikeCommand || !animation ||
        !mem::IsCommitted(animation + kAnimationFrame + 3))
        return true;
    float frame, end, scale;
    std::memcpy(&frame, kernel::HostPtr(animation + kAnimationFrame), sizeof frame);
    std::memcpy(&end, kernel::HostPtr(block + s->strike + 4), sizeof end);
    if (frame < end) return true;
    std::memcpy(&scale, kernel::HostPtr(ctx.esp + 8), sizeof scale);
    const float grow = g_test_follow > 0 ? g_test_follow : s->grow;
    LOGR_FIRST(32, "combos: follow-up %d: %d, %.2f (scale %.2f)", int(s - kFollowUps), int(contact), grow, scale);
    if (s->columns && g_grown) std::memcpy(kernel::HostPtr(g_grown), &grow, sizeof grow);
    scale *= grow;
    std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
    return true;
}

// Whether a fighter was knocked off its feet and has not moved on its own since. In the air is the game's own test,
// sub_000581F0, by which a hit's reaction (sub_0011B050) is one for the floor or for the air: states 0x605 and 0xC602, or
// its object going up or down (+0x98). Its last part, the pull down (+0x28), is left out, and so is a fighter thrown against
// a wall on its feet (0x0601): that one has the pull, and for a frame the speed, without leaving the floor. A launched
// opponent reels in 0x0600 like one on the floor, comes down in it and lies in it, its combo's count at 0, so what tells them
// apart is kept, per side, in guest memory from each frame's top: kOffFeet, and kEdge once it was at the arena's edge since.
uint32_t g_off_feet = 0;
constexpr uint32_t kOffFeet = 1, kEdge = 2;
constexpr uint32_t kAgainstWall = 0x601;
constexpr uint32_t kObject = 0x28, kObjectRise = 0x98;

bool InTheAir(uint32_t fighter) {
    const uint32_t state = kernel::R32(fighter + kState), object = kernel::R32(fighter + kObject);
    if (state == 0x605 || state == 0xC602) return true;
    if (state == kAgainstWall || !object || !mem::IsCommitted(object + kObjectRise + 3)) return false;
    float rise;
    std::memcpy(&rise, kernel::HostPtr(object + kObjectRise), sizeof rise);
    return rise != 0.0f;
}

// standing, crouching, walking, attacking, blocking or in a jump of its own
bool OnItsOwn(uint32_t state) {
    const uint32_t kind = state & 0xFF00;
    return state == 0 || kind == 0x0100 || kind == 0x2000 || kind == 0x1200 || kind == 0x1300 || kind == 0x0A00 ||
           kind == 0x0900 || kind == 0x3200 || kind == 0x6000 || kind == 0x6200;
}

// Whether a fighter is at the arena's edge, within 0.5 of where the game stops it: sub_0004BC10 holds a fighter's object
// inside the stage's walls (sub_0004C8F0: a closed line of them, 0x34 bytes each, the ends at +0x1C and +0x28), or inside a
// circle on a stage without any.
constexpr uint32_t kWalls = 0x2CE17C, kWallCount = 0x2CE148, kWallSize = 0x34, kRadius = 0x25B280;
constexpr float kAtEdge = 0.5f;

float F32(uint32_t at) {
    float v;
    std::memcpy(&v, kernel::HostPtr(at), sizeof v);
    return v;
}

bool AtEdge(uint32_t fighter) {
    const uint32_t object = kernel::R32(fighter + kObject);
    if (!object || !mem::IsCommitted(object + 0x8F)) return false;
    const float x = F32(object + 0x84), z = F32(object + 0x8C);
    const uint32_t walls = kernel::R32(kWalls), count = kernel::R32(kWallCount);
    if (!walls) {
        const float inside = F32(kRadius) - kAtEdge;
        return x * x + z * z > inside * inside;
    }
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t wall = walls + i * kWallSize;
        if (!mem::IsCommitted(wall) || !mem::IsCommitted(wall + kWallSize - 1)) return false;
        const float ax = F32(wall + 0x1C), az = F32(wall + 0x24), dx = F32(wall + 0x28) - ax, dz = F32(wall + 0x30) - az;
        const float length = dx * dx + dz * dz;
        float along = length > 0 ? ((x - ax) * dx + (z - az) * dz) / length : 0.0f;
        along = along < 0 ? 0.0f : along > 1 ? 1.0f : along;
        const float px = ax + along * dx - x, pz = az + along * dz - z;
        if (px * px + pz * pz < kAtEdge * kAtEdge) return true;
    }
    return false;
}

void OffFeetAtTop(uint64_t) {
    if (!g_off_feet) {  // at the first frame after boot, the same moment in both games of a match
        g_off_feet = mem::AllocContiguous(8, 0, 0xFFFFFFFF, 16);
        if (!g_off_feet) return;
        kernel::W32(g_off_feet, 0);
        kernel::W32(g_off_feet + 4, 0);
    }
    for (uint32_t side = 0; side < 2; side++) {
        const uint32_t f = kernel::R32(kFighter[side]), word = g_off_feet + side * 4, was = kernel::R32(word);
        uint32_t now = 0;
        if (f && mem::IsCommitted(f) && !OnItsOwn(kernel::R32(f + kState)) && (was || InTheAir(f)))
            now = kOffFeet | (was & kEdge || AtEdge(f) ? kEdge : 0);
        if (now != was) kernel::W32(word, now);
    }
}
const bool g_off_feet_registered = (OnFrameStart(&OffFeetAtTop), true);

bool OffFeet(uint32_t fighter) {
    for (uint32_t side = 0; side < 2; side++)
        if (g_off_feet && kernel::R32(kFighter[side]) == fighter && kernel::R32(g_off_feet + side * 4)) return true;
    return InTheAir(fighter);
}

// one off its feet that has been at the arena's edge since it left them
bool AtEdgeOffFeet(uint32_t fighter) {
    for (uint32_t side = 0; side < 2; side++)
        if (g_off_feet && kernel::R32(kFighter[side]) == fighter && kernel::R32(g_off_feet + side * 4) & kEdge) return true;
    return AtEdge(fighter);
}

// a strike of the tables above, for the fighters who have them
void BranchReach(X86Context& ctx, uint32_t self, uint32_t opp) {
    const uint32_t character = kernel::R32(self + kCharacterId);
    if (character != kBoRaiCho && character != kFrost && character != kKitana && character != kKenshi &&
        character != kNitara)
        return;
    // still reeling from the string's last hit
    if ((kernel::R32(opp + kState) & 0xFF00) != 0x0600 || !kernel::R32(opp + kComboHits)) return;
    const uint32_t block = kernel::R32(self + kBlock), command = kernel::R32(self + kCommand) - block;
    const Hit* const first = character == kFrost    ? kFrostHits
                             : character == kKitana ? kKitanaHits
                             : character == kKenshi ? kKenshiHits
                             : character == kNitara ? kNitaraHits
                                                    : kHits;
    const size_t count = character == kFrost    ? std::size(kFrostHits)
                         : character == kKitana ? std::size(kKitanaHits)
                         : character == kKenshi ? std::size(kKenshiHits)
                         : character == kNitara ? std::size(kNitaraHits)
                                                : std::size(kHits);
    for (size_t i = 0; i < count; i++) {
        const Hit& h = first[i];
        if (command != h.command || !BlockIs(block, h.block)) continue;
        if (character == kNitara && !g_test_juggles && OffFeet(opp)) {
            LOGR_FIRST(16, "combos: character %u, hit %d: the game's own spheres, the opponent is off its feet", character,
                       h.number);
            return;
        }
        const bool juggled = character == kFrost && OffFeet(opp), edge = juggled && h.edge > 0 && AtEdgeOffFeet(opp);
        float scale;
        std::memcpy(&scale, kernel::HostPtr(ctx.esp + 8), sizeof scale);
        float grow = g_test_branch > 0 ? g_test_branch : h.grow;
        if (h.last > 0 && LastTest(self)) grow = g_test_last > 0 ? g_test_last : h.last;
        if (edge) grow = g_test_edge > 0 ? g_test_edge : g_test_branch > 0 ? g_test_branch : h.edge;
        if (grow == 1.0f) return;
        LOGR_FIRST(32, "combos: character %u, hit %d: its spheres %.2f times larger (scale %.2f)%s", character, h.number,
                   grow, scale, edge ? ", juggled at the edge" : juggled ? ", juggled" : "");
        if (juggled && g_grown) std::memcpy(kernel::HostPtr(g_grown), &grow, sizeof grow);
        scale *= grow;
        std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
        return;
    }
}

}  // namespace

void BeforeHitTest(X86Context& ctx) {
    if (g_grown && kernel::R32(g_grown)) kernel::W32(g_grown, 0);
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!self || !opp) return;
    if (FollowUpReach(ctx, self, opp)) return;
    BranchReach(ctx, self, opp);
    if (!g_landed) return;
    uint32_t number = 0;
    float grow = 1.0f, on_block = 0.0f;
    bool every = false, on_feet = false;
    if (!InString(self, number, grow, &every, &on_feet, &on_block) || number < 2) return;
    const uint32_t side = kernel::R32(self + kSideOf);
    if (side > 1) return;
    const uint32_t kind = kernel::R32(opp + kState) & 0xFF00;
    const bool blocks = kind == kStandingBlock;
    if (blocks) {
        if (on_block <= 0 || !g_grown || !g_touched || !kernel::R32(g_touched + side * 4)) return;
        // not once the button is up, or the larger spheres would hit instead of being blocked
        if (!kernel::CallGuest(ctx, kWouldBlock, {})) return;
        grow = on_block;
        every = false;
    } else {
        if ((kernel::R32(g_landed + side * 4) & 0xFF) != number - 1) return;
        if (kind != 0x0600 || !kernel::R32(opp + kComboHits)) return;
        if (on_feet && !g_test_juggles && OffFeet(opp)) return;
    }
    // its last test: sub_00054900 tests until the animation passes the strike's end frame, and clamps it there
    const uint32_t strike = kernel::R32(self + kCommand) - kStrikeSize, animation = kernel::R32(kAnimation);
    if (kernel::R32(strike) != kStrikeCommand || !animation || !mem::IsCommitted(animation + kAnimationFrame + 3)) return;
    float frame, end, scale;
    std::memcpy(&frame, kernel::HostPtr(animation + kAnimationFrame), sizeof frame);
    std::memcpy(&end, kernel::HostPtr(strike + 4), sizeof end);
    if (frame < end && !every) return;
    if (g_test_grow > 0) grow = g_test_grow;
    if (blocks && g_test_block > 0) grow = g_test_block;
    if (grow <= 1.0f) return;
    std::memcpy(&scale, kernel::HostPtr(ctx.esp + 8), sizeof scale);
    LOGR_FIRST(32, "combos: character %u, strike %u: its test at %.1f of %.1f %.2f times larger%s", kernel::R32(self + kCharacterId),
               number, frame, end, grow, blocks ? ", blocking" : "");
    if (blocks) std::memcpy(kernel::HostPtr(g_grown), &grow, sizeof grow);
    scale *= grow;
    std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
}

// A sphere of the strike made larger on block or in a juggle, before the stage's columns are tested against it
// (sub_00048A80 does so for each sphere, then tests it against the body): its own size for that. Returns the size to put
// back, 0 none.
float OwnSize(const X86Context& ctx) {
    if (!g_grown || !kernel::R32(g_grown) || kernel::R32(ctx.esp) != kSphereTest) return 0.0f;
    const uint32_t radius = kernel::R32(ctx.esp + 8) + 0xC;
    float grown, own;
    std::memcpy(&grown, kernel::HostPtr(radius), sizeof grown);
    std::memcpy(&own, kernel::HostPtr(g_grown), sizeof own);
    own = grown / own;
    std::memcpy(kernel::HostPtr(radius), &own, sizeof own);
    return grown;
}

// After it: the larger size again. A column that broke on the opponent has hit it already (the strike's contact is
// set): then this sphere and the ones after it stay their own size for the body too.
void LargerAgain(uint32_t sphere, float grown) {
    if (grown <= 0) return;
    const uint32_t self = kernel::R32(kSelf);
    if (self && kernel::R32(self + kContact)) {
        float times, r;
        std::memcpy(&times, kernel::HostPtr(g_grown), sizeof times);
        kernel::W32(g_grown, 0);
        LOGR_FIRST(32, "combos: a column broke on the opponent, the strike's own size (%.3f)", grown / times);
        const uint32_t shape = kShape[kernel::R32(self + kSideOf) & 1];
        const uint32_t end = kernel::R32(shape + 8) + kernel::R32(shape + 0x1C) * kSphereSize;
        for (uint32_t at = sphere + kSphereSize; at < end; at += kSphereSize) {
            std::memcpy(&r, kernel::HostPtr(at + 0xC), sizeof r);
            r /= times;
            std::memcpy(kernel::HostPtr(at + 0xC), &r, sizeof r);
        }
        return;
    }
    std::memcpy(kernel::HostPtr(sphere + 0xC), &grown, sizeof grown);
}

}  // namespace mkda::combos

// The stage's columns against a sphere: 1 when it touches one, which then breaks (sub_00020A30 hits the fighter beside
// it for 0.05, level 2: never blocked)
X86_EXTERN_FUNC(__imp__sub_0004AF40);
X86_FUNC(sub_0004AF40) {
    const uint32_t sphere = kernel::R32(ctx.esp + 8);
    const float grown = mkda::combos::OwnSize(ctx);
    __imp__sub_0004AF40(ctx, base);
    mkda::combos::LargerAgain(sphere, grown);
}
