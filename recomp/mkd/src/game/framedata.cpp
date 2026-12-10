// Deception's side of the practice frame data (mk3d/framedata.h; research/mkd/notes.md, "Frame data"): where its
// fighters are, the game's own rule for when a fighter may start a move, and its hit test reporting live attacks;
// and the practice dummy's block (F8).
#include "mk3d/framedata.h"

#include <cstdint>

#include "cpu/x86_ops.h"
#include "game/events.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

X86_EXTERN_FUNC(__imp__sub_00071730);
X86_EXTERN_FUNC(__imp__sub_0008A210);

namespace mkd {
namespace {

constexpr uint32_t kModeVersus = 1, kModePractice = 4;
constexpr uint32_t kGameFrames = 0x61C418;  // the engine's frame counter, still while paused
constexpr uint32_t kSelf = 0x5FE9E0;        // the fighter whose task runs
// The block-hold routines, standing and crouching, let go of block in the frame they see the button up (state 0, or
// 0x101 crouching with down held) and a move can start in the next. After a blocked hit, the standing one is first seen
// at the top of a frame it is about to run in; the crouching one already ran its first frame (the reaction's tail
// waits a frame, then starts it at once), so a crouching blocker who let go there acts in the frame it is first seen.
// Measured in versus against both players pressing a new button every frame.
constexpr uint32_t kBlockHold = 0x1455F0, kCrouchBlockHold = 0x145C60;
constexpr uint32_t kNames = 0x3F89E0;       // character names, 16 bytes per character, name pointer first
// a fighter object's fields (player record + 0x58)
constexpr uint32_t kTask = 0x20, kTaskId = 0x24;  // its task (pointer, id); a task's function is at +0x30
constexpr uint32_t kContact = 0x1BC;              // its strike's result: -1 none, 1 hit, 2 blocked, 3 armed again
constexpr uint32_t kBusyUntil = 0x1D8;            // no new move before this game frame
constexpr uint32_t kPhase = 0x20C;                // sub_0014AE00's attack: 1 startup, 2 hit window, 3 recovery
constexpr uint32_t kState = 0x214;                // 0 stance, 0x1200 attack, 0x60x hit reaction, 0xA0x block ...
constexpr uint32_t kControls = 0x21C;             // the port its actions are read from (sub_0008A210)
constexpr uint32_t kStrikeLevel = 0x2C4;          // its attack's level: 1 and 8 low (sub_0019E8D0 below)
constexpr int kActionBlock = 1, kActionDown = 0xE;  // sub_0008A210's actions: block, crouch
// sub_00075610 blocks both a fighter holding block and a hit's victim: not in 0x605 or 0x3202, its body on the ground
// (its control object's +0xB4 or +0x30 at the value 0x381024 holds, or state 0x60C), +0x1C4 and +0x1C8 clear, +0x1CC
// and +0x1D0 no later than now, the fight's blocking bit, block held. A move's end (sub_00072A40, sub_00072D50) sets
// +0x1CC or +0x1D0 and the move gate +0x1D8 from different numbers, so a fighter blocks frames before it can attack:
// Scorpion's X blocks from move frame 29 and attacks from 36, his B from 44 and 54. Its own task clears +0x1C4 as the
// move ends, before the other fighter's strike tests in that frame: a jab landing there is blocked (measured), so the
// flags count from the frame before they are first seen clear (Adapter::block_flags_early).
constexpr uint32_t kNoBlock = 0x1C4, kNoBlockToo = 0x1C8, kBlockFrom = 0x1CC, kBlockFromToo = 0x1D0;
constexpr uint32_t kBody = 0x30, kBodyId = 0x34;  // its control object (pointer, id)
constexpr uint32_t kOnGround = 0x381024;          // what the body's +0xB4 or +0x30 holds on the ground
constexpr uint32_t kFightFlags = 0x620F20;        // bit 2: the fight lets fighters block

uint32_t FighterObject(int side) { return kernel::R32((side ? kP2Record : kP1Record) + 0x58); }

bool Practice() {
    return (GameMode() == kModePractice || (mk3d::framedata::VersusToo() && GameMode() == kModeVersus)) &&
           !InFrontEnd() && FightSetups() > 0;
}

uint32_t Time() { return kernel::R32(kGameFrames); }

// a fight is on screen, whatever the mode (Practice's test without its mode): a lobby invite waits under it
bool Fighting() { return !InFrontEnd() && FightSetups() > 0; }

bool Read(int side, mk3d::framedata::Fighter& f) {
    const uint32_t record = side ? kP2Record : kP1Record;
    const uint32_t obj = kernel::R32(record + 0x58);
    const uint32_t select = kernel::R32(record + 8);
    if (!obj || !mem::IsCommitted(obj) || (select != 2 && select != 3)) return false;
    const uint32_t state = kernel::R32(obj + kState), now = Time(), busy = kernel::R32(obj + kBusyUntil);
    const bool alive = kernel::R32(record + 0xC) != 0;  // health, a float: 0 is knocked out
    // sub_0014A070, which the command task asks before it starts a move on the fighter's task in this frame; holding
    // block, as if it let go at the first chance
    const uint32_t task = kernel::R32(obj + kTask);
    const uint32_t routine = task && mem::IsCommitted(task) && kernel::R32(task + 4) == kernel::R32(obj + kTaskId)
                                 ? kernel::R32(task + 0x30)
                                 : 0;
    f.can_act = alive && now >= busy &&
                ((!((state & 0x200) && state != 0x420D) && !(state & 0x800) && state != 0x6000) ||
                 routine == kCrouchBlockHold);
    f.can_act_next = alive && routine == kBlockHold && now + 1 >= busy;
    f.neutral = alive && state == 0;
    f.state = state;
    const uint32_t body = kernel::R32(obj + kBody), ground = kernel::R32(kOnGround);
    const bool grounded = body && mem::IsCommitted(body) && kernel::R32(body + 4) == kernel::R32(obj + kBodyId) &&
                          (kernel::R32(body + 0xB4) == ground || kernel::R32(body + 0x30) == ground || state == 0x60C);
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
    const uint32_t id = kernel::R32(side ? kP2Character : kP1Character);
    if (id >= 40) return nullptr;
    const uint32_t p = kernel::R32(kNames + id * 16);
    return p ? static_cast<const char*>(kernel::HostPtr(p)) : nullptr;
}

// Player 1's attack on its way is a low one (Adapter::low_coming), read as the game's own computer player reads it to
// block: sub_001455F0 crouches for an opponent's +0x2C4 of 1 or 8, sub_00145C60 stands for 0 or 7. An attack
// (sub_0014AE00) sets it as it starts (sub_001411D0, with its phase 1), so through its startup, and the strike loops
// (sub_00071880, sub_00071E90) as a strike starts. So it is the coming strike's while the fighter attacks (state bit
// 0x1000) in an attack's startup or hit window (phase 1 or 2; 3 its recovery). The standing block asks for down only
// between braces: as the attacker's +0x234 changes it plays one (0xA01 to 0xA03, sub_00145170) that ends at the
// attacker's +0x238, the strike's arrival, so the dummy goes down in the frame before the hit at best.
bool LowComing() {
    const uint32_t p1 = FighterObject(0);
    if (!p1 || !mem::IsCommitted(p1) || !(kernel::R32(p1 + kState) & 0x1000)) return false;
    const uint32_t phase = kernel::R32(p1 + kPhase), level = kernel::R32(p1 + kStrikeLevel);
    return (phase == 1 || phase == 2) && (level == 1 || level == 8);
}

const bool g_installed = [] {
    mk3d::framedata::Install({Practice, Time, Read, Name, true, true, nullptr, 0, LowComing, Fighting});
    return true;
}();

}  // namespace
}  // namespace mkd

