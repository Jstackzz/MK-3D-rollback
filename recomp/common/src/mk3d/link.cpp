// The game's side of the launcher protocol (docs/PROTOCOL.md section 3), shared by the games: with MK3D_NET=1 the
// launcher owns this process. The game boots to the main menu and waits there (the hold point, "ready"), takes
// commands from cmd.txt (claimed by renaming it to cmd.txt.taken) and reports its state in status.txt (written to a
// .tmp file and moved over it).
//
//   start    the autopilot drives the front end to the mode and both players' picks (linkgame.h Begin); for an online
//            match netplay meets the other game at the match's first frame (netplay.cpp) and the status turns in_match
//   result   once the game names a winner from what both games agree on (linkgame.h Outcome), or that nobody won the
//            match (draw=1, winner=0: its deciding round drawn online, draws.h)
//   park     back to the main menu through the game's own state switch, run on the main thread at the top of a frame
//   hold     as park, but on the character select screen the match returns to by itself, where the next start is
//            taken too ("ready at=select"); a game or a mode without it parks (link.h SelectHold)
//   ask      between two matches of a series: the after-match menu over the game (rematch.h: REMATCH, CHARACTER
//            SELECT, MAIN MENU), whose answer the status carries back ("ready ... choice=rematch")
//   rematch  the next match with the same picks
//   quit     exit
//
// While the launcher drives the game the player's controller only reaches the game during the match itself, so it
// cannot wander off the hold point or disturb the autopilot.
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "mk3d/link.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <map>
#include <mutex>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

#include "app/app.h"
#include "core/log.h"
#include "cpu/x86_ops.h"
#include "mk3d/border.h"
#include "mk3d/framedata.h"
#include "mk3d/game.h"
#include "mk3d/linkgame.h"
#include "mk3d/names.h"
#include "mk3d/ranks.h"
#include "mk3d/netplay.h"
#include "mk3d/online.h"
#include "mk3d/record.h"
#include "mk3d/rematch.h"
#include "mk3d/sparring.h"
#include "mk3d/volume.h"

