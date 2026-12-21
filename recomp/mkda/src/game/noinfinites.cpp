// Deadly Alliance's rules against infinites (MK3D Online 0.1.21; crouch blocking ends a combo since 0.1.22):
//   - Bo' Rai Cho's Puke Puddle (back, forward + 2) cannot come out while the opponent is in a combo: hit since they
//     last stood, crouched, walked, attacked or blocked (down or getting up counts), or slipping in a puddle (the
//     puddle as they get up from a knockdown, a hit while they slip, a knockdown, the puddle again); a shove alone is
//     no combo for it;
//   - Frost's Ground Ice (down, back + 3) cannot come out once the combo has 3 hits or more (2.0.0 to 2.0.5 held her
//     slide back at 2 hits instead and lifted the game's own limit on Ground Ice; as before again since 2026-12-04);
//   - Drahmin's Ground Smash (back, down + 4) cannot come out once the combo has 6 hits or more (it stands a fighter
//     who is down or getting up back up, stunned, for another combo, another knockdown, the smash again);
//   - Sonya's Kiss of Death (down, back + 1) cannot come out in a combo of 9 hits or more;
//   a combo's hits count from when the opponent was last free, across knockdowns that cannot be teched (the game
//   starts its count again at each one); landing from one that can be teched ends the combo, rolled or not, as the
//   fighter could have rolled away (0.1.23), and since 0.1.33 the fighter may block from there: lying, getting up or
//   rolling (see the hook of sub_00051290).
// Blocking out of a knockdown is the game's own, as on the original Xbox: from 0.1.29 to 0.1.31 a fighter knocked off its
// feet could not block until it stood (hooks of sub_00057E20 and sub_00057F30), and with a fighter on its knees counted
// down too, Sonya's 2-Hit Axe Kick (Tae Kwon Do 4) became an infinite on a fighter holding block, so it went again.
// Also here: Scorpion's Hellfire and a fighter getting up, and an attack over Bo' Rai Cho's puddle; see the hooks of
// sub_00051B20 and sub_001381E0.
//
// The game's knockdowns that can be teched run the check sub_00051290 for the fighter as it lands (up or down rolls,
// away rolls back, the computer rolls at random): ten reaction routines call it (sub_00119280 after an uppercut, for
// one), and their twins for knockdowns that cannot be teched do not (sub_00119390 after Bo' Rai Cho's sweep; Frost's
// slide lands through sub_00053160).
//
// Deadly Alliance offers each character's special moves per attack button through sub_00076700(table): the button
// routines (sub_000E9440 button 1, sub_000E97A0 button 2, sub_000E9A40 button 3, sub_000E9D30 button 4) switch on
// the attacker's character (fighter +0x144) and pass that character's table for the button, some only below a
// number of hits (the game's own limits: Bo's button 2 only at 0 hits, Frost's button 3 under 3, which a knockdown
// that ends the combo gets round). A table's entries: a condition, a kind and an input window, the move, the
// directions before the button. The hits of the combo a fighter is in are its +0x1A0 (sub_00056480 shows them as
// "%d HITS" when the combo ends, and clears them).
//
// What these rules remember lives in guest physical memory, which a rollback puts back with the rest of the game,
// so two games playing online decide the same.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/events.h"
#include "game/frame.h"
#include "mk3d/framedata.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

X86_EXTERN_FUNC(__imp__sub_00076700);
X86_EXTERN_FUNC(__imp__sub_00051290);
X86_EXTERN_FUNC(__imp__sub_000537B0);
X86_EXTERN_FUNC(__imp__sub_0011D560);
X86_EXTERN_FUNC(__imp__sub_000E97A0);
X86_EXTERN_FUNC(__imp__sub_00053650);
X86_EXTERN_FUNC(__imp__sub_001381E0);
X86_EXTERN_FUNC(__imp__sub_00138100);
X86_EXTERN_FUNC(__imp__sub_00051B20);
X86_EXTERN_FUNC(__imp__sub_00050DF0);
X86_EXTERN_FUNC(__imp__sub_00053070);
X86_EXTERN_FUNC(__imp__sub_000580C0);

