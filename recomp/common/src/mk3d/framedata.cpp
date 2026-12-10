// Frame data in practice (framedata.h). The tracker runs at the top of every main loop frame on the main thread and
// only reads: the game's adapter reads both fighters as the game's own rules see them, the game's hit test reports
// each frame an attack is live (ActiveCheck, also on the main thread: the fighters' tasks are fibers of it). The
// overlay is drawn on the render path with the runtime's UI lock held, from a copy the tracker publishes.
//
// Counting, in the game's frames (its frame counter, which stands still while the game is paused), the press being
// move frame 1: a move starts in the frame at whose top player 1 could act and after which it no longer can, without
// having been hit; its startup is the first frame its attack was tested against player 2, its active frames run from
// there to the last frame it was tested or its hit window stood open, its recovery from there to the first frame
// player 1 can act again. A move that never tested an attack (a walk, a jump, blocking) is not shown.
//
// On hit or block, the advantage starts from the first frame player 2 can attack after the last contact (holding block:
// had it let go at its first chance). Where the game opens player 1's block and attack at different frames (all
// three, Adapter::block_rule), the number shown is what matters next: how far ahead its next attack is when that
// comes first, else how far behind its next block is, so that -N means an attack of startup N or less lands while
// player 1 holds block. The other number stands beside it. Recovery and total end at whichever opens first.
//
// The practice dummy's block (F8) and tech roll (F6) are the only things that change the game: each game's "is this
// action held" hook asks DummyHolds and TechHolds, which answer only in a practice fight on this PC alone, and a low
// hit's reaction may put a dummy that blocks standing in its crouching block first (LowScope), there alone too.
//
// Online Practice (1.0.8): OnlineFrame follows this PC's player instead, from the pad update of every frame run (the
// netplay's frame top, a rollback's restore with it, came first): the tracker's player 1 is this PC's player, player 2
// the other one. A frame a rollback runs again starts from the tracker's and the adapter's state as that frame's
// earlier run had it at that point (g_saved), so the frames that count decide what is shown; a move published again in
// a run again is not logged again.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "mk3d/framedata.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <mutex>

#include "core/log.h"
#include "mk3d/game.h"
#include "mk3d/netplay.h"
#include "mk3d/record.h"
#include "mk3d/sparring.h"

namespace mk3d::framedata {
namespace {

constexpr UINT kToggleKey = VK_F7, kDummyKey = VK_F8, kTechKey = VK_F6;
constexpr int kUp = 0xC, kRight = 0xD, kDown = 0xE, kLeft = 0xF;  // the games' actions for the directions
constexpr auto kNoticeFor = std::chrono::milliseconds(2500);  // a key's new setting on screen, panel or not
constexpr float kFontPixels = 48.0f;
constexpr uint32_t kGiveUp = 300;  // frames: a move not over by then (a throw, a scripted sequence) shows nothing
constexpr uint32_t kBlockWait = 30;  // frames past its next attack that player 1's next block is waited for

Adapter g_game{};
bool g_installed = false;
std::atomic<bool> g_on{true};          // MK3D_FRAMEDATA, F7
std::atomic<bool> g_practice{false};   // a practice fight on this PC alone (the dummy may block)
std::atomic<bool> g_following{false};  // ... and the overlay follows it
std::atomic<bool> g_fight{false};      // ... with both fighters readable at the top of this frame (g_top)
Fighter g_top[2];                      // both fighters as read at the top of this frame (main thread)
std::atomic<int> g_dummy{int(Dummy::Stands)};  // what the dummy does now (g_block's setting, as the fight goes)
std::atomic<int> g_block{int(Block::Off)};     // F8, the practice options menu
bool g_pinned = false;                         // a test's environment set the block or the tech roll
std::atomic<int> g_tech{int(Tech::Off)};       // F6
int g_tech_now = -1;          // the tech roll being decided (main thread): a Tech, -1 none
bool g_low_now = false;       // a low hit on the dummy is being decided (main thread, LowScope)
uint32_t g_low_logged = 0;
bool g_low_seen = false;      // the dummy last held down for player 1's low on its way (tests' trace)
uint32_t g_tech_draw = 0x9E3779B9u;  // Tech::Random's draws (this PC alone: nothing online rests on them)
uint32_t g_tech_logged = 0;
std::chrono::steady_clock::time_point g_notice_until;  // under g_shown_lock
char g_notice[64] = {};                                // under g_shown_lock
ImFont* g_font = nullptr;              // a larger font than the runtime's 13 px default, when Windows has one

// player 1's attack being followed (main thread)
struct Move {
    bool on = false;
    uint32_t start = 0;  // its first frame
    // its active frames: the frames its attack was tested or its hit window stood open, as runs (a hit each, mostly)
    static constexpr int kWindows = 6;
    uint32_t window_start[kWindows] = {}, window_end[kWindows] = {};
    int windows = 0;
    int contact = 0;          // 1 hit (any of its contacts), 2 blocked (all of them)
    uint32_t contact_at = 0;  // the frame of its last contact
    int hits = 0;
    uint32_t p1_free = 0;   // the first frame player 1 can attack again
    uint32_t p1_block = 0;  // the first frame after its attack that a hit on player 1 would be blocked (block_rule)
    uint32_t p2_free = 0;   // the first frame player 2 can act again after the last contact