namespace mk3d::link {
namespace {

std::wstring g_cmd, g_status;
bool g_on = false;

std::mutex g_lock;
std::string g_last_status;     // the status the launcher has
std::string g_pending_status;  // one whose file was busy: written again from the loop until it is
std::string g_match = "none";
game::Start g_start;
bool g_in_match = false;      // a start was taken and not parked
bool g_online = false;
bool g_fighting = false;      // the match runs (in sync online, set up offline)
bool g_reported = false;      // result / desync / disconnected written for this match
uint64_t g_started_base = 0;  // matches started before this one (offline)
int g_wins_needed = 2;
std::atomic<bool> g_park{false};
std::atomic<bool> g_open_menu{false};  // WantOnlineMenu: the online menu once the game is at its main menu
// LeaveForLobby: a lobby invite accepted in a fight (the player's own practice, arcade, versus): out of it to the main
// menu once it can be left (its fight up a moment, not paused), its online menu there
std::atomic<bool> g_leave_for_lobby{false};
std::chrono::steady_clock::time_point g_leave_since, g_leave_fight_since;
bool g_park_after_end = false;  // asked to park while the match's end still plays in sync
std::chrono::steady_clock::time_point g_park_deadline;
std::chrono::steady_clock::time_point g_park_left_at;  // when netplay was first seen out of the match (none: {})
std::chrono::steady_clock::time_point g_link_start;    // when the link's loop started, as the game boots
std::atomic<bool> g_reached_hold{false};               // the game got to its hold point once: its boot is over
// Between two matches on the character select screen (the launcher's `hold`, link.h SelectHold)
SelectHold g_select{};            // the game's; none installed: every hold is a park
bool g_hold_wanted = false;       // with g_park_after_end: hold on the select screen, not the main menu
bool g_result_out = false;        // this match's report was a result (a winner), not a desync or a lost connection
bool g_select_hold = false;       // holding on the select screen, or waiting for it to come up
std::chrono::steady_clock::time_point g_select_deadline;  // not up by then: the main menu after all
bool g_curtain = false;           // a rematch's select screen is up, the autopilot picking on it (shown, no curtain)
std::chrono::steady_clock::time_point g_curtain_until;

std::wstring Widen(const char* s) {
    std::wstring w;
    for (; *s; s++) w += wchar_t(static_cast<unsigned char>(*s));
    return w;
}

bool PutStatus(const std::string& line) {
    std::wstring tmp = g_status + L".tmp";
    FILE* f = _wfopen(tmp.c_str(), L"wb");
    if (!f) return false;
    std::string text = line + "\n";
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    for (int i = 0; i < 10; i++) {
        if (MoveFileExW(tmp.c_str(), g_status.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        Sleep(5);
    }
    return false;
}

// The status not written yet, again: its file can be held a while by another program (an antivirus scanning it, a
// cloud folder syncing it). Dropped, a "ready" left the launcher waiting for a game long at its hold point and the
// match never started; a ranked set's player who closed that game lost the set (0.1.21).
void FlushStatus() {
    if (g_pending_status.empty()) return;
    if (!PutStatus(g_pending_status)) {
        static bool told = false;
        if (!told) LOGR("link: the status file is busy (another program holds it): writing it again");
        told = true;
        return;
    }
    g_last_status = g_pending_status;
    g_pending_status.clear();
    LOGI("link: status %s", g_last_status.c_str());
}

void WriteStatus(const std::string& line) {
    if (line == g_last_status && g_pending_status.empty()) return;
    g_pending_status = line;  // the newest status wins over one still waiting
    FlushStatus();
}

bool g_taken_unread = false;  // a command claimed whose file could not be read yet: read on the next look

bool ClaimCommand(std::string& out) {
    std::wstring taken = g_cmd + L".taken";
    // a newer command takes the place of one still unread
    if (!MoveFileExW(g_cmd.c_str(), taken.c_str(), MOVEFILE_REPLACE_EXISTING) && !g_taken_unread) return false;
    FILE* f = _wfopen(taken.c_str(), L"rb");
    if (!f) {
        // held a moment by another program (an antivirus scanning the file just moved, a cloud folder syncing it).
        // Dropped here, a match's start left the game at its hold point for good and its player closed it (2026-11-23)
        if (!g_taken_unread) LOGR("link: the command file is busy (another program holds it): reading it again");
        g_taken_unread = true;
        return false;
    }
    g_taken_unread = false;
    char buf[2048];
    size_t n = std::fread(buf, 1, sizeof buf - 1, f);
    std::fclose(f);
    buf[n] = 0;
    out = buf;
    while (!out.empty() && (out.back() == '\n' || out.back() == '\r' || out.back() == ' ')) out.pop_back();
    return true;
}

struct Command {
    std::string verb;
    std::map<std::string, std::string> keys;
};

Command Parse(const std::string& line) {
    Command c;
    std::istringstream in(line);
    in >> c.verb;
    for (std::string tok; in >> tok;) {
        size_t eq = tok.find('=');
        if (eq != std::string::npos) c.keys[tok.substr(0, eq)] = tok.substr(eq + 1);
    }
    return c;
}

std::string Key(const Command& c, const char* k, const char* def = "") {
    auto it = c.keys.find(k);
    return it == c.keys.end() ? def : it->second;
}

// a pick "<character id>.<costume>" (a fighter a ranked set's winner keeps, with the costume they won in): the
// costume taken off the pick, -1 for any other pick
int64_t TakeCostume(std::string& pick) {
    const size_t dot = pick.find('.');
    if (dot == std::string::npos || dot == 0 || dot + 1 == pick.size()) return -1;
    for (size_t i = 0; i < pick.size(); i++)
        if (i != dot && !std::isdigit(static_cast<unsigned char>(pick[i]))) return -1;
    const int64_t costume = std::strtoll(pick.c_str() + dot + 1, nullptr, 10);
    if (costume > 0xFFFFFFFFll) return -1;
    pick.resize(dot);
    return costume;
}

// a fighter as the result names it: the character id, then its costume when the game knows it
std::string FighterWord(int character, int64_t costume) {
    return std::to_string(character) + (costume >= 0 ? "." + std::to_string(costume) : std::string());
}

void Park();

// The game's own practice while a search runs (BeginSearchPractice)
std::atomic<bool> g_search_practice{false};  // in it: "ready at=practice"
std::chrono::steady_clock::time_point g_practice_since;
bool g_practice_off_menu = false;  // the game has left its main menu for practice's screens
// where practice was last seen before the main menu: its fight up (true), or its select screen and the load after it.
// Only leaving the fight ends the search (the owner, 2026-12-09: "character select should keep searching ... wait for
// the player to be fully in training")
bool g_practice_left_fight = false;
// A match's start in practice leaves it by the game's own state switch, which may come only where practice can be
// left: on its select screen, or once its fight is up (set up a moment ago). Between the two the fight loads, and a
// state switch in the middle of that load left Armageddon hung ("I got a game while I was loading in in training
// mode and when I pressed accept it completely messed up everything", the owner, 2026-12-01): the start waits.
bool g_handover_wait = false;
// Nothing else ends that wait: whatever kept practice from becoming leavable (the autopilot's walk to it blanked by the
// wait itself, a park that left practice's flags behind, 2026-12-03) left the game behind NEW CHALLENGER until its
// player closed it, charged with leaving. After this long the match is called off (Update).
constexpr auto kHandoverLimit = std::chrono::seconds(15);  // the slowest good handover took about 4 s (a fight loading)
std::chrono::steady_clock::time_point g_handover_since;
// an error status kept up this long before "ready" may replace it: the launcher reads the status every 100 ms
std::chrono::steady_clock::time_point g_error_until;
uint64_t g_setups_seen = 0;  // fights set up as practice's select screen was last seen
std::chrono::steady_clock::time_point g_fight_up_at;  // when the fight after it was first seen set up ({}: not yet)

// practice's fight is up: set up since its select screen was last seen, a moment ago (its load done)
bool PracticeFightUp() {
    if (g_select.up && g_select.up()) return false;
    if (game::MatchesStarted() <= g_setups_seen) return false;
    const auto now = std::chrono::steady_clock::now();
    if (g_fight_up_at == std::chrono::steady_clock::time_point{}) g_fight_up_at = now;
    return now - g_fight_up_at > std::chrono::milliseconds(1500);
}

bool PracticeLeavable() {
    // (nor while the game is paused: its pause menu, PRACTICE OPTIONS; online.cpp takes it out of the pause meanwhile)
    if (record::GamePaused()) return false;
    if (g_select.up && g_select.up()) return true;
    return PracticeFightUp();
}

// "ready at=practice", with "fight=1" once practice's fight is up: after a set the launcher searches again only then
// (MatchController::releaseHeldJoin; the owner, 2026-12-05: "don't allow people to find you until your fully in
// tarining since you cuold get a match the second the match just ended")
std::string PracticeLine() { return PracticeFightUp() ? "ready at=practice fight=1" : "ready at=practice"; }
bool g_have_pending = false;     // a match's start taken there: begun once the game is at its main menu
Command g_pending;
bool g_curtain_in = false;       // the way from practice to the match's select screen is behind a curtain
std::chrono::steady_clock::time_point g_curtain_in_until, g_curtain_in_up;

void Park();

void Start(const Command& c) {
    std::string mode = Key(c, "mode", "kombat");
    if (!game::ModeKnown(mode)) {
        WriteStatus("error bad command mode " + mode);
        return;
    }
    // a match found while the player practises: out of practice behind a curtain, to the main menu (the park), and
    // the match starts from there as from the online menu (Update)
    if (g_search_practice && Key(c, "handover") != "1") {
        g_pending = c;
        g_handover_wait = true;  // out of practice at its next safe moment (Update, PracticeLeavable)
        g_handover_since = std::chrono::steady_clock::now();
        LOGR("link: a match's start in practice: by the main menu to its select screen%s",
             PracticeLeavable() ? "" : ", once practice can be left (its fight loads, or the game is paused)");
        g_curtain_in = true;
        g_curtain_in_until = std::chrono::steady_clock::now() + std::chrono::seconds(25);
        g_curtain_in_up = {};
        rematch::Curtain(true, "NEW CHALLENGER");
        WriteStatus("starting match=" + Key(c, "match", "none"));
        return;
    }
    // the launcher sends a start again while it reads this game at its hold point (one it may have read just before
    // the first was taken): the match already taken goes on
    const std::string match = Key(c, "match");
    if (g_in_match && !match.empty() && match == g_match && match != "none" && match != "practice") {
        LOGI("link: start of match %s again: already taken", match.c_str());
        return;
    }
    // waiting on the select screen (hold): an online fight starts from there; anything else (a match to watch, another
    // mode) goes by the main menu, so the game parks and the launcher sends the start again once it is there
    const bool at_select = g_select_hold && g_select.at && g_select.at();
    const bool from_select = at_select && mode == "kombat" && Key(c, "watch") != "1" && !Key(c, "remote").empty();
    if (g_select_hold && !from_select) {
        if (at_select) {
            LOGR("link: a start that cannot begin on the select screen: to the main menu first");
            Park();
        }
        WriteStatus("error not at the hold point");
        return;
    }
    if (!from_select && !game::AtHoldPoint()) {
        WriteStatus("error not at the hold point");
        return;
    }
    // a game with its own online menu (online.h) takes a match only while that menu is up: anywhere else the player
    // is doing something of their own
    if (!from_select && online::Enabled() && !online::Open()) {
        LOGR("link: a start while the player is not in the online menu: not taken");
        WriteStatus("away");
        return;
    }
    std::string picks[2] = {Key(c, "p1"), Key(c, "p2")};
    int64_t costumes[2] = {-1, -1};
    for (int i = 0; i < 2; i++) {
        if (picks[i] == "-") picks[i].clear();
        costumes[i] = TakeCostume(picks[i]);
    }
    int rounds = std::atoi(Key(c, "rounds", "3").c_str());
    g_wins_needed = rounds > 1 ? rounds / 2 + 1 : 1;
    g_match = Key(c, "match", mode == "practice" ? "practice" : "none");
    // watch=1: a spectator, both players' inputs from the launcher's feed (no remote); a player's game writes to it
    const bool watch = Key(c, "watch") == "1" && !Key(c, "feed").empty();
    g_online = (!Key(c, "remote").empty() || watch) && mode != "practice";
    const int side = Key(c, "side", "1") == "2" ? 1 : 0;
    if (g_online) {
        net::Settings st;
        st.watch = watch;
        st.feed = Key(c, "feed");
        st.bind = uint16_t(std::atoi(Key(c, "local_port", "7001").c_str()));
        st.peer = Key(c, "remote");
        st.side = side;
        st.delay = std::atoi(Key(c, "delay", "2").c_str());
        st.loopback_only = st.peer.rfind("127.", 0) == 0;
        st.sparring = mode == "sparring";
        // tests: a simulated network on what this game sends, as for a game started by hand (netplay.cpp Load)
        if (const char* v = Env("NET_LAG")) st.lag_ms = std::atoi(v);
        if (const char* v = Env("NET_JITTER")) st.jitter_ms = std::atoi(v);
        if (const char* v = Env("NET_LOSS")) st.loss_percent = std::atoi(v);
        if (const char* log = Env("NET_LOG")) {  // "{side}" becomes 0, 1 or w (games on one PC), "{match}" the id
            st.log = log;
            size_t at = st.log.find("{side}");
            if (at != std::string::npos) st.log.replace(at, 6, watch ? std::string("w") : std::to_string(st.side));
            at = st.log.find("{match}");
            if (at != std::string::npos) st.log.replace(at, 7, Key(c, "match", "none"));
        }
        net::Configure(st);
    } else {
        net::Disable();
    }
    // the players' names over the fight and their rank badges behind the portraits, an online or a watched match's
    // only (names.h, ranks.h)
    sparring::Set(g_online && mode == "sparring");
    names::SetPlayers(g_online ? Key(c, "p1_name") : std::string(), g_online ? Key(c, "p2_name") : std::string());
    ranks::SetPlayers(g_online ? Key(c, "p1_rank") : std::string(), g_online ? Key(c, "p2_rank") : std::string());
    game::Start start;
    start.mode = mode;
    start.picks[0] = picks[0];
    start.picks[1] = picks[1];
    start.costumes[0] = costumes[0];
    start.costumes[1] = costumes[1];
    start.seed = uint32_t(std::strtoul(Key(c, "seed", "0").c_str(), nullptr, 10));
    start.stage = Key(c, "stage");
    start.wins_needed = g_wins_needed;
    start.death_traps = Key(c, "traps", "1") != "0";
    start.ranked = Key(c, "ranked") == "1";
    start.online = g_online;
    start.side = side;
    start.watch = watch;
    start.handover = Key(c, "handover") == "1";
    g_start = start;
    g_in_match = true;
    g_fighting = false;
    g_reported = false;
    g_result_out = false;
    g_started_base = game::MatchesStarted();
    game::MatchBegins(mode);
    if (!(from_select ? g_select.begin(start) : game::Begin(start))) {
        WriteStatus("error the autopilot did not take the start");
        g_in_match = false;
        if (from_select) Park();  // the launcher sends it again once the game is at its main menu
        return;
    }
    g_select_hold = false;
    rematch::Clear();
    online::SetMatch(true);  // the online menu waits behind the match
    // a rematch (both fighters picked for the players): the autopilot runs through the select screen until the
    // fight's load takes over. The screen is shown as it does (2.0.1; a black curtain named REMATCH hid it before:
    // the owner, 2026-12-02, "just let it show the character select screen when the characters are being chosen
    // again"); g_curtain still says the screen is the autopilot's.
    if (from_select && !picks[0].empty() && !picks[1].empty()) {
        g_curtain = true;
        g_curtain_until = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    }
    LOGR("link: start %s (%s vs %s), match %s, %s%s%s", mode.c_str(), Key(c, "p1").c_str(), Key(c, "p2").c_str(),
         g_match.c_str(), watch ? "watching" : g_online ? "online" : "offline",
         start.death_traps ? "" : ", no death traps", from_select ? ", from the select screen" : "");
    // off the hold point from now on: a launcher still reading "ready" until the fight began would send its next
    // start (a spectator's next match) into this one
    WriteStatus("starting match=" + g_match);
}

void Rematch(const Command& c) {
    if (!g_in_match) {
        WriteStatus("error no match to repeat");
        return;
    }
    std::string m = Key(c, "match");
    if (!m.empty()) g_match = m;
    std::string seed = Key(c, "seed");
    if (!seed.empty()) g_start.seed = uint32_t(std::strtoul(seed.c_str(), nullptr, 10));
    g_fighting = false;
    g_reported = false;
    g_started_base = game::MatchesStarted();
    game::MatchBegins(g_start.mode);
    game::Rematch(g_start);
    LOGI("link: rematch, match %s", g_match.c_str());
}

void Park() {
    g_park_after_end = false;
    g_hold_wanted = false;
    g_select_hold = false;
    g_curtain = false;
    rematch::Curtain(false);
    g_in_match = false;
    g_fighting = false;
    sparring::Set(false);
    net::Disable();
    names::SetPlayers(std::string(), std::string());
    ranks::SetPlayers(std::string(), std::string());
    game::ExpectMenu();
    g_park = true;  // the frame hook switches the game to the main menu
}

// The launcher's park ends practice while searching too, with a match's start still waiting in it: the launcher has
// called that match off. Park alone left them set (2026-12-03): practice never started again (the online menu stayed
// in its overlay), the pad stayed blanked, and the next match's start waited for practice to be left, on a main menu
// where it never could be; a start waiting for the main menu (g_have_pending) began a match already called off.
void EndSearchPractice() {
    if (!g_search_practice && !g_handover_wait && !g_have_pending) return;
    LOGR("link: practice while searching ended%s",
         g_handover_wait || g_have_pending ? ", with the match's start waiting in it" : "");
    g_search_practice = false;
    g_handover_wait = false;
    g_have_pending = false;
    g_curtain_in = false;
    rematch::Curtain(false);
    online::SetPractice(false);
}

bool InSync() {
    const net::Status ns = net::GetStatus();
    return ns == net::Status::Lockstep || ns == net::Status::Rollback;
}

// The result goes out at the round that decides the match, and the launcher parks once both players reported it,
// while the game still plays the match's end: the finisher, a fatality, the winner's pose. Both games leave the match
// in sync together after that (netplay.cpp, MatchOver), so the park waits for it, and for 30 s at most.
void RequestPark() {
    EndSearchPractice();
    if (g_in_match && g_online && g_reported) {
        if (!g_park_after_end) {
            g_park_after_end = true;
            g_park_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            g_park_left_at = {};
        }
        g_hold_wanted = false;  // a hold asked before: the main menu after all (the series ended with this match)
        LOGI("link: park once the match's end has played");
        return;
    }
    // at the main menu's hold point already: nothing to switch
    if (!g_in_match && !g_select_hold && !g_park.load() && game::AtHoldPoint()) return;
    Park();
}

// The launcher's `hold`: as a park, the match's end plays first; then the game stays on the character select screen
// its fight returns to, where the next match starts (Start). Only after a match that ended with a result, for a
// player's game, in a game and a mode that have it: anything else parks.
// <prefix>_NET_TEST_NO_HOLD=1 (tests): this game parks at every hold, so a match can meet a game that starts from its
// main menu with one that starts from its select screen.
void RequestHold() {
    static const bool no_hold = Env("NET_TEST_NO_HOLD") != nullptr;
    // a game with its own online menu, in a lobby: its room (READY, the line, LEAVE) is in that menu, which is up at
    // the main menu and not over the select screen, so a lobby's match ends there
    if (online::Enabled() && online::InLobby()) {
        RequestPark();
        return;
    }
    if (g_in_match && g_online && g_reported && g_result_out && !g_start.watch && g_select.expect && !no_hold) {
        if (!g_park_after_end) {
            g_park_after_end = true;
            g_park_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
            g_park_left_at = {};
        }
        g_hold_wanted = true;
        LOGI("link: hold on the select screen once the match's end has played");
        return;
    }
    RequestPark();
}

// the match's end has played: on the select screen from here (false: this mode has none, the caller parks)
bool HoldSelect() {
    if (!g_select.expect || !g_select.expect(g_start.mode)) return false;
    g_park_after_end = false;
    g_hold_wanted = false;
    g_in_match = false;
    g_fighting = false;
    sparring::Set(false);
    net::Disable();
    names::SetPlayers(std::string(), std::string());
    ranks::SetPlayers(std::string(), std::string());
    g_select_hold = true;
    g_select_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    LOGR("link: waiting on the character select screen for the next match");
    return true;
}

// the launcher's `ask` (rematch.h): the after-match menu for the series' match `id`, or its end (no id)
void Ask(const Command& c) {
    rematch::Prompt p;
    p.id = Key(c, "id");
    if (p.id.empty()) {
        rematch::Clear();
        return;
    }
    p.can_select = Key(c, "select", "1") == "1";
    p.opponent = Key(c, "opponent");
    p.them = Key(c, "them");
    p.seconds = std::atoi(Key(c, "secs", "0").c_str());
    p.fallback = Key(c, "default");
    p.ranked = Key(c, "ranked") == "1";
    p.private_match = Key(c, "private") == "1";
    p.test = Key(c, "test");
    p.can_choose = Key(c, "choose", "1") == "1";
    p.they_wait = Key(c, "waits") == "1";
    p.me = Key(c, "me");
    const std::string wins = Key(c, "wins");
    if (const size_t dash = wins.find('-'); dash != std::string::npos) {
        p.my_wins = std::atoi(wins.substr(0, dash).c_str());
        p.their_wins = std::atoi(wins.substr(dash + 1).c_str());
    }
    p.need = std::atoi(Key(c, "need", "0").c_str());
    rematch::Ask(p);
}

// "ready", where (the main menu's hold point, or at=select) and the player's choice once made
std::string ReadyLine(bool at_select) {
    std::string line = at_select ? "ready at=select" : "ready";
    // the searching panel by the player's choice (they left practice): a search held for practice goes ahead
    if (!at_select && online::StaysOnPanel()) line += " panel=1";
    const std::string choice = rematch::Choice();
    if (!choice.empty()) line += " choice=" + choice;
    return line;
}

// A launcher's game still not at its hold point long after it started (some 11 s on a fast PC): where it stands goes
// into its log once, at 30 s, the frames its main loop ran (none more since the last look: it hangs) and every thread's
// stack, and the frames again at 60 s. Its player sees a black window meanwhile: games stood so from 30 s to over 3
// minutes after a ranked match was accepted, their logs silent after the window came up (2026-11-23), and their players
// closed them. The launcher sends these lines with its report of a game that ended before its match started.
void WatchBoot() {
    static int told = 0;
    static uint64_t frames = 0;
    if (g_reached_hold || told >= 2) return;
    const long long secs =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_link_start).count();
    if (secs < (told == 0 ? 30 : 60)) return;
    const uint64_t now = Frame();
    LOGR("link: not at the hold point %lld s after the start: %llu frames run, %llu since the last look", secs,
         (unsigned long long)now, (unsigned long long)(now - frames));
    frames = now;
    if (told++ == 0) DumpThreads("the game has not reached its hold point");
}

// the match's state, written when it changes
void Update() {
    if (g_leave_for_lobby.load()) {
        const auto now = std::chrono::steady_clock::now();
        if (g_in_match || g_park.load() || game::AtHoldPoint()) {
            g_leave_for_lobby = false;  // a match has the game, or it is at its main menu already
        } else if (!record::GamePaused() && framedata::FightOnScreen()) {
            // (not while the fight loads: a state switch then left Armageddon hung, practice's handover above)
            if (g_leave_fight_since == std::chrono::steady_clock::time_point{}) g_leave_fight_since = now;
            if (now - g_leave_fight_since > std::chrono::milliseconds(1200)) {
                LOGR("link: out of the fight for the lobby invite: the main menu, its online menu there");
                g_leave_for_lobby = false;
                Park();
            }
        } else {
            g_leave_fight_since = {};
            if (now - g_leave_since > std::chrono::seconds(15)) {
                LOGR("link: the fight could not be left for the lobby invite: its online menu once at the main menu");
                g_leave_for_lobby = false;
            }
        }
    }
    if (g_curtain_in) {
        // up until the match's select screen has faded in (a side mode has another screen: until its match runs)
        const auto now = std::chrono::steady_clock::now();
        const bool up = g_select.up && g_select.up();
        if (up && g_curtain_in_up == std::chrono::steady_clock::time_point{}) g_curtain_in_up = now;
        if ((up && now - g_curtain_in_up > std::chrono::milliseconds(900)) || g_fighting || now > g_curtain_in_until ||
            (!g_in_match && !g_have_pending)) {
            g_curtain_in = false;
            rematch::Curtain(false);
        }
    }
    if (g_park_after_end) {
        // Out of the match, the other game may still need this one's last inputs (a packet lost at the end), which
        // netplay sends again when asked, until the park closes it: so the park waits 2 s more. Parked at once, this
        // game left the other one waiting out its 15 s for them, on the match's last frame (a fatality's).
        const auto now = std::chrono::steady_clock::now();
        if (!InSync() && g_park_left_at == std::chrono::steady_clock::time_point{}) g_park_left_at = now;
        if ((!InSync() && now - g_park_left_at >= std::chrono::seconds(2)) || now > g_park_deadline) {
            LOGI("link: the match's end has played");
            if (!(g_hold_wanted && now <= g_park_deadline && HoldSelect())) Park();
        }
        return;
    }
    if (g_curtain && (!g_select.up || !g_select.up() || std::chrono::steady_clock::now() > g_curtain_until)) {
        g_curtain = false;  // the select screen is gone (the fight loads)
        rematch::Curtain(false);
    }
    if (!g_in_match) {
        if (g_select_hold) {
            const auto now = std::chrono::steady_clock::now();
            rematch::SetVisible(true);
            if (g_select.at()) {
                g_select_deadline = now + std::chrono::seconds(20);
                WriteStatus(ReadyLine(true));
            } else if (now > g_select_deadline) {
                LOGR("link: the select screen is not up: to the main menu");
                Park();
            }
            return;
        }
        if (g_have_pending) {  // out of practice for a match: its start, once the main menu is up
            if (game::AtHoldPoint() && !g_park.load()) {
                const Command c = g_pending;
                g_have_pending = false;
                Start(c);
            }
            return;
        }
        // out of the match (its end has played): the after-match menu, if one is asked, while the game goes back to
        // its hold point and waits there
        rematch::SetVisible(true);
        if (game::AtHoldPoint()) {
            g_reached_hold = true;
            if (std::chrono::steady_clock::now() < g_error_until) return;  // the launcher reads the error first
            if (online::Enabled()) {
                // the game's own online menu: on screen again after a match, and "ready" for one only while it is up
                // ("away": the player is somewhere else in the game, no match is started there)
                if (!g_park.load()) online::SetMatch(false);
                // MK3D_ONLINE_OPEN=1 (a game the launcher started again for a match, tests): straight into it
                static bool open_once = std::getenv("MK3D_ONLINE_OPEN") != nullptr;
                if (open_once) {
                    open_once = false;
                    online::Enter();
                }
                // a lobby invite accepted elsewhere in the game (WantOnlineMenu): its lobby's room
                if (!g_park.load() && g_open_menu.exchange(false)) {
                    LOGR("link: at the main menu for the lobby invite: the online menu");
                    online::Enter();
                }
                WriteStatus(online::Open() ? ReadyLine(false) : "away");
            } else {
                WriteStatus(ReadyLine(false));
            }
        }
        return;
    }
    rematch::SetVisible(false);
    if (g_search_practice) {
        // practice's select screen seen: the fight that follows it is a new one, up once it was set up
        if (g_select.up && g_select.up()) {
            g_setups_seen = game::MatchesStarted();
            g_fight_up_at = {};
        }
        if (g_handover_wait) {  // a match's start taken here: out of practice once that is safe
            if (PracticeLeavable()) {
                LOGR("link: out of practice for the match");
                g_handover_wait = false;
                g_search_practice = false;
                online::SetPractice(false);
                g_have_pending = true;
                g_curtain_in_until = std::chrono::steady_clock::now() + std::chrono::seconds(25);
                Park();
            } else if (std::chrono::steady_clock::now() - g_handover_since > kHandoverLimit) {
                // the match is called off: an error from the game is a match without a result for the launcher
                // (MatchController, "error"), no contest for the server, nobody charged; the game goes back to its
                // main menu, where the search goes on
                LOGE("link: practice could not be left for the match in %lld s (main menu %d, autopilot %d, paused %d, "
                     "select screen %d): the match is called off",
                     (long long)std::chrono::duration_cast<std::chrono::seconds>(kHandoverLimit).count(),
                     int(game::AtMainMenu()), int(game::AutopilotActive()), int(record::GamePaused()),
                     int(g_select.up && g_select.up()));
                EndSearchPractice();
                WriteStatus("error practice could not be left match=" + Key(g_pending, "match", "none"));
                g_error_until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                Park();
            }
            return;
        }
        WriteStatus(PracticeLine());
        // the player left practice by hand (its pause menu's way out, B on its select screen): the online menu again,
        // and out of the queue if they left its fight (online.cpp LeftPractice)
        // (the main menu again: the autopilot's walk starts on it, and is done a moment before the menu is gone)
        if (!game::AtMainMenu()) {
            g_practice_off_menu = true;
            if (g_select.up && g_select.up()) g_practice_left_fight = false;
            else if (PracticeFightUp()) g_practice_left_fight = true;
        }
        if (g_practice_off_menu && std::chrono::steady_clock::now() - g_practice_since > std::chrono::seconds(3) &&
            !game::AutopilotActive() && game::AtMainMenu()) {
            // from the fight (QUIT GAME): out of the queue, the ONLINE menu's first screen; from its select screen
            // (B there, however the player got to it) or before the fight was up: the searching panel, still searching
            LOGR("link: the player left practice from %s", g_practice_left_fight
                     ? "its fight: the online menu, out of the queue"
                     : "its select screen: the searching panel, still searching");
            g_search_practice = false;
            online::SetPractice(false);
            online::LeftPractice(true, g_practice_left_fight);
            Park();
        }
        return;
    }
    net::Status ns = g_online ? net::GetStatus() : net::Status::Off;
    if (!g_reported && g_online && ns == net::Status::Desynced) {
        WriteStatus("desync frame=" + std::to_string(net::DesyncFrame()) + " match=" + g_match);
        g_reported = true;
        return;
    }
    if (!g_reported && g_online && ns == net::Status::Disconnected) {
        WriteStatus("disconnected match=" + g_match);
        g_reported = true;
        return;
    }
    if (!g_fighting) {
        bool started = g_online ? (ns == net::Status::Lockstep || ns == net::Status::Rollback)
                                : game::MatchesStarted() > g_started_base;
        if (started) {
            g_fighting = true;
            WriteStatus("in_match match=" + g_match);
        }
        return;
    }
    // Online Practice has no result: once the match in sync is over (a player pressed BACK, or the fight ended some
    // other way), the launcher reports it and the lobby's next match brings both players to the select screen again
    if (g_start.mode == "sparring") {
        if (!g_reported && !InSync()) {
            WriteStatus("sparring_over match=" + g_match);
            g_reported = true;
        }
        return;
    }
    if (g_reported || g_match == "practice") return;
    // online, only what both games agree on: with rollback the present frame may rest on a predicted input
    net::Settled s;
    if (g_online) {
        if (!net::GetSettled(s)) return;
    } else {
        game::SettleNow(s);
    }
    int winner = 0;
    uint32_t r1 = 0, r2 = 0;
    if (game::Outcome(g_start.mode, s, g_wins_needed, winner, r1, r2) && winner >= 0 && winner <= 2) {
        std::string fighters;
        int chars[2] = {-1, -1};
        int64_t costumes[2] = {-1, -1};
        if (game::Fighters(g_start.mode, chars, costumes) && chars[0] >= 0 && chars[1] >= 0)
            fighters = " p1_char=" + FighterWord(chars[0], costumes[0]) +
                       " p2_char=" + FighterWord(chars[1], costumes[1]);
        // winner 0: nobody won the match, a draw (draws.h); the launcher reports it as the outcome "draw"
        WriteStatus("result winner=" + std::to_string(winner) + (winner == 0 ? " draw=1" : "") +
                    " p1_rounds=" + std::to_string(r1) + " p2_rounds=" + std::to_string(r2) + fighters +
                    " match=" + g_match);
        g_reported = true;
        g_result_out = true;
    }
}

// An online match whose game stands still: no main loop frame for kStill while netplay does not wait on the other game
// (its waits keep sending and end by themselves). Where every thread is goes into the log, once a match, so a player's
// log says where it hung: a Deception game stood still inside one frame of a match's load until its player closed it
// (2026-10-29), and its log said nothing more. Link thread only, as the match's state it reads.
constexpr auto kStill = std::chrono::seconds(10);

void WatchFrames() {
    using SteadyClock = std::chrono::steady_clock;
    static uint64_t frame = 0;
    static SteadyClock::time_point since, last;
    static bool dumped = false;
    const auto now = SteadyClock::now();
    const uint64_t f = Frame();
    // a gap between two looks: the whole process stood still (frozen by the launcher, a debugger), not its main thread
    const bool gap = now - last > std::chrono::seconds(1);
    last = now;
    if (f != frame || gap || !g_in_match || !g_online || net::Waiting()) {
        frame = f;
        since = now;
        if (!g_in_match) dumped = false;
        return;
    }
    if (dumped || now - since < kStill) return;
    dumped = true;
    LOGR("link: no frame for %lld s in match %s (frame %llu, netplay %d)",
         (long long)std::chrono::duration_cast<std::chrono::seconds>(now - since).count(), g_match.c_str(),
         (unsigned long long)f, int(net::GetStatus()));
    DumpThreads("the game stands still");
}

void Loop() {
    g_link_start = std::chrono::steady_clock::now();
    WriteStatus("booting");
    for (;;) {
        std::string line;
        if (ClaimCommand(line)) {
            std::lock_guard<std::mutex> lock(g_lock);
            LOGI("link: command %s", line.c_str());
            Command c = Parse(line);
            // <prefix>_NET_TEST_DROP_START=1 (tests): the first start is taken and lost, as one whose file another
            // program held; the launcher sends it again
            static bool drop = Env("NET_TEST_DROP_START") != nullptr;
            if (c.verb == "start" && drop) {
                drop = false;
                LOGR("link: test: the first start dropped (NET_TEST_DROP_START)");
            } else if (c.verb == "start") Start(c);
            else if (c.verb == "park") {
                rematch::Clear();  // nothing follows: no choice to show
                RequestPark();
            } else if (c.verb == "hold") RequestHold();
            else if (c.verb == "ask") Ask(c);
            else if (c.verb == "rematch") Rematch(c);
            else if (c.verb == "quit") {
                WriteStatus("quitting");
                ExitProcess(0);
            } else WriteStatus("error bad command " + c.verb);
        }
        {
            std::lock_guard<std::mutex> lock(g_lock);
            FlushStatus();
            Update();
        }
        WatchFrames();
        WatchBoot();  // as WatchFrames, outside the lock: a thread dump suspends the other threads one by one
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

// a park waiting for a moment its state switch is safe (game::ParkWaits): since when ({}: not waiting)
std::chrono::steady_clock::time_point g_park_waits_since;

void FrameStart(uint64_t) {
    if (!g_park.load()) return;
    // the game says when the switch must wait (the main menu on its way to its next screen, a fight loading): 10 s
    // at most, then as before
    if (const char* why = game::ParkWaits()) {
        const auto now = std::chrono::steady_clock::now();
        if (g_park_waits_since == std::chrono::steady_clock::time_point{}) {
            g_park_waits_since = now;
            LOGR("link: the park waits: %s", why);
        }
        if (now - g_park_waits_since < std::chrono::seconds(10)) return;
        LOGR("link: the park waited 10 s (%s): now", why);
    } else if (g_park_waits_since != std::chrono::steady_clock::time_point{}) {
        LOGR("link: the park's wait is over");
    }
    g_park_waits_since = {};
    if (!g_park.exchange(false)) return;
    X86Context* ctx = MainContext();
    if (!ctx) return;
    LOGR("link: back to the main menu");
    game::Park(*ctx);
}

const bool g_registered = [] {
    const char* net = std::getenv("MK3D_NET");
    const char* cmd = std::getenv("MK3D_CMD");
    const char* status = std::getenv("MK3D_STATUS");
    if (!net || std::strcmp(net, "1") || !cmd || !status) return false;
    g_cmd = Widen(cmd);
    g_status = Widen(status);
    g_on = true;
    game::WaitForRequest();
    OnFrameStart(&FrameStart);
    std::thread(Loop).detach();
    return true;
}();

}  // namespace

bool Active() { return g_on; }

bool InSearchPractice() { return g_search_practice.load(); }

bool HandoverWaiting() {
    std::lock_guard<std::mutex> lock(g_lock);
    return g_handover_wait;
}

bool PlayerFree() {
    if (!g_on || !online::Enabled() || !g_reached_hold) return false;
    std::lock_guard<std::mutex> lock(g_lock);
    const bool match = g_in_match && !g_search_practice;
    return !match && !g_select_hold && !g_park_after_end && !g_have_pending && !g_handover_wait && !g_park.load() &&
           !g_curtain &&
           !g_curtain_in && !game::AutopilotActive() && !rematch::Up();
}

void LeaveSearchPractice() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_search_practice) return;
    LOGR("link: the player left practice from the LAUNCHER OPTIONS menu: the online menu");
    g_search_practice = false;
    online::SetPractice(false);
    online::LeftPractice(false);
    Park();
}

void WantOnlineMenu(bool on) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (on && (!g_on || (!g_in_match && game::AtHoldPoint() && !g_park.load()))) {
        g_open_menu = false;
        online::Enter();
        return;
    }
    if (on && !g_open_menu.load()) LOGR("link: a lobby invite accepted away from the main menu: the online menu there");
    g_open_menu = on;
}

bool OnlineMenuWanted() { return g_open_menu.load(); }

void LeaveForLobby() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_in_match && !g_search_practice) return;
    g_open_menu = true;
    if (g_search_practice) {  // practice kept after its search ended: left as LAUNCHER OPTIONS leaves it
        LOGR("link: a lobby invite accepted in practice (a search's): the main menu, its online menu there");
        g_search_practice = false;
        online::SetPractice(false);
        online::LeftPractice(false);
        Park();
        return;
    }
    LOGR("link: a lobby invite accepted in a fight: the main menu once the fight can be left, its online menu there");
    g_leave_since = std::chrono::steady_clock::now();
    g_leave_fight_since = {};
    g_leave_for_lobby = true;
}

