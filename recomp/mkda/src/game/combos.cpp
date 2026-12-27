// Strings whose later hits always follow a first hit that landed: Kano's and Blaze's Xing Yi 1, 1, 2 and Johnny Cage's
// Nunchaku 1, 1, 3, 3 and 1, 1, 2, back 2. Their earlier hits push the opponent back, and a later one came out short.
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
// (`every`). Blocked, or out of the reaction, the strikes test as the game made them. It is all game state and guest
// memory, so a rollback restores it and two games online decide the same.
#include "game/combos.h"

#include <cstdint>
#include <cstdlib>
#include <cstring>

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
constexpr uint32_t kBlock = 0x9F0, kCommand = 0x9F8;  // its move's script block, the command after the one it is at
constexpr uint32_t kAnimation = 0x3209FC, kAnimationFrame = 0x34;  // the running fighter's animation, its frame
constexpr uint32_t kStrikeCommand = 0x0107008A;  // 0x8A: top byte 1, 7 argument words, the first its end frame
constexpr uint32_t kStrikeSize = 0x20;
constexpr uint32_t kJohnnyCage = 0x0E, kKano = 0x15, kBlaze = 0x16;

struct Strike {
    uint32_t after;  // the command after it, counted from the block's name; 0: none
    float grow;      // its last test's spheres, times (1: the game's own)
    bool every = false;  // every test's, not only the last one's: for a strike that never lands by itself
};
constexpr int kMostStrikes = 4;
struct String {
    uint32_t character;
    const char* block;  // the block's first name
    Strike strikes[kMostStrikes];
};
constexpr String kStrings[] = {
    {kKano, "xiangyi_1", {{0x340, 1.0f}, {0x404, 8.0f}, {0x878, 8.0f}}},
    {kBlaze, "xiangyi_1", {{0x340, 1.0f}, {0x404, 8.0f}, {0x878, 8.0f}}},
    {kJohnnyCage, "nunchaku_1", {{0x2C8, 1.0f}, {0x394, 9.0f}, {0x59C, 9.0f}, {0x670, 10.0f, true}}},
    {kJohnnyCage, "nunchaku_1", {{0x2C8, 1.0f}, {0x394, 9.0f}, {0x6F0, 9.0f}, {0x7D0, 10.0f, true}}},
};
// MKDA_TEST_STRING_GROW=<times> (tests): that size for every strike after a string's first instead
const float g_test_grow = [] {
    const char* v = std::getenv("MKDA_TEST_STRING_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// guest memory, per side: the low byte how many of the string's strikes in a row have landed, the next one the number
// of the strike the fighter was last seen in (from 1); 0 out of a string
uint32_t g_landed = 0;

bool BlockIs(uint32_t block, const char* name) {
    const uint32_t n = uint32_t(std::strlen(name)) + 1;  // with its zero
    return mem::IsCommitted(block) && mem::IsCommitted(block + n - 1) &&
           std::memcmp(kernel::HostPtr(block), name, n) == 0;
}

// whether the fighter attacks from a string's block; its strike's number there (0: between strikes, or another of the
// block's) and how much that one grows
bool InString(uint32_t fighter, uint32_t& number, float& grow, bool* every = nullptr) {
    number = 0;
    grow = 1.0f;
    const uint32_t character = kernel::R32(fighter + kCharacterId), kind = kernel::R32(fighter + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return false;
    const uint32_t block = kernel::R32(fighter + kBlock), at = kernel::R32(fighter + kCommand) - block;
    bool in = false;
    for (const String& s : kStrings) {
        if (s.character != character || (!in && !BlockIs(block, s.block))) continue;
        in = true;
        for (uint32_t i = 0; i < kMostStrikes; i++) {
            if (!s.strikes[i].after || at != s.strikes[i].after) continue;
            number = i + 1;
            grow = s.strikes[i].grow;
            if (every) *every = s.strikes[i].every;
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
    for (uint32_t side = 0; side < 2; side++) {
        const uint32_t f = kernel::R32(kFighter[side]);
        if (!f || !mem::IsCommitted(f)) continue;
        const uint32_t word = g_landed + side * 4, was = kernel::R32(word);
        uint32_t number = 0, now = 0;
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
        }
        if (now != was) kernel::W32(word, now);
    }
}
const bool g_registered = (OnFrameStart(&LandedAtTop), true);

}  // namespace

void BeforeHitTest(X86Context& ctx) {
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!self || !opp || !g_landed) return;
    uint32_t number = 0;
    float grow = 1.0f;
    bool every = false;
    if (!InString(self, number, grow, &every) || number < 2) return;
    const uint32_t side = kernel::R32(self + kSideOf);
    if (side > 1 || (kernel::R32(g_landed + side * 4) & 0xFF) != number - 1) return;
    if ((kernel::R32(opp + kState) & 0xFF00) != 0x0600 || !kernel::R32(opp + kComboHits)) return;
    // its last test: sub_00054900 tests until the animation passes the strike's end frame, and clamps it there
    const uint32_t strike = kernel::R32(self + kCommand) - kStrikeSize, animation = kernel::R32(kAnimation);
    if (kernel::R32(strike) != kStrikeCommand || !animation || !mem::IsCommitted(animation + kAnimationFrame + 3)) return;
    float frame, end, scale;
    std::memcpy(&frame, kernel::HostPtr(animation + kAnimationFrame), sizeof frame);
    std::memcpy(&end, kernel::HostPtr(strike + 4), sizeof end);
    if (frame < end && !every) return;
    if (g_test_grow > 0) grow = g_test_grow;
    if (grow <= 1.0f) return;
    std::memcpy(&scale, kernel::HostPtr(ctx.esp + 8), sizeof scale);
    LOGR_FIRST(32, "combos: character %u, strike %u: its test at %.1f of %.1f %.2f times larger", kernel::R32(self + kCharacterId),
               number, frame, end, grow);
    scale *= grow;
    std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
}

}  // namespace mkda::combos