namespace mkda::rules {
namespace {

constexpr uint32_t kSelf = 0x320A18;      // the fighter whose task runs
constexpr uint32_t kOpponent = 0x320A0C;  // the other one, while it runs
constexpr uint32_t kFighter[2] = {0x2EA540, 0x2EA544};
constexpr uint32_t kCharacterId = 0x144;
constexpr uint32_t kState = 0x194;      // 0 stance, 0x12xx 0x13xx attacks, 0x0Axx blocks, others reactions
constexpr uint32_t kComboHits = 0x1A0;  // the hits of the combo it is in
constexpr uint32_t kSonya = 0x09, kFrost = 0x0B, kDrahmin = 0x12, kBoRaiCho = 0x14;
constexpr uint32_t kPuddleSlip = 0x4207;  // slipping in Bo' Rai Cho's puddle
constexpr uint32_t kPuddleTable = 0x2712AC;  // his button 2's special moves: back, forward

struct Limit {
    uint32_t character, table, hits;
    const char* move;
};
constexpr Limit kLimits[] = {
    {kBoRaiCho, kPuddleTable, 1, "Bo' Rai Cho's Puke Puddle"},  // button 2: back, forward
    {kFrost, 0x271330, 3, "Frost's Ground Ice"},             // button 3: down, back (the table's only move)
    {kDrahmin, 0x271200, 6, "Drahmin's Ground Smash"},       // button 4: back, down (the table's only move)
    {kSonya, 0x270D90, 9, "Sonya's Kiss of Death"},          // button 1: down, back
};

// blocking: sub_00057F30 (a hit landing) and sub_00057E20 (a block starting) refuse while +0x158 or +0x15C is set or
// before the frame +0x160 (on the count 0x42A8A0)
constexpr uint32_t kNoBlock = 0x158, kNoBlockToo = 0x15C, kBlockFrom = 0x160;
constexpr uint32_t kGameFrames = 0x42A8A0;

// Bo' Rai Cho's Jojutsu forward + 3: the name of a fighter's move script and the command after the one it is at, the
// command after this move's recovery counted from the name, what a strike did (0 nothing, 1 hit, 2 blocked)
constexpr uint32_t kScriptName = 0x9F0, kCommand = 0x9F8, kContact = 0x154, kBlocked = 2;
constexpr char kForwardThree[] = "jojutsu_3_towards";
constexpr uint32_t kForwardThreeRecovery = 0x970, kForwardThreeFirst = 0x918, kForwardThreeSecond = 0x94C;
constexpr uint32_t kForwardThreeOpensAfter = 12;  // frames after the second strike's last live frame

// his Jojutsu standing 4 and 2,4: -14 on block, by the block time their recovery commands give (14 frames in the script)
struct BlockTime {
    const char* script;
    uint32_t recovery, frames;  // the command after the recovery, counted from the name; the block time then
};
constexpr BlockTime kBlockTimes[] = {{"jojutsu_4", 0xAD8, 1}, {"jojutsu_2", 0x5E0, 4}};

// Moves -9 on block whose script gives the block back only as the move ends, the fighter in it to the end: from a set
// time after the strike was first seen blocked, the block opens for the rest of the move; the move gate (the next
// attack) stays. Sonya's Tae Kwon Do 3 (-30 on block in its script): the kick live while the next command is +0x950,
// then a wait (+0x958), then the recovery command (the one after it +0x974) with 9 more frames of block wait and of move
// gate, then stance. Bo' Rai Cho's Drunken Fist standing 4 (-14 on block and to attack in its script, 2026-11-24): the
// kick live at +0xEE8, a wait at +0xEF4, the recovery at +0xF10 (10 frames of block wait and move gate), then stance.
struct OpensAfter {
    uint32_t character;
    const char* script;
    uint32_t strike, wait, recovery;  // the command after each, counted from the script's name
    uint32_t frames;                  // after the frame's top that first sees the strike blocked
};
constexpr OpensAfter kOpensAfter[] = {
    {kSonya, "taekwondo_attack3", 0x950, 0x958, 0x974, 12},
    {kBoRaiCho, "drunken_4", 0xEE8, 0xEF4, 0xF10, 12},
};

// Moves that hold the opponent after a hit until a set number of frames after the attacker's own move gate opens: it
// stays in its hit reaction (the hook of sub_00053070 waits in it) until the frame before, and its move gate, stance
// wait and block stay shut to then, so it does nothing before. `after` is the command after the strike, counted from
// the script's name; the contact word says the strike hit.
struct HitHold {
    uint32_t character;
    const char* script;
    uint32_t after;
    uint32_t frames;
};
constexpr HitHold kHitHolds[] = {
    {kBoRaiCho, "drunken_1_down", 0x55C, 3},
};
constexpr uint32_t kMoveGate = 0x168, kStanceWait = 0x164;  // no new move, no stance before this frame (the count 0x42A8A0)
constexpr uint32_t kHit = 1;
constexpr uint32_t kHoldWait = 120;  // frames after the hit that the attacker's gate is waited for

// Moves whose strike, blocked, keeps the blocker in its block reaction `frames` longer. The reaction (sub_0011BD80)
// shows the block for a frame (sub_00055D20 waits it out) and then asks whether block is still held (its call of
// sub_000580C0) to go on to holding block, crouch blocking or stance. Before that ask the blocker waits a frame at a
// time in its block state, its task parked, so it does nothing before, whatever it presses. `after` is the command
// after the strike, counted from the script's name; the contact word says the strike was blocked.
struct BlockStun {
    uint32_t character;
    const char* script;
    uint32_t after;
    uint32_t frames;
};
constexpr BlockStun kBlockStuns[] = {
    {kBoRaiCho, "mizong_4_away", 0x764, 2},
};
constexpr uint32_t kStunAsk = 0x11C083;  // where the reaction's ask returns to
constexpr uint32_t kStunWait = 10;       // frames after the block was seen that the blocker's ask is waited for

// the block lock, see the hook of sub_000537B0
constexpr uint32_t kLockLater = 4;          // frames
constexpr uint32_t kFrameCount = 0x42A888;  // the count sub_000E7A90 times the block reaction with
constexpr uint32_t kAttackNoted = 0x1E4;    // the opponent's attack this fighter's block routine knows of
constexpr uint32_t kHitAt = 0x1B4;          // when the opponent's attack is to land, on that count
constexpr uint32_t kComputer = 0x20C;       // not 0: the computer plays this fighter

// guest memory: per side, the hits of the combo it is in or still getting up from (added up across knockdowns), and
// the game's own count when last looked at; the attack its block routine is not told of yet, and since when; the count
// set aside for the Puke Puddle's test (the hook of sub_000E97A0); per side, when a kOpensAfter move was seen blocked;
// per side, down from a knockdown it could tech roll out of (the hook of sub_00051290) and not free or hit since;
// per side, for a kHitHolds move, the count when it was first seen to hit, the count its opponent is held to, and which
// entry of the table it is; per side, for a kBlockStuns move, the count when it was first seen blocked and which entry
// it is, and per side, the count a blocker waits in its block reaction to
constexpr uint32_t kComboOf = 0, kSeenOf = 8, kLockAttack = 16, kLockSince = 24, kStyleAt = 32, kStrikeLive = 40, kFirstStrike = 48, kHeldHits = 56, kKickBlocked = 60, kTechDown = 68, kHitHold = 76, kHitUntil = 84, kHitIndex = 92, kStunSeen = 100, kStunIndex = 108, kStunUntil = 116, kBytes = 124;
uint32_t g_mem = 0;
uint32_t g_logged = 0;  // rule lines logged so far, the first 200 (LOG_FIRST is silent in release builds)

bool LogMore() { return g_logged < 200 && ++g_logged; }

constexpr uint32_t kShape[2] = {0x25B210, 0x25B248};  // the fighters' shapes: +4 the body spheres, +0x18 how many
constexpr uint32_t kSphereSize = 0x84;

// Bo' Rai Cho's Puke Puddle, see the hook of sub_001381E0
constexpr uint32_t kProjectile = 0x31FA8C, kProjectileObject = 0x31FA88;  // the one whose routine runs, and its object
constexpr uint32_t kProjectileVictim = 0x10;  // the fighter it is against
constexpr uint32_t kObjectPlace = 0x84;       // x, height, z
constexpr uint32_t kSideOf = 0x148;           // a fighter's side: 0 or 1
constexpr uint32_t kSphereCentre = 0x44, kSphereRadius = 0x50;
constexpr float kPuddleReach = 0.6f;   // its size: a sphere's edge this near its middle
constexpr uint32_t kProjectileReach = 0x38;  // where the game's own test reads it
constexpr float kLegOver = 1.1f;      // its underside at most this high above the puddle
constexpr float kOnFloor = 0.2f;      // and the fighter's lowest sphere this near the floor: one foot on it
constexpr uint32_t kBodyObject = 0x28;   // a fighter's object: +0x98 how fast it goes up
constexpr uint32_t kBodyPoint = 0xA28;   // a fighter's body point: x, height, z
// The splats drawn on the floor, which the game's own logic scatters and grows (sub_00093240, the effect's task): the
// task's data holds the effect's block, the block its object and three copies of the splats, one read a frame.
constexpr uint32_t kTaskList = 0x32141C;  // nodes: +0x00 the task, +0x04 the next node, +0x10 the task's serial
constexpr uint32_t kNodeNext = 0x04, kNodeSerial = 0x10;
constexpr uint32_t kTaskSerial = 0x04, kTaskId = 0x08, kTaskRoutine = 0x30, kTaskData = 0x38;
constexpr uint32_t kSplatTask = 0xA002, kSplatRoutine = 0x93240;
constexpr uint32_t kBlockObject = 0x2C, kBlockSerial = 0x30, kBlockBytes = 0x1000;
constexpr uint32_t kSplatCount = 0x9C, kSplatCopy = 0xA4, kSplatStride = 0x13C;
constexpr uint32_t kCopyBytes = 0x60, kCopyPlaces = 0xE0, kCopySizes = 0xEC;
constexpr uint32_t kMaxSplats = 64;
constexpr float kSplatRadius = 0.43f;  // of a splat's width: the round part of its picture

// Scorpion's Hellfire, see the hook of sub_00051B20
constexpr uint32_t kScorpion = 0x00;
constexpr uint32_t kOpponentObject = 0x320A10;  // the object of the other fighter, while a task runs
constexpr uint32_t kHellfireSpot = 0x200;       // the fighter's: the x and, 4 on, the z it remembers
constexpr float kHellfireGame = 0.5f, kHellfireReach = 0.6f;

// LT in Frost's string, see the hook of sub_00053650: the players' rings of presses, 30 entries {action, frame count
// 0x42A888, ...}, the index of the newest, and the action and frame of the press a move last used
constexpr uint32_t kObject = 0x320A14;  // the object of the fighter whose task runs
constexpr uint32_t kObjects[2] = {0x2EA538, 0x2EA53C};
constexpr uint32_t kRing[2] = {0x42C220, 0x42C0A0}, kNewest[2] = {0x266B3C, 0x266B40};
constexpr uint32_t kRingEntries = 30, kRingEntry = 12;
constexpr uint32_t kUsedAction[2] = {0x3209F8, 0x3209F0}, kUsedFrame[2] = {0x3209F4, 0x3209EC};
constexpr uint32_t kActionStyle = 2, kActionAttackFirst = 4, kActionAttackLast = 7;  // LT; buttons 2, 4, 3, 1
constexpr uint32_t kStyleWait = 20;  // frames an attack button may come after the LT and still leave it standing

struct Presses {
    uint32_t action, frame, beforeAction, beforeFrame;
};

Presses PressesOf(int side) {
    const uint32_t i = kernel::R32(kNewest[side]) % kRingEntries;
    const uint32_t newest = kRing[side] + i * kRingEntry;
    const uint32_t before = kRing[side] + ((i + kRingEntries - 1) % kRingEntries) * kRingEntry;
    return {kernel::R32(newest), kernel::R32(newest + 4), kernel::R32(before), kernel::R32(before + 4)};
}

uint32_t Mem() {
    if (!g_mem) {
        g_mem = mem::AllocContiguous(kBytes, 0, 0xFFFFFFFF, 16);
        if (g_mem)
            for (uint32_t i = 0; i < kBytes; i += 4) kernel::W32(g_mem + i, 0);
    }
    return g_mem;
}

int Side(uint32_t fighter) {
    if (!fighter) return -1;
    for (int s = 0; s < 2; s++)
        if (kernel::R32(kFighter[s]) == fighter) return s;
    return -1;
}

// free again: standing, crouching (0x100 going down, 0x101 down), walking (0x2000 forward, 0x2001 back), attacking,
// or blocking standing (0x0Axx) or crouching (0x900 holding it, 0x901: the crouch block routines set them)
bool Free(uint32_t state) {
    const uint32_t kind = state & 0xFF00;
    return state == 0 || kind == 0x0100 || kind == 0x2000 || kind == 0x1200 || kind == 0x1300 || kind == 0x0A00 ||
           kind == 0x0900;
}

// Bo' Rai Cho in his Jojutsu forward + 3
bool InForwardThree(uint32_t f) {
    if (kernel::R32(f + kCharacterId) != kBoRaiCho) return false;
    const uint32_t kind = kernel::R32(f + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return false;
    const uint32_t name = kernel::R32(f + kScriptName);
    return mem::IsCommitted(name) && mem::IsCommitted(name + sizeof kForwardThree - 1) &&
           std::memcmp(kernel::HostPtr(name), kForwardThree, sizeof kForwardThree) == 0;
}

void OpenBlock(uint32_t f) {
    kernel::W32(f + kBlockFrom, 0);
    kernel::W32(f + kNoBlock, 0);
    kernel::W32(f + kNoBlockToo, 0);
}

// from a frame's top, so both sides have it before either's task runs: the last frame the second strike was live (the
// first must have come: a command left over from one cut short is not this one's), and with that strike blocked, the
// block open from kForwardThreeOpensAfter frames later
void ForwardThreeBlock(uint32_t f, int side, uint32_t m) {
    uint32_t live = 0, first = 0;
    if (f && mem::IsCommitted(f) && InForwardThree(f)) {
        const uint32_t at = kernel::R32(f + kCommand) - kernel::R32(f + kScriptName), now = kernel::R32(kGameFrames);
        live = kernel::R32(m + kStrikeLive + side * 4);
        first = kernel::R32(m + kFirstStrike + side * 4);
        if (at == kForwardThreeFirst) first = 1;
        if (first && at == kForwardThreeSecond) live = now;
        if (live && kernel::R32(f + kContact) == kBlocked && now >= live + kForwardThreeOpensAfter) OpenBlock(f);
    }
    kernel::W32(m + kStrikeLive + side * 4, live);
    kernel::W32(m + kFirstStrike + side * 4, first);
}

// a fighter in a kOpensAfter move past its startup: the strike live, the wait after it, or the recovery (`at`, the
// command after the one it is at). The contact word is cleared as a strike starts, so from the strike on it is its own.
const OpensAfter* InOpensAfter(uint32_t f, uint32_t& at) {
    const uint32_t kind = kernel::R32(f + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return nullptr;
    const uint32_t character = kernel::R32(f + kCharacterId), name = kernel::R32(f + kScriptName);
    for (const OpensAfter& move : kOpensAfter) {
        const size_t size = std::strlen(move.script) + 1;
        if (character != move.character || !mem::IsCommitted(name) || !mem::IsCommitted(name + uint32_t(size) - 1) ||
            std::memcmp(kernel::HostPtr(name), move.script, size) != 0)
            continue;
        at = kernel::R32(f + kCommand) - name;
        return at == move.strike || at == move.wait || at == move.recovery ? &move : nullptr;
    }
    return nullptr;
}

// from a frame's top, so both sides have it before either's task runs: the count when the strike was first seen
// blocked, and from the move's frames later the block open for the rest of the move
void OpensAfterBlock(uint32_t f, int side, uint32_t m) {
    uint32_t blocked = 0, at = 0;
    if (f && mem::IsCommitted(f)) {
        if (const OpensAfter* move = InOpensAfter(f, at)) {
            const uint32_t now = kernel::R32(kGameFrames);
            blocked = kernel::R32(m + kKickBlocked + side * 4);
            if (!blocked && kernel::R32(f + kContact) == kBlocked) blocked = now;
            if (blocked && at != move->strike && now >= blocked + move->frames) OpenBlock(f);
        }
    }
    kernel::W32(m + kKickBlocked + side * 4, blocked);
}

// a fighter in a kHitHolds move, from its strike on
bool InHitHold(uint32_t f, const HitHold& move) {
    const uint32_t kind = kernel::R32(f + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return false;
    const uint32_t name = kernel::R32(f + kScriptName);
    const size_t size = std::strlen(move.script) + 1;
    return kernel::R32(f + kCharacterId) == move.character && mem::IsCommitted(name) &&
           mem::IsCommitted(name + uint32_t(size) - 1) && std::memcmp(kernel::HostPtr(name), move.script, size) == 0 &&
           kernel::R32(f + kCommand) - name >= move.after;
}

// from a frame's top, so both sides have it before either's task runs: the frame a kHitHolds move was first seen to
// hit, then, once the attacker's move gate is set by the move's recovery, the frame the opponent is held to (that
// gate and `frames` more), with its move gate, stance wait and block raised to it every frame until then
void HitHolds(int side, uint32_t m) {
    const uint32_t f = kernel::R32(kFighter[side]), v = kernel::R32(kFighter[1 - side]);
    uint32_t since = kernel::R32(m + kHitHold + side * 4), until = kernel::R32(m + kHitUntil + side * 4);
    uint32_t index = kernel::R32(m + kHitIndex + side * 4);
    if (f && v && mem::IsCommitted(f) && mem::IsCommitted(v)) {
        const uint32_t now = kernel::R32(kGameFrames);
        if (!since && kernel::R32(f + kContact) == kHit) {
            for (uint32_t i = 0; i < std::size(kHitHolds); i++) {
                if (!InHitHold(f, kHitHolds[i])) continue;
                since = now;
                until = 0;
                index = i;
                break;
            }
        }
        if (since && index < std::size(kHitHolds)) {
            const uint32_t gate = kernel::R32(f + kMoveGate);
            if ((kernel::R32(f + kState) & 0xFF00) == 0x600) {
                since = until = 0;  // the attacker was hit
            } else if (!until) {
                if (gate > now) until = gate + kHitHolds[index].frames;
                else if (now > since + kHoldWait) since = 0;
            }
            if (until) {
                if (now >= until) {
                    since = until = 0;
                } else {
                    for (uint32_t at : {kMoveGate, kStanceWait, kBlockFrom})
                        kernel::W32(v + at, std::max(kernel::R32(v + at), until));
                }
            }
        }
    } else {
        since = until = 0;
    }
    kernel::W32(m + kHitHold + side * 4, since);
    kernel::W32(m + kHitUntil + side * 4, until);
    kernel::W32(m + kHitIndex + side * 4, index);
}

// a fighter a kHitHolds move holds that has not been let go yet: from the hit until the frame before its hold ends,
// when the neutral it goes to after its reaction runs and its stance wait is the last frame of the hold
bool HeldByHit(uint32_t f) {
    const uint32_t m = Mem();
    const int side = Side(f);
    if (!m || side < 0 || (kernel::R32(f + kState) & 0xFF00) != 0x600) return false;
    const uint32_t since = kernel::R32(m + kHitHold + (1 - side) * 4), until = kernel::R32(m + kHitUntil + (1 - side) * 4);
    return since && (!until || kernel::R32(kGameFrames) + 1 < until);
}

// a fighter in a kBlockStuns move, from its strike on
bool InBlockStun(uint32_t f, const BlockStun& move) {
    const uint32_t kind = kernel::R32(f + kState) & 0xFF00;
    if (kind != 0x1200 && kind != 0x1300) return false;
    const uint32_t name = kernel::R32(f + kScriptName);
    const size_t size = std::strlen(move.script) + 1;
    return kernel::R32(f + kCharacterId) == move.character && mem::IsCommitted(name) &&
           mem::IsCommitted(name + uint32_t(size) - 1) && std::memcmp(kernel::HostPtr(name), move.script, size) == 0 &&
           kernel::R32(f + kCommand) - name >= move.after;
}

// from a frame's top, so both sides have it before either's task runs: the count a kBlockStuns move was first seen
// blocked, kept while the move goes on and at least kStunWait frames; with it gone, the opponent's wait too
void BlockStunSeen(uint32_t f, int side, uint32_t m) {
    uint32_t seen = kernel::R32(m + kStunSeen + side * 4), index = kernel::R32(m + kStunIndex + side * 4);
    const uint32_t now = kernel::R32(kGameFrames);
    bool in = false;
    if (f && mem::IsCommitted(f) && kernel::R32(f + kContact) == kBlocked) {
        for (uint32_t i = 0; i < std::size(kBlockStuns) && !in; i++) {
            if (!InBlockStun(f, kBlockStuns[i])) continue;
            in = true;
            if (!seen) {
                seen = now;
                index = i;
            }
        }
    }
    if (seen && !in && (now > seen + kStunWait || now < seen)) seen = 0;
    if (!seen) kernel::W32(m + kStunUntil + (1 - side) * 4, 0);
    kernel::W32(m + kStunSeen + side * 4, seen);
    kernel::W32(m + kStunIndex + side * 4, index);
}

void BlockRules(int side, uint32_t m) {
    const uint32_t f = kernel::R32(kFighter[side]);
    ForwardThreeBlock(f, side, m);
    OpensAfterBlock(f, side, m);
    HitHolds(side, m);
    BlockStunSeen(f, side, m);
}

// a blocker at its block reaction's ask, for the first time since the opponent's kBlockStuns move was seen blocked:
// the count it waits to from here
bool BlockStunStarts(uint32_t f) {
    const uint32_t m = Mem();
    const int side = Side(f);
    if (!m || side < 0) return false;
    const uint32_t seen = kernel::R32(m + kStunSeen + (1 - side) * 4);
    const uint32_t index = kernel::R32(m + kStunIndex + (1 - side) * 4);
    const uint32_t now = kernel::R32(kGameFrames);
    if (!seen || now > seen + kStunWait || kernel::R32(m + kStunUntil + side * 4) || index >= std::size(kBlockStuns))
        return false;
    kernel::W32(m + kStunUntil + side * 4, now + kBlockStuns[index].frames);
    return true;
}

// still waiting in the block reaction
bool InBlockStunWait(uint32_t f) {
    const uint32_t m = Mem();
    const int side = Side(f);
    return m && side >= 0 && kernel::R32(kGameFrames) < kernel::R32(m + kStunUntil + side * 4);
}

// The special button's wait: none, as the PS2 plays it. The BLACK command (sub_000EA4B0) starts no move while the timer
// of the fighter's style (+0x16C, +0x170) is later than the always count (0x42A888), and the timers' only writer
// (sub_00050DF0) sets them on the other count (0x42A8A0), which stands still while the game is paused. The PS2's two
// counts are far apart before its first fight (900 frames in the owner's save), so there a special comes out again as
// soon as its last one ends. Here the timers are never set, which plays the same from the first frame, paused or not,
// on both sides of a match; nothing is state, so a rollback changes nothing.
// From 2.0.0 to 2.0.32 the Xbox's wait was held through a pause instead: a timer set on the always count (the hook of
// sub_00050DF0 added what the two counts are apart), and while a fight was paused its timers went on with that count
// (the main loop has counted this frame already, so the pause flag here says whether the unpaused count stood still).
// MKDA_TEST_SPECIAL_WAIT (tests): 1 that held wait, 0 the game's own (every paused frame comes off every later wait).
constexpr uint32_t kSpecialWait[2] = {0x16C, 0x170};  // style 0 and 1; the weapon has none
constexpr uint32_t kStyle = 0x8A0;
enum class SpecialWait { kGame, kHeld, kNone };
SpecialWait SpecialWaitMode() {
    static const SpecialWait mode = [] {
        const char* const v = std::getenv("MKDA_TEST_SPECIAL_WAIT");
        return v && v[0] == '0' ? SpecialWait::kGame : v && v[0] == '1' ? SpecialWait::kHeld : SpecialWait::kNone;
    }();
    return mode;
}

void SpecialWaitWhilePaused() {
    if (!kernel::R32(mkda::kPaused) || kernel::R32(mkda::kMainTask) != mkda::kFightTask ||
        SpecialWaitMode() != SpecialWait::kHeld)
        return;
    for (int s = 0; s < 2; s++) {
        const uint32_t f = kernel::R32(kFighter[s]);
        if (!f || !mem::IsCommitted(f) || !mem::IsCommitted(f + kSpecialWait[1] + 3)) continue;
        for (uint32_t at : kSpecialWait) kernel::W32(f + at, kernel::R32(f + at) + 1);
    }
}

void EachFrame(uint64_t) {
    const uint32_t m = Mem();
    if (!m) return;
    SpecialWaitWhilePaused();
    for (int s = 0; s < 2; s++) {
        BlockRules(s, m);
        const uint32_t f = kernel::R32(kFighter[s]);
        const bool here = f && mem::IsCommitted(f);
        // a style change that went ahead of an attack button: as it started it marked the newest press used, and that
        // is the button. Mark the LT instead, so the new style's script sees the button.
        if (const uint32_t since = kernel::R32(m + kStyleAt + s * 4)) {
            const Presses p = PressesOf(s);
            if (kernel::R32(kUsedAction[s]) == p.action && kernel::R32(kUsedFrame[s]) == p.frame) {
                kernel::W32(kUsedAction[s], p.beforeAction);
                kernel::W32(kUsedFrame[s], p.beforeFrame);
                kernel::W32(m + kStyleAt + s * 4, 0);
            } else if (kernel::R32(kFrameCount) - since > 8) {
                kernel::W32(m + kStyleAt + s * 4, 0);
            }
        }
        const uint32_t hits = here ? kernel::R32(f + kComboHits) : 0;
        if (!here || Free(kernel::R32(f + kState))) {
            kernel::W32(m + kComboOf + s * 4, 0);
            kernel::W32(m + kSeenOf + s * 4, hits);
            kernel::W32(m + kTechDown + s * 4, 0);
            continue;
        }
        const uint32_t seen = kernel::R32(m + kSeenOf + s * 4);
        if (hits > seen) {
            kernel::W32(m + kComboOf + s * 4, kernel::R32(m + kComboOf + s * 4) + hits - seen);
            kernel::W32(m + kTechDown + s * 4, 0);
        }
        kernel::W32(m + kSeenOf + s * 4, hits);
    }
}

// the hits of the combo a fighter is in, with those of this frame so far
uint32_t ComboHits(uint32_t fighter, int side, uint32_t m) {
    const uint32_t hits = kernel::R32(fighter + kComboHits);
    if (side < 0 || !m) return hits;
    const uint32_t seen = kernel::R32(m + kSeenOf + side * 4);
    return std::max(hits, kernel::R32(m + kComboOf + side * 4) + (hits > seen ? hits - seen : 0));
}

// down from a knockdown it could tech roll out of and not hit since: its combo is over (the hook of sub_00051290),
// though the game may keep its count until it stands again (a knockdown whose reaction does not end the combo as it
// lands, as the reaction script r_face3_spinonback)
bool DownFromTech(uint32_t fighter, uint32_t m) {
    const int side = Side(fighter);
    return m && side >= 0 && kernel::R32(m + kTechDown + side * 4) && !kernel::R32(m + kComboOf + side * 4) &&
           kernel::R32(fighter + kComboHits) <= kernel::R32(m + kSeenOf + side * 4);
}

// in the reaction to a shove (the Black button's move in a style) with no other hit in its combo: the Puke Puddle's
// test takes it as free
constexpr char kShoved[] = "r_shoved";
bool OnlyShoved(uint32_t fighter, uint32_t m) {
    const uint32_t name = kernel::R32(fighter + kScriptName);
    if (!mem::IsCommitted(name) || !mem::IsCommitted(name + sizeof kShoved - 1) ||
        std::memcmp(kernel::HostPtr(name), kShoved, sizeof kShoved) != 0)
        return false;
    return ComboHits(fighter, Side(fighter), m) <= 1;
}

// the opponent's count, set aside for the Puke Puddle's test, back where the game had it
void PutHitsBack() {
    const uint32_t m = Mem(), opp = kernel::R32(kOpponent);
    const uint32_t held = m ? kernel::R32(m + kHeldHits) : 0;
    if (!held) return;
    kernel::W32(m + kHeldHits, 0);
    if (opp && mem::IsCommitted(opp) && !kernel::R32(opp + kComboHits)) kernel::W32(opp + kComboHits, held);
}

// PutHitsBack as the button routine returns or a task switch in it unwinds
class HitsBack {
public:
    HitsBack() = default;
    ~HitsBack() { PutHitsBack(); }
    HitsBack(const HitsBack&) = delete;
    HitsBack& operator=(const HitsBack&) = delete;
};

const bool g_registered = (mk3d::OnFrameStart(&EachFrame), true);

float AsFloat(uint32_t word) {
    float v;
    std::memcpy(&v, &word, sizeof v);
    return v;
}

float ReadFloat(uint32_t at) { return AsFloat(kernel::R32(at)); }

// a fighter attacking on one foot, with its body over the puddle whose routine runs
bool KickOverPuddle() {
    const uint32_t p = kernel::R32(kProjectile), o = kernel::R32(kProjectileObject);
    const uint32_t victim = p ? kernel::R32(p + kProjectileVictim) : 0;
    if (!o || !victim) return false;
    const uint32_t kind = kernel::R32(victim + kState) & 0xFF00;
    const uint32_t side = kernel::R32(victim + kSideOf);
    if ((kind != 0x1200 && kind != 0x1300) || side > 1) return false;
    const uint32_t spheres = kernel::R32(kShape[side] + 4), count = kernel::R32(kShape[side] + 0x18);
    if (!spheres || !count || count > 64 || !mem::IsCommitted(spheres) ||
        !mem::IsCommitted(spheres + count * kSphereSize - 1))
        return false;
    const float px = ReadFloat(o + kObjectPlace), py = ReadFloat(o + kObjectPlace + 4), pz = ReadFloat(o + kObjectPlace + 8);
    float lowest = 1e9f;
    bool over = false;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t c = spheres + i * kSphereSize + kSphereCentre;
        const float dx = ReadFloat(c) - px, dz = ReadFloat(c + 8) - pz;
        const float r = ReadFloat(spheres + i * kSphereSize + kSphereRadius);
        const float under = ReadFloat(c + 4) - r - py;
        const float reach = kPuddleReach + r;
        lowest = std::min(lowest, under);
        if (under < kLegOver && dx * dx + dz * dz < reach * reach) over = true;
    }
    return over && lowest < kOnFloor;
}

// the splats on the floor of the puddle whose object this is: the effect nearest to it
struct Splats {
    uint32_t places = 0, sizes = 0, stride = 0, count = 0;

    // a circle on the floor touches one of them
    bool Touch(float x, float z, float r) const {
        for (uint32_t i = 0; i < count; i++) {
            const float dx = x - ReadFloat(places + i * stride), dz = z - ReadFloat(places + i * stride + 8);
            const float reach = ReadFloat(sizes + i * stride) * kSplatRadius + r;
            if (dx * dx + dz * dz < reach * reach) return true;
        }
        return false;
    }
};

Splats SplatsOf(uint32_t object) {
    Splats out;
    float nearest = 1.0f;  // squared: one further away is another puddle's
    uint32_t node = kernel::R32(kTaskList);
    for (int i = 0; node && mem::IsCommitted(node) && i < 1024; i++, node = kernel::R32(node + kNodeNext)) {
        const uint32_t task = kernel::R32(node);
        if (!task || !mem::IsCommitted(task) || kernel::R32(node + kNodeSerial) != kernel::R32(task + kTaskSerial) ||
            kernel::R32(task + kTaskId) != kSplatTask || kernel::R32(task + kTaskRoutine) != kSplatRoutine)
            continue;
        const uint32_t data = kernel::R32(task + kTaskData);
        const uint32_t block = data && mem::IsCommitted(data) ? kernel::R32(data) : 0;
        if (!block || !mem::IsCommitted(block) || !mem::IsCommitted(block + kBlockBytes - 1)) continue;
        const uint32_t at = kernel::R32(block + kBlockObject);
        if (!at || !mem::IsCommitted(at) || kernel::R32(at + 4) != kernel::R32(block + kBlockSerial)) continue;
        const float dx = ReadFloat(at + kObjectPlace) - ReadFloat(object + kObjectPlace);
        const float dz = ReadFloat(at + kObjectPlace + 8) - ReadFloat(object + kObjectPlace + 8);
        const uint32_t count = kernel::R32(block + kSplatCount), copy = kernel::R32(block + kSplatCopy);
        if (dx * dx + dz * dz >= nearest || !count || count > kMaxSplats || copy > 2) continue;
        Splats s;
        s.places = kernel::R32(block + kCopyPlaces + copy * kCopyBytes);
        s.sizes = kernel::R32(block + kCopySizes + copy * kCopyBytes);
        s.stride = kernel::R32(block + kSplatStride);
        s.count = count;
        const uint32_t bytes = count * s.stride;
        if (!s.places || !s.sizes || s.stride < 12 || s.stride > 64 || !mem::IsCommitted(s.places) ||
            !mem::IsCommitted(s.sizes) || !mem::IsCommitted(s.places + bytes - 1) ||
            !mem::IsCommitted(s.sizes + bytes - 1))
            continue;
        nearest = dx * dx + dz * dz;
        out = s;
    }
    return out;
}

// a fighter with a foot at the floor on one of them, or coming down from a jump (0x6001 forward, 0x6200 back, 0x32xx an
// attack in the air; not 0x6000, the take-off) with a foot at the floor and its body over them. Only a fighter that acts
// for itself: one that is hit or down has the game's own test alone.
bool StandsInPuddle() {
    const uint32_t p = kernel::R32(kProjectile), o = kernel::R32(kProjectileObject);
    const uint32_t victim = p ? kernel::R32(p + kProjectileVictim) : 0;
    if (!o || !victim) return false;
    const uint32_t state = kernel::R32(victim + kState), kind = state & 0xFF00;
    const uint32_t side = kernel::R32(victim + kSideOf);
    const bool air = kind == 0x3200 || kind == 0x6200 || (kind == 0x6000 && state != 0x6000);
    const bool turns = kind == 0x0200;  // turning round on its feet, as after a jump past the other one
    if (side > 1 || !(air || turns || state == 0x6000 || Free(state))) return false;
    const uint32_t spheres = kernel::R32(kShape[side] + 4), count = kernel::R32(kShape[side] + 0x18);
    if (!spheres || !count || count > 64 || !mem::IsCommitted(spheres) ||
        !mem::IsCommitted(spheres + count * kSphereSize - 1))
        return false;
    const float floor = ReadFloat(o + kObjectPlace + 4);
    Splats splats;
    bool down = false;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t c = spheres + i * kSphereSize + kSphereCentre;
        const float r = ReadFloat(spheres + i * kSphereSize + kSphereRadius);
        if (ReadFloat(c + 4) - r - floor >= kOnFloor) continue;
        if (!down) splats = SplatsOf(o);
        down = true;
        if (splats.Touch(ReadFloat(c), ReadFloat(c + 8), r)) return true;
    }
    if (!down || !air) return false;
    const uint32_t body = kernel::R32(victim + kBodyObject);
    if (!body || !mem::IsCommitted(body + 0x9B) || ReadFloat(body + 0x98) > 0.0f) return false;
    return splats.Touch(ReadFloat(victim + kBodyPoint), ReadFloat(victim + kBodyPoint + 8), 0.0f);
}

}  // namespace

// the frame data panel asks first, from its own frame hook, so it reads what this frame's fighters can do
void BlockRulesAtTop(int side) {
    if (const uint32_t m = Mem()) BlockRules(side, m);
}

}  // namespace mkda::rules

// the neutral a fighter goes to as its hit reaction ends: while a move holds it, it waits in the reaction a frame at a
// time, as the game's own waits do (the wait time 0x321420, the task's yield at vtable +0x18)
X86_FUNC(sub_00053070) {
    using namespace mkda::rules;
    while (HeldByHit(kernel::R32(kSelf))) {
        kernel::W32(0x321420, 0x3F800000);
        X86_PUSH32(0x53098u);
        x86_icall(ctx, base, kernel::R32(kernel::R32(kernel::R32(0x321428)) + 0x18));
    }
    __imp__sub_00053070(ctx, base);
}

// the block reaction's ask whether block is still held: a kBlockStuns move's blocker waits before it a frame at a time,
// as the reaction's own wait does (the wait time 0x321420, the task's yield at vtable +0x18)
X86_FUNC(sub_000580C0) {
    using namespace mkda::rules;
    if (kernel::R32(ctx.esp) == kStunAsk && BlockStunStarts(kernel::R32(kSelf))) {
        while (InBlockStunWait(kernel::R32(kSelf))) {
            kernel::W32(0x321420, 0x3F800000);
            X86_PUSH32(0x55D52u);
            x86_icall(ctx, base, kernel::R32(kernel::R32(kernel::R32(0x321428)) + 0x18));
        }
    }
    __imp__sub_000580C0(ctx, base);
}

// a character's special moves for a button: the limited ones are not looked at past their hits
X86_FUNC(sub_00076700) {
    using namespace mkda::rules;
    const uint32_t table = kernel::R32(ctx.esp + 4), self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    for (const Limit& l : kLimits) {
        if (table != l.table || !self || !opp || kernel::R32(self + kCharacterId) != l.character) continue;
        uint32_t hits = ComboHits(opp, Side(opp), Mem());
        if (table == kPuddleTable && OnlyShoved(opp, Mem())) hits = 0;
        // slipping in a puddle is a combo too, before any hit has counted
        if (kernel::R32(opp + kState) == kPuddleSlip) hits = std::max<uint32_t>(hits, 1);
        if (hits >= l.hits) {
            if (LogMore()) LOGR("rules: %s held back: the opponent is in a %u hit combo", l.move, hits);
            ctx.esp += 4;  // ret: the caller pops the table
            return;
        }
        if (LogMore()) LOGR("rules: %s may come out: the opponent is at %u hits", l.move, hits);
    }
    if (table == kPuddleTable) PutHitsBack();  // the game's test has passed: nothing else sees the difference
    __imp__sub_00076700(ctx, base);
}

// the fighter whose task runs lands from a knockdown it can tech roll out of: its combo ends here, rolled or not, and
// the hits it takes from now start a new one.
//
// And it may block from here (0.1.33), lying, getting up or rolling. A hit's reaction (the table at 0x2455D8, read by
// sub_0011B050) can leave its victim unable to block (+0x15C), and the end of the attacker's move lets it go
// (sub_000558E0 and the recovery 0x55AC0 call sub_00057DA0); a fighter knocked down after that blocks as it lies, gets up
// and rolls. A move that never lets go left its victim unable to block until it stood again: Frost's slide (sub_000EBFD0
// ends into stance without it), so a slide under a juggled opponent and a strike as it landed caught it getting up or
// rolling, again and again. Now landing clears the three, as the game's own sub_00057D60 does. The computer's fighters
// stay as they are (it blocks by its own state, sub_00057F30). Game state only, so two games online decide the same.
X86_FUNC(sub_00051290) {
    using namespace mkda::rules;
    const uint32_t self = kernel::R32(kSelf), m = Mem();
    const int side = Side(self);
    if (m && side >= 0) {
        if (kernel::R32(m + kComboOf + side * 4) && LogMore())
            LOGR("rules: P%d lands from a knockdown it can tech roll out of: its combo ends", side + 1);
        kernel::W32(m + kComboOf + side * 4, 0);
        kernel::W32(m + kSeenOf + side * 4, kernel::R32(self + kComboHits));
        kernel::W32(m + kTechDown + side * 4, 1);
    }
    if (side >= 0 && !kernel::R32(self + kComputer)) {
        if (kernel::R32(self + kNoBlock) || kernel::R32(self + kNoBlockToo) ||
            kernel::R32(self + kBlockFrom) > kernel::R32(kGameFrames)) {
            if (LogMore()) LOGR("rules: P%d lands from a knockdown it can tech roll out of: it may block again", side + 1);
        }
        kernel::W32(self + kNoBlock, 0);
        kernel::W32(self + kNoBlockToo, 0);
        kernel::W32(self + kBlockFrom, 0);
    }
    // the practice dummy's tech roll (F6, framedata.h): the dummy holds the roll's direction while the check reads it
    mk3d::framedata::TechScope tech(side == 1);
    __imp__sub_00051290(ctx, base);
}

// The block lock comes four frames later. Holding block (sub_000E7480), a fighter asks every frame which attack the
// opponent is on (this function, the opponent's +0x1B0, against its own +0x1E4). A new one starts a block reaction timed
// to end as the hit lands (sub_000E7A90), and the routine reads no buttons until it ends: a fighter who lets go after
// that stays in block, and then takes the hit in full. Here the routine hears of a new attack kLockLater frames after it
// starts, so for those frames its own check of the block button still lets the fighter go; the frame it hears, it locks
// as before. A fighter who keeps holding blocks as ever. The computer's fighters stay as they are. All of it is game
// state and guest memory, so a rollback puts it back and two games online decide the same.
X86_FUNC(sub_000537B0) {
    using namespace mkda::rules;
    const uint32_t from = kernel::R32(ctx.esp);  // the three places in sub_000E7480 that ask
    __imp__sub_000537B0(ctx, base);
    if (from != 0xE7661 && from != 0xE768F && from != 0xE7875) return;
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent), m = Mem();
    const int side = Side(self);
    if (!m || side < 0 || !opp || kernel::R32(self + kComputer)) return;
    const uint32_t attack = ctx.eax, noted = kernel::R32(self + kAttackNoted), now = kernel::R32(kFrameCount);
    if (attack == noted) {
        kernel::W32(m + kLockAttack + side * 4, attack);
        return;
    }
    if (kernel::R32(m + kLockAttack + side * 4) != attack) {
        kernel::W32(m + kLockAttack + side * 4, attack);
        kernel::W32(m + kLockSince + side * 4, now);
    }
    // a hit about to land gets its reaction now: sub_000E7A90 divides by the frames left
    const int32_t left = int32_t(kernel::R32(opp + kHitAt) - now);
    if (now - kernel::R32(m + kLockSince + side * 4) >= kLockLater || left <= 2) return;
    ctx.eax = noted;
}

