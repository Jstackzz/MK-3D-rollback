// Some moves' mid strikes that passed over a crouching fighter (or beside it, by the two fighters' stances) from places
// where they hit a standing one: they connect with the crouching one there too.
//
// A strike tests its attack in each frame of its window (sub_000547B0): sub_00047DE0 puts spheres along the striking
// limb, and between where they are and where they were in the last test when they moved further than their size, and
// sub_00048A80 tests them against the other fighter's body, 20 spheres on its bones. Each of these strikes swings at
// the height of a standing fighter's head and chest (1.2 to 1.65); a crouching one's head is at 1.1, so it hit only
// where the limb came low enough, which the arms' and heads' sides (the stances) and each fighter's build decided.
// Larger spheres are the wrong tool: 6.75 times were needed at the far end of Frost's, which then reached fighters
// out of a standing one's reach from nearer.
//
// So these strikes are tested against a crouching fighter twice: as the game does, and, when that missed, against the
// body it had when it last stood, put where it crouches now (its place and turn, mirrored if its stance side changed
// since), less what the strike's own swing pushed it away. A strike connects then where it can with that fighter
// standing, and all after it (the reaction, the damage) is the game's own. The standing body is kept over about a
// second of the stance's idle movement, once a fighter has been in it for a while (so not as it still rises), in guest
// memory: a rollback restores it and both games of a match decide the same.
//
// Sonya's and Mokap's Tae Kwon Do back 4 (low, mid, mid) is the same case after its low strike: a fighter that blocked it
// crouching was out of its reach for the two mids in most stances and distances. The third also counts for one that reels
// from the second, when the move met it crouching: hit at the second's farthest, it was left a few hundredths too far.
// The last hits of strings (Cage's and Mokap's 1, 2, forward 2, Hsu Hao's 1, 1, 2, Cyrax's 1, 1, back 1, Jax's tonfa 4, 4
// and his three styles' string) are here for the fighter whom the hits before them passed over, or who blocked those.
#include "game/lowhits.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>

