// Mavado's crouching body in Hookswords can be hit where the one of his other two styles is.
//
// A strike is tested against 20 spheres on the other fighter's bones (sub_00048A80). Crouching with his swords drawn,
// Mavado's front foot is half a step further out than in Long Fist and Wing Chun and his knee, arms and head are held
// elsewhere. Low pokes that hit him crouching in those (Frost's Tong Bei down 3, Bo' Rai Cho's Drunken Fist down 1) went
// past him, for two reasons: they swing where his body is in the other two and not in this one, and his foot keeps an
// attacker who comes close that half step further away.
//
// So while he crouches or crouch blocks in Hookswords, a strike the game's test missed is tested against the spheres he
// has there in the others, put at his place, his turn and his stance's side; where his own body holds the attacker off, as
// much nearer as the other one would let them come. Crouch blocking is one pose, the same in both other styles. Crouching
// differs between the two and moves a little: Wing Chun's, midway, which more pokes reach. Nothing is written: his looks,
// his moves, his standing body and the room the bodies take stay the game's own. On the way down his own body counts
// alone until he is as low.
// A low poke on him crouch blocking there also connects where it would with him standing (lowhits.cpp).
// No state is kept here: the fighters' own decide, the same in both games of a match.
#include "game/crouchbody.h"

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

#include "game/lowhits.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