// Frost's string 1, 1, 2, 2, LT, 4, 1 has LT and then the next attack button a few frames later. A move's script
// only asks about the newest press (this function: the newest entry of the player's ring of presses, unless a move has
// used it), and it reaches its style change check some frames after the hit, so an attack button pressed in those frames
// hid the LT and the old style's move came out, or none: the string ended there. Now, for Frost, the check
// also sees an unused LT right behind the newest press: the style change happens and the button waits for the new style's
// script (EachFrame). The ring and the mark are guest memory, so a rollback puts them back. The computer's stay as they
// are, and so do other fighters'.
X86_FUNC(sub_00053650) {
    using namespace mkda::rules;
    const uint32_t self = kernel::R32(kSelf), m = Mem();
    const uint32_t character = self ? kernel::R32(self + kCharacterId) : 0xFFFFFFFF;
    if (kernel::R32(ctx.esp + 4) == kActionStyle && self && m && character == kFrost &&
        !kernel::R32(self + kComputer)) {
        const int side = kernel::R32(kObject) == kernel::R32(kObjects[0]) ? 0 : 1;
        const Presses p = PressesOf(side);
        const uint32_t usedAction = kernel::R32(kUsedAction[side]), usedFrame = kernel::R32(kUsedFrame[side]);
        const bool used = (usedAction == p.action && usedFrame == p.frame) ||
                          (usedAction == p.beforeAction && usedFrame == p.beforeFrame);
        if (p.action >= kActionAttackFirst && p.action <= kActionAttackLast && p.beforeAction == kActionStyle && !used &&
            p.frame - p.beforeFrame <= kStyleWait) {
            if (LogMore()) LOGR("rules: an LT right before an attack button in a string: the style change comes first");
            kernel::W32(m + kStyleAt + side * 4, kernel::R32(kFrameCount));
            ctx.eax = 1;
            ctx.esp += 4;  // ret
            return;
        }
    }
    __imp__sub_00053650(ctx, base);
}