#include "core/log.h"
#include "game/crouchbody.h"
#include "game/events.h"
#include "game/frame.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace mkda::lowhits {
namespace {

constexpr uint32_t kSelf = 0x320A18, kOpponent = 0x320A0C;  // the fighter whose task runs, the other one
constexpr uint32_t kCharacterId = 0x144, kState = 0x194;
constexpr uint32_t kBlock = 0x9F0, kCommand = 0x9F8;  // its move's script block, the command after its strike
constexpr uint32_t kControlObject = 0x28;             // where it is: x +0x84, z +0x8C, its turn +0xA8, flags +8
constexpr uint32_t kPlaceX = 0x84, kPlaceZ = 0x8C, kTurn = 0xA8, kFlags = 8, kStanceSide = 1u << 17;
// each fighter's shape: its body's spheres (+4, their count +0x18), its strike's of this test (+8, count +0x1C); a
// sphere is 0x84 bytes, its x, height, z and radius at +0x44
constexpr uint32_t kShape[2] = {0x25B210, 0x25B248};
constexpr uint32_t kBody = 4, kBodyCount = 0x18, kStrike = 8, kStrikeCount = 0x1C, kSphere = 0x84, kCentre = 0x44;

struct Row {
    uint32_t character;
    const char* block;  // the script block's first name
    uint32_t after;     // the command after the strike, counted from the name
    bool pushed;        // the first strike of its move: what its swing pushed the crouching fighter away counts
    float near;         // the two fighters' places this near, neither the stances nor a hand's width decide (below)
    bool sway;          // the place a standing fighter leans to counts too, not only its body's own movement
    float advance;      // how far its swing carries the attacker before it strikes, where that must be made good (0 not)
    float touch;        // this much more where the swing pushed it: the bodies touch, it cannot come nearer; or it reels
    bool reels = false;  // also one that reels from an earlier strike of the move, which met it crouching
};
constexpr Row kRows[] = {
    {0x0B, "tongbei_2", 0x75C, true, 0.0f, false, 0.0f, 0.0f},               // Frost, Tong Bei 2
    {0x11, "leopard_2", 0x694, true, 0.0f, true, 0.0f, 0.0f},                // Nitara, Leopard 2
    {0x10, "crab_2_away", 0x7D0, true, 0.0f, false, 0.0f, 0.0f},             // Reptile, Crab back 2
    {0x13, "shotokan_2_away", 0x72C, true, 0.0f, false, 0.0f, 0.0f},         // Sub-Zero, Shotokan back 2
    {0x13, "dragons_2_down", 0xBB0, true, 1.25f, true, 0.21f, 0.15f},        // Sub-Zero, Dragon down 2
    {0x0E, "karate_attack2_towards", 0x9D4, true, 0.0f, false, 0.0f, 0.0f},  // Johnny Cage, Karate forward 2
    {0x0E, "karate_attack1", 0xA48, false, 0.0f, false, 0.0f, 0.0f},         // Johnny Cage, Karate 1, 2, forward 2: the last
    {0x0E, "karate_attack2", 0x870, true, 0.0f, true, 0.0f, 0.0f},          // Johnny Cage, Karate 2
    {0x06, "sambo_2", 0x59C, true, 0.0f, true, 0.0f, 0.0f},                  // Cyrax, Sambo 2
    {0x06, "sambo_1_away", 0x4BC, true, 1.2f, true, 0.0f, 0.0f},             // Cyrax, Sambo back 1
    {0x05, "taichi_1_away", 0x530, true, 1.4f, false, 0.0f, 0.0f},           // Kenshi, Tai Chi back 1
    {0x05, "taichi_3", 0xC6C, true, 0.0f, true, 0.0f, 0.0f},                 // Kenshi, Tai Chi 3
    {0x0F, "eagleclaw_1", 0x3A4, true, 0.0f, false, 0.0f, 0.0f},             // Kitana, Eagle Claw 1
    // Sonya and Mokap, Tae Kwon Do back 4: its second and third strikes, on one that blocked the low first
    {0x09, "taekwondo_4_away", 0xE34, false, 1.7f, true, 0.0f, 0.0f},
    {0x09, "taekwondo_4_away", 0xE88, false, 1.5f, true, 0.0f, 0.1f, true},
    {0x17, "taekwondo_4_away", 0xE34, false, 1.7f, true, 0.0f, 0.0f},
    {0x17, "taekwondo_4_away", 0xE88, false, 1.5f, true, 0.0f, 0.1f, true},
    // Sonya, the same kicks as Kenpo 1, 1's style change into Tae Kwon Do
    {0x09, "taekwondo_entry_4away", 0x388, false, 1.7f, true, 0.0f, 0.0f},
    {0x09, "taekwondo_entry_4away", 0x3DC, false, 1.5f, true, 0.0f, 0.1f, true},
    {0x14, "drunken_3", 0xB40, true, 0.0f, false, 0.0f, 0.0f},              // Bo' Rai Cho, Drunken Fist 3
    // Mokap's Karate and Tai Chi are Johnny Cage's and Kenshi's, byte for byte
    {0x17, "karate_attack2_towards", 0x9D4, true, 0.0f, false, 0.0f, 0.0f},  // Karate forward 2
    {0x17, "karate_attack1", 0xA48, false, 0.0f, false, 0.0f, 0.0f},         // Karate 1, 2, forward 2: the last
    {0x17, "karate_attack2", 0x980, false, 0.0f, false, 0.0f, 0.0f},         // Karate 2, forward 2: the second
    {0x17, "karate_attack2", 0x870, true, 0.0f, true, 0.0f, 0.0f},          // Karate 2
    {0x17, "taichi_1_away", 0x530, true, 1.4f, false, 0.0f, 0.0f},           // Tai Chi back 1
    {0x17, "taichi_3", 0xC6C, true, 0.0f, true, 0.0f, 0.0f},                 // Tai Chi 3
    // Hsu Hao, Shuai Chiao 2 and 1, 1, 2 (the last), Wrestling 1 and back 1
    {0x07, "shuaichiao_2", 0x53C, true, 1.8f, false, 0.0f, 0.0f},
    {0x07, "shuaichiao_1", 0x3C0, true, 1.8f, true, 0.0f, 0.0f},
    {0x07, "wrestling_1", 0x238, true, 0.0f, true, 0.0f, 0.0f},
    {0x07, "wrestling_1_away", 0x374, true, 0.0f, true, 0.0f, 0.0f},
    {0x06, "sambo_1", 0x4F8, false, 1.2f, true, 0.0f, 0.0f},                 // Cyrax, Sambo 1, 1, back 1: the last
    // Jax, tonfa 4, 4 (the second) and the last of Muay Thai 2, 2, style change, 4, style change, 4
    {0x01, "tonfa_4", 0x704, false, 1.4f, true, 0.0f, 0.1f, true},
    {0x01, "tonfa_entry_4neutral", 0x240, false, 0.0f, false, 0.0f, 0.0f},
    // Johnny Cage and Blaze, Jeet Kune Do 2 and 2, 2
    {0x0E, "jeet_2", 0x5D0, true, 0.0f, false, 0.0f, 0.0f},
    {0x0E, "jeet_2", 0x6A4, false, 0.0f, false, 0.0f, 0.0f},
    {0x16, "jeet_2", 0x5D0, true, 0.0f, false, 0.0f, 0.0f},
    {0x16, "jeet_2", 0x6A4, false, 0.0f, false, 0.0f, 0.0f},
    {0x02, "crane_attack2", 0x598, true, 0.0f, true, 0.0f, 0.0f},           // Shang Tsung, Crane 2
};

// Any low poke (down 1, 3, 4) on Mavado crouch blocking in Hookswords (crouchbody.cpp): some miss his crouching body in his
// other styles too (Frost's Tong Bei down 4), and none is to whiff there
constexpr Row kPokeOnMavado = {0, nullptr, 0, true, 1.5f, true, 0.0f, 0.0f};
constexpr uint32_t kDownAttacks = 0x1300;
constexpr char kUppercut[] = "2_d";  // in its block's name: ..2_down, ..2_duck

// The ways the standing body is tried where the fighter crouches: as it stood; near, also in the other stance, and a
// little to either side (never nearer to the attacker)
struct Stood {
    float mirror, aside;
};
constexpr Stood kStood[] = {{1.0f, 0.0f}, {-1.0f, 0.0f}, {1.0f, 0.1f}, {1.0f, -0.1f}, {-1.0f, 0.1f}, {-1.0f, -0.1f}};

constexpr float kPushStep = 0.1f, kMostPush = 1.0f, kTouched = 0.04f;

// a standing body, as it was at one moment of its stance's idle movement
struct Pose {
    uint32_t side;    // its stance side then
    uint32_t count;
    float at[32][4];  // each sphere to its side, its height, before it, its radius
};

// guest memory, per side: the standing body as it last was. A standing fighter leans to and fro, and the same strike
// touches it at one moment and not at another: a crouching one is hit from where a standing one can be.
constexpr uint32_t kPoses = 8, kPoseEvery = 8;  // about a second
constexpr float kIdleStep = 0.02f, kMostSway = 0.1f;
struct Kept {
    uint32_t standing;   // the frames it has been in its stance, up to kSettled
    uint32_t character;  // whose body, plus 1 (0 none)
    uint32_t frames;     // in its stance, settled, in all
    Pose pose[kPoses];
    float was[2], lean, least, most;  // its place a frame ago, and how far the stance has carried it to and fro
    float sway;                       // the widest that was
    uint32_t block;  // the other fighter's move, and where this one crouched when it began
    float from[2];
    float apart;     // and how far from the other one
    uint32_t low;    // the other fighter's move that met it crouching, while that runs (its script block; 0 none)
};
constexpr uint32_t kSettled = 20, kAttacks = 0x1000;  // frames; the attacking states (0x12xx, 0x13xx)
uint32_t g_kept = 0;

// MKDA_TEST_LOWHITS=0 (tests): the game's own
const bool g_on = [] {
    const char* v = std::getenv("MKDA_TEST_LOWHITS");
    return !v || std::strcmp(v, "0") != 0;
}();

float ReadFloat(uint32_t at) {
    float v;
    std::memcpy(&v, kernel::HostPtr(at), sizeof v);
    return v;
}

bool Spheres(uint32_t shape, uint32_t list, uint32_t counted, uint32_t& at, uint32_t& count) {
    at = kernel::R32(shape + list);
    count = kernel::R32(shape + counted);
    return at && count && count <= 64 && mem::IsCommitted(at) && mem::IsCommitted(at + count * kSphere - 1);
}

bool Crouches(uint32_t fighter) {  // crouching, crouch blocking
    const uint32_t state = kernel::R32(fighter + kState) & 0xFF00;
    return state == 0x0100 || state == 0x0900;
}

bool Reels(uint32_t fighter) { return (kernel::R32(fighter + kState) & 0xFF00) == 0x0600; }

// Where a fighter is, until it crouches and the other one's attack runs: a crouching fighter does not move by itself, so
// what it has moved from there is the attack's push.
void KeepPlace(Kept& k, uint32_t fighter, uint32_t other) {
    const uint32_t control = kernel::R32(fighter + kControlObject);
    if (!other || !mem::IsCommitted(other) || !control || !mem::IsCommitted(control + kTurn + 3)) return;
    const uint32_t block = kernel::R32(other + kBlock);
    const bool attacked = (kernel::R32(other + kState) & 0xF000) == kAttacks, crouches = Crouches(fighter);
    k.low = attacked && (crouches || k.low == block) ? block : 0;
    if (crouches && attacked && block == k.block) return;
    k.block = block;
    k.from[0] = ReadFloat(control + kPlaceX);
    k.from[1] = ReadFloat(control + kPlaceZ);
    const uint32_t its = kernel::R32(other + kControlObject);
    if (!its || !mem::IsCommitted(its + kTurn + 3)) return;
    const float dx = ReadFloat(its + kPlaceX) - k.from[0], dz = ReadFloat(its + kPlaceZ) - k.from[1];
    k.apart = std::sqrt(dx * dx + dz * dz);
}

void KeepStandingAtTop(uint64_t) {
    if (!g_kept) {  // at the first frame after boot, the same moment in both games of a match
        g_kept = mem::AllocContiguous(sizeof(Kept) * 2, 0, 0xFFFFFFFF, 16);
        if (!g_kept) return;
        std::memset(kernel::HostPtr(g_kept), 0, sizeof(Kept) * 2);
    }
    for (int side = 0; side < 2; side++) {
        const uint32_t f = kernel::R32(kFighter[side]);
        if (!f || !mem::IsCommitted(f)) continue;
        Kept& k = *reinterpret_cast<Kept*>(kernel::HostPtr(g_kept + uint32_t(side * sizeof(Kept))));
        const uint32_t character = kernel::R32(f + kCharacterId) + 1;
        if (k.character && k.character != character) std::memset(&k, 0, sizeof k);
        KeepPlace(k, f, kernel::R32(kFighter[1 - side]));
        if (kernel::R32(f + kState) != 0) {
            k.standing = 0;
            continue;
        }
        if (k.standing < kSettled) {
            k.standing++;
            continue;
        }
        const uint32_t control = kernel::R32(f + kControlObject);
        uint32_t at, count;
        if (!control || !mem::IsCommitted(control + kTurn + 3) ||
            !Spheres(kShape[side], kBody, kBodyCount, at, count) || count > std::size(k.pose[0].at))
            continue;
        const float x = ReadFloat(control + kPlaceX), z = ReadFloat(control + kPlaceZ);
        float s, c;
        Turn(ReadFloat(control + kTurn), s, c);
        const float mx = x - k.was[0], mz = z - k.was[1];
        k.was[0] = x, k.was[1] = z;
        if (mx * mx + mz * mz > kIdleStep * kIdleStep) {  // it walks, or is moved
            k.lean = k.least = k.most = 0.0f;
        } else {
            k.lean += mx * s + mz * c;
            k.least = k.lean < k.least ? k.lean : k.least;
            k.most = k.lean > k.most ? k.lean : k.most;
            const float sway = k.most - k.least;
            k.sway = sway > kMostSway ? kMostSway : sway > k.sway ? sway : k.sway;
        }
        const uint32_t frame = k.frames++;
        if (frame % kPoseEvery) continue;
        Pose& pose = k.pose[frame / kPoseEvery % kPoses];
        for (uint32_t i = 0; i < count; i++) {
            float b[4];
            std::memcpy(b, kernel::HostPtr(at + i * kSphere + kCentre), sizeof b);
            const float dx = b[0] - x, dz = b[2] - z;
            pose.at[i][0] = dx * c - dz * s;
            pose.at[i][1] = b[1];
            pose.at[i][2] = dx * s + dz * c;
            pose.at[i][3] = b[3];
        }
        pose.count = count;
        pose.side = kernel::R32(control + kFlags) & kStanceSide;
        k.character = character;
    }
}
const bool g_registered = (OnFrameStart(&KeepStandingAtTop), true);

const Row* FindRow(uint32_t self) {
    const uint32_t character = kernel::R32(self + kCharacterId);
    const uint32_t block = kernel::R32(self + kBlock), after = kernel::R32(self + kCommand) - block;
    for (const Row& r : kRows) {
        if (character != r.character || after != r.after) continue;
        const uint32_t n = uint32_t(std::strlen(r.block)) + 1;  // with its zero
        if (mem::IsCommitted(block) && mem::IsCommitted(block + n - 1) &&
            std::memcmp(kernel::HostPtr(block), r.block, n) == 0)
            return &r;
    }
    return nullptr;
}

bool LowPoke(uint32_t self) {
    if ((kernel::R32(self + kState) & 0xFF00) != kDownAttacks) return false;
    const uint32_t block = kernel::R32(self + kBlock);
    constexpr uint32_t kLongest = 32;
    if (!block || !mem::IsCommitted(block) || !mem::IsCommitted(block + kLongest)) return false;
    char name[kLongest + 1] = {};
    std::memcpy(name, kernel::HostPtr(block), kLongest);
    return !std::strstr(name, kUppercut);
}

}  // namespace

