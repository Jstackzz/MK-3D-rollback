// Armageddon's side of the practice frame data (mk3d/framedata.h; research/mka/notes.md, "Frame data"): where its
// fighters are, the game's own rule for when a fighter may start a move, and its hit test reporting live attacks;
// and the practice dummy's block (F8).
#include "mk3d/framedata.h"

#include <cstdint>

#include "cpu/x86_ops.h"
#include "game/events.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

X86_EXTERN_FUNC(__imp__sub_000843D0);
X86_EXTERN_FUNC(__imp__sub_000A0FD0);

namespace mka {
namespace {

constexpr uint32_t kGameFrames = 0x829304;  // the engine's frame counter, still while paused
constexpr uint32_t kSelf = 0x734FFC;        // the fighter whose task runs
constexpr uint32_t kRecordTask = 0x3C;      // a player record's fighter task; a task's function is at +0x30
// The block-hold routines, standing and crouching, let go of block in the frame they see the button up (state 0, or
// 0x101 crouching with down held) and a move can start in the next. After a blocked hit, the standing one is first seen
// at the top of a frame it is about to run in; the crouching one already ran its first frame (the reaction's tail
// waits a frame, then starts it at once), so a crouching blocker who let go there acts in the frame it is first seen
// (as in Deception).
constexpr uint32_t kBlockHold = 0x1CCF60, kCrouchBlockHold = 0x1CD680;
// a fighter object's fields (player record + 0x30)
constexpr uint32_t kContact = 0x304;    // its strike's result: -1 none, 1 hit, 2 blocked, 3 armed again
constexpr uint32_t kBusyUntil = 0x320;  // no new move before this game frame
constexpr uint32_t kPhase = 0x380;      // sub_001D34B0's attack: 1 startup, 2 hit window, 3 recovery
constexpr uint32_t kState = 0x388;      // 0 stance, 0x1200 attack, 0x60x hit reaction, 0xA0x block ...
constexpr uint32_t kControls = 0x390;   // the port its actions are read from (sub_000A0FD0)
constexpr uint32_t kStrikeLevel = 0x438;  // its attack's level: 1 low (sub_002144A0 below)
constexpr int kActionBlock = 1, kActionDown = 0xE;  // sub_000A0FD0's actions: block, crouch
// sub_00089B50 blocks both a fighter holding block and a hit's victim, Deception's rule (mkd framedata.cpp) at this
// game's offsets: its body on the ground (its control object's +0xD4 or +0x34 at the value 0x4D7C38 holds, or state
// 0x60C), +0x30C and +0x310 clear, +0x314 and +0x318 no later than now, the fight's blocking bit, block held. As there,
// a fighter blocks frames before it can attack (Scorpion's X from move frame 29, attacks from 36; his B from 44 and 54,
// a jab landing on 43 hits and on 44 is blocked), and its own task clears the flags before the other fighter's strike
// tests in the frame (Adapter::block_flags_early).
constexpr uint32_t kNoBlock = 0x30C, kNoBlockToo = 0x310, kBlockFrom = 0x314, kBlockFromToo = 0x318;
constexpr uint32_t kBody = 0x30, kBodyId = 0x34;  // its control object (pointer, id)
constexpr uint32_t kOnGround = 0x4D7C38;          // what the body's +0xD4 or +0x34 holds on the ground
constexpr uint32_t kFightFlags = 0x831A40;        // bit 2: the fight lets fighters block

uint32_t Record(int side) { return side ? kP2Record : kP1Record; }

uint32_t FighterObject(int side) { return kernel::R32(Record(side) + kRecordFighter); }

bool Practice() {
    return (GameMode() == kModePractice || (mk3d::framedata::VersusToo() && GameMode() == kModeVersus)) &&
           !InFrontEnd() && FightSetups() > 0;
}

uint32_t Time() { return kernel::R32(kGameFrames); }

// a fight is on screen, whatever the mode (Practice's test without its mode): a lobby invite waits under it
bool Fighting() { return !InFrontEnd() && FightSetups() > 0; }

bool Read(int side, mk3d::framedata::Fighter& f) {
    const uint32_t record = Record(side), obj = kernel::R32(record + kRecordFighter);
    if (!obj || !mem::IsCommitted(obj)) return false;
    const uint32_t state = kernel::R32(obj + kState), now = Time(), busy = kernel::R32(obj + kBusyUntil);
    const bool alive = kernel::R32(record + kRecordHealth) != 0;  // a float: 0 is knocked out
    // sub_001D1A90, which the command task asks before it starts a move on the fighter's task in this frame; holding
    // block, as if it let go at the first chance
    const uint32_t task = kernel::R32(record + kRecordTask);
    const uint32_t routine = task && mem::IsCommitted(task) ? kernel::R32(task + 0x30) : 0;
    f.can_act = alive && now >= busy &&
                ((!((state & 0x200) && state != 0x420D) && !(state & 0x800) && state != 0x6000) ||
                 routine == kCrouchBlockHold);
    f.can_act_next = alive && routine == kBlockHold && now + 1 >= busy;
    f.neutral = alive && state == 0;
    f.state = state;
    const uint32_t body = kernel::R32(obj + kBody), ground = kernel::R32(kOnGround);
    const bool grounded = body && mem::IsCommitted(body) && kernel::R32(body + 4) == kernel::R32(obj + kBodyId) &&
                          (kernel::R32(body + 0xD4) == ground || kernel::R32(body + 0x34) == ground || state == 0x60C);
    f.block_waits_over = alive && state != 0x605 && state != 0x3202 && grounded &&
                         now >= kernel::R32(obj + kBlockFrom) && now >= kernel::R32(obj + kBlockFromToo) &&
                         (kernel::R32(kFightFlags) & 4);
    f.can_block = f.block_waits_over && !kernel::R32(obj + kNoBlock) && !kernel::R32(obj + kNoBlockToo);
    f.striking = kernel::R32(obj + kPhase) == 2;
    const int32_t contact = int32_t(kernel::R32(obj + kContact));
    f.contact = contact == 1 || contact == 2 ? contact : 0;
    return true;
}

const char* Name(int side) {
    const uint32_t id = kernel::R32(Record(side) + kRecordCharacter);
    if (id >= 0x40) return nullptr;
    const uint32_t p = kernel::R32(kCharacterNames + id * 0x14);
    return p ? static_cast<const char*>(kernel::HostPtr(p)) : nullptr;
}

// Player 1's attack on its way is a low one (Adapter::low_coming), read as the game's own computer player reads it to
// block: sub_001CCF60 crouches for an opponent's +0x438 of 1, sub_001CD680 stands for 0. An attack (sub_001D34B0) sets
// it as it starts (sub_001CBB00, with its phase 1), so through its startup, and the strike loop (sub_00084730) as a
// strike starts. So it is the coming strike's while the fighter attacks (state bit 0x1000) in an attack's startup or
// hit window (phase 1 or 2; 3 its recovery). The standing block asks for down only between braces: as the attacker's
// +0x3AC changes it plays one (0xA01 to 0xA03, sub_001CCAB0) that ends at the attacker's +0x3B0, the strike's arrival,
// so the dummy goes down in the frame before the hit at best.
bool LowComing() {
    const uint32_t p1 = FighterObject(0);
    if (!p1 || !mem::IsCommitted(p1) || !(kernel::R32(p1 + kState) & 0x1000)) return false;
    const uint32_t phase = kernel::R32(p1 + kPhase);
    return (phase == 1 || phase == 2) && kernel::R32(p1 + kStrikeLevel) == 1;
}

const bool g_installed = [] {
    mk3d::framedata::Install({Practice, Time, Read, Name, true, true, nullptr, 0, LowComing, Fighting});
    return true;
}();

}  // namespace
}  // namespace mka

