// Per-strike hit damage.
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
// the routine reads only for a hit, at 0x11B87E) is scaled for the length of the call, as if the script had the table's
// number, and is put back after. The combo scaling, the weapon style's and every other rule stay the game's own.
// Game state only, set and put back inside one call, so a rollback and two games online decide the same.
#include "game/damage.h"

#include <cstring>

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
constexpr uint32_t kScorpion = 0x00, kSonya = 0x09, kBoRaiCho = 0x14, kMokap = 0x17;
constexpr uint32_t kDrunkenThree = 0x90C;
constexpr uint32_t kReboundDamage = 0x117DD8;

struct Strike {
    uint32_t character;
    const char* script;  // the move script's entry: fighter +0x9F0 points at its name
    uint32_t live;       // the command after the strike, counted from the name: +0x9F8 is there while it is live
    float damage;        // the strike's damage in the script, the chip's number too
    float bar;           // what it takes off a full bar at a hit factor of 1 now (the script's damage x 0.75 before)
    bool in_combo;       // only on a victim already in a combo (the string's hit before it landed)
};

constexpr Strike kStrikes[] = {{kBoRaiCho, "drunken_4_down", 0xF60, 0.09f, 0.12f, false},
                               {kBoRaiCho, "drunken_2", kDrunkenThree, 0.09f, 0.085f / 0.75f, true},
                               {kBoRaiCho, "drunken_4_away", 0xFCC, 0.22f, 0.19f, false},
                               {kSonya, "taekwondo_attack3", 0x950, 0.14f, 0.15f, false},
                               {kMokap, "taekwondo_attack3", 0x950, 0.14f, 0.15f, false},
                               {kScorpion, "pigua_3", 0x81C, 0.14f, 0.15f, false}};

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
}

// the game's own factor back, unless something in the call wrote one of its own
HitScope::~HitScope() {
    if (victim_ && kernel::R32(victim_ + kHitFactor) == set_) kernel::W32(victim_ + kHitFactor, kept_);
}

void ExtraHit(const X86Context& ctx) {
    if (kernel::R32(ctx.esp) != kReboundDamage) return;
    const uint32_t victim = kernel::R32(kSelf), attacker = kernel::R32(kOpponent);
    if (!victim || !attacker || !mem::IsCommitted(victim) || !mem::IsCommitted(attacker)) return;
    if (kernel::R32(victim + kComboHits) != 2 || kernel::R32(attacker + kCharacterId) != kBoRaiCho) return;
    const uint32_t name = kernel::R32(attacker + kScriptName), at = kernel::R32(attacker + kCommand) - name;
    if (at < kDrunkenThree || !ScriptIs(name, "drunken_2")) return;
    kernel::W32(ctx.esp + 4, 0);
}

}  // namespace mkda::damage
