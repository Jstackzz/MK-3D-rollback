// Bo' Rai Cho's string 2, 2, 1, 1, style change (Mi Zong into Drunken Fist; MK3D Online 0.1.22): once its first hit
// lands, the other four land too, on every opponent. Each hit pushes the opponent back, and started from the first
// hit's longer reaches the later hits came out short (of Scorpion, Mavado and others): the string stopped at 2 to 4
// hits.
//
// A strike tests its attack in each frame of its window with sub_000547B0(kind, scale, reach): sub_000483D0 puts
// spheres along the striking limb, from the list 0x25B18C[kind] (kinds 6 and 7, the arms: five bones each) and the
// table at 0x2324A8 (the hand's radius 0.125), their radii times scale, and they are tested against the other
// fighter. (A reach adds one more sphere past the limb's end along its last bone, which for this string's upright
// palm strikes points up, not at the opponent.) A fighter's move runs a script from a block of its style's moves
// (+0x9F0), and +0x9F8 is the command it is at, the same through a strike's whole window: the string's hits 2 to 4
// strike from commands +0x688, +0x76C and +0x810 of the block whose names start "drunken_2", its style change hit
// from +0x1D4 of the one that starts "mizong_entry_2center".
//
// Those strikes' spheres are larger while the opponent still reels from the string's last hit (a hit reaction,
// 0x06xx, in a combo); blocked, or out of the reaction, they test as the game made them. It is all the game's own
// state, so two games online decide the same.
//
// Frost's string 1, 1, 2, 2, style change, 4, 1 and the 1s after it (Tong Bei into Yuan Yang, 8 hits): the same. Its second
// hit fell short of Mavado, Hsu Hao and Kung Lao from further off, its seventh of Li Mei and its eighth of Kenshi, Moloch,
// Quan Chi, Mavado and Drahmin from one side of the arena or the other, so the strikes from its second on are larger too
// while the opponent reels.
//
// Her Yuan Yang string 4, 4, 1, 1, style change and the 1s after it (into the ice daggers, 8 hits; MK3D Online 1.0.10): the
// same. Its third hit, the first 1, reaches about 1.24: a start a few hundredths further off (what the fight before it
// left) and it missed, the opponent stood up and the rest began a new combo (the user's clip, against Li Mei: 2 hits,
// then 5). Its strikes from the second on, the daggers' too, are larger while the opponent reels.
//
// Jax's string ... 4, 4, style change (Judo into tonfa), its two swings: a juggle. Once the Judo 4 starts, the kicks and
// the swings come on fixed frames, and each only reaches the falling opponent at the right height (7 of 70 timings of
// the launch and the 4 landed all 10 hits, on Frost). MK3D Online 0.1.29 to 1.0.11 made those strikes' spheres 2.5 times
// larger (the first kick) and 4.5 times (the rest) while the opponent reels; 1.0.12 took that out. Since 1.0.21 they
// are 2% of that growth: 1 + 0.02 x 1.5 = 1.03 times and 1 + 0.02 x 3.5 = 1.07 times (DA test 32). His early button
// after the style change stays the Xbox game's (noinfinites.cpp: 2% of its 20 frames is no whole frame).
//
// A fighter slipping in Bo' Rai Cho's Puke Puddle cannot block (MK3D Online 0.1.24). The slip (state 0x4207, the
// scripted reaction 0x11AE80) sets the slipping fighter's +0x15C, which keeps a hit from being blocked, until it
// stands again. The end of the other fighter's move (sub_000558E0, the recovery 0x55AC0) or of its reaction's
// script (command sub_0011DBA0) clears it through sub_00057DA0. When Bo is hit as the puke leaves him (a trade),
// his reaction ends after the slip began, and the slipping fighter blocked his follow-up. Now the slip keeps it.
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

X86_EXTERN_FUNC(__imp__sub_00057DA0);
X86_EXTERN_FUNC(__imp__sub_000E6950);