bool LeavingForLobby() { return g_leave_for_lobby.load(); }

bool BeginSearchPractice() {
    std::lock_guard<std::mutex> lock(g_lock);
    if (!g_on || !online::Enabled() || g_in_match || g_select_hold || g_have_pending || g_park.load() ||
        !game::AtHoldPoint() || !game::ModeKnown("practice"))
        return false;
    Command c;
    c.verb = "start";
    c.keys["mode"] = "practice";
    c.keys["handover"] = "1";
    c.keys["match"] = "practice";
    Start(c);
    if (!g_in_match) return false;
    g_search_practice = true;
    g_practice_off_menu = false;
    g_practice_left_fight = false;
    g_handover_wait = false;
    g_setups_seen = game::MatchesStarted();
    g_fight_up_at = {};
    g_practice_since = std::chrono::steady_clock::now();
    online::SetPractice(true);
    WriteStatus("ready at=practice");
    return true;
}

void InstallSelectHold(const SelectHold& hold) { g_select = hold; }

bool Booting() { return g_on && !g_reached_hold && !online::Enabled(); }

bool SuppressPhysicalPads() {
    if (!g_on) return false;
    // a game with its own online menu: the game is the player's whenever no match is being set up, played or left
    // (the online menu keeps its own controls from the game, online.h Pad)
    if (online::Enabled() && g_reached_hold && !g_in_match && !g_select_hold && !g_park_after_end && !g_park.load() &&
        !g_have_pending && !game::AutopilotActive() && !rematch::Up())
        return false;
    // the game's own practice while a search runs: the player's from its select screen on
    if (g_search_practice && !game::AutopilotActive()) return false;
    // the player's controller reaches the game only while the match runs, its end included: online the result goes
    // out at the round that decides it, and the finisher, a fatality and the winner's pose still play in sync after
    // (and on the select screen, for their own side's cursor when they pick there: the game's pads route it,
    // autopilot LocalPickPort); a spectator's never
    if (g_in_match && g_start.watch) return true;
    return !(g_in_match && g_fighting && (!g_reported || InSync())) || game::AutopilotActive();
}

