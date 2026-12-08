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
// Bo' Rai Cho's Drunken Fist 3, 2 (3DO 2.0.12; the owner asked that its 2 never miss after a 3 from its longest
// reach). Both hits run in the block "drunken_3": the 3 strikes from command +0xB20 (active on frames 15
// to 17, as the frame data counts), the 2 from +0xDE4 (+0x9F8 is +0xE04 through it; frames 30 to 34, its test running
// until the animation reaches 14). The 3 pushes the opponent back and Bo steps in through the 2, which from most of the
// 3's reach lands on its last frame. From the far part of it (the 3 landing on its last frames) the opponent is still
// too far there and the 2 missed, in both of Bo's mirror orientations (bit 17 of his control object's flags, which
// turns after every combo; with it set a little sooner, as with Kenshi's San Shou 2, 1 below): from the 3's longest
// reach the 2 needed up to 5.1 times its spheres' size (Jax; Raiden 5.0, Scorpion 4.7, Quan Chi of the owner's clip
// 2.8). Now, once the 3 has made contact, the 2's last test is made with its spheres 10 times larger: the 2 that would
// have missed lands there, or is blocked there if the 3 was blocked, on its last frame as a 2 from most of the 3's
// reach does on its own, so the string's frames, damage and advantage stay the game's; a 2 that reaches on its own
// lands as before. 10 leaves room for a 3 that reaches further: with bo-3-range's 3 (the other fighter's body 0.22
// nearer for its test, 7 to 15% more reach) the 2 needed up to 6.7 (Raiden, Jax), with 0.44 up to 8.8 (Jax); on
// block 3.5 at most. Its condition: the 3's contact, kept per side at each frame's top in guest memory
// (the 2's strike clears the contact word as it starts), and the opponent still reeling from it (hit) or still blocking
// standing (blocked). Blocked or not is the game's own rule as ever (sub_00054710 asks sub_00057F30 whatever the
// spheres' size). It is all game state, so a rollback puts it back and two games online decide the same.
//
// A fighter slipping in Bo' Rai Cho's Puke Puddle cannot block (MK3D Online 0.1.24). The slip (state 0x4207, the
// scripted reaction 0x11AE80) sets the slipping fighter's +0x15C, which keeps a hit from being blocked, until it
// stands again. The end of the other fighter's move (sub_000558E0, the recovery 0x55AC0) or of its reaction's
// script (command sub_0011DBA0) clears it through sub_00057DA0. When Bo is hit as the puke leaves him (a trade),
// his reaction ends after the slip began, and the slipping fighter blocked his follow-up. Now the slip keeps it.
#include "game/combos.h"

#include <cmath>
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