// A turn's sine and cosine from its series, for angles brought to -pi..pi: plain arithmetic, so every PC gets the same
// bits (the C library's own differ between processors, and these decide hits and are kept in guest memory).
void Turn(float turn, float& sine, float& cosine) {
    constexpr double kPi = 3.14159265358979323846;
    double x = turn;
    if (!(x > -1000.0 && x < 1000.0)) x = 0.0;
    while (x > kPi) x -= 2.0 * kPi;
    while (x < -kPi) x += 2.0 * kPi;
    const double q = x * x;
    double s = 0.0, c = 0.0;
    for (int n = 12; n >= 1; n--) {
        s = (1.0 + s) * -q / double((2 * n) * (2 * n + 1));
        c = (1.0 + c) * -q / double((2 * n - 1) * (2 * n));
    }
    sine = float(x * (1.0 + s));
    cosine = float(1.0 + c);
}

bool TouchesStanding() {
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!g_on || !g_kept || !self || !opp) return false;
    const Row* row = FindRow(self);
    if (!row && crouchbody::BlocksInHookswords(opp) && LowPoke(self)) row = &kPokeOnMavado;
    if (!row) return false;
    const int side = opp == kernel::R32(kFighter[1]) ? 1 : 0;
    const Kept& k = *reinterpret_cast<const Kept*>(kernel::HostPtr(g_kept + uint32_t(side * sizeof(Kept))));
    if (!Crouches(opp) && !(row->reels && Reels(opp) && k.low == kernel::R32(self + kBlock))) return false;
    const uint32_t control = kernel::R32(opp + kControlObject);
    uint32_t at, count;
    if (!k.character || k.character != kernel::R32(opp + kCharacterId) + 1 || !control ||
        !mem::IsCommitted(control + kTurn + 3) || !Spheres(kShape[1 - side], kStrike, kStrikeCount, at, count))
        return false;
    const uint32_t mine = kernel::R32(self + kControlObject);
    if (!mine || !mem::IsCommitted(mine + kTurn + 3)) return false;
    const float x = ReadFloat(control + kPlaceX), z = ReadFloat(control + kPlaceZ);
    const float ax = ReadFloat(mine + kPlaceX) - x, az = ReadFloat(mine + kPlaceZ) - z;
    float s, c;
    Turn(ReadFloat(control + kTurn), s, c);
    const uint32_t side_now = kernel::R32(control + kFlags) & kStanceSide;
    const float apart = std::sqrt(ax * ax + az * az);
    if (apart < 0.01f) return false;
    const float tox = ax / apart, toz = az / apart;
    // what the swing pushed it away, and the attacker back as much: the same strike would not have pushed it standing
    float nearer = 0.0f;
    if (row->pushed) {
        nearer = 2.0f * ((k.from[0] - x) * tox + (k.from[1] - z) * toz);
        const float lost = row->advance > 0.0f ? apart - (k.apart - row->advance) : 0.0f;  // both ways, as measured
        nearer = lost > nearer ? lost : nearer;
        nearer = nearer < 0.0f ? 0.0f : nearer > kMostPush ? kMostPush : nearer;
        if (nearer > kTouched) nearer += row->touch;
    }
    if (row->sway) nearer += k.sway;
    if (row->reels && Reels(opp)) nearer += row->touch;
    for (float back = 0.0f;; back = back + kPushStep < nearer ? back + kPushStep : nearer) {
        for (const Stood& t : kStood) {
            for (const Pose& pose : k.pose) {
                const float mirror = pose.side == side_now ? t.mirror : -t.mirror;
                for (uint32_t i = 0; i < pose.count; i++) {
                    const float a = pose.at[i][0] * mirror + t.aside, b = pose.at[i][2];
                    const float bx = x + tox * back + a * c + b * s, bz = z + toz * back - a * s + b * c;
                    for (uint32_t j = 0; j < count; j++) {
                        float h[4];
                        std::memcpy(h, kernel::HostPtr(at + j * kSphere + kCentre), sizeof h);
                        const float dx = h[0] - bx, dy = h[1] - pose.at[i][1], dz = h[2] - bz;
                        const float r = h[3] + pose.at[i][3];
                        if (dx * dx + dy * dy + dz * dz < r * r) return true;
                    }
                }
            }
            if (apart - back > row->near) break;  // further out: only as it stood
        }
        if (back >= nearer) return false;
    }
}