// Scorpion's Hellfire (down, back + 2) remembers where the opponent stands (sub_00051AE0, 3 frames after the press) and about
// 18 frames later hits if the opponent is still within 0.5 of that spot (this function, the game's: squared, 0.25). A
// fighter getting up slides about half a unit, up to 0.53 after Scorpion's 4, so pressed 17 to 13 frames before the
// fighter stood it missed, and it hit a few frames either side. Now it reaches 0.6. Someone walking off still gets out,
// a few frames later. Between 0.5 and 0.6 the game's own check is shown the opponent on the spot, so all it does on a hit
// is its own; the spot is put back after. Game state only, so a rollback puts it back and two games online decide the same.
X86_FUNC(sub_00051B20) {
    using namespace mkda::rules;
    const uint32_t self = kernel::R32(kSelf), o = kernel::R32(kOpponentObject);
    if (self && o && kernel::R32(self + kCharacterId) == kScorpion) {
        const uint32_t sx = kernel::R32(self + kHellfireSpot), sz = kernel::R32(self + kHellfireSpot + 4);
        const uint32_t ox = kernel::R32(o + kObjectPlace), oz = kernel::R32(o + kObjectPlace + 8);
        const float dx = AsFloat(ox) - AsFloat(sx), dz = AsFloat(oz) - AsFloat(sz);
        const float d = dx * dx + dz * dz;
        if (d >= kHellfireGame * kHellfireGame && d < kHellfireReach * kHellfireReach) {
            if (LogMore()) LOGR("rules: Scorpion's Hellfire reaches a fighter who slid off the spot");
            kernel::W32(self + kHellfireSpot, ox);
            kernel::W32(self + kHellfireSpot + 4, oz);
            __imp__sub_00051B20(ctx, base);
            kernel::W32(self + kHellfireSpot, sx);
            kernel::W32(self + kHellfireSpot + 4, sz);
            return;
        }
    }
    __imp__sub_00051B20(ctx, base);
}