// The hit test: every strike loop (sub_00071880, sub_00071E90, the special moves' sub_00146400..sub_001472C0) tests the
// attack of the fighter whose task runs against the other one here, once a frame while the attack is live and has not
// made contact yet.
X86_FUNC(sub_00071730) {
    if (mk3d::framedata::Following()) {
        const uint32_t self = kernel::R32(mkd::kSelf);
        if (self && self == mkd::FighterObject(0)) mk3d::framedata::ActiveCheck(0);
        else if (self && self == mkd::FighterObject(1)) mk3d::framedata::ActiveCheck(1);
    }
    __imp__sub_00071730(ctx, base);
}

// Whether a port holds an action (sub_0008A210(port, action)), which every block check asks for the blocking fighter
// (sub_00075610: its own block, the hit's victim's). No controller drives the practice dummy, so with F8 this answers
// for it: block held (and down, crouching).
X86_FUNC(sub_0008A210) {
    const int tech = mk3d::framedata::TechHolds(int(kernel::R32(ctx.esp + 8)));  // -1: no tech roll being decided
    if (tech >= 0 || mk3d::framedata::DummyBlock() != mk3d::framedata::Dummy::Stands) {
        const uint32_t dummy = mkd::FighterObject(1), player = mkd::FighterObject(0);
        const uint32_t port = kernel::R32(ctx.esp + 4), action = kernel::R32(ctx.esp + 8);
        if (dummy && player && port == kernel::R32(dummy + mkd::kControls) &&
            port != kernel::R32(player + mkd::kControls) &&
            (tech >= 0 || mk3d::framedata::DummyHolds(int(action), mkd::kActionBlock, mkd::kActionDown))) {
            ctx.eax = tech >= 0 ? uint32_t(tech) : 1;  // a tech roll: its direction alone (no block, no buttons)
            ctx.esp += 4;  // ret (the caller pops the arguments)
            return;
        }
    }
    __imp__sub_0008A210(ctx, base);
}