namespace mkda::crouchbody {
namespace {

constexpr uint32_t kCharacterId = 0x144, kState = 0x194, kStyle = 0x8A0, kControlObject = 0x28;
constexpr uint32_t kPlaceX = 0x84, kPlaceZ = 0x8C, kTurn = 0xA8, kFlags = 8, kStanceSide = 1u << 17;
constexpr uint32_t kMavado = 0x0D, kHookswords = 2;
constexpr uint32_t kIsCrouching = 0x0101, kIsCrouchBlocking = 0x0900;
constexpr uint32_t kSphere = 0x84, kCentre = 0x44;  // a sphere's x, height, z, radius
constexpr uint32_t kSpheres = 20;
constexpr float kDown = 0.5f;                             // his hips' height (the first sphere) once he is down
constexpr float kOut = 0.39f, kOutBlocking = 0.48f;       // how much further out his foot is, by the two poses
constexpr float kTouch = 0.05f, kStep = 0.05f;            // the bodies touch this near

// each sphere to his side, its height, before him, its radius; with the stance flag set, the other stance mirrored
constexpr float kCrouching[kSpheres][4] = {
    {0.107f, 0.427f, -0.049f, 0.225f}, {-0.126f, 0.460f, 0.029f, 0.225f}, {0.197f, 0.322f, 0.391f, 0.160f}, {-0.068f, 0.578f, 0.472f, 0.160f},
    {0.022f, 0.768f, 0.128f, 0.225f}, {0.052f, 0.196f, -0.032f, 0.188f}, {-0.100f, 0.116f, 0.509f, 0.188f}, {0.053f, 0.005f, -0.002f, 0.125f},
    {-0.043f, 0.010f, 0.660f, 0.125f}, {0.139f, 0.899f, 0.249f, 0.125f}, {-0.053f, 0.901f, 0.279f, 0.125f}, {0.243f, 0.857f, 0.255f, 0.125f},
    {-0.157f, 0.864f, 0.303f, 0.125f}, {0.039f, 0.980f, 0.354f, 0.125f}, {0.264f, 0.774f, 0.352f, 0.125f}, {-0.146f, 0.816f, 0.423f, 0.125f},
    {0.293f, 0.660f, 0.486f, 0.100f}, {-0.130f, 0.751f, 0.587f, 0.100f}, {0.218f, 0.723f, 0.564f, 0.125f}, {-0.077f, 0.781f, 0.696f, 0.125f},
};
constexpr float kCrouchBlocking[kSpheres][4] = {
    {0.111f, 0.417f, -0.055f, 0.225f}, {-0.085f, 0.431f, 0.096f, 0.225f}, {0.541f, 0.330f, 0.086f, 0.160f}, {0.090f, 0.417f, 0.522f, 0.160f},
    {0.106f, 0.663f, 0.080f, 0.225f}, {0.188f, 0.119f, -0.130f, 0.188f}, {-0.124f, 0.107f, 0.250f, 0.188f}, {0.346f, 0.014f, -0.095f, 0.125f},
    {-0.055f, 0.005f, 0.399f, 0.125f}, {0.265f, 0.804f, 0.096f, 0.125f}, {0.088f, 0.864f, 0.151f, 0.125f}, {0.375f, 0.779f, 0.106f, 0.125f},
    {0.006f, 0.910f, 0.213f, 0.125f}, {0.234f, 0.932f, 0.170f, 0.125f}, {0.385f, 0.784f, 0.234f, 0.125f}, {0.047f, 0.877f, 0.332f, 0.125f},
    {0.399f, 0.792f, 0.410f, 0.100f}, {0.102f, 0.833f, 0.493f, 0.100f}, {0.319f, 0.885f, 0.398f, 0.125f}, {0.218f, 0.878f, 0.492f, 0.125f},
};

// MKDA_TEST_CROUCHBODY=0 (tests): the game's own
const bool g_on = [] {
    const char* v = std::getenv("MKDA_TEST_CROUCHBODY");
    return !v || std::strcmp(v, "0") != 0;
}();

float ReadFloat(uint32_t at) {
    float v;
    std::memcpy(&v, kernel::HostPtr(at), sizeof v);
    return v;
}

struct Ball {
    float x, y, z, r;
};
Ball Read(const Spheres& s, uint32_t i) {
    Ball b;
    std::memcpy(&b, kernel::HostPtr(s.at + i * kSphere + kCentre), sizeof b);
    return b;
}
bool Near(const Ball& a, const Ball& b, float apart) {
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z, r = a.r + b.r + apart;
    return x * x + y * y + z * z < r * r;
}

}  // namespace

bool BlocksInHookswords(uint32_t fighter) {
    return g_on && kernel::R32(fighter + kCharacterId) == kMavado && kernel::R32(fighter + kStyle) == kHookswords &&
           kernel::R32(fighter + kState) == kIsCrouchBlocking;
}

bool Touches(uint32_t attacker, uint32_t fighter, const Spheres& strike, const Spheres& body, const Spheres& other) {
    if (!g_on || body.count != kSpheres || kernel::R32(fighter + kCharacterId) != kMavado ||
        kernel::R32(fighter + kStyle) != kHookswords)
        return false;
    const uint32_t state = kernel::R32(fighter + kState);
    if (state != kIsCrouching && state != kIsCrouchBlocking) return false;
    const uint32_t control = kernel::R32(fighter + kControlObject), its = kernel::R32(attacker + kControlObject);
    if (!control || !its || !mem::IsCommitted(control + kTurn + 3) || !mem::IsCommitted(its + kTurn + 3)) return false;
    Ball own[kSpheres];
    float floor = 1e9f;
    for (uint32_t i = 0; i < kSpheres; i++) {
        own[i] = Read(body, i);
        floor = own[i].y < floor ? own[i].y : floor;
    }
    if (own[0].y - floor > kDown) return false;
    const float x = ReadFloat(control + kPlaceX), z = ReadFloat(control + kPlaceZ);
    const float ax = ReadFloat(its + kPlaceX) - x, az = ReadFloat(its + kPlaceZ) - z;
    const float apart = std::sqrt(ax * ax + az * az);
    if (apart < 0.01f) return false;
    const auto& pose = state == kIsCrouching ? kCrouching : kCrouchBlocking;
    const float mirror = kernel::R32(control + kFlags) & kStanceSide ? 1.0f : -1.0f;
    float s, c;
    lowhits::Turn(ReadFloat(control + kTurn), s, c);
    Ball put[kSpheres];
    for (uint32_t i = 0; i < kSpheres; i++) {
        const float a = pose[i][0] * mirror, b = pose[i][2];
        put[i] = {x + a * c + b * s, floor + pose[i][1], z - a * s + b * c, pose[i][3]};
    }
    const auto touches = [&other](const Ball* his) {
        for (uint32_t i = 0; i < other.count; i++) {
            const Ball b = Read(other, i);
            for (uint32_t j = 0; j < kSpheres; j++)
                if (Near(b, his[j], kTouch)) return true;
        }
        return false;
    };
    if (touches(own)) {  // held off by his own body: as near as this one would let the attacker come
        const float most = state == kIsCrouching ? kOut : kOutBlocking;
        for (float in = 0.0f; in < most && !touches(put); in += kStep)
            for (Ball& b : put) {
                b.x += ax / apart * kStep;
                b.z += az / apart * kStep;
            }
    }
    for (uint32_t j = 0; j < strike.count; j++) {
        const Ball b = Read(strike, j);
        for (const Ball& his : put)
            if (Near(b, his, 0.0f)) return true;
    }
    return false;
}

}  // namespace mkda::crouchbody