// The puddle only touches what is low down. A fighter kicking through it, on one foot beside its middle with the kicking leg
// over it, stayed out of it as it turned on, went on past and left it behind: the kick hit Bo and the puddle did nothing.
// Now an attacker with a foot on the floor and its body over the puddle's middle slips too: the kick and the puddle trade.
// Feet at the floor and jumps coming down are asked with the splats on the floor too (StandsInPuddle).
// sub_001381E0, the puddle's own test, answers 0 for a touch and 4 for none.
X86_FUNC(sub_001381E0) {
    using namespace mkda::rules;
    if (const uint32_t p = kernel::R32(kProjectile)) {
        uint32_t reach;
        std::memcpy(&reach, &kPuddleReach, sizeof reach);
        kernel::W32(p + kProjectileReach, reach);
    }
    __imp__sub_001381E0(ctx, base);
    if (ctx.eax == 4 && KickOverPuddle()) {
        if (LogMore()) LOGR("rules: an attack over Bo' Rai Cho's puddle: it slips");
        ctx.eax = 0;
    } else if (ctx.eax == 4 && StandsInPuddle()) {
        ctx.eax = 0;
    }
}

// sub_00138100 runs the floor projectile of sub_00137EB0 (type 0x500C) each frame. Its clock is +0x88 of the process
// at 0x31FA8C (0 at the spawn, 1 more a frame). Under 30 it flies its object (0x31FA88: +0x84 the position, +0x94 the
// speed, a thirtieth of the way) to its spot; from 30 it stands there armed (+0x2C 0x98) until its life (+0x64) is up.
// It is armed from kArmAt: before that it flies 30 / kArmAt times as fast (its speed put back after each step). Sooner
// than 30, at kArmAt its clock goes on from 30 and the time skipped comes off its life; later than 30, its clock goes
// 30 / kArmAt a step (each step's worked out from the step count, so it is 30 exactly at kArmAt) and the time added
// goes on its life as it arms. Either way it stays armed as long as before.
// MKDA_TEST_ARM=<clock> (tests): that one.
namespace {

constexpr uint32_t kProcess = 0x31FA8C, kObject = 0x31FA88;
constexpr uint32_t kLife = 0x64, kClock = 0x88, kSpeed = 0x94;
constexpr float kArmed = 30.0f;  // the game's (0x232428)
constexpr float kArmAt = 35.0f;
constexpr float kArmLatest = 60.0f;
const bool g_test_arm = std::getenv("MKDA_TEST_ARM") != nullptr;
const float g_arm_at = [] {
    const char* v = std::getenv("MKDA_TEST_ARM");
    const float f = v ? float(std::atof(v)) : kArmAt;
    return f > 0 && f <= kArmLatest ? float(std::lround(f)) : kArmAt;
}();

uint32_t FloatBits(float f) {
    uint32_t w;
    std::memcpy(&w, &f, sizeof w);
    return w;
}

// the object's speed, faster for one step and then as it was, to the bit
class FasterStep {
public:
    FasterStep(uint32_t object, float times) : object_(object) {
        for (uint32_t i = 0; i < 3; i++) {
            saved_[i] = kernel::R32(object_ + kSpeed + 4 * i);
            kernel::W32(object_ + kSpeed + 4 * i, FloatBits(mkda::rules::AsFloat(saved_[i]) * times));
        }
    }
    ~FasterStep() {
        for (uint32_t i = 0; i < 3; i++) kernel::W32(object_ + kSpeed + 4 * i, saved_[i]);
    }
    FasterStep(const FasterStep&) = delete;
    FasterStep& operator=(const FasterStep&) = delete;

private:
    uint32_t object_;
    uint32_t saved_[3];
};

}  // namespace