namespace {

// The display as the launcher's Settings have it: from the environment at start, from its display file while the game
// runs. A field the launcher did not give stays empty.
struct Display {
    std::optional<app::DisplayMode> mode;
    std::optional<std::pair<uint32_t, uint32_t>> size;  // 0x0: the monitor's own
    std::optional<bool> vsync, adaptive_sync, stretch_4x3, frame_data;
    std::optional<uint32_t> brightness;  // percent, 100 as the game draws it
    std::optional<int> volume[volume::kLevels];  // the sound levels (volume.h), percent
    bool Any() const { return mode || size || vsync || adaptive_sync || stretch_4x3 || frame_data || brightness; }
};

// one setting by its display file key (the launcher's names, as in its settings file)
void Take(Display& d, const std::string& key, const std::string& v) {
    if (key == "mode") {
        if (v == "windowed") d.mode = app::DisplayMode::Windowed;
        else if (v == "borderless") d.mode = app::DisplayMode::Borderless;
        else if (v == "fullscreen") d.mode = app::DisplayMode::Fullscreen;
        else LOGR("display: %s is no display mode", v.c_str());
    } else if (key == "resolution") {
        char* end = nullptr;
        const unsigned long w = std::strtoul(v.c_str(), &end, 10);
        const unsigned long h = (*end == 'x' || *end == 'X') ? std::strtoul(end + 1, &end, 10) : 0;
        if (v == "desktop") d.size = std::pair<uint32_t, uint32_t>(0, 0);
        else if (!*end && w >= 320 && h >= 240 && w <= 16384 && h <= 16384) d.size = std::pair(uint32_t(w), uint32_t(h));
        else LOGR("display: %s is no resolution", v.c_str());
    } else if (key == "vsync") {
        d.vsync = std::atoi(v.c_str()) != 0;
    } else if (key == "adaptive_sync") {
        d.adaptive_sync = std::atoi(v.c_str()) != 0;
    } else if (key == "stretch_4x3") {  // the picture fills the screen or keeps its shape, in all three games
        d.stretch_4x3 = std::atoi(v.c_str()) != 0;
    } else if (key == "brightness") {
        d.brightness = uint32_t(std::clamp(std::atoi(v.c_str()), 50, 200));
    } else if (key == "frame_data") {
        d.frame_data = std::atoi(v.c_str()) != 0;
    } else if (key.rfind("volume_", 0) == 0) {
        for (int i = 0; i < volume::kLevels; i++)
            if (key.compare(7, std::string::npos, volume::Name(volume::Level(i))) == 0) d.volume[i] = std::atoi(v.c_str());
    }
}

// key=value lines; the launcher writes the file whole and moves it over the last one, so it is never half written (and
// it is read sharing everything, so that move never fails because of this read: docs/PROTOCOL.md 3.2)
Display ReadDisplayFile(const std::wstring& path) {
    Display d;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return d;
    char buf[1024];
    DWORD n = 0;
    const bool read = ReadFile(f, buf, sizeof buf - 1, &n, nullptr);
    CloseHandle(f);
    if (!read) return d;
    std::istringstream text(std::string(buf, n));
    for (std::string line; std::getline(text, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        const size_t eq = line.find('=');
        if (eq != std::string::npos) Take(d, line.substr(0, eq), line.substr(eq + 1));
    }
    return d;
}

// A window's size: as asked when it fits on its monitor's work area with its frame, else the largest of the same shape
// that does (the monitor's own size, 0x0, never fits: a window as large as fits on it then)
std::pair<uint32_t, uint32_t> FitWindow(uint32_t w, uint32_t h) {
    if (!w || !h) {
        const app::Mode desk = app::Desktop();
        w = desk.width;
        h = desk.height;
    }
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(MonitorFromWindow(static_cast<HWND>(app::Window()), MONITOR_DEFAULTTOPRIMARY), &mi))
        return {w, h};
    RECT frame{0, 0, 0, 0};
    AdjustWindowRect(&frame, WS_OVERLAPPEDWINDOW, FALSE);  // as the window gets it (runtime app/main.cpp ApplyNow)
    const long room_w = (mi.rcWork.right - mi.rcWork.left) - (frame.right - frame.left);
    const long room_h = (mi.rcWork.bottom - mi.rcWork.top) - (frame.bottom - frame.top);
    if (room_w < 320 || room_h < 240 || (long(w) <= room_w && long(h) <= room_h)) return {w, h};
    const double scale = std::min(double(room_w) / w, double(room_h) / h);
    return {std::max(320u, uint32_t(w * scale)), std::max(240u, uint32_t(h * scale))};
}

const char* ModeName(app::DisplayMode m) {
    return m == app::DisplayMode::Windowed ? "windowed" : m == app::DisplayMode::Fullscreen ? "fullscreen" : "borderless";
}

// The window's mode and size into the settings; the window applies them itself (at start, or app::ApplyDisplay)
void SetWindow(app::DisplayMode mode, std::pair<uint32_t, uint32_t> size) {
    app::Settings& s = app::Get();
    if (mode == app::DisplayMode::Windowed) size = FitWindow(size.first, size.second);
    s.display_mode = mode;
    s.width = size.first;
    s.height = size.second;
}

// The launcher's Settings while the game runs (MK3D_DISPLAY_FILE, written again at each change): vsync, brightness,
// the picture's stretch and frame data change at once; the window's mode and size the next time the game is in front
// (app::ApplyDisplayWhenActive), so a change made in the launcher never pulls the game over it, nor switches the
// display's mode behind it. `last`: what the game took at start.
void WatchDisplayFile(std::wstring path, Display last) {
    std::thread([path = std::move(path), last]() mutable {
        FILETIME seen{};
        for (;;) {
            WIN32_FILE_ATTRIBUTE_DATA a{};
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a) &&
                CompareFileTime(&a.ftLastWriteTime, &seen) != 0) {
                seen = a.ftLastWriteTime;
                const Display d = ReadDisplayFile(path);
                app::Settings& s = app::Get();
                if (d.vsync && d.vsync != last.vsync) {
                    s.vsync = *d.vsync;
                    LOGR("display: vsync %s, from the launcher", s.vsync ? "on" : "off");
                }
                if (d.adaptive_sync && d.adaptive_sync != last.adaptive_sync) {
                    s.adaptive_sync = *d.adaptive_sync;
                    LOGR("display: G-SYNC or FreeSync %s, from the launcher", s.adaptive_sync ? "on" : "off");
                }
                if (d.brightness && d.brightness != last.brightness) s.brightness = *d.brightness;
                if (d.stretch_4x3 && d.stretch_4x3 != last.stretch_4x3) s.stretch_4x3 = *d.stretch_4x3;
                if (d.frame_data && d.frame_data != last.frame_data) framedata::SetShown(*d.frame_data);
                for (int i = 0; i < volume::kLevels; i++)
                    if (d.volume[i] && d.volume[i] != last.volume[i]) volume::Set(volume::Level(i), *d.volume[i]);
                if ((d.mode && d.mode != last.mode) || (d.size && d.size != last.size)) {
                    SetWindow(d.mode.value_or(last.mode.value_or(s.display_mode)),
                              d.size.value_or(last.size.value_or(std::pair(s.width, s.height))));
                    LOGR("display: %s %ux%u, from the launcher", ModeName(s.display_mode), s.width, s.height);
                    app::ApplyDisplayWhenActive();
                }
                if (d.vsync) last.vsync = d.vsync;
                if (d.adaptive_sync) last.adaptive_sync = d.adaptive_sync;
                if (d.brightness) last.brightness = d.brightness;
                if (d.stretch_4x3) last.stretch_4x3 = d.stretch_4x3;
                if (d.frame_data) last.frame_data = d.frame_data;
                for (int i = 0; i < volume::kLevels; i++)
                    if (d.volume[i]) last.volume[i] = d.volume[i];
                if (d.mode) last.mode = d.mode;
                if (d.size) last.size = d.size;
            }
            Sleep(500);
        }
    }).detach();
}

}  // namespace