// The hit test: the strike loops (sub_00084730, sub_00084B80 and moves' own) test the attack of the fighter whose task
// runs against the other one here, once a frame while the attack is live and has not made contact yet.
X86_FUNC(sub_000843D0) {
    if (mk3d::framedata::Following()) {
        const uint32_t self = kernel::R32(mka::kSelf);
        if (self && self == mka::FighterObject(0)) mk3d::framedata::ActiveCheck(0);
        else if (self && self == mka::FighterObject(1)) mk3d::framedata::ActiveCheck(1);
    }
    __imp__sub_000843D0(ctx, base);
}

// Whether a port holds an action (sub_000A0FD0(port, action)), which every block check asks for the blocking fighter
// (sub_00089B50: its own block, the hit's victim's). No controller drives the practice dummy, so with F8 this answers
// for it: block held (and down, crouching).
X86_FUNC(sub_000A0FD0) {
    const int tech = mk3d::framedata::TechHolds(int(kernel::R32(ctx.esp + 8)));  // -1: no tech roll being decided
    if (tech >= 0 || mk3d::framedata::DummyBlock() != mk3d::framedata::Dummy::Stands) {
        const uint32_t dummy = mka::FighterObject(1), player = mka::FighterObject(0);
        const uint32_t port = kernel::R32(ctx.esp + 4), action = kernel::R32(ctx.esp + 8);
        if (dummy && player && port == kernel::R32(dummy + mka::kControls) &&
            port != kernel::R32(player + mka::kControls) &&
            (tech >= 0 || mk3d::framedata::DummyHolds(int(action), mka::kActionBlock, mka::kActionDown))) {
            ctx.eax = tech >= 0 ? uint32_t(tech) : 1;  // a tech roll: its direction alone (no block, no buttons)
            ctx.esp += 4;  // ret (the caller pops the arguments)
            return;
        }
    }
    __imp__sub_000A0FD0(ctx, base);
}