// The practice dummy's tech roll (F6, framedata.h): while the game decides whether a fighter landing from a knockdown
// rolls, the dummy holds the roll's direction. A roll starts through the game's task switch, which leaves these checks
// by unwinding them, the scope with them.
// the tech roll check of twelve knockdown reactions and script command 0xD5
X86_EXTERN_FUNC(__imp__sub_0006E920);
X86_FUNC(sub_0006E920) {
    const uint32_t self = kernel::R32(mkd::kSelf);
    mk3d::framedata::TechScope tech(self && self == mkd::FighterObject(1));
    __imp__sub_0006E920(ctx, base);
}

// script command 0xD6's (Deadly Alliance's order: away, up, down)
X86_EXTERN_FUNC(__imp__sub_0006EB00);
X86_FUNC(sub_0006EB00) {
    const uint32_t self = kernel::R32(mkd::kSelf);
    mk3d::framedata::TechScope tech(self && self == mkd::FighterObject(1));
    __imp__sub_0006EB00(ctx, base);
}

// script command 0xDD's (rolls of their own)
X86_EXTERN_FUNC(__imp__sub_0006ECA0);
X86_FUNC(sub_0006ECA0) {
    const uint32_t self = kernel::R32(mkd::kSelf);
    mk3d::framedata::TechScope tech(self && self == mkd::FighterObject(1));
    __imp__sub_0006ECA0(ctx, base);
}

// The practice dummy crouches to block low attacks while it blocks standing (block all, after the first hit, at random;
// framedata.h LowScope, LowComing above). The hit's reaction decides the block. It is entered with the attacker as the
// fighter whose task runs and changes over to the victim itself (sub_00169440), so the victim is the other fighter as
// it begins: sub_0019E8D0(reaction, float, level): level 0 or 7 is blocked standing (sub_000755D0, not sub_00075860),
// 1 or 8 crouching (sub_00075860: it can block and holds down), 4 standing only, 5 and 9 either way. It keeps the
// victim's state at the hit as the one before (+0x218) and its block's tail (sub_0019D080) plays the crouching block
// (0xF00) when that has bit 0x100.
// For a low one on the dummy, the dummy holds down as well until this is decided, crouched first if still standing.
X86_EXTERN_FUNC(__imp__sub_0019E8D0);
X86_FUNC(sub_0019E8D0) {
    const uint32_t victim = kernel::R32(0x5FE9D4), level = kernel::R32(ctx.esp + 12);  // the other fighter
    const uint32_t attacker = kernel::R32(mkd::kSelf);
    const bool dummy = victim && victim == mkd::FighterObject(1);
    mk3d::framedata::LowScope low(dummy, level, level == 1 || level == 8, dummy ? kernel::R32(victim + mkd::kState) : 0);
    if (low.Crouch()) kernel::W32(victim + mkd::kState, low.Crouch());
    __imp__sub_0019E8D0(ctx, base);
    if (dummy && attacker) low.After(int(kernel::R32(attacker + mkd::kContact)), kernel::R32(victim + mkd::kState));
}