namespace mkda::combos {
namespace {

constexpr uint32_t kSelf = 0x320A18, kOpponent = 0x320A0C;  // the fighter whose task runs, the other one
constexpr uint32_t kCharacterId = 0x144, kState = 0x194, kComboHits = 0x1A0;
constexpr uint32_t kBlock = 0x9F0, kCommand = 0x9F8;  // its move's script block, the command it is at
constexpr uint32_t kBoRaiCho = 0x14, kJax = 0x01, kFrost = 0x0B, kKitana = 0x0F, kKenshi = 0x05, kMavado = 0x0D;
constexpr uint32_t kPuddleSlip = 0x4207;  // slipping in Bo' Rai Cho's puddle

struct Hit {
    const char* block;  // the block's first name
    uint32_t command;   // the strike's command in it
    int number;         // its hit in the string
    float grow;         // its spheres' radii, times (the hand's 0.125 at 2.5 becomes about 0.31)
};
constexpr Hit kHits[] = {{"drunken_2", 0x688, 2, 2.5f},
                         {"drunken_2", 0x76C, 3, 2.5f},
                         {"drunken_2", 0x810, 4, 2.5f},
                         {"mizong_entry_2center", 0x1D4, 5, 2.5f}};
constexpr Hit kFrostHits[] = {{"tongbei_1", 0x2C8, 2, 2.5f},
                              {"tongbei_1", 0x498, 3, 2.5f},
                              {"tongbei_1", 0x550, 4, 2.5f},
                              {"yuanyang_entry_4", 0x20C, 5, 2.5f},
                              {"yuanyang_entry_4", 0xAB4, 6, 2.5f},
                              {"yuanyang_entry_4", 0x3B4, 7, 2.5f},
                              {"yuanyang_entry_4", 0x47C, 8, 2.5f},
                              // Yuan Yang's 4, 4, 1, 1 into the daggers
                              {"yuanyang_4", 0x9A4, 2, 2.5f},
                              {"yuanyang_4", 0x2A4, 3, 2.5f},
                              {"yuanyang_4", 0x36C, 4, 2.5f},
                              {"double_entry_1", 0x208, 5, 2.5f},
                              {"double_entry_1", 0x380, 6, 2.5f},
                              {"double_entry_1", 0x428, 7, 2.5f},
                              {"double_entry_1", 0x4C8, 8, 2.5f}};
// 2% of the growth 0.1.29 gave (2.5 and 4.5 times)
constexpr Hit kJaxHits[] = {{"judo_4", 0x78C, 1, 1.03f},
                            {"judo_4", 0x840, 1, 1.03f},
                            {"judo_4", 0x860, 2, 1.07f},
                            {"tonfa_entry_4neutral", 0x170, 3, 1.07f},
                            {"tonfa_entry_4neutral", 0x240, 4, 1.07f},
                            {"tonfa_entry_4neutral", 0x264, 4, 1.07f}};

// Kitana's string 1, 4, 4, style change (Eagle Claw into Ba Gua): the style change's own strike, the string's fourth hit
constexpr Hit kKitanaHits[] = {{"bagua_entry_1", 0x1A0, 4, 1.75f}};
// MKDA_TEST_KITANA_GROW=<times> (tests): that growth instead, to find the smallest that lands
const float g_test_kitana = [] {
    const char* v = std::getenv("MKDA_TEST_KITANA_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// Kenshi's San Shou 2, 1: the 1, the string's second hit (2026-12-02). It landed in only one of his two mirror
// orientations: bit 17 of his control object's flags (fighter +0x28, +8) turns after every combo, and with it set the 1
// missed 8 of 24 opponents (Li Mei, Mavado, Scorpion, Shang Tsung, Johnny Cage, Cyrax, Sub-Zero, Mokap) from every
// distance the 2 lands at, so the string hit twice every other time. 1.25 still left Li Mei and Mavado, 1.4 Li Mei,
// 1.5 none: 1.75 for a margin, as Kitana's.
constexpr Hit kKenshiHits[] = {{"sanshu_2", 0x5AC, 2, 1.75f}};
// MKDA_TEST_KENSHI_GROW=<times> (tests): that growth instead
const float g_test_kenshi = [] {
    const char* v = std::getenv("MKDA_TEST_KENSHI_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

bool BlockIs(uint32_t block, const char* name) {
    const uint32_t n = uint32_t(std::strlen(name)) + 1;  // with its zero
    return mem::IsCommitted(block) && mem::IsCommitted(block + n - 1) &&
           std::memcmp(kernel::HostPtr(block), name, n) == 0;
}

// Kenshi's Tai Chi 2 and away 1: the opponent near, on the ground and standing, reeling or blocking
struct Near {
    const char* block;   // the block's first name
    uint32_t after;      // the command after its strike (+0x9F8 through the strike)
    bool crouch_block;   // crouch blocking too
    float grow;          // its spheres' radii, times
};
constexpr Near kKenshiNear[] = {{"taichi_2", 0x684, false, 1.75f}, {"taichi_1_away", 0x530, true, 3.0f}};
constexpr float kNear = 1.2f, kOffGround = 0.1f;  // the fighters at most this far apart, the opponent this high above
constexpr uint32_t kControlObject = 0x28, kPlace = 0x84;  // a fighter's control object, its x, height, z

// whether this strike is one of those (then handled here)
bool KenshiNear(X86Context& ctx, uint32_t self, uint32_t opp) {
    const uint32_t block = kernel::R32(self + kBlock), command = kernel::R32(self + kCommand) - block;
    const Near* n = nullptr;
    for (const Near& k : kKenshiNear)
        if (command == k.after && BlockIs(block, k.block)) n = &k;
    if (!n) return false;
    const uint32_t state = kernel::R32(opp + kState) & 0xFF00;
    if (state != 0 && state != 0x0600 && state != 0x0A00 && !(n->crouch_block && state == 0x0900)) return true;
    const uint32_t a = kernel::R32(self + kControlObject), b = kernel::R32(opp + kControlObject);
    if (!a || !b || !mem::IsCommitted(a + kPlace + 11) || !mem::IsCommitted(b + kPlace + 11)) return true;
    float p[3], q[3];
    std::memcpy(p, kernel::HostPtr(a + kPlace), sizeof p);
    std::memcpy(q, kernel::HostPtr(b + kPlace), sizeof q);
    const float dx = q[0] - p[0], dz = q[2] - p[2];
    if (dx * dx + dz * dz > kNear * kNear || q[1] - p[1] > kOffGround) return true;
    float scale;
    std::memcpy(&scale, kernel::HostPtr(ctx.esp + 8), sizeof scale);
    const float grow = g_test_kenshi > 0 ? g_test_kenshi : n->grow;
    LOGR_FIRST(16, "combos: Kenshi %d: %.2f (scale %.2f)", int(n - kKenshiNear), grow, scale);
    scale *= grow;
    std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
    return true;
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
};
constexpr FollowUp kFollowUps[] = {
    {kBoRaiCho, "drunken_3", 0xDE4, 0xE04, 0x0602, 1, false, false, 10.0f},
    {kBoRaiCho, "jojutsu_2", 0x548, 0x568, 0x0602, 1, true, true, 7.5f},
    {kBoRaiCho, "jojutsu_2", 0x7F0, 0x810, 0x0602, 2, true, false, 9.0f},
    {kMavado, "hooksword_3", 0x5B4, 0x5D4, 0x0600, 1, true, false, 7.5f},
};
constexpr uint32_t kStrikeCommand = 0x0107008A;  // 0x8A: top byte 1, 7 argument words, the first its end frame
constexpr uint32_t kAnimation = 0x3209FC, kAnimationFrame = 0x34;  // the running fighter's animation, its frame
constexpr uint32_t kContact = 0x154;  // a fighter's strike's contact: 0 none, 1 hit, 2 blocked
constexpr uint32_t kSideOf = 0x148;   // a fighter's side, 0 or 1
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

// A move whose recovery gives the block and the move gate the same time: the block opens kBlockSooner frames before
// the gate. Seen at a frame's top after the recovery set both (equal, still ahead); once moved they differ, so it moves
// once. The gate stays. Game state only: a rollback restores it and both games of a match decide the same.
constexpr uint32_t kGameFrames = 0x42A8A0;            // the game's frame count
constexpr uint32_t kBlockFrom = 0x160, kGate = 0x168;  // no block before this frame, no new move before this one
constexpr char kSoonerBlock[] = "belly_vomit";
constexpr uint32_t kBlockSooner = 13;

void SoonerBlockAtTop(uint64_t) {
    for (uint32_t fighter_at : kFighter) {
        const uint32_t f = kernel::R32(fighter_at);
        if (!f || !mem::IsCommitted(f) || kernel::R32(f + kCharacterId) != kBoRaiCho) continue;
        const uint32_t kind = kernel::R32(f + kState) & 0xFF00;
        if (kind != 0x1200 && kind != 0x1300) continue;
        const uint32_t from = kernel::R32(f + kBlockFrom), now = kernel::R32(kGameFrames);
        if (from != kernel::R32(f + kGate) || from <= now + kBlockSooner || !BlockIs(kernel::R32(f + kBlock), kSoonerBlock))
            continue;
        kernel::W32(f + kBlockFrom, from - kBlockSooner);
        LOGR_FIRST(8, "combos: block %u frames sooner (gate %u)", kBlockSooner, from - now);
    }
}
const bool g_sooner_block_registered = (OnFrameStart(&SoonerBlockAtTop), true);

// A move whose windup plays faster: its start command (opcode 0x75, sub_000E6950: the animation's speed, then a wait
// until the animation passes a frame) runs at kWindupTimes the script's speed, and as it returns the animation
// goes on at the script's own. It passes the same animation frames, a few game frames sooner: the strike, its reach
// and all after it are the game's. Game state only (the speed is an argument and the animation's), so a rollback and
// both games of a match decide the same.
constexpr char kWindupFaster[] = "mizong_4_away";
constexpr uint32_t kWindupNext = 0x744;    // the command after the start command, where the script is while it runs
constexpr uint32_t kWindupSpeed = 0x730;   // the start command's speed in the script
constexpr float kWindupTimes = 13.0f / 11.0f;  // ends at the animation frame the game's does
constexpr uint32_t kSpeedArgument = 0x10;  // sub_000E6950's fourth argument, from the stack pointer as it is called
constexpr uint32_t kAnimationSpeed = 0x40;

// the fighter whose task runs is in that start command; its script block, else 0
uint32_t InWindup() {
    const uint32_t self = kernel::R32(kSelf);
    if (!self || !mem::IsCommitted(self) || kernel::R32(self + kCharacterId) != kBoRaiCho) return 0;
    const uint32_t block = kernel::R32(self + kBlock);
    if (kernel::R32(self + kCommand) - block != kWindupNext || !BlockIs(block, kWindupFaster) ||
        !mem::IsCommitted(block + kWindupSpeed + 3))
        return 0;
    return block;
}

uint32_t Bits(float v) {
    uint32_t w;
    std::memcpy(&w, &v, sizeof w);
    return w;
}

float Float(uint32_t w) {
    float v;
    std::memcpy(&v, &w, sizeof v);
    return v;
}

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
    if (!(contact == 1 && state == s->reel && kernel::R32(opp + kComboHits) >= s->hits) &&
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
    scale *= grow;
    std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
    return true;
}

}  // namespace

void BeforeHitTest(X86Context& ctx) {
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!self || !opp) return;
    if (FollowUpReach(ctx, self, opp)) return;
    const uint32_t character = kernel::R32(self + kCharacterId);
    if (character != kBoRaiCho && character != kJax && character != kFrost && character != kKitana &&
        character != kKenshi)
        return;
    if (character == kKenshi && KenshiNear(ctx, self, opp)) return;
    // still reeling from the string's last hit
    if ((kernel::R32(opp + kState) & 0xFF00) != 0x0600 || !kernel::R32(opp + kComboHits)) return;
    const uint32_t block = kernel::R32(self + kBlock), command = kernel::R32(self + kCommand) - block;
    const Hit* const first = character == kJax      ? kJaxHits
                             : character == kFrost  ? kFrostHits
                             : character == kKitana ? kKitanaHits
                             : character == kKenshi ? kKenshiHits
                                                    : kHits;
    const size_t count = character == kJax      ? std::size(kJaxHits)
                         : character == kFrost  ? std::size(kFrostHits)
                         : character == kKitana ? std::size(kKitanaHits)
                         : character == kKenshi ? std::size(kKenshiHits)
                                                : std::size(kHits);
    for (size_t i = 0; i < count; i++) {
        const Hit& h = first[i];
        if (command != h.command || !BlockIs(block, h.block)) continue;
        float scale;
        std::memcpy(&scale, kernel::HostPtr(ctx.esp + 8), sizeof scale);
        const float grow = character == kKitana && g_test_kitana > 0   ? g_test_kitana
                           : character == kKenshi && g_test_kenshi > 0 ? g_test_kenshi
                                                                       : h.grow;
        LOGR_FIRST(16, "combos: %s string, hit %d: its spheres %.2f times larger (scale %.2f)",
                   character == kJax      ? "Jax's"
                   : character == kFrost  ? "Frost's"
                   : character == kKitana ? "Kitana's"
                   : character == kKenshi ? "Kenshi's"
                                          : "Bo' Rai Cho's",
                   h.number, grow, scale);
        scale *= grow;
        std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
        return;
    }
}

}  // namespace mkda::combos

// the fighter whose task runs lets the other one block again: not while the other one slips in the puddle
X86_FUNC(sub_00057DA0) {
    using namespace mkda::combos;
    const uint32_t opp = kernel::R32(kOpponent);
    if (opp && kernel::R32(opp + kState) == kPuddleSlip) {
        LOGR_FIRST(8, "combos: the opponent slips in the puddle: it still cannot block");
        ctx.eax = opp;  // as the game's own leaves it
        ctx.esp += 4;   // ret
        return;
    }
    __imp__sub_00057DA0(ctx, base);
}

// a move's start command: see kWindupFaster
X86_FUNC(sub_000E6950) {
    using namespace mkda::combos;
    const uint32_t block = InWindup();
    if (block && kernel::R32(ctx.esp + kSpeedArgument) == kernel::R32(block + kWindupSpeed))
        kernel::W32(ctx.esp + kSpeedArgument, Bits(Float(kernel::R32(block + kWindupSpeed)) * kWindupTimes));
    __imp__sub_000E6950(ctx, base);
    if (InWindup()) {
        const uint32_t animation = kernel::R32(kAnimation);
        if (animation && mem::IsCommitted(animation + kAnimationSpeed + 3))
            kernel::W32(animation + kAnimationSpeed, kernel::R32(InWindup() + kWindupSpeed));
    }
}