void ApplyLauncherDisplay() {
    // a game the launcher started logs into its session folder (MK3D_LOG), beside the session's other files, not into
    // the logs folder that two games of one PC would write into at once; a relaunch into another image carries on
    if (const char* log = std::getenv("MK3D_LOG"); log && *log) {
        const std::filesystem::path p(log);
        logx::Init(p.parent_path().string(), p.stem().string(), std::wcsstr(GetCommandLineW(), L"--relaunched") != nullptr);
    }
    border::Init();  // the game's picture for the bars beside the frame (border.h)
    Display d;
    // the sound levels (MK3D_VOLUME_MASTER, _MUSIC...), whether or not the launcher gave the display's
    for (int i = 0; i < volume::kLevels; i++) {
        std::string var = std::string("MK3D_VOLUME_") + volume::Name(volume::Level(i));
        for (char& ch : var) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        if (const char* v = std::getenv(var.c_str())) {
            d.volume[i] = std::atoi(v);
            volume::Set(volume::Level(i), *d.volume[i]);
        }
    }
    for (const auto& [key, var] : {std::pair("mode", "MK3D_DISPLAY"), std::pair("resolution", "MK3D_RESOLUTION"),
                                   std::pair("vsync", "MK3D_VSYNC"), std::pair("adaptive_sync", "MK3D_ADAPTIVE_SYNC"),
                                   std::pair("stretch_4x3", "MK3D_STRETCH_4X3"), std::pair("brightness", "MK3D_BRIGHTNESS")})
        if (const char* v = std::getenv(var)) Take(d, key, v);
    // Online the two games of a match must lay out alike. Deception and Armageddon lay out 16:9 or 4:3 by each PC's
    // screen, and the fight camera's framing follows the layout, so in a 4:3 player's game and a wide one's the camera
    // stood apart and the fighters took forward and back differently: the match went out of sync. A game for online
    // play lays out 16:9 whatever the screen (a 4:3 one shows it between bars above and below); Deadly Alliance has
    // no 16:9 layout and stays as it is.
    const char* net = std::getenv("MK3D_NET");
    const bool online_wide = net && !std::strcmp(net, "1") && app::kGame.widescreen;
    if (online_wide) app::Get().widescreen_always = true;
    if (!d.Any()) return;  // started by hand: the settings file alone
    app::Settings& s = app::Get();
    SetWindow(d.mode.value_or(s.display_mode), d.size.value_or(std::pair(s.width, s.height)));
    if (d.vsync) s.vsync = *d.vsync;
    if (d.adaptive_sync) s.adaptive_sync = *d.adaptive_sync;
    if (d.stretch_4x3) s.stretch_4x3 = *d.stretch_4x3;
    if (d.brightness) s.brightness = *d.brightness;
    if (online_wide)
        LOGR("display: online, so 16:9 on every screen (both games of a match lay out alike)%s",
             app::WidescreenOutput() ? "" : ", kept at its own shape at this narrower size");
    if (const char* v = std::getenv("MK3D_FRAMEDATA")) d.frame_data = std::atoi(v) != 0;  // framedata.cpp took it
    if (const wchar_t* file = _wgetenv(L"MK3D_DISPLAY_FILE"); file && *file) WatchDisplayFile(file, d);
}

}  // namespace mk3d::link