    void Active(uint32_t frame) {
        if (windows && frame <= window_end[windows - 1] + 1) {
            window_end[windows - 1] = std::max(window_end[windows - 1], frame);
        } else if (windows < kWindows) {
            window_start[windows] = window_end[windows] = frame;
            windows++;
        } else {
            window_end[windows - 1] = frame;  // more hits than kept: the last run takes them
        }
    }
};

// what the overlay shows
struct Shown {
    bool valid = false;
    int startup = 0, recovery = 0, total = 0;
    char active[48] = {};  // "6", or each hit's run with the gaps between: "6 (7) 2"
    int contact = 0, hits = 0;
    int contact_frame = 0;  // the move frame of its last contact
    bool advantage_known = false;
    bool advantage_at_least = false;  // player 2 had not recovered yet when player 1 attacked again
    int advantage = 0;
    // player 1's block and attack open at different frames: the one the number above is not
    bool other_known = false;
    const char* other_is = "";  // "attack" or "block"
    int other = 0;              // its advantage; on a whiff, how many frames after the first it comes
    char name[32] = {};
};

Move g_move;
Fighter g_prev[2];
bool g_prev_valid = false;
uint32_t g_prev_time = 0;
uint32_t g_tested[2] = {~0u, ~0u};  // the frame each side's attack was last tested
std::mutex g_shown_lock;
Shown g_shown;  // under g_shown_lock

// Online Practice (OnlineFrame, main thread)
std::atomic<bool> g_online{false};  // the tracker follows Online Practice now: OnFrame leaves it alone
int g_me = 0;                       // the game's side of this PC's player, the tracker's player 1 (0 offline)
bool g_after_top = false;           // the adapter reads at the pad update (AfterTop)
bool g_quiet = false;               // a frame run again: what it publishes is shown, not logged again
uint32_t g_newest = 0;              // the newest frame the online tracker ran (0 none yet)
// tests: <prefix>_FRAMEDATA_FOLLOW=0|1, the side followed online instead of this PC's player's;
// <prefix>_FRAMEDATA_TRACE=1, every move published logged with the frame it began, a frame run again's too ("again"):
// the last line for a move is what was shown in the end. Two games of a match following one side end alike.
int g_follow = -1;
bool g_trace = false;
constexpr int kSaved = 128;         // frames of state kept for runs again (a rollback goes back far less)
constexpr size_t kLocalMax = 64;    // bytes of an adapter's own state kept
struct Saved {
    bool valid = false;
    uint32_t t = 0;
    Move move;
    Fighter prev[2];
    bool prev_valid = false;
    uint32_t prev_time = 0;
    uint32_t tested[2] = {};
    unsigned char local[kLocalMax] = {};
};
Saved g_saved[kSaved];

const char* ContactText(int contact) { return contact == 1 ? "On hit" : contact == 2 ? "On block" : "Whiff"; }

const char* BlockText(Block b) {
    switch (b) {
        case Block::All: return "blocks";
        case Block::Low: return "crouch blocks";
        case Block::AfterHit: return "blocks after the first hit";
        case Block::Random: return "blocks at random";
        default: return "stands";
    }
}

const char* TechText(Tech t) {
    switch (t) {
        case Tech::Up: return "tech rolls up";
        case Tech::Down: return "tech rolls down";
        case Tech::Back: return "tech rolls back";
        case Tech::Random: return "tech rolls at random";
        default: return "does not tech roll";
    }
}

void Notice(const char* what, const char* text) {
    std::lock_guard<std::mutex> lock(g_shown_lock);
    std::snprintf(g_notice, sizeof g_notice, "%s: the dummy %s", what, text);
    g_notice_until = std::chrono::steady_clock::now() + kNoticeFor;
}

bool Allowed() {
    // never with netplay configured: only a practice fight on this PC alone. In the launcher's game that is the game's
    // own PRACTICE, entered from its main menu, as much as the practice a search runs in (from 2.0.1; before, the
    // game's own had none of this, "never in a game the launcher drives").
    return g_installed && !net::Enabled() && g_game.practice && g_game.practice();
}

// Online Practice in sync, this PC a player in it
bool OnlineAllowed() {
    if (!g_installed || !sparring::On() || !net::Enabled() || net::LocalSide() < 0) return false;
    const net::Status st = net::GetStatus();
    return st == net::Status::Rollback || st == net::Status::Lockstep;
}

void Publish(const Move& m, bool interrupted, uint32_t now) {
    if (!m.windows && !m.contact) return;  // no attack in it
    Shown s;
    s.valid = true;
    const uint32_t first = m.windows ? m.window_start[0] : m.contact_at;
    const uint32_t last = m.windows ? std::max(m.window_end[m.windows - 1], first) : first;
    s.startup = int(first - m.start) + 1;
    if (!m.windows) {
        std::snprintf(s.active, sizeof s.active, "1");
    } else {
        int at = 0;
        for (int i = 0; i < m.windows && at < int(sizeof s.active) - 12; i++) {
            if (i) at += std::snprintf(s.active + at, sizeof s.active - at, " (%u) ",
                                       m.window_start[i] - m.window_end[i - 1] - 1);
            at += std::snprintf(s.active + at, sizeof s.active - at, "%u", m.window_end[i] - m.window_start[i] + 1);
        }
    }
    // recovery ends with whichever of its next block and next attack opens first
    const uint32_t free = m.p1_block && (!m.p1_free || m.p1_block < m.p1_free) ? m.p1_block : m.p1_free;
    if (free) {
        s.total = int(free - m.start);
        s.recovery = std::max(0, int(free - (last + 1)));
    }
    s.contact = m.contact;
    s.hits = m.hits;
    s.contact_frame = m.contact ? int(m.contact_at - m.start) + 1 : 0;
    if (m.contact && m.p2_free && free) {
        const int to_attack = int(m.p2_free) - int(m.p1_free), to_block = int(m.p2_free) - int(m.p1_block);
        const bool attack_shown = m.p1_free && (!m.p1_block || to_attack >= 0);
        s.advantage_known = true;
        s.advantage = attack_shown ? to_attack : to_block;
        if (m.p1_free && m.p1_block && to_attack != to_block) {
            s.other_known = true;
            s.other_is = attack_shown ? "block" : "attack";
            s.other = attack_shown ? to_block : to_attack;
        }
    } else if (m.contact && m.p1_free && interrupted) {
        // player 1 attacked again in frame now, before player 2 could act
        s.advantage_known = s.advantage_at_least = true;
        s.advantage = int(now + 1) - int(m.p1_free);
    } else if (!m.contact && m.p1_free && m.p1_block && m.p1_free != m.p1_block) {
        s.other_known = true;
        s.other_is = m.p1_block < m.p1_free ? "attack" : "block";
        s.other = std::abs(int(m.p1_free) - int(m.p1_block));
    }
    if (g_game.name)
        if (const char* n = g_game.name(g_me)) std::snprintf(s.name, sizeof s.name, "%s", n);
    if (g_trace)
        LOGR("framedata: trace%s move from %u: startup %d active %s recovery %d total %d, %s %s%d, other %s %d, "
             "%d hits, last in frame %d", g_quiet ? " again" : "", m.start, s.startup, s.active, s.recovery, s.total,
             ContactText(s.contact), s.advantage_known ? (s.advantage_at_least ? ">=" : "") : "?", s.advantage,
             s.other_known ? s.other_is : "-", s.other, s.hits, s.contact_frame);
    if (g_quiet) {  // a frame run again after a rollback: shown, logged the first time
    } else if (s.advantage_known && s.other_known)
        LOGR("framedata: %s startup %d active %s recovery %d total %d, %s %+d, %+d to %s "
             "(%d hits, the last in frame %d)",
             s.name, s.startup, s.active, s.recovery, s.total, ContactText(s.contact), s.advantage, s.other, s.other_is,
             s.hits, s.contact_frame);
    else if (s.advantage_known)
        LOGR("framedata: %s startup %d active %s recovery %d total %d, %s %s%+d (%d hits, the last in frame %d)", s.name,
             s.startup, s.active, s.recovery, s.total, ContactText(s.contact), s.advantage_at_least ? ">= " : "",
             s.advantage, s.hits, s.contact_frame);
    else if (s.other_known)
        LOGR("framedata: %s startup %d active %s recovery %d total %d, %s, %d more to %s", s.name, s.startup, s.active,
             s.recovery, s.total, ContactText(s.contact), s.other, s.other_is);
    else
        LOGR("framedata: %s startup %d active %s recovery %d total %d, %s", s.name, s.startup, s.active, s.recovery,
             s.total, ContactText(s.contact));
    std::lock_guard<std::mutex> lock(g_shown_lock);
    g_shown = s;
}

void Reset() {
    g_move = {};
    g_prev_valid = false;
}

void Track(const Fighter p[2], uint32_t t);

// A state player 1 is in without attacking (Fighter::state): standing, crouching, landing, blocking, walking, jumping
// (0x6000 up and forward, 0x6001 in the air, 0x6200 back; its attack in the air is 0x32xx), a reaction, down or getting
// up. Anything else it goes into is an attack: a strike, a special move, a throw.
bool NoAttack(uint32_t state) {
    const uint32_t kind = state & 0xFF00;
    return state == 0 || kind == 0x100 || kind == 0x200 || kind == 0x900 || kind == 0xA00 || kind == 0x600 ||
           kind == 0x2000 || (state & 0xF000) == 0x6000 || kind == 0x4200;
}

// Block::Random (main thread): the dummy stands as with the block off until player 1's attack starts, and the coin is
// thrown then, on the attack's first frame (seen at the top of its second, the first the dummy's block is asked in
// after it): heads, the dummy holds block at once and for the whole attack, its block stun with it; tails, it takes the
// attack. Nothing shows the coin before the attack is on its way. A new attack (one started from a stance, a walk, a
// crouch, a block or a jump, or as player 1 could act again) gets a new coin; the hits of one string share theirs.
struct RandomBlock {
    bool coin = false;     // the attack under way came up heads
    bool holding = false;  // the dummy held block last frame
    bool could = true;     // player 1 could act at the last frame's top
    uint32_t state = 0;    // player 1's state then
    uint32_t draw = 0;     // the coin's generator, seeded from the clock once: a new order every time the game runs
    // tests' trace (<prefix>_FRAMEDATA_TRACE=1): each attack, its coin and what came of it
    int attacks = 0, heads = 0, blocked = 0, hit = 0;
    bool on = false;      // an attack is under way
    int result = 0;       // its contact so far: 1 hit, 2 blocked
    uint32_t started = 0;