bool TouchesCrouching() {
    const uint32_t self = kernel::R32(kSelf), opp = kernel::R32(kOpponent);
    if (!self || !opp) return false;
    const int side = opp == kernel::R32(kFighter[1]) ? 1 : 0;
    crouchbody::Spheres strike, body, other;
    return Spheres(kShape[1 - side], kStrike, kStrikeCount, strike.at, strike.count) &&
           Spheres(kShape[side], kBody, kBodyCount, body.at, body.count) &&
           Spheres(kShape[1 - side], kBody, kBodyCount, other.at, other.count) &&
           crouchbody::Touches(self, opp, strike, body, other);
}

}  // namespace mkda::lowhits

// The strike's test: its spheres against the other fighter's body, 1 when they touch (called by sub_000547B0 alone)
X86_EXTERN_FUNC(__imp__sub_00048A80);
X86_FUNC(sub_00048A80) {
    // before: the test takes the strike's spheres away
    const bool standing = mkda::lowhits::TouchesStanding(), crouching = mkda::lowhits::TouchesCrouching();
    __imp__sub_00048A80(ctx, base);
    if ((!standing && !crouching) || ctx.eax == 1) return;
    if (standing) LOGR_FIRST(32, "lowhits: connects with the crouching fighter");
    if (crouching) LOGR_FIRST(32, "crouchbody: connects with Mavado crouching in Hookswords");
    ctx.eax = 1;
}
