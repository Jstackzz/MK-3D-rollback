// Strikes whose hit takes more off the bar than their script's number (3DO 2.0.12, 2026-12-07).
//
// A strike's damage is an argument of its script command (0x8A: the animation frame it lasts to, the limb, the sphere
// scale, ..., the reaction, the damage, the level; research/mkda-rev1/notes.md has the format). The strike loop
// (sub_00054900) passes it to the hit routine sub_0011B050(reaction, damage, level), which decides block or hit and
// takes it off the other fighter's bar (a float, 1.0 full: 0x42C774 player 1's, 0x42C770 player 2's): blocked, the
// damage times 0.1 (0x232424: the chip); a hit, times the victim's hit factor (fighter +0x1E0: 1.0 from stance, made
// smaller by the game's own combo scaling, the script command sub_000537E0, down to 0.01). Then, either way, times 0.75
// for everyone (0x232418, in sub_0011AEB0 and sub_0011AF30), times 1.25 on a fighter in its weapon style
// (sub_00055EB0), and times the attacker's timed bonus (+0x1D0 until the count +0x1CC). The victim's +0x1DC adds up
// what it took in the combo; the combo text shows it as a percent (times 100.5, sub_00056480) from 3 hits, or 2 that
// took more than 15%.
//
// The chip comes from the same number, so the number stays: for a strike in kStrikes, the victim's hit factor (which
// the routine reads only for a hit, at 0x11B87E) is larger for the length of the call, as if the script had the new
// number, and is put back after. The combo scaling, the weapon style's and every other rule stay the game's own.
// Game state only, set and put back inside one call, so a rollback and two games online decide the same.
#include "game/damage.h"

#include <cstring>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace mkda::damage {
namespace {

constexpr uint32_t kSelf = 0x320A18, kOpponent = 0x320A0C;  // the attacker, the other fighter (as the routine starts)
constexpr uint32_t kCharacterId = 0x144, kState = 0x194;
constexpr uint32_t kComboHits = 0x1A0;                     // the hits of the combo a fighter is taking, 0 none
constexpr uint32_t kScriptName = 0x9F0, kCommand = 0x9F8;  // its move script's entry name, the command after this one
constexpr uint32_t kHitFactor = 0x1E0;                     // the victim's: what a hit's damage is multiplied by
constexpr float kEveryHit = 0.75f;                         // 0x232418
constexpr uint32_t kBoRaiCho = 0x14;

struct Strike {
    uint32_t character;
    const char* script;  // the move script's entry: fighter +0x9F0 points at its name
    uint32_t live;       // the command after the strike, counted from the name: +0x9F8 is there while it is live
    float damage;        // the strike's damage in the script, the chip's number too
    float bar;           // what it takes off a full bar at a hit factor of 1 now (the script's damage x 0.75 before)
    bool in_combo;       // only on a victim already in a combo (the string's hit before it landed)
};

// Bo' Rai Cho's Drunken Fist (the same in both costumes' files):
// - down 4 (drunken_4_down, the strike before command +0xF60, a low): 0.09 in the script, so 6.75% of the bar on a
//   clean hit; now 12%. The chip stays 0.675%.
// - 2, 3: the 2 (drunken_2, 0.06) takes 4.5% and its reaction leaves the hit factor at 0.75; the 3 after it (the block
//   drunken_2 runs on into drunken2to3, the strike before +0x90C, 0.09) took 0.09 x 0.75 x 0.75 = 5.0625%, 9.5625% in
//   all. Now 8.5% after a 2 that landed (0.085 / 0.75 at a factor of 1): 13% in all. A 3 after a whiffed or blocked 2
//   (no combo yet) keeps its 6.75%, so a whiffed 2 into 3 never hits harder than the plain 3.
constexpr Strike kStrikes[] = {{kBoRaiCho, "drunken_4_down", 0xF60, 0.09f, 0.12f, false},
                               {kBoRaiCho, "drunken_2", 0x90C, 0.09f, 0.085f / 0.75f, true}};

bool ScriptIs(uint32_t name, const char* script) {
    const uint32_t n = uint32_t(std::strlen(script)) + 1;  // with its zero
    return mem::IsCommitted(name) && mem::IsCommitted(name + n - 1) &&
           std::memcmp(kernel::HostPtr(name), script, n) == 0;
}

float AsFloat(uint32_t bits) {
    float v;
    std::memcpy(&v, &bits, sizeof v);
    return v;
}

uint32_t Bits(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    return bits;
}

// the attacker's strike in kStrikes that this hit is: its move, its live strike and the script's number
const Strike* StrikeOf(uint32_t self, uint32_t damage) {
    if (!self || !mem::IsCommitted(self)) return nullptr;
    const uint32_t kind = kernel::R32(self + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return nullptr;
    const uint32_t character = kernel::R32(self + kCharacterId), name = kernel::R32(self + kScriptName);
    const uint32_t at = kernel::R32(self + kCommand) - name;
    for (const Strike& s : kStrikes)
        if (character == s.character && at == s.live && damage == Bits(s.damage) && ScriptIs(name, s.script)) return &s;
    return nullptr;
}

}  // namespace

HitScope::HitScope(const X86Context& ctx) {
    const uint32_t self = kernel::R32(kSelf), victim = kernel::R32(kOpponent);
    const Strike* s = StrikeOf(self, kernel::R32(ctx.esp + 8));
    if (!s || !victim || !mem::IsCommitted(victim)) return;
    if (s->in_combo && !kernel::R32(victim + kComboHits)) return;
    victim_ = victim;
    kept_ = kernel::R32(victim + kHitFactor);
    set_ = Bits(AsFloat(kept_) * (s->bar / (s->damage * kEveryHit)));
    kernel::W32(victim + kHitFactor, set_);
    LOGR_FIRST(32, "damage: %s: the hit factor %.3f is %.3f for this hit", s->script, double(AsFloat(kept_)),
               double(AsFloat(set_)));
}

// the game's own factor back, unless something in the call wrote one of its own
HitScope::~HitScope() {
    if (victim_ && kernel::R32(victim_ + kHitFactor) == set_) kernel::W32(victim_ + kHitFactor, kept_);
}

}  // namespace mkda::damage