    bool Flip() {
        if (!draw) {
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            draw = uint32_t(now.QuadPart ^ (now.QuadPart >> 32)) | 1u;
        }
        draw ^= draw << 13;
        draw ^= draw >> 17;
        draw ^= draw << 5;
        return (draw >> 7) & 1;
    }

    void End() {
        if (!on) return;
        on = false;
        if (result == 2) blocked++;
        else if (result == 1) hit++;
        if (g_trace)
            LOGR("framedata: trace random block attack %d from frame %u: %s, %s (%d heads, %d blocked, %d hit)", attacks,
                 started, coin ? "heads" : "tails", result == 2 ? "blocked" : result == 1 ? "hit" : "no contact", heads,
                 blocked, hit);
    }

    // one frame's top: whether the dummy holds block in it
    bool Frame(const Fighter p[2], uint32_t t) {
        const bool p1_free = p[0].can_act || p[0].can_act_next;
        const bool dummy_free = p[1].can_act || p[1].can_act_next;
        if (on && p[0].contact > result) result = p[0].contact == 1 || result == 1 ? 1 : 2;
        const bool starts = !NoAttack(p[0].state) && ((could && !p[0].can_act) || NoAttack(state));
        if (starts) {
            End();
            coin = Flip();
            attacks++;
            heads += coin;
            on = true;
            result = 0;
            started = t - 1;
            if (g_trace)
                LOGR("framedata: trace random block attack %d starts in frame %u (player 1's state 0x%X): %s", attacks,
                     t - 1, p[0].state, coin ? "heads, the dummy blocks" : "tails, the dummy takes it");
        } else if (p1_free) {
            End();
            coin = false;
        }
        // heads: through the attack; a block already held: until its stun is over
        holding = coin || (holding && !dummy_free);
        if (g_trace)
            LOGR("framedata: trace random block frame %u: player 1 0x%X%s, the dummy 0x%X%s, %s", t, p[0].state,
                 p1_free ? " free" : "", p[1].state, dummy_free ? " free" : "", holding ? "holds block" : "stands");
        could = p[0].can_act;
        state = p[0].state;
        return holding;
    }
};
RandomBlock g_random;

// What the dummy does this frame under the block setting (a practice fight on this PC alone, main thread). After the
// first hit: it blocks from the frame after a hit landed on it until it has been free (out of the hit or the block)
// for a third of a second, so the hits of a real combo land and anything slower is blocked. At random: RandomBlock.
void UpdateBlock(const Fighter p[2], uint32_t t) {
    static uint32_t last_t = 0, free_frames = 0;
    static bool guard = false, random = false;
    const Block b = Block(g_block.load(std::memory_order_relaxed));
    if (t != last_t) {  // not paused
        last_t = t;
        const bool is_free = p[1].can_act || p[1].can_act_next;
        free_frames = is_free ? free_frames + 1 : 0;
        if (p[0].contact == 1 && !is_free) guard = true;
        else if (free_frames >= 20) guard = false;
        if (b == Block::Random) {
            random = g_random.Frame(p, t);
        } else {  // another setting: a coin only for the attacks that start once it is chosen
            g_random.coin = g_random.holding = g_random.on = random = false;
            g_random.could = p[0].can_act;
            g_random.state = p[0].state;
        }
    }
    Dummy d = Dummy::Stands;
    if (b == Block::All || (b == Block::AfterHit && guard) || (b == Block::Random && random)) d = Dummy::Blocks;
    else if (b == Block::Low) d = Dummy::CrouchBlocks;
    g_dummy.store(int(d), std::memory_order_relaxed);
}

void OnFrame(uint64_t) {
    if (g_online.load(std::memory_order_relaxed) || OnlineAllowed()) {  // OnlineFrame follows it
        g_practice = false;
        g_fight = false;
        return;
    }
    const bool practice = Allowed();
    g_practice = practice;
    // both fighters, read once at the top of the frame for the panel and the practice record alike
    Fighter p[2];
    const bool fight = practice && g_game.read(0, p[0]) && g_game.read(1, p[1]);
    if (fight) {
        g_top[0] = p[0];
        g_top[1] = p[1];
        UpdateBlock(p, g_game.time());
    }
    g_fight = fight;
    if (!g_on.load(std::memory_order_relaxed) || !practice) {
        g_following = false;
        Reset();
        return;
    }
    const uint32_t t = g_game.time();
    if (g_prev_valid && t == g_prev_time) return;  // paused: nothing ran
    if (!fight) {
        g_following = false;
        Reset();
        return;
    }
    g_following = true;
    Track(p, t);
}

// one frame's top as the tracker sees it: p[0] its player 1 (offline the game's; online this PC's player), p[1] the
// other fighter, t the game's frame
void Track(const Fighter p[2], uint32_t t) {
    if (!g_prev_valid || t != g_prev_time + 1) {  // the first frame of a fight, or time jumped
        g_move = {};
        g_prev[0] = p[0];
        g_prev[1] = p[1];
        g_prev_valid = true;
        g_prev_time = t;
        return;
    }
    const uint32_t ran = t - 1;  // the frame that just ran; this is the top of frame t
    const bool p2_hit_p1 = p[1].contact && p[1].contact != g_prev[1].contact;

    // player 1 started something in the frame that ran: it could act at its top and cannot now
    if (g_prev[0].can_act && !p[0].can_act && !p2_hit_p1) {
        // the last one is over, whatever had not come yet
        if (g_move.on && (g_move.p1_free || (g_move.contact && !g_move.p2_free)))
            Publish(g_move, g_move.contact && !g_move.p2_free, ran);
        g_move = {};
        g_move.on = true;
        g_move.start = ran;
    }
    if (g_move.on) {
        Move& m = g_move;
        if (p2_hit_p1) {
            m = {};  // a trade, or player 2 struck first: nothing to show
        } else {
            if (g_tested[0] == ran) m.Active(ran);
            // its hit window stands open for this frame: tested in it unless it made contact already, or the game
            // skips the test (a high attack over a crouching fighter)
            if (p[0].striking) m.Active(t);
            if (p[0].contact && p[0].contact != g_prev[0].contact) {
                m.contact = (p[0].contact == 1 || m.contact == 1) ? 1 : 2;
                m.contact_at = ran;
                m.hits++;
                m.p2_free = 0;
            }
            if (!m.p1_free && t > m.start) {
                if (p[0].can_act) m.p1_free = t;
                else if (p[0].can_act_next) m.p1_free = t + 1;  // it went straight on to holding block
            }
            if (g_tested[0] == ran || p[0].striking) {
                m.p1_block = 0;  // its attack still goes on: blocking comes after it
            } else if (!m.p1_block && t > m.start && p[0].can_block) {
                // its own task cleared the flags in the frame that ran, before player 2's strike tested (the game's
                // player 1's task runs first: not so when the tracker follows player 2 online)
                const bool sooner = g_game.block_flags_early && g_me == 0 && t - 1 > m.start && !g_prev[0].can_block &&
                                    g_prev[0].block_waits_over && !g_prev[0].striking;
                m.p1_block = sooner ? t - 1 : t;
            }
            if (m.contact && !m.p2_free && t > m.contact_at) {
                if (p[1].can_act) m.p2_free = t;
                else if (p[1].can_act_next) m.p2_free = t + 1;
            }
            // done once player 1 can attack and block again and, after a contact, player 2 can act; a move without an
            // attack is dropped
            const bool block_settled = !g_game.block_rule || m.p1_block || (m.p1_free && t >= m.p1_free + kBlockWait);
            if (m.p1_free && (!m.contact || m.p2_free) && block_settled) {
                Publish(m, false, ran);
                m = {};
            } else if ((m.p1_free && !m.windows && !m.contact) || t - m.start > kGiveUp) {
                m = {};
            }
        }
    }
    g_prev[0] = p[0];
    g_prev[1] = p[1];
    g_prev_time = t;
}

// Online Practice: this PC's player's frame data, from the pad update of every frame run (see the top)
void OnlineFrame(uint64_t) {
    if (!OnlineAllowed() || !g_on.load(std::memory_order_relaxed)) {
        if (g_online.exchange(false)) {
            g_following = false;
            g_me = 0;
            g_after_top = false;
            g_quiet = false;
            g_newest = 0;
            for (Saved& s : g_saved) s.valid = false;
            Reset();
        }
        return;
    }
    g_online = true;
    const int me = g_follow >= 0 ? g_follow : net::LocalSide();
    g_me = me;
    g_after_top = true;
    const uint32_t t = g_game.time();
    const size_t local = g_game.local ? std::min(g_game.local_size, kLocalMax) : 0;
    // a frame run again after a rollback (and the ones after it): shown, not logged again. Where the rollback went
    // back, the tracker and the adapter as that frame's last run had them before its reads (the adapter's reads carry
    // what it saw in the frames before, so they come after); the frames after it go on from there as they run again,
    // as the first run did
    g_quiet = g_newest && t <= g_newest;
    if (g_quiet && (!g_prev_valid || t <= g_prev_time)) {
        const Saved& s = g_saved[t % kSaved];
        if (s.valid && s.t == t) {
            g_move = s.move;
            g_prev[0] = s.prev[0];
            g_prev[1] = s.prev[1];
            g_prev_valid = s.prev_valid;
            g_prev_time = s.prev_time;
            g_tested[0] = s.tested[0];
            g_tested[1] = s.tested[1];
            if (local) std::memcpy(g_game.local, s.local, local);
        } else {
            Reset();  // further back than kept: as a new fight from here
        }
    }
    if (!g_quiet) g_newest = t;
    Saved& s = g_saved[t % kSaved];
    s.valid = true;
    s.t = t;
    s.move = g_move;
    s.prev[0] = g_prev[0];
    s.prev[1] = g_prev[1];
    s.prev_valid = g_prev_valid;
    s.prev_time = g_prev_time;
    s.tested[0] = g_tested[0];
    s.tested[1] = g_tested[1];
    if (local) std::memcpy(s.local, g_game.local, local);
    Fighter p[2];
    if (!g_game.read(me, p[0]) || !g_game.read(1 - me, p[1])) {  // no fight on screen (character select, a load)
        g_following = false;
        Reset();
        return;
    }
    g_following = true;
    Track(p, t);
}

}  // namespace

void Install(const Adapter& adapter) {
    g_game = adapter;
    g_installed = true;
    // shown from the start, always (the owner, 2026-12-02: "have so frame data is always on"); F7 and the practice
    // options menu hide it until the game closes. Tests: <prefix>_FRAMEDATA_HIDE=1 starts hidden.
    if (Env("FRAMEDATA_HIDE")) g_on = false;
    if (const char* v = Env("FRAMEDATA_DUMMY")) {  // tests: the block setting from the start
        SetBlock(Block(std::clamp(std::atoi(v), 0, 4)));
        g_pinned = true;
    }
    if (const char* v = Env("FRAMEDATA_TECH")) {  // tests: F6 from the start
        g_tech = std::clamp(std::atoi(v), 0, 4);
        g_pinned = true;
    }
    if (const char* v = Env("FRAMEDATA_FOLLOW")) g_follow = std::clamp(std::atoi(v), 0, 1);  // tests: online side
    g_trace = Env("FRAMEDATA_TRACE") != nullptr;                                             // tests: every publish
    OnFrameStart(&OnFrame);
    OnBeforePads(&OnlineFrame);
}

bool AfterTop() { return g_after_top; }

void SetShown(bool on) { g_on = on; }

bool IsShown() { return g_on.load(std::memory_order_relaxed); }

// whether or not the panel is shown (g_online is the tracker's, which stands still while the panel is hidden)
bool OnlinePractice() { return OnlineAllowed(); }

void SetBlock(Block b) {
    g_block = int(b);
    // the two that never change show at once; the others as the fight goes (UpdateBlock)
    g_dummy = int(b == Block::All ? Dummy::Blocks : b == Block::Low ? Dummy::CrouchBlocks : Dummy::Stands);
}

Block BlockSetting() { return Block(g_block.load(std::memory_order_relaxed)); }

void SetTech(Tech t) { g_tech = int(t); }

Tech TechSetting() { return Tech(g_tech.load(std::memory_order_relaxed)); }

bool TestPinned() { return g_pinned; }

bool Following() { return g_following.load(std::memory_order_relaxed); }

bool VersusToo() {
    static const bool on = Env("FRAMEDATA_VERSUS") != nullptr;
    return on;
}

Dummy DummyBlock() {
    if (!g_practice.load(std::memory_order_relaxed) || record::DrivesDummy()) return Dummy::Stands;
    return Dummy(g_dummy.load(std::memory_order_relaxed));
}

bool PracticeFight() { return g_fight.load(std::memory_order_relaxed); }

bool FightOnScreen() { return g_installed && g_game.fighting && g_game.fighting(); }

bool TopFighter(int side, Fighter& out) {
    if (!g_fight.load(std::memory_order_relaxed) || (side != 0 && side != 1)) return false;
    out = g_top[side];
    return true;
}

const char* FighterName(int side) { return g_installed && g_game.name ? g_game.name(side) : nullptr; }

ImFont* OverlayFont() { return g_font; }

float OverlayFontPixels() { return kFontPixels; }

// tests: <prefix>_FRAMEDATA_NO_LOW=1, the games' own rule: lows hit a dummy that blocks standing
bool NoLow() {
    static const bool off = Env("FRAMEDATA_NO_LOW") != nullptr;
    return off;
}

bool DummyHolds(int action, int block_action, int down_action) {
    const Dummy d = DummyBlock();
    if (d != Dummy::Stands && action == block_action) return true;
    if (action != down_action) return false;
    if (d == Dummy::CrouchBlocks) return true;
    if (d != Dummy::Blocks || NoLow()) return false;
    if (g_low_now) return true;
    // player 1's low on its way: crouched to block it before it lands, standing again for an attack that is not low
    const bool coming = g_game.low_coming && g_game.low_coming();
    if (g_trace && coming != g_low_seen)
        LOGR("framedata: trace the dummy %s (frame %u)", coming ? "crouches for a low on its way" : "stands again",
             g_game.time());
    g_low_seen = coming;
    return coming;
}

LowScope::LowScope(bool on_dummy, uint32_t level, bool low, uint32_t state) {
    if (g_trace && g_practice.load(std::memory_order_relaxed)) {
        traced_ = on_dummy;
        if (on_dummy) LOGR("framedata: trace a hit on the dummy, level %u, its state 0x%X (frame %u)", level, state,
                           g_game.time());
        else LOGR("framedata: trace a hit on another fighter, level %u", level);
    }
    if (!on_dummy || !low || g_low_now || NoLow() || DummyBlock() != Dummy::Blocks) return;
    g_low_now = on_ = true;
    // still standing in its block: crouched first, so the reaction plays the crouching block
    const bool standing = (state & 0xFFF0) == 0xA00;
    if (standing) crouch_ = 0x900;
    if (g_low_logged < 40 && ++g_low_logged)
        LOGR("framedata: a low attack reaches the blocking dummy %s: it crouches to block it",
             standing ? "still standing" : "crouched");
}

LowScope::~LowScope() {
    if (on_) g_low_now = false;
}

void LowScope::After(int contact, uint32_t state) const {
    if (traced_) LOGR("framedata: trace the hit on the dummy is %s, its state now 0x%X", contact == 2 ? "blocked" :
                      contact == 1 ? "a hit" : "neither", state);
}

Tech DummyTech() {
    if (!g_practice.load(std::memory_order_relaxed) || record::DrivesDummy()) return Tech::Off;
    return Tech(g_tech.load(std::memory_order_relaxed));
}

TechScope::TechScope(bool dummy_lands) {
    if (!dummy_lands || g_tech_now >= 0) return;
    Tech t = DummyTech();
    if (t == Tech::Off) return;
    if (t == Tech::Random) {
        g_tech_draw ^= g_tech_draw << 13;
        g_tech_draw ^= g_tech_draw >> 17;
        g_tech_draw ^= g_tech_draw << 5;
        t = Tech(int(Tech::Up) + int(g_tech_draw % 3));
    }
    g_tech_now = int(t);
    on_ = true;
    unwinding_ = std::uncaught_exceptions();
}

TechScope::~TechScope() {
    if (!on_) return;
    // the game's task switch to the roll leaves the check as an exception: one more in flight than as it began
    const bool rolled = std::uncaught_exceptions() > unwinding_;
    if (g_tech_logged < 60 && ++g_tech_logged)
        LOGR("framedata: the dummy lands from a knockdown it can roll out of, %s: %s", TechText(Tech(g_tech_now)),
             rolled ? "it rolls" : "no roll");
    g_tech_now = -1;
}

int TechHolds(int action) {
    switch (g_tech_now) {
        case int(Tech::Up): return action == kUp;
        case int(Tech::Down): return action == kDown;
        case int(Tech::Back): return action == kRight || action == kLeft;
        default: return -1;
    }
}

void ActiveCheck(int side) {
    if (!Following() || (side != 0 && side != 1)) return;
    g_tested[g_online.load(std::memory_order_relaxed) ? side ^ g_me : side] = g_game.time();  // the tracker's sides
}

void Window(void*) {
    // before the renderer builds the font atlas: a Windows font for the overlay, the runtime's default kept first
    ImGuiIO& io = ImGui::GetIO();
    if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();
    char path[MAX_PATH];
    const UINT n = GetWindowsDirectoryA(path, MAX_PATH);
    if (n && n < MAX_PATH - 32) {
        std::strcat(path, "\\Fonts\\segoeuib.ttf");
        if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) g_font = io.Fonts->AddFontFromFileTTF(path, kFontPixels);
    }
}