X86_FUNC(sub_00138100) {
    const uint32_t process = kernel::R32(kProcess), object = kernel::R32(kObject);
    if (process && object && mem::IsCommitted(process + kLife) && mem::IsCommitted(process + kClock) &&
        mem::IsCommitted(object + kSpeed + 11)) {
        const float clock = mkda::rules::ReadFloat(process + kClock);
        if (g_test_arm && clock == 0) LOGR("rules: process %08X object %08X starts", process, object);
        if (g_arm_at > kArmed) {
            if (clock >= 0 && clock < kArmed) {
                // step n of the flight (its clock n * 30 / kArmAt), slower; then the clock of step n + 1
                const long n = std::lround(clock * g_arm_at / kArmed);
                {
                    const FasterStep slower(object, kArmed / g_arm_at);
                    __imp__sub_00138100(ctx, base);
                }
                const float next = n + 1 >= std::lround(g_arm_at) ? kArmed : float(n + 1) * kArmed / g_arm_at;
                kernel::W32(process + kClock, FloatBits(next));
                return;
            }
            if (clock == kArmed) {
                if (g_test_arm) LOGR("rules: process %08X armed at step %.0f", process, g_arm_at);
                kernel::W32(process + kLife, FloatBits(mkda::rules::ReadFloat(process + kLife) + (g_arm_at - kArmed)));
            }
        } else if (clock >= g_arm_at && clock < kArmed) {
            if (g_test_arm) LOGR("rules: process %08X armed at clock %.0f", process, clock);
            kernel::W32(process + kClock, FloatBits(kArmed));
            kernel::W32(process + kLife, FloatBits(mkda::rules::ReadFloat(process + kLife) - (kArmed - clock)));
        } else if (clock >= 0 && clock < g_arm_at) {
            const FasterStep faster(object, kArmed / g_arm_at);
            __imp__sub_00138100(ctx, base);
            return;
        }
    }
    __imp__sub_00138100(ctx, base);
}