namespace mkda::combos {
namespace {

constexpr uint32_t kSelf = 0x320A18, kOpponent = 0x320A0C;  // the fighter whose task runs, the other one
constexpr uint32_t kCharacterId = 0x144, kState = 0x194, kComboHits = 0x1A0;
constexpr uint32_t kBlock = 0x9F0, kCommand = 0x9F8;  // its move's script block, the command it is at
constexpr uint32_t kBoRaiCho = 0x14, kJax = 0x01, kFrost = 0x0B, kKitana = 0x0F, kKenshi = 0x05;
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

// Bo' Rai Cho's Drunken Fist 3, 2 (see the top): in the block "drunken_3", the 2's strike command (0x8A: top byte 1,
// 7 argument words, the first its end frame), the command after it, the reel the 3 leaves a standing opponent in, and
// the growth of the 2's last test (the most it needed: 5.1 against Jax from the 3's longest reach, 6.7 and 8.8 with
// the 3 reaching 0.22 and 0.44 further)
constexpr char kThreeTwoBlock[] = "drunken_3";
constexpr uint32_t kThreeTwoStrike = 0xDE4, kThreeTwoAfter = 0xE04, kStrikeCommand = 0x0107008A;
constexpr uint32_t kThreeReel = 0x0602;
constexpr float kThreeTwoGrow = 10.0f;
constexpr uint32_t kAnimation = 0x3209FC, kAnimationFrame = 0x34;  // the running fighter's animation, its frame
constexpr uint32_t kContact = 0x154;  // a fighter's strike's contact: 0 none (a strike starts there), 1 hit, 2 blocked
constexpr uint32_t kSideOf = 0x148;   // a fighter's side, 0 or 1
// MKDA_TEST_BO_THREE_TWO_GROW=<times> (tests): that growth instead
const float g_test_three_two = [] {
    const char* v = std::getenv("MKDA_TEST_BO_THREE_TWO_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// guest memory: per side, the contact the 3 of the 3, 2 made (0 none, 1 hit, 2 blocked)
uint32_t g_three_contact = 0;

// Bo' Rai Cho attacking from the block "drunken_3": `at`, the command after the one his script is at, from its name
bool InThreeTwo(uint32_t fighter, uint32_t& at) {
    if (kernel::R32(fighter + kCharacterId) != kBoRaiCho) return false;
    const uint32_t kind = kernel::R32(fighter + kState) & 0xFF00;
    const uint32_t block = kernel::R32(fighter + kBlock);
    if ((kind != 0x1200 && kind != 0x1300) || !BlockIs(block, kThreeTwoBlock)) return false;
    at = kernel::R32(fighter + kCommand) - block;
    return true;
}

// at each frame's top: the 3's contact until the 2's strike starts (and clears the contact word), then kept
void ThreeContactAtTop(uint64_t) {
    if (!g_three_contact) {  // at the first frame after boot, the same moment in both games of a match
        g_three_contact = mem::AllocContiguous(8, 0, 0xFFFFFFFF, 16);
        if (!g_three_contact) return;
        kernel::W32(g_three_contact, 0);
        kernel::W32(g_three_contact + 4, 0);
    }
    for (uint32_t fighter_at : kFighter) {
        const uint32_t f = kernel::R32(fighter_at);
        if (!f || !mem::IsCommitted(f)) continue;
        const uint32_t side = kernel::R32(f + kSideOf), word = g_three_contact + side * 4;
        uint32_t at = 0;
        if (side > 1) continue;
        const uint32_t was = kernel::R32(word);
        const uint32_t now = !InThreeTwo(f, at) ? 0 : at < kThreeTwoAfter ? kernel::R32(f + kContact) : was;
        if (now != was) kernel::W32(word, now);
    }
}
const bool g_three_contact_registered = (OnFrameStart(&ThreeContactAtTop), true);

// Bo' Rai Cho's 3, 2: whether this strike is its 2, its last test made larger when the 3 made contact and the opponent
// still reels from it (0x602, the reel the 3 left it in, in a combo) or still blocks standing (0x0Axx). Any other state
// is left to the game, a crouching block (0x09xx) among them: the 2 (level 0) is blocked standing only, and its larger
// spheres must not reach a crouching blocker.
bool ThreeTwo(X86Context& ctx, uint32_t self, uint32_t opp) {
    uint32_t at = 0;
    if (!InThreeTwo(self, at) || at != kThreeTwoAfter) return false;
    const uint32_t side = kernel::R32(self + kSideOf);
    const uint32_t contact = g_three_contact && side <= 1 ? kernel::R32(g_three_contact + side * 4) : 0;
    const uint32_t state = kernel::R32(opp + kState);
    if (!(contact == 1 && state == kThreeReel && kernel::R32(opp + kComboHits)) &&
        !(contact == 2 && (state & 0xFF00) == 0x0A00))
        return true;
    // its last test: sub_00054900 tests until the animation passes the strike's end frame, and clamps it there for that
    // test
    const uint32_t block = kernel::R32(self + kBlock), animation = kernel::R32(kAnimation);
    if (kernel::R32(block + kThreeTwoStrike) != kStrikeCommand || !animation ||
        !mem::IsCommitted(animation + kAnimationFrame + 3))
        return true;
    float frame, end, scale;
    std::memcpy(&frame, kernel::HostPtr(animation + kAnimationFrame), sizeof frame);
    std::memcpy(&end, kernel::HostPtr(block + kThreeTwoStrike + 4), sizeof end);
    if (frame < end) return true;
    std::memcpy(&scale, kernel::HostPtr(ctx.esp + 8), sizeof scale);
    const float grow = g_test_three_two > 0 ? g_test_three_two : kThreeTwoGrow;
    LOGR_FIRST(16, "combos: Bo' Rai Cho's 3, 2: the 3 %s, the 2's last test %.2f times larger (scale %.2f)",
               contact == 1 ? "hit" : "was blocked", grow, scale);
    scale *= grow;
    std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
    return true;
}

}  // namespace

void BeforeHitTest(X86Context& ctx) {
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!self || !opp) return;
    if (ThreeTwo(ctx, self, opp)) return;  // Bo' Rai Cho's Drunken Fist 3, 2: its own rule (above)
    const uint32_t character = kernel::R32(self + kCharacterId);
    if (character != kBoRaiCho && character != kJax && character != kFrost && character != kKitana &&
        character != kKenshi)
        return;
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

// Bo' Rai Cho's Drunken Fist 3 (3DO 2.0.12; the owner: "increase te range of his bo rai cho 3 in drunkin fist by ten
// percent"): his standing 3, a leaning push kick, connects from 10% farther. It is the script block "drunken_3" (both
// costumes' scripts are the same), its one strike tested from command +0xB40 with kind 9, one leg's hip, knee, ankle
// and foot (the 3 that starts his 3, 2 and 3, 3 is this strike too). A reach (sub_000483D0) would add a sphere past the
// foot along its last bone, which in this kick points up, not at the opponent; so for this strike's hit test the other
// fighter's body spheres stand `further` nearer along the way Bo faces (his control object's yaw), level, and are put
// back as they were, to the bit, once it is done: as if the kick went that much further forward, no wider. The kick,
// Bo and his test against the arena's objects are the game's; only how far it reaches the other fighter changes, not
// its startup, active frames, recovery, damage or animation. It is the game's own state (the yaw's sine and cosine as
// the game's own fsin and fcos take them), so two games online decide the same.
// 0.242 is a tenth of how far apart (roots) the 3 connected from at most, 2.419 on average over Quan Chi, Li Mei, Jax
// and Drahmin from both sides (2.18 to 2.62). Measured after, one search a side: 0.18 to 0.28 farther (the edge moves
// by a few hundredths with the idle animations; Jax's by up to 0.4, his searches 0.46 and 0.03), 0.23 on average,
// about as much when blocked; 4 tries a distance put Quan Chi's and Jax's edges 0.20 to 0.25 farther (to 0.05).
// Mi Zong's 3 reaches as far as before.
namespace {

struct Reach {
    const char* block;  // the block's first name
    uint32_t command;   // the strike's command in it
    float further;      // how much nearer the other fighter's body stands for the strike's test
};
constexpr Reach kBoThree = {"drunken_3", 0xB40, 0.242f};
// MKDA_TEST_BO_THREE=<units> (tests): that much instead (0: the game's own reach)
const float g_test_bo_three = [] {
    const char* v = std::getenv("MKDA_TEST_BO_THREE");
    return v ? float(std::atof(v)) : -1.0f;
}();
constexpr uint32_t kFighters[2] = {0x2EA540, 0x2EA544};
// each fighter's spheres (sub_0004A120: the first fighter's, the second's): +0x04 the body's, +0x18 how many; 0x84
// bytes each, the centre at +0x44 (x, y, z)
constexpr uint32_t kShapes[2] = {0x25B210, 0x25B248};
constexpr uint32_t kBodyArray = 0x04, kBodyCount = 0x18, kSphere = 0x84, kCentre = 0x44;
constexpr uint32_t kBodyPoint = 0xA28;  // a fighter's body point (x, y, z), recomputed every frame
// a fighter's control object and its id after the pointer; in the object the id at +4 and the yaw at +0xA8 (the game's
// atan2 of x over z: 0 faces +z, pi / 2 faces +x)
constexpr uint32_t kControl = 0x28, kControlId = 0x2C, kYaw = 0xA8;

float F32(uint32_t va) {
    const uint32_t w = kernel::R32(va);
    float f;
    std::memcpy(&f, &w, sizeof f);
    return f;
}

uint32_t Bits(float f) {
    uint32_t w;
    std::memcpy(&w, &f, sizeof w);
    return w;
}

}  // namespace

FartherReach::FartherReach() {
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!self || !opp || kernel::R32(self + kCharacterId) != kBoRaiCho) return;
    const uint32_t block = kernel::R32(self + kBlock);
    if (kernel::R32(self + kCommand) - block != kBoThree.command || !BlockIs(block, kBoThree.block)) return;
    const float further = g_test_bo_three >= 0 ? g_test_bo_three : kBoThree.further;
    // the spheres the test takes for the other fighter's (sub_00048A80): those that are not the striker's
    const uint32_t shape = self == kernel::R32(kFighters[0])   ? kShapes[1]
                           : self == kernel::R32(kFighters[1]) ? kShapes[0]
                                                               : 0;
    if (!shape || !(further > 0)) return;
    const uint32_t array = kernel::R32(shape + kBodyArray), count = kernel::R32(shape + kBodyCount);
    if (!array || !count || count > kMost || !mem::IsCommitted(array) || !mem::IsCommitted(array + count * kSphere - 1))
        return;
    const uint32_t control = kernel::R32(self + kControl);
    if (!control || !mem::IsCommitted(control) || !mem::IsCommitted(control + kYaw + 3) ||
        kernel::R32(control + 4) != kernel::R32(self + kControlId))
        return;
    const double yaw = F32(control + kYaw);
    if (!std::isfinite(yaw)) return;
    const float mx = float(std::sin(yaw) * further), mz = float(std::cos(yaw) * further);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t at = array + i * kSphere + kCentre;
        saved_[i][0] = kernel::R32(at);
        saved_[i][1] = kernel::R32(at + 8);
        kernel::W32(at, Bits(F32(at) - mx));
        kernel::W32(at + 8, Bits(F32(at + 8) - mz));
    }
    array_ = array;
    count_ = count;
    const float dx = F32(opp + kBodyPoint) - F32(self + kBodyPoint);
    const float dz = F32(opp + kBodyPoint + 8) - F32(self + kBodyPoint + 8);
    LOGR_FIRST(16, "combos: Bo' Rai Cho's Drunken Fist 3: the other fighter's body %.3f nearer for its test "
               "(body points %.3f apart, yaw %.3f)", further, std::sqrt(dx * dx + dz * dz), yaw);
}

FartherReach::~FartherReach() {
    for (uint32_t i = 0; i < count_; i++) {
        const uint32_t at = array_ + i * kSphere + kCentre;
        kernel::W32(at, saved_[i][0]);
        kernel::W32(at + 8, saved_[i][1]);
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