// The practice dummy's tech roll (F6, framedata.h): while the game decides whether a fighter landing from a knockdown
// rolls, the dummy holds the roll's direction. A roll starts through the game's task switch, which leaves these checks
// by unwinding them, the scope with them.
// the tech roll check of sixteen knockdown reactions and the script wrapper sub_00225180
X86_EXTERN_FUNC(__imp__sub_00080560);
X86_FUNC(sub_00080560) {
    const uint32_t self = kernel::R32(mka::kSelf);
    mk3d::framedata::TechScope tech(self && self == mka::FighterObject(1));
    __imp__sub_00080560(ctx, base);
}

// the check of the reaction sub_0020FD50
X86_EXTERN_FUNC(__imp__sub_00080D30);
X86_FUNC(sub_00080D30) {
    const uint32_t self = kernel::R32(mka::kSelf);
    mk3d::framedata::TechScope tech(self && self == mka::FighterObject(1));
    __imp__sub_00080D30(ctx, base);
}

// a script wrapper's check
X86_EXTERN_FUNC(__imp__sub_00080B00);
X86_FUNC(sub_00080B00) {
    const uint32_t self = kernel::R32(mka::kSelf);
    mk3d::framedata::TechScope tech(self && self == mka::FighterObject(1));
    __imp__sub_00080B00(ctx, base);
}

// a script wrapper's check
X86_EXTERN_FUNC(__imp__sub_000807A0);
X86_FUNC(sub_000807A0) {
    const uint32_t self = kernel::R32(mka::kSelf);
    mk3d::framedata::TechScope tech(self && self == mka::FighterObject(1));
    __imp__sub_000807A0(ctx, base);
}

// a script wrapper's check (up first)
X86_EXTERN_FUNC(__imp__sub_00080950);
X86_FUNC(sub_00080950) {
    const uint32_t self = kernel::R32(mka::kSelf);
    mk3d::framedata::TechScope tech(self && self == mka::FighterObject(1));
    __imp__sub_00080950(ctx, base);
}

// The practice dummy crouches to block low attacks while it blocks standing (block all, after the first hit, at random;
// framedata.h LowScope, LowComing above). The hit's reaction decides the block. It is entered with the attacker as the
// fighter whose task runs and changes over to the victim itself (sub_001F1CA0), so the victim is the other fighter as
// it begins: sub_002144A0(reaction, float, level): level 0 is blocked standing (sub_00089B10, not sub_00089D80), 1
// crouching (sub_00089D80: it can block and holds down), 2 standing only, 3 either way. It keeps the victim's state at
// the hit as the one before (+0x38C), which decides a crouching block as in the other two games.
// For a low one on the dummy, the dummy holds down as well until this is decided, crouched first if still standing.
X86_EXTERN_FUNC(__imp__sub_002144A0);
X86_FUNC(sub_002144A0) {
    const uint32_t victim = kernel::R32(0x734FF0), level = kernel::R32(ctx.esp + 12);  // the other fighter
    const uint32_t attacker = kernel::R32(mka::kSelf);
    const bool dummy = victim && victim == mka::FighterObject(1);
    mk3d::framedata::LowScope low(dummy, level, level == 1, dummy ? kernel::R32(victim + mka::kState) : 0);
    if (low.Crouch()) kernel::W32(victim + mka::kState, low.Crouch());
    __imp__sub_002144A0(ctx, base);
    if (dummy && attacker) low.After(int(kernel::R32(attacker + mka::kContact)), kernel::R32(victim + mka::kState));
}