// Bo' Rai Cho's Jojutsu forward + 3 is -14 on block. The script's recovery command gives the block 15 more frames from
// the start of the recovery (-29 on block) and his no-block marks stay until he is back in stance. With the second
// strike blocked, the block opens at that frame's top (ForwardThreeBlock) and this command's time is 0, so the recovery
// (sub_00055AC0) does not shut it again. Only that changes: the move gate (-19 to attack), the animation, and the move
// on hit or on a whiff stay as they are. Game state only, so a rollback puts it back and two games online decide the same.
// Sonya's Tae Kwon Do 3 and Bo's Drunken Fist standing 4 are -9 on block the same way (kOpensAfter): with the strike
// blocked the block opens at a frame's top (OpensAfterBlock), and from there the recovery gives it no more time; the
// move gate (-30 and -14 to attack) stays.
X86_FUNC(sub_0011D560) {
    using namespace mkda::rules;
    __imp__sub_0011D560(ctx, base);
    const uint32_t self = kernel::R32(kSelf);
    if (!self || !mem::IsCommitted(self) || kernel::R32(self + kContact) != kBlocked) return;
    {
        uint32_t at = 0;
        if (const OpensAfter* move = InOpensAfter(self, at)) {
            const uint32_t m = Mem();
            const int side = Side(self);
            if (!m || side < 0 || at != move->recovery) return;
            const uint32_t blocked = kernel::R32(m + kKickBlocked + side * 4), now = kernel::R32(kGameFrames);
            if (!blocked) return;
            const uint32_t opens = blocked + move->frames;
            if (now >= opens) OpenBlock(self);
            else kernel::W32(self + kBlockFrom, std::min(kernel::R32(self + kBlockFrom), opens - now));
            return;
        }
    }
    if (kernel::R32(self + kCharacterId) != kBoRaiCho) return;
    const uint32_t name = kernel::R32(self + kScriptName), at = kernel::R32(self + kCommand) - name;
    if (InForwardThree(self) && at == kForwardThreeRecovery) {
        OpenBlock(self);
        return;
    }
    // his Jojutsu standing 4 and 2,4 (-14) and Drunken Fist standing 4 (-9), the last strike blocked: the block's
    // time alone changes
    if (!mem::IsCommitted(name) || !mem::IsCommitted(name + 15)) return;
    for (const BlockTime& move : kBlockTimes)
        if (at == move.recovery && std::strncmp(static_cast<const char*>(kernel::HostPtr(name)), move.script, 16) == 0)
            kernel::W32(self + kBlockFrom, move.frames);
}

