// Each player's rank badge beside the timer, above their health bar (ranks.h). The game's adapter says at the top of
// every frame where the bars and the timer are and which textures the HUD's bars draw with; the draw filter
// (d3d::SetDrawFilter) puts both badges into the frame just before the first of those draws, on the title's drawing
// thread, so whatever the HUD draws after goes over them.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "mk3d/ranks.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cctype>
#include <cstdlib>
#include <map>
#include <mutex>
#include <span>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "gpu/state.h"
#include "gpu/texture.h"
#include "mk3d/game.h"
#include "mk3d/online.h"
#include "xdk/d3d8.h"

namespace mk3d::ranks {
namespace {

constexpr uint32_t kQuadList = 8;          // D3DPT_QUADLIST: the HUDs' sprites, four vertices each
constexpr float kBox = 2.4f;               // a badge fits in a box this many times as wide as tall, as seen
// the ranks below Eldest God are longer by bracket in Deadly Alliance (Adapter::longer; 2026-12-04, in every game
// until 2026-12-05): their pictures, the regular width (make_ranks.py), are drawn this many times as wide, as tall.
// Their box is that much wider, so the longest still fill the box's height and none goes nearer the bars
struct Longer {
    const char* rank;
    float by;
};
constexpr Longer kLongerBy[] = {{"warrior", 1.2f},     {"gladiator", 1.2f},  {"master", 1.2f},   {"commander", 1.2f},
                                {"grandmaster", 1.4f}, {"warlord", 1.4f},    {"chosen-one", 1.4f}, {"demi-god", 1.4f},
                                {"god", 1.45f},        {"elder-god", 1.45f}, {"titan", 1.45f}};
constexpr float kLonger = kBox * 1.45f;
// Eldest God's pictures' width over height as they were until 2.0.8 (399 x 240, -big 622 x 312): the MK ranks are
// sized after Eldest God's badge as it was then (kSpecial::than), so squaring Eldest God off (make_ranks.py SQUARE,
// 2026-12-05) leaves them as they were
constexpr float kThanAspect[2] = {399.0f / 240.0f, 622.0f / 312.0f};
constexpr float kGap = 6.0f;               // frame pixels (of 640) between a badge and its player's name
constexpr uint32_t kFirstPicture = 0x100;  // the renderer's picture ids for the badges (0 is the select screen's)
constexpr size_t kLongestRank = 32;

// ranks whose badge is drawn unlike the rest:
// - scale: this many times the box's height where the game gives it the room (Place::room, ::behind: Deadly
//   Alliance), from its own picture (<rank>-big.png); elsewhere the regular picture at the box's height
// - box: the widest its larger picture may be, its width over its height as seen (the rest, and the regular
//   picture: kBox)
// - than: sized after another rank's badge as this game draws it: as tall as that one shows above the bars and as
//   wide, standing on the bars with nothing of it behind them (stretched to that shape)
// - wider, size: with the larger picture (Deadly Alliance) `wider` times as wide as that, then this much of that size,
//   in width and height, still standing on the bars against the timer
// Eldest God's is a little larger than the rest in Deadly Alliance, its foot behind the bars. The three Mortal Kombat
// ranks above it (2026-12-02, the owner: 50% larger than Eldest God, in width and not height, so they don't bleed
// into the health bars) are as tall as Eldest God's shows and 1.5 times as wide; their names are at their foot, so
// none of them goes behind the bars. Their pictures already have about that shape (make_ranks.py WIDER), which their
// box lets through when Eldest God's picture is missing. (For a while they were Eldest God's size; with their art's
// words resized, the owner asked for this wide shape again: "two times bigger like before". Then, with the words
// resized again, "make the size of them fifteen percent smaller": size 0.85.) That large wide badge is Deadly
// Alliance's only (the owner: "the mortal kombat sizes should be bigger only in DA"): in Deception and Armageddon, from
// the regular picture, they are the size of Eldest God's there, like every other rank's. MK God Prime above them
// (2026-12-03) is Deadly Alliance's only (the owner: "make sure that the new rank mk god prime is a mk da exclusive"):
// the server gives it in no other game (server/elo.py ONLY_IN), and the games have only its larger picture, which
// Deadly Alliance draws as it draws theirs (make_ranks.py DA_ONLY). The same day the three became MK King, MK Emperor
// and MK God, with new art 3 to 1 like MK God Prime's: their regular picture keeps its own shape, with as much area as
// Eldest God's badge shows (Eldest God's shape would squash it to half its width).
struct Special {
    const char* rank;
    float scale;
    float box;
    const char* than = nullptr;
    float wider = 1.0f;
    float size = 1.0f;
};
constexpr float kWide = 3.2f;  // the MK ranks' box: their pictures are 2.6 to 3 (regular) and 3 (-big) to 1
constexpr float kMkSize = 0.85f;  // the MK ranks: 15% smaller than Eldest God's height x 1.5
constexpr Special kSpecial[] = {
    {"eldest-god", 1.3f, kBox},
    {"mk-king", 1.3f, kWide, "eldest-god", 1.5f, kMkSize},
    {"mk-emperor", 1.3f, kWide, "eldest-god", 1.5f, kMkSize},
    {"mk-god", 1.3f, kWide, "eldest-god", 1.5f, kMkSize},
    {"mk-god-prime", 1.3f, kWide, "eldest-god", 1.5f, kMkSize},
};

// set once at start (Install, before any frame), then read only
Adapter g_game{};

// a badge's picture: the renderer's id, its width over its height
struct Picture {
    uint32_t id = 0;
    float aspect = 0;
};

std::mutex g_lock;  // everything below, between the main thread's frame start, the drawing thread's filter and the UI
bool g_ready = false;                       // the test switches read
std::string g_match[2], g_test[2];          // the match's ranks (the link's), the test switch's
std::string g_own[2];                       // practice: the player's own rank on P1's side (MK3D_PLAYER_RANK)
float g_test_height = 0;                    // the test switch's badge height, 0: the game's
bool g_big = true;                          // kSpecial's drawn larger (<prefix>_TEST_RANK_BIG=0: not)
std::map<std::string, Picture> g_pictures;  // a rank's picture (id 0: none), named to the renderer at first sight
std::string g_logged[2];                    // the ranks the log last named

// what the filter draws this frame
struct Frame {
    bool drawn = false;
    uint32_t anchor[4] = {};
    uint32_t picture[2] = {};  // 0: none for that side
    float rect[2][4] = {};     // x0 y0 x1 y1 in the HUD's units across and lines down
    float hud_width = 640;
};
Frame g_frame;
std::atomic<bool> g_armed{false};  // a badge waits to be drawn this frame (the filter's quick test, without the lock)

// a start line's rank as a picture's name: lower case letters, digits and dashes, else none
std::string Clean(const std::string& rank) {
    if (rank.empty() || rank == "-" || rank.size() > kLongestRank) return {};
    for (const char c : rank)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return {};
    return rank;
}

// a badge's picture as built into the executable (recomp/common/data/ranks.cmake: the RCDATA resource RANK_<NAME>,
// the picture's name in capitals with '_' for '-'): its PNG's bytes, none when this game has no such picture. Until
// 2.0.5 the package had them in a ranks folder beside the games, where a player could swap one badge's picture for
// another's; now nothing on disk is read.
std::span<const uint8_t> BuiltIn(const std::string& name) {
    std::string id = "RANK_";
    for (const char c : name) id += c == '-' ? '_' : char(std::toupper(static_cast<unsigned char>(c)));
    const HMODULE exe = GetModuleHandleW(nullptr);  // this code is the executable's own
    const HRSRC res = FindResourceA(exe, id.c_str(), MAKEINTRESOURCEA(10));  // RT_RCDATA
    const HGLOBAL data = res ? LoadResource(exe, res) : nullptr;
    const void* bytes = data ? LockResource(data) : nullptr;
    const DWORD size = res ? SizeofResource(exe, res) : 0;
    if (!bytes || !size) return {};
    return {static_cast<const uint8_t*>(bytes), size};
}

// a PNG's width over its height (its IHDR chunk), 0 when it is none
float PngAspect(std::span<const uint8_t> png) {
    if (png.size() < 24 || png[1] != 'P' || png[2] != 'N' || png[3] != 'G') return 0;
    const auto be = [&](size_t at) {
        return uint32_t(png[at]) << 24 | uint32_t(png[at + 1]) << 16 | uint32_t(png[at + 2]) << 8 | png[at + 3];
    };
    const uint32_t w = be(16), h = be(20);
    return w && h && w < 16384 && h < 16384 ? float(w) / float(h) : 0;
}

// with g_lock: the test switches, read at the first frame rather than while the program's statics are still being
// made (each game's adapter installs from one of them)
void Ready() {
    if (g_ready) return;
    g_ready = true;
    if (const char* v = Env("TEST_RANK_SIZE"); v && *v) g_test_height = float(std::atof(v));
    if (const char* v = Env("TEST_RANK_BIG"); v && *v) g_big = std::atoi(v) != 0;
    if (const char* v = Env("TEST_RANKS"); v && *v) {
        const std::string s(v);
        const size_t bar = s.find('|');
        g_test[0] = Clean(s.substr(0, bar));
        g_test[1] = bar == std::string::npos ? std::string() : Clean(s.substr(bar + 1));
    }
    // the launcher's practice (alone, or while a search waits) names the player's own rank: theirs is P1's fighter,
    // the dummy has none
    if (const char* v = std::getenv("MK3D_PLAYER_RANK"); v && *v) g_own[0] = Clean(v);
    LOGR("ranks: badges built in%s", BuiltIn("beginner").empty() ? ": NONE (built without them)" : "");
}

// how many times as wide as its picture this game draws a rank's badge (kLongerBy, Deadly Alliance's), 1 for the rest
float LongerOf(const std::string& rank) {
    if (!g_game.longer) return 1.0f;
    for (const Longer& l : kLongerBy)
        if (rank == l.rank) return l.by;
    return 1.0f;
}

// with g_lock: a rank's picture, named to the renderer the first time; id 0 for no rank or no picture of it. Its aspect
// is as this game draws it (LongerOf: the picture stretched sideways)
Picture PictureOf(const std::string& rank) {
    if (rank.empty()) return {};
    if (auto it = g_pictures.find(rank); it != g_pictures.end()) return it->second;
    Picture pic;
    const std::span<const uint8_t> png = BuiltIn(rank);
    if ((pic.aspect = PngAspect(png) * LongerOf(rank)) > 0) {
        pic.id = kFirstPicture + uint32_t(g_pictures.size());
        gpu::SetPictureData(pic.id, std::vector<uint8_t>(png.begin(), png.end()));
    } else {
        LOGR("ranks: no badge for %s", rank.c_str());
    }
    g_pictures[rank] = pic;
    return pic;
}

// with g_lock: a rank's regular picture, or its larger one when the game has only that (MK God Prime, Deadly Alliance's
// only rank: make_ranks.py DA_ONLY builds only mk-god-prime-big.png, so OPPONENT FOUND showed its name and no badge
// until 2.0.9)
Picture RegularOf(const std::string& rank) {
    const Picture pic = PictureOf(rank);
    return pic.id || rank.empty() ? pic : PictureOf(rank + "-big");
}

// a rank's entry in kSpecial; nullptr for the rest
const Special* SpecialOf(const std::string& rank) {
    for (const Special& s : kSpecial)
        if (rank == s.rank) return &s;
    return nullptr;
}

// how many times the box's height a rank's badge is drawn where the game gives the room: kSpecial's, 1 for the rest
float Scale(const std::string& rank) {
    const Special* s = g_big ? SpecialOf(rank) : nullptr;
    return s ? s->scale : 1.0f;
}

// the widest a rank's badge may be, its width over its height as seen: kSpecial's, kBox for the rest
float BoxOf(const std::string& rank) {
    const Special* s = SpecialOf(rank);
    return s ? s->box : kBox;
}

// a rank's badge as this game draws it: its picture, its height in lines, its width in lines (as wide as a line is tall
// on screen) and how far its foot goes below the bars' top (behind them)
struct Size {
    Picture pic;
    float h = 0, w = 0, under = 0;
};

// with g_lock: `box` the badges' box height in lines; `as`: the regular and -big pictures' aspect taken as these
// (kThanAspect)
Size SizeOf(const std::string& rank, const Place& place, float box, int depth = 0, const float* as = nullptr) {
    Size s;
    // a larger one (kSpecial) where the game gives it the room, from its own picture (the regular one without it)
    const float scale = place.room > 0 ? Scale(rank) : 1.0f;
    s.pic = scale > 1 ? PictureOf(rank + "-big") : Picture{};
    const bool big = s.pic.id != 0;
    if (!big) s.pic = RegularOf(rank);
    if (!s.pic.id) return s;
    if (as) s.pic.aspect = as[big ? 1 : 0];
    // as large as fits in the box (a wider one's for kSpecial's), its own shape kept, standing on the bar. A larger
    // one is taller than the room above the bars, which the box fills: it reaches up to the room's top and its foot
    // goes behind the bars (drawn over it), never lower than they cover. Eldest God's is squared off since 2026-12-05,
    // its rim at the foot of its picture: it stands on the bars (`as`: as it was, for the MK ranks' sizes)
    const Special* sp = SpecialOf(rank);
    s.h = std::min(box, box * (big ? BoxOf(rank) : sp ? kBox : kLonger) / s.pic.aspect);
    if (big) s.h = std::min(s.h * scale, place.room + (as ? place.behind : 0.0f));
    // the larger picture's width and size (Deadly Alliance); the regular one is as large as `than`'s
    const float wider = sp && big ? sp->wider : 1.0f, size = sp && big ? sp->size : 1.0f;
    if (sp && depth == 0) s.h *= size;
    s.w = s.h * s.pic.aspect;
    s.under = place.room > 0 ? std::max(0.0f, s.h - place.room) : 0.0f;
    // sized after another rank's (kSpecial::than), nothing behind the bars: the larger picture as tall as that one
    // shows above the bars and `wider` times as wide, then `size` of that; the regular one in its own shape with as
    // much area as that one shows
    if (sp && sp->than && depth == 0) {
        const Size like = SizeOf(sp->than, place, box, depth + 1, kThanAspect);
        if (like.pic.id) {
            if (big) {
                s.h = (like.h - like.under) * size;
                s.w = like.w * wider * size;
            } else {
                s.h = std::sqrt((like.h - like.under) * like.w / s.pic.aspect);
                s.w = s.h * s.pic.aspect;
            }
            s.under = 0;
        }
    }
    return s;
}

void FrameStart(uint64_t) {
    Place place;
    const bool up = g_game.place && g_game.place(place) && place.hud_width >= 320;
    // the frame's width over its height on screen (app::FrameAspect: the window's own when the picture is stretched to
    // fill it, else 16:9 when app::Widescreen, 4:3 when not) spread over the HUD's width: a HUD unit as wide as a line is
    // tall on screen times this, so a badge keeps its own shape however the frame is stretched
    const float unit = place.hud_width / (app::FrameAspect() * 480.0f);
    std::lock_guard<std::mutex> lock(g_lock);
    Ready();
    // a match's ranks; else the test switch's; else, in the launcher's practice, the player's own
    const bool match = !g_match[0].empty() || !g_match[1].empty(), test = !g_test[0].empty() || !g_test[1].empty();
    const std::string* source = match ? g_match : test ? g_test : g_own;
    Frame f;
    const float box = g_test_height > 0 ? g_test_height : place.height;
    if (up && box > 0) {
        std::copy(std::begin(place.anchor), std::end(place.anchor), f.anchor);
        f.hud_width = place.hud_width;
        for (int side = 0; side < 2; side++) {
            // against the timer, standing on the bar (SizeOf)
            const Size s = SizeOf(source[side], place, box);
            if (!s.pic.id) continue;
            const float w = s.w * unit;
            const float x0 = side == 0 ? place.inner[0] - w : place.inner[1];
            const float foot = place.bottom + s.under;
            f.picture[side] = s.pic.id;
            f.rect[side][0] = x0;
            f.rect[side][1] = foot - s.h;
            f.rect[side][2] = x0 + w;
            f.rect[side][3] = foot;
        }
        if ((f.picture[0] || f.picture[1]) && (source[0] != g_logged[0] || source[1] != g_logged[1])) {
            g_logged[0] = source[0];
            g_logged[1] = source[1];
            LOGR("ranks: P1 %s, P2 %s beside the timer", source[0].empty() ? "-" : source[0].c_str(),
                 source[1].empty() ? "-" : source[1].c_str());
        }
    }
    g_frame = f;
    g_armed = f.picture[0] || f.picture[1];
}

int Filter(const gpu::State& s, uint32_t prim, uint32_t count, const uint8_t* vertices, uint32_t stride) {
    online::OnDraw(s, prim, count, vertices, stride);  // the online menu's own pictures in the frame (online.h)
    if (!g_armed.load(std::memory_order_relaxed) || prim != kQuadList || count != 4 || !s.textures[0])
        return d3d::kDrawAsIs;
    const uint32_t texture = s.textures[0];
    Frame f;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        if (g_frame.drawn || std::find(std::begin(g_frame.anchor), std::end(g_frame.anchor), texture) ==
                                 std::end(g_frame.anchor))
            return d3d::kDrawAsIs;
        g_frame.drawn = true;
        g_armed = false;
        f = g_frame;
    }
    // into the target's own pixels: its width spans the HUD's, its height the 480 lines
    uint32_t w = 0, h = 0;
    gpu::SurfaceSize(s.rt, w, h);
    const float sx = float(w) / f.hud_width, sy = float(h) / 480.0f;
    for (int side = 0; side < 2; side++)
        if (f.picture[side])
            d3d::DrawPicture(f.picture[side], f.rect[side][0] * sx, f.rect[side][1] * sy, f.rect[side][2] * sx,
                             f.rect[side][3] * sy);
    return d3d::kDrawAsIs;
}

}  // namespace

void Install(const Adapter& adapter) {
    g_game = adapter;
    OnFrameStart(&FrameStart);
    d3d::SetDrawFilter(&Filter);
}

void SetPlayers(const std::string& p1, const std::string& p2) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_match[0] = Clean(p1);
    g_match[1] = Clean(p2);
}

bool Badge(const std::string& rank, uint32_t& picture, float& aspect) {
    std::lock_guard<std::mutex> lock(g_lock);
    Ready();
    const Picture pic = RegularOf(Clean(rank));
    picture = pic.id;
    aspect = pic.aspect;
    return pic.id != 0;
}

void KeepClear(float& p1_end, float& p2_start) {
    std::lock_guard<std::mutex> lock(g_lock);
    const float k = 640.0f / g_frame.hud_width;  // the names' room is in the frame's 640 pixels across
    if (g_frame.picture[0]) p1_end = std::min(p1_end, g_frame.rect[0][0] * k - kGap);
    if (g_frame.picture[1]) p2_start = std::max(p2_start, g_frame.rect[1][2] * k + kGap);
}

}  // namespace mk3d::ranks
