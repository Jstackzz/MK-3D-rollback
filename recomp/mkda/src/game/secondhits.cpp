// Moves of two strikes whose second one cannot be blocked once the first has hit: Cyrax's Pulse Blade down + 2, Shang
// Tsung's Straight Sword down + 2, Kung Lao's Broadsword down + 4 and Mavado's Wing Chun 2, 4.
//
// A hit's reaction (the table at 0x2455D0, 0x14 bytes each, its word +0xC, read by sub_0011B050) either keeps its victim
// from blocking (1: the victim's +0x15C is set until its own reset or the end of the attacker's move, sub_00057DA0) or
// lets it block at once (0 and 2: cleared). These moves' first strikes have reactions of the second sort (0x46 the trip
// and 0x5A), so the victim, still reeling, blocked the second strike by holding block. Here a first strike that hit
// sets +0x15C, as the first sort does, at every frame's top until the second strike starts; the game clears it as it
// always does. A blocked first strike changes nothing, nor does Mavado's 2 without the 4.
//
// The first strike also pushes the victim back, and from its longer reaches the second one came out short of some of
// them: after a first strike that hit, the second one's last test has larger spheres (sub_000547B0's scale; the test of
// sub_00054900's last frame) while the victim still reels, so it lands on the frame its latest hits do. Kung Lao's goes
// on testing after the reaction's end, 24 frames after the hit: there it is the test on the reaction's last frame.
// Blocked, or with the first strike missed, it tests as the game made it.
//
// Raiden's Jujutsu 1, 1, back 1 (kStrings) is another case: its first two strikes' reaction (0x23) is of the first sort,
// but it is over 23 frames after the second hit, in the very frame the third strike's test may land in. That frame the
// victim's task has just reset it (sub_00050E40: +0x15C cleared) when Raiden's tests, so one that held block blocked the
// third strike, or not, by a frame, which the distance and the two stances decide. So here the later strikes of a
// string whose first one hit keep the victim from blocking whether it reels or not: at every frame's top while they
// come, and at the hit test itself. Their spheres are the game's own.
//
// What this remembers is guest memory, the rest the game's own state: a rollback restores it and two games online
// decide the same.
#include "game/secondhits.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/events.h"
#include "game/frame.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace mkda::secondhits {
namespace {

constexpr uint32_t kCharacterId = 0x144, kContact = 0x154, kNoBlockToo = 0x15C, kState = 0x194;
constexpr uint32_t kBlock = 0x9F0, kCommand = 0x9F8;  // its move's script block, the command after the one it is at
constexpr uint32_t kHit = 1;

struct Move {
    uint32_t character;
    const char* block;   // the block's first name
    uint32_t from, to;   // the commands between the first strike's start and the second's, counted from the name
    uint32_t second;     // the command after the second strike (+0x9F8 through it)
    float grow;          // its last test's spheres, times
};
constexpr Move kMoves[] = {
    {0x06, "pulse_2_down", 0x5B8, 0x5D0, 0x5F0, 8.0f},
    {0x02, "ssword_attack2_down", 0xBDC, 0xBF4, 0xC14, 12.0f},
    {0x03, "broadsword_attack4_down", 0xA14, 0xA24, 0xA44, 20.0f},
    {0x0D, "wingchun_2", 0x8E4, 0x91C, 0x93C, 8.0f},
};

struct Commands {
    uint32_t from, to;  // from the one after a strike's animation starts to the one after the strike (+0x9F8 through it)
};
struct String {
    uint32_t character;
    const char* block;  // the block's first name
    uint32_t first;     // the command after the first strike
    Commands later[2];  // its later strikes, in the block's order
};
constexpr String kStrings[] = {
    {0x0A, "jujustu_1", 0x2DC, {{0x364, 0x3B0}, {0x464, 0x4B0}}},
};

// MKDA_TEST_SECOND_HITS=0 (tests): the game's own
const bool g_on = [] {
    const char* v = std::getenv("MKDA_TEST_SECOND_HITS");
    return !v || v[0] != '0';
}();

// MKDA_TEST_SECOND_GROW=<times> (tests): that size instead
const float g_test_grow = [] {
    const char* v = std::getenv("MKDA_TEST_SECOND_GROW");
    return v ? float(std::atof(v)) : 0.0f;
}();

// guest memory, per side: from a listed first strike's hit to the end of the second strike the game's frame (never 0) at
// the top after the hit, else 0
uint32_t g_first_hit = 0;
// guest memory after it, per side: kStringHit from a listed string's first hit to its last strike's end, with kHeld once
// this set the victim's +0x15C
constexpr uint32_t kStringWords = 8, kStringHit = 1, kHeld = 2;

constexpr uint32_t kSelf = 0x320A18, kOpponent = 0x320A0C;  // the fighter whose task runs, the other one
constexpr uint32_t kSideOf = 0x148;
constexpr uint32_t kLastReel = 22;  // the reactions' last frame, counted from that one
constexpr uint32_t kStrike = 0x0107008A, kStrikeSize = 0x20;  // command 0x8A: 7 argument words, the first its end frame
constexpr uint32_t kAnimation = 0x3209FC, kAnimationFrame = 0x34;  // the running fighter's animation, its frame

constexpr uint32_t kComputer = 0x20C;  // a computer player blocks by its state's bit 0x800 alone (sub_00057E20)

bool Reels(uint32_t f) { return (kernel::R32(f + kState) & 0xFF00) == 0x0600; }

float ReadFloat(uint32_t at) {
    float v;
    std::memcpy(&v, kernel::HostPtr(at), sizeof v);
    return v;
}

// the listed move or string a fighter attacks with, and the command it is at
template <typename Row, size_t N>
const Row* InRow(const Row (&rows)[N], uint32_t f, uint32_t& at) {
    const uint32_t kind = kernel::R32(f + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return nullptr;
    const uint32_t character = kernel::R32(f + kCharacterId), block = kernel::R32(f + kBlock);
    for (const Row& m : rows) {
        const uint32_t size = uint32_t(std::strlen(m.block)) + 1;
        if (character != m.character || !mem::IsCommitted(block) || !mem::IsCommitted(block + size - 1) ||
            std::memcmp(kernel::HostPtr(block), m.block, size) != 0)
            continue;
        at = kernel::R32(f + kCommand) - block;
        return &m;
    }
    return nullptr;
}

const Move* InMove(uint32_t f, uint32_t& at) { return InRow(kMoves, f, at); }

bool InLater(const String& s, uint32_t at) {
    for (const Commands& c : s.later)
        if (at >= c.from && at <= c.to) return true;
    return false;
}

// the victim of a string's first hit, as a later strike comes: it cannot block
void HoldBlock(uint32_t v, uint32_t word) {
    if (kernel::R32(v + kComputer) && (kernel::R32(v + kState) & 0x800)) kernel::W32(v + kState, 0);
    if (kernel::R32(v + kNoBlockToo)) return;
    kernel::W32(v + kNoBlockToo, 1);
    kernel::W32(word, kStringHit | kHeld);
    LOGR_FIRST(32, "secondhits: a string's later strike: no block, victim in %03X", kernel::R32(v + kState));
}

void StringAtTop(uint32_t f, uint32_t v, uint32_t word) {
    const uint32_t was = kernel::R32(word);
    uint32_t at = 0;
    const String* const s = InRow(kStrings, f, at);
    // a strike clears the contact as it starts: until the second's window it is the first one's
    const bool first = s && at >= s->first && at < s->later[0].to && kernel::R32(f + kContact) == kHit;
    if (s && at >= s->first && at <= s->later[1].to && (was || first)) {
        if (!was) kernel::W32(word, kStringHit);
        if (InLater(*s, at) && !(at == s->later[1].to && kernel::R32(f + kContact))) HoldBlock(v, word);
    } else if (was) {
        if ((was & kHeld) && !Reels(v)) kernel::W32(v + kNoBlockToo, 0);  // the last strike missed
        kernel::W32(word, 0);
    }
}

void AtTop(uint64_t) {
    if (!g_first_hit) {  // at the first frame after boot, the same moment in both games of a match
        g_first_hit = mem::AllocContiguous(16, 0, 0xFFFFFFFF, 16);
        if (!g_first_hit) return;
        for (uint32_t i = 0; i < 16; i += 4) kernel::W32(g_first_hit + i, 0);
    }
    if (!g_on) return;
    for (uint32_t side = 0; side < 2; side++) {
        const uint32_t f = kernel::R32(kFighter[side]), v = kernel::R32(kFighter[1 - side]), word = g_first_hit + side * 4;
        uint32_t at = 0, hit = 0;
        const bool here = f && v && mem::IsCommitted(f) && mem::IsCommitted(v);
        if (const Move* const m = here ? InMove(f, at) : nullptr) {
            if (at == m->second) hit = kernel::R32(word);
            else if (at >= m->from && at <= m->to) {
                const uint32_t since = kernel::R32(word);
                if (kernel::R32(f + kContact) == kHit) hit = since ? since : std::max(kernel::R32(kGameCounter), 1u);
            }
            // only while it reels: a victim that is out of it blocks as ever
            if (hit && at != m->second && Reels(v) && !kernel::R32(v + kNoBlockToo)) {
                kernel::W32(v + kNoBlockToo, 1);
                LOGR_FIRST(16, "secondhits: move %d hit: no block until its second strike", int(m - kMoves));
            }
        }
        if (hit != kernel::R32(word)) kernel::W32(word, hit);
        if (here) StringAtTop(f, v, word + kStringWords);
    }
}
const bool g_registered = (OnFrameStart(&AtTop), true);

}  // namespace

void BeforeHitTest(X86Context& ctx) {
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!g_on || !g_first_hit || !self || !opp) return;
    uint32_t at = 0;
    const uint32_t side = kernel::R32(self + kSideOf);
    if (side > 1) return;
    const uint32_t word = g_first_hit + kStringWords + side * 4;
    if (kernel::R32(word)) {  // the victim's task may have ended its reaction in this very frame
        const String* const s = InRow(kStrings, self, at);
        if (s && InLater(*s, at)) HoldBlock(opp, word);
        return;
    }
    const Move* const m = InMove(self, at);
    if (!m || at != m->second) return;
    if (!kernel::R32(g_first_hit + side * 4) || !Reels(opp)) return;
    // its last test: sub_00054900 tests until the animation passes the strike's end frame, and clamps it there; or the
    // last one before the victim is out of its reaction
    const uint32_t strike = kernel::R32(self + kBlock) + m->second - kStrikeSize, animation = kernel::R32(kAnimation);
    if (kernel::R32(strike) != kStrike || !animation || !mem::IsCommitted(animation + kAnimationFrame + 3) ||
        (ReadFloat(animation + kAnimationFrame) < ReadFloat(strike + 4) &&
         kernel::R32(kGameCounter) - kernel::R32(g_first_hit + side * 4) < kLastReel))
        return;
    const float scale = ReadFloat(ctx.esp + 8) * (g_test_grow > 0 ? g_test_grow : m->grow);
    std::memcpy(kernel::HostPtr(ctx.esp + 8), &scale, sizeof scale);
    LOGR_FIRST(32, "secondhits: move %d, second strike's last test: scale %.2f", int(m - kMoves), scale);
}

}  // namespace mkda::secondhits