// The special button's wait, set by the fighter whose task runs for the style it is in: never, as on the PS2; in tests
// held (on the always count, which the BLACK command checks it against) or the game's own (see SpecialWaitMode)
X86_FUNC(sub_00050DF0) {
    using namespace mkda::rules;
    if (SpecialWaitMode() == SpecialWait::kNone) {
        ctx.esp += 4;  // ret: the caller pops the frames
        return;
    }
    __imp__sub_00050DF0(ctx, base);
    const uint32_t self = kernel::R32(kSelf);
    const uint32_t apart = kernel::R32(kFrameCount) - kernel::R32(kGameFrames);
    if (!self || !apart || SpecialWaitMode() != SpecialWait::kHeld) return;
    const uint32_t style = kernel::R32(self + kStyle);
    if (style < 2) kernel::W32(self + kSpecialWait[style], kernel::R32(self + kSpecialWait[style]) + apart);
}

// Bo' Rai Cho's button 2 offers his Puke Puddle only while the opponent's combo count is 0 (+0x1A0, the game's own test
// in this routine). The game clears the count on the way back to stance, so a fighter who was hit and then keeps
// holding block never gets there and the puddle stays refused, though nobody is in a combo any more. A free opponent
// (see Free, the rule at the top of this file), or one down from a knockdown it could tech roll out of and not hit
// since (DownFromTech), or one shoved and not hit otherwise (OnlyShoved), shows 0 to that test: the count is set aside
// here, and the hook of sub_00076700 puts it back right after the test. A move that starts does not come back here for
// a long while, so that is the place; here (a scope object, so a task switch's unwind runs it too) is for the way out
// that never reaches the test.
X86_FUNC(sub_000E97A0) {
    using namespace mkda::rules;
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent), m = Mem();
    if (m && self && opp && mem::IsCommitted(opp) && kernel::R32(self + kCharacterId) == kBoRaiCho &&
        (Free(kernel::R32(opp + kState)) || DownFromTech(opp, m) || OnlyShoved(opp, m))) {
        kernel::W32(m + kHeldHits, kernel::R32(opp + kComboHits));
        kernel::W32(opp + kComboHits, 0);
    }
    const HitsBack back;
    __imp__sub_000E97A0(ctx, base);
}