// a key's new setting for a moment, where the panel goes (the panel says it itself while it is shown)
void DrawNotice() {
    char text[64];
    {
        std::lock_guard<std::mutex> lock(g_shown_lock);
        if (!g_notice[0] || std::chrono::steady_clock::now() > g_notice_until) return;
        std::memcpy(text, g_notice, sizeof text);
    }
    const ImGuiIO& io = ImGui::GetIO();
    const float px = std::max(14.0f, io.DisplaySize.y / 34.0f);
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.87f), ImGuiCond_Always,
                            ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                   ImGuiWindowFlags_NoSavedSettings;
    if (g_font) ImGui::PushFont(g_font);
    if (ImGui::Begin("##mk3d_framedata_notice", nullptr, flags)) {
        ImGui::SetWindowFontScale(px / (g_font ? kFontPixels : 13.0f));
        ImGui::Text("%s", text);
        ImGui::SetWindowFontScale(1.0f);
    }
    ImGui::End();
    if (g_font) ImGui::PopFont();
}

void Ui(double) {
    if (!g_on.load(std::memory_order_relaxed) || !g_following.load(std::memory_order_relaxed)) {
        if (g_practice.load(std::memory_order_relaxed)) DrawNotice();
        return;
    }
    Shown s;
    {
        std::lock_guard<std::mutex> lock(g_shown_lock);
        s = g_shown;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const float px = std::max(14.0f, io.DisplaySize.y / 34.0f);  // text height
    // two lines at the bottom of the screen, in the middle, just above Deadly Alliance's fighting style names (they
    // stay from 89 % of the height down the whole fight)
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.87f), ImGuiCond_Always,
                            ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                   ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                   ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoBringToFrontOnFocus |
                                   ImGuiWindowFlags_NoSavedSettings;
    if (g_font) ImGui::PushFont(g_font);
    if (ImGui::Begin("##mk3d_framedata", nullptr, flags)) {
        ImGui::SetWindowFontScale(px / (g_font ? kFontPixels : 13.0f));
        const ImVec4 dim(0.75f, 0.75f, 0.75f, 1.0f);
        const float gap = px;  // between the parts of a line
        // Online Practice has no dummy: its keys do nothing there
        const bool online = g_online.load(std::memory_order_relaxed);
        const Block block = online ? Block::Off : Block(g_block.load(std::memory_order_relaxed));
        const Tech tech = online ? Tech::Off : Tech(g_tech.load(std::memory_order_relaxed));
        if (!s.valid && online) {
            ImGui::TextColored(dim, "Frame data: attack");
        } else if (!s.valid) {
            ImGui::TextColored(dim, "Frame data: attack with player 1");
            if (block != Block::Off) {
                ImGui::SameLine(0.0f, gap);
                ImGui::TextColored(dim, "The dummy %s", BlockText(block));
            }
            if (tech != Tech::Off) {
                ImGui::SameLine(0.0f, gap);
                ImGui::TextColored(dim, "It %s", TechText(tech));
            }
        } else {
            if (s.name[0]) {
                ImGui::TextColored(dim, "%s", s.name);
                ImGui::SameLine(0.0f, gap);
            }
            if (s.total)
                ImGui::Text("Startup %d   Active %s   Recovery %d   Total %d", s.startup, s.active, s.recovery,
                            s.total);
            else
                ImGui::Text("Startup %d   Active %s", s.startup, s.active);
            if (!s.contact) {
                ImGui::TextColored(dim, "Whiff");
                if (s.other_known) {
                    ImGui::SameLine();
                    ImGui::TextColored(dim, "(%d more to %s)", s.other, s.other_is);
                }
            } else {
                const auto tint = [](int advantage) {
                    return advantage > 0   ? ImVec4(0.45f, 0.9f, 0.45f, 1.0f)
                           : advantage < 0 ? ImVec4(1.0f, 0.45f, 0.4f, 1.0f)
                                           : ImVec4(1.0f, 1.0f, 1.0f, 1.0f);
                };
                if (!s.advantage_known)
                    ImGui::TextColored(ImVec4(1.0f, 1.0f, 1.0f, 1.0f), "%s ?", ContactText(s.contact));
                else
                    ImGui::TextColored(tint(s.advantage), "%s %s%+d", ContactText(s.contact),
                                       s.advantage_at_least ? ">= " : "", s.advantage);
                // its next block and next attack open at different frames: the one the number is not
                if (s.other_known) {
                    ImGui::SameLine();
                    ImGui::TextColored(tint(s.other), "(%+d to %s)", s.other, s.other_is);
                }
                // a hit that did not land on the first active frame changes the advantage: name its frame
                if (s.hits > 1 || s.contact_frame != s.startup) {
                    ImGui::SameLine();
                    if (s.hits > 1) ImGui::TextColored(dim, "(%d hits, last on frame %d)", s.hits, s.contact_frame);
                    else ImGui::TextColored(dim, "(on frame %d)", s.contact_frame);
                }
            }
            if (block != Block::Off) {
                ImGui::SameLine(0.0f, gap);
                ImGui::TextColored(dim, "The dummy %s", BlockText(block));
            }
            if (tech != Tech::Off) {
                ImGui::SameLine(0.0f, gap);
                ImGui::TextColored(dim, "%s", TechText(tech));
            }
        }
        ImGui::SetWindowFontScale(1.0f);
    }
    ImGui::End();
    if (g_font) ImGui::PopFont();
}

bool Message(void*, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t*) {
    if (msg != WM_KEYDOWN || (lp & (1 << 30))) return false;  // not the key's autorepeat
    if (wp == kToggleKey) {
        const bool on = !g_on.load();
        g_on = on;
        LOGR("framedata: %s", on ? "shown" : "hidden");
    } else if (g_online.load()) {
        return false;  // Online Practice: no dummy for F8 and F6
    } else if (wp == kDummyKey) {
        const int d = (g_block.load() + 1) % 5;  // off, all, low, after the first hit, at random
        SetBlock(Block(d));
        LOGR("framedata: the practice dummy %s", BlockText(Block(d)));
        Notice("F8", BlockText(Block(d)));
    } else if (wp == kTechKey) {
        const int t = (g_tech.load() + 1) % 5;
        g_tech = t;
        LOGR("framedata: the practice dummy %s", TechText(Tech(t)));
        Notice("F6", TechText(Tech(t)));
    }
    return false;  // the game and the runtime see the key as before
}

}  // namespace mk3d::framedata
