// The game's own online menu (online.h).
#include "mk3d/online.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>

#include <filesystem>
#include <fstream>

#include "app/app.h"
#include "core/input.h"
#include "gpu/backend.h"
#include "gpu/state.h"
#include "gpu/texture.h"
#include "xdk/d3d8.h"
#include "core/log.h"
#include "mk3d/game.h"
#include "mk3d/link.h"
#include "mk3d/linkgame.h"
#include "mk3d/menu.h"
#include "mk3d/ranks.h"
#include "mk3d/record.h"
#include "mk3d/rematch.h"
#include "mk3d/spear.h"
#include "mk3d/uilink.h"

namespace mk3d::online {
namespace {

using Clock = std::chrono::steady_clock;
using uilink::Json;

constexpr uint32_t kGold = 0xFFF4CC6A, kLit = 0xFFFFF4D8, kPlain = 0xFFB4AEA2, kDim = 0xFF6A6660, kSoft = 0xFFD2CABA;
constexpr uint32_t kRed = 0xFFE86A5A, kDimLit = 0xFF96908A;
// the option under the cursor: yellow (2026-12-04, the owner's; white, kLit, before), pure enough to stand apart from
// the gold titles (Deadly Alliance's letters darken every colour)
constexpr uint32_t kCursor = 0xFFFFE600;
// the frame: the rows' column, their values', the right edge, the lines
constexpr float kLeft = 100, kValue = 330, kRight = 592, kTitleY = 62, kRowsY = 112, kStep = 27;
// lists end here on the right: the games show a fighter beside the menu, under the player's card
constexpr float kEdge = 468;
constexpr float kNoteY = 388, kInfoY = 418, kHintY = 446;

std::mutex g_lock;  // what the render path and the main thread share: the view, the sounds
GameUi g_ui{};
bool g_has_ui = false;
std::atomic<bool> g_open{false};
std::atomic<bool> g_match{false};  // a match's game has the screen: the menu waits behind it
std::atomic<bool> g_practice{false};  // the game's own practice while a search runs: a line of the search over it
std::atomic<bool> g_capture{false};   // ... and a match found there: its ACCEPT and DECLINE have the controllers
std::atomic<bool> g_in_lobby{false};       // the launcher's state has a lobby
std::atomic<bool> g_left_practice{false};
// The LAUNCHER OPTIONS menu: BACK (the controller's, its keyboard key) where the player's game is not in a match opens
// it, over practice, the online menu or the game's own menus: CANCEL SEARCH, ONLINE MENU, CHANGE GAME, CLOSE GAME,
// RESUME. While it is up the game gets no controls; a match found closes it.
std::atomic<bool> g_opts{false};
std::atomic<bool> g_opts_wanted{false};  // BACK went down (the pad hook): open it on the render path
std::atomic<int> g_back_held{0};         // the ports whose BACK is down (a press is one going down)
Clock::time_point g_quit_at;             // CHANGE GAME / CLOSE GAME: the game ends once its ask is taken, or then  // the player left that practice by hand (the link's word, any thread)
std::vector<Text> g_view;          // what the menu shows now (render path writes, main thread shows)
bool g_view_new = false;
std::vector<int> g_sounds;         // to play on the main thread
bool g_shown = false;              // main thread: the game's text is up

// The opponent's rank badge under OPPONENT FOUND and OPPONENT (2026-12-04): its key (the launcher's queue
// opponent_badge: ranks/<key>.png), where it goes in the menu's 640 x 480 lines (its top; its left edge, or its middle
// with `align` 1) and its height in lines. The render path writes it with the view (g_lock), the main thread works out
// where that is in the game's frame (FrameStart), and it goes into the frame with the veil, before the menu's first
// text (TextDrawBegins, OnDraw).
struct Badge {
    std::string rank;
    float x = 0, y = 0, h = 0;
    int align = 0;
    bool operator==(const Badge&) const = default;
};
constexpr float kBadgeH = 60, kBadgeMaxW = 200;  // lines; frame units (the MK ranks' pictures are 3 times as wide)
Badge g_badge;                                  // with g_lock: the view's
struct BadgeDraw {
    uint32_t picture = 0;  // the renderer's (ranks.h Badge), 0: none
    float rect[4] = {};    // x0 y0 x1 y1 in the frame's units across and its 480 lines down
    float frame_width = 640;
};
BadgeDraw g_badge_draw;                    // with g_lock: this frame's
std::atomic<bool> g_badge_armed{false};    // wanted this frame and not in it yet
std::atomic<bool> g_badge_next{false};     // before the game's next draw
std::atomic<bool> g_panel{false};          // OPPONENT over the game's practice (accepted, connecting): dimmed behind it

// the dark picture under a match found over a fight (TextDrawBegins, OnDraw): 4 x 4 pixels of near black, two
// thirds opaque
constexpr uint32_t kVeilPicture = 0x3F0;  // the renderer's picture id (the rank badges' start at 0x100)
const unsigned char kVeilPng[] = {
    0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A, 0x00, 0x00, 0x00, 0x0D, 0x49, 0x48, 0x44, 0x52, 0x00, 0x00,
    0x00, 0x04, 0x00, 0x00, 0x00, 0x04, 0x08, 0x06, 0x00, 0x00, 0x00, 0xA9, 0xF1, 0x9E, 0x7E, 0x00, 0x00, 0x00,
    0x12, 0x49, 0x44, 0x41, 0x54, 0x78, 0xDA, 0x63, 0x60, 0x63, 0xE3, 0x58, 0x8A, 0x8C, 0x19, 0x48, 0x17, 0x00,
    0x00, 0x7A, 0x7B, 0x0B, 0x91, 0x53, 0xC7, 0xD5, 0xA6, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4E, 0x44, 0xAE,
    0x42, 0x60, 0x82};
DrawSpy g_spy = nullptr;
std::atomic<bool> g_veil_armed{false};  // wanted this frame and not in it yet
std::atomic<bool> g_veil_next{false};   // before the game's next draw

// ---- render path only: the menu's state ----

enum class Screen { Top, Search, Lobbies, Create, Room, Settings, Code };
Screen g_screen = Screen::Top;
Clock::time_point g_screen_since;  // when this screen came up
Clock::time_point g_left_at;       // when the player last left a search or a lobby: the launcher's state lags a moment
std::map<Screen, int> g_cursor;
int g_scroll = 0;                  // a list's first row shown
std::string g_mode;                // the mode to search and to list ("" until the launcher said)
std::map<std::string, std::pair<std::string, Clock::time_point>> g_chosen;  // a setting just changed here, until it echoes
std::map<std::string, std::string> g_create;                                // the lobby being made: its options
bool g_stay_panel = false;         // the player left that practice: the searching panel until the search is over
int64_t g_message_id = 0;
std::string g_message;
bool g_message_error = false;
Clock::time_point g_message_until;
// the code or password being entered
std::string g_code;
size_t g_code_at = 0;
std::string g_code_for;  // the locked lobby's code (a password is being entered), empty: a lobby's code

struct Row {
    std::string id, label, value;
    bool enabled = true;
    std::vector<std::string> values;  // a setting's: LEFT and RIGHT go through them
};

void Play(int which) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_sounds.push_back(which);
}

void Go(Screen s) {
    if (g_screen == s) return;
    g_screen = s;
    g_screen_since = Clock::now();
    g_scroll = 0;
    if (s == Screen::Lobbies || s == Screen::Search || s == Screen::Create || s == Screen::Code) g_cursor[s] = 0;
}

double Since(Clock::time_point t) { return std::chrono::duration<double>(Clock::now() - t).count(); }

std::string Upper(std::string s) {
    for (char& c : s) c = (c >= 'a' && c <= 'z') ? char(c - 32) : c;
    return s;
}

// the game's fonts have the plain letters only
std::string Plain(const std::string& s, size_t max = 60) {
    std::string out;
    for (unsigned char c : s) {
        if (out.size() >= max) break;
        out += (c >= 0x20 && c < 0x7F) ? char(c) : '?';
    }
    return out;
}

void Close() {
    g_open = false;
    Play(kSoundBack);
    LOGR("online: the menu closed");
}

// UP and DOWN over the rows that can be chosen. A row that cannot be chosen any more keeps the cursor (greyed: a
// lobby's READY while its match ends), and nothing but UP, DOWN and B is taken there: the cursor never slips onto
// the next row by itself, which may be LEAVE
void Move(int& cursor, const std::vector<Row>& rows, uint32_t& pressed) {
    const int n = int(rows.size());
    if (!n) return;
    cursor = std::clamp(cursor, 0, n - 1);
    auto step = [&](int by) {
        for (int i = 0, at = cursor; i < n; i++) {
            at = (at + by + n) % n;
            if (rows[size_t(at)].enabled) {
                if (at != cursor) Play(kSoundMove);
                cursor = at;
                return;
            }
        }
    };
    if (pressed & menu::kUp) step(-1);
    if (pressed & menu::kDown) step(1);
    if (!rows[size_t(cursor)].enabled) pressed &= ~(menu::kConfirm | menu::kLeft | menu::kRight);
}

// a column of rows, the one under the cursor lit, a row's value beside it; `shown` rows from `first`. With
// `values_right` the values end at the right edge instead of starting in their column: the pages of settings, whose
// long names ("PRACTICE WHILE SEARCHING", "AUTO DELAY FOR PING") ran over a value that began at kValue (2.0.1).
void Rows(std::vector<Text>& out, const std::vector<Row>& rows, int cursor, float y = kRowsY, int first = 0,
          int shown = 99, bool values_right = false) {
    for (int i = first; i < int(rows.size()) && i < first + shown; i++) {
        const Row& r = rows[size_t(i)];
        const bool on = i == cursor;
        const float ry = y + kStep * float(i - first);
        out.push_back({r.label, kLeft, ry, 0, !r.enabled ? (on ? kDimLit : kDim) : on ? kCursor : kPlain, 0});
        if (!r.value.empty())
            out.push_back({on && r.values.size() > 1 ? "< " + r.value + " >" : r.value, values_right ? kRight : kValue,
                           ry, values_right ? 2 : 0, !r.enabled ? kDim : on ? kGold : kSoft, 0});
    }
}

// a setting's rows from the launcher's list: [{key, name, value, values: [..]}]; a value changed here a moment ago
// stands until the launcher's list says the same
std::vector<Row> Options(const Json& list, std::map<std::string, std::string>* local = nullptr) {
    std::vector<Row> rows;
    for (const Json& o : list.a) {
        Row r;
        r.id = o["key"].Str();
        r.label = Upper(Plain(o["name"].Str(), 28));
        r.value = o["value"].Str();
        for (const Json& v : o["values"].a) r.values.push_back(v.Str());
        r.enabled = o["enabled"].kind != Json::kBool || o["enabled"].Bool();
        if (local) {
            auto it = local->find(r.id);
            if (it == local->end()) (*local)[r.id] = r.value;
            else r.value = it->second;
        } else if (auto it = g_chosen.find(r.id); it != g_chosen.end()) {
            if (it->second.first == r.value || Clock::now() > it->second.second) g_chosen.erase(it);
            else r.value = it->second.first;
        }
        r.value = Upper(Plain(r.value, 24));
        rows.push_back(std::move(r));
    }
    return rows;
}

// LEFT, RIGHT or A on a setting's row: its next value ("" when the row has none to change to)
std::string Turn(const Row& r, uint32_t pressed) {
    if (r.values.size() < 2 || !(pressed & (menu::kLeft | menu::kRight | menu::kConfirm))) return {};
    size_t at = 0;
    for (size_t i = 0; i < r.values.size(); i++)
        if (Upper(Plain(r.values[i], 24)) == r.value) at = i;
    at = (pressed & menu::kLeft) ? (at + r.values.size() - 1) % r.values.size() : (at + 1) % r.values.size();
    Play(kSoundMove);
    return r.values[at];
}

void Hint(std::vector<Text>& out, const char* text) { out.push_back({text, 320, kHintY, 1, kSoft, 1}); }

// why nothing online can be chosen ("" when it can): the launcher, the account
std::string Why(const uilink::Reading& r) {
    if (!uilink::On()) return "START THE GAME FROM THE LAUNCHER TO PLAY ONLINE";
    if (!r.seen || !r.fresh) return "WAITING FOR THE LAUNCHER";
    const Json& acc = (*r.ui)["account"];
    const std::string state = acc["state"].Str();
    if (state == "signed_in") return {};
    if (state == "connecting") return "CONNECTING";
    const std::string error = Upper(Plain(acc["error"].Str(), 56));
    if (state == "offline") return error.empty() ? "THE SERVER DOES NOT ANSWER" : error;
    return error.empty() ? "SIGN IN IN THE LAUNCHER TO PLAY ONLINE" : error;
}

// a launcher setting's value, upper case ("" when the launcher has no such row)
std::string Setting(const Json& ui, const char* key) {
    for (const Json& o : ui["settings"].a)
        if (o["key"].Str() == key) return Upper(o["value"].Str());
    return {};
}

// the setting "practice while searching" (the launcher's row `practice_wait`)
bool PracticeWait(const Json& ui) { return Setting(ui, "practice_wait") == "ON"; }

// the game's own drawing has the menu (a badge can go in with it), not the shared menus' lettering
bool GameDraws() { return g_has_ui && (!g_ui.ready || g_ui.ready()); }

// The opponent as OPPONENT FOUND and OPPONENT show them, from `y` down at x (align 0: left edges, 1: centred): their
// name (a ranked one's only once both accepted: the launcher has none until then), then their rank's badge (its name
// where no picture of it can be drawn). Returns the line under them.
float Opponent(std::vector<Text>& out, Badge& badge, const Json& q, float x, float y, int align) {
    const std::string name = Upper(Plain(q["opponent"].Str(), 20));
    if (!name.empty()) {
        out.push_back({name, x, y, align, kLit, 0});
        y += kStep;
    }
    const std::string key = q["opponent_badge"].Str(), rank = Upper(Plain(q["opponent_rank"].Str(), 24));
    uint32_t picture = 0;
    float aspect = 0;
    if (!key.empty() && GameDraws() && ranks::Badge(key, picture, aspect)) {
        badge = {key, x, y + 4, kBadgeH, align};
        y += kBadgeH + 14;
    } else if (!rank.empty()) {
        out.push_back({rank, x, y, align, kGold, 0});
        y += kStep;
    }
    return y;
}

// After ACCEPT, until the match starts
std::string AfterAccept(const std::string& state) {
    return state == "accepted" ? "WAITING FOR THEM TO ACCEPT" : state == "connecting" ? "CONNECTING" : "STARTING";
}

std::string ModeName(const Json& ui, const std::string& id) {
    for (const Json& m : ui["modes"].a)
        if (m["id"].Str() == id) return Upper(Plain(m["name"].Str(), 24));
    return Upper(id);
}

// the player's card, top right: the name, the rank and Elo, then the two records apart, Ranked's (a ranked mode's
// only; it counts sets) and Kasual's, all above the rows (the second record's line reaches over their column); and
// the server's counts above the hints. Without the records (a search's screens): the title's row is the title's
// alone, as OPPONENT FOUND needs it
void Card(std::vector<Text>& out, const Json& ui, bool usable, bool records = true) {
    const Json& acc = ui["account"];
    if (usable) {
        out.push_back({Upper(Plain(acc["name"].Str(), 20)), kRight, 20, 2, kLit, 0});
        float y = 42;
        const std::string rank = Upper(Plain(acc["rank"].Str(), 24));
        if (!rank.empty() || acc["elo"].Int()) {
            out.push_back({rank + (rank.empty() ? "" : "  ") + std::to_string(acc["elo"].Int()), kRight, y, 2, kGold, 0});
            y += 22;
        }
        char line[64];
        if (records && acc["ranked"].Bool()) {
            std::snprintf(line, sizeof line, "RANKED   WINS %d   LOSSES %d", int(acc["ranked_wins"].Int()),
                          int(acc["ranked_losses"].Int()));
            out.push_back({line, kRight, y, 2, kSoft, 1});
            y += 20;
        }
        if (records) {
            std::snprintf(line, sizeof line, "KASUAL   WINS %d   LOSSES %d", int(acc["casual_wins"].Int()),
                          int(acc["casual_losses"].Int()));
            out.push_back({line, kRight, y, 2, kSoft, 1});
        }
        std::snprintf(line, sizeof line, "PLAYERS ONLINE %d   IN MATCHES %d", int(ui["server"]["online"].Int()),
                      int(ui["server"]["in_matches"].Int()));
        out.push_back({line, 320, kInfoY, 1, kSoft, 1});
    }
}

void Note(std::vector<Text>& out, const std::string& text, uint32_t colour = kGold) {
    if (!text.empty()) out.push_back({Plain(text, 64), 320, kNoteY, 1, colour, 1});
}

std::string Time(int secs) {
    char t[16];
    std::snprintf(t, sizeof t, "%d:%02d", secs / 60, secs % 60);
    return t;
}

// ---- the screens: each takes the frame's presses and adds what it shows ----

void Top(uint32_t pressed, std::vector<Text>& out, const Json& ui, bool usable, const std::string& why) {
    bool ranked_mode = true;
    for (const Json& m : ui["modes"].a)
        if (m["id"].Str() == g_mode) ranked_mode = m["ranked"].Bool();
    std::vector<Row> rows = {{"ranked", "RANKED MATCH", "", usable && ranked_mode},
                             {"casual", "KASUAL MATCH", "", usable},
                             {"lobbies", "LOBBIES", "", usable},
                             {"practice", "ONLINE PRACTICE", "", usable}};
    if (ui["modes"].a.size() > 1) {
        Row mode{"mode", "MODE", ModeName(ui, g_mode), usable};
        for (const Json& m : ui["modes"].a) mode.values.push_back(m["id"].Str());
        rows.push_back(std::move(mode));
    }
    rows.push_back({"settings", "ONLINE SETTINGS", "", usable});
    rows.push_back({"back", "BACK"});
    int& cursor = g_cursor[Screen::Top];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if (pressed & menu::kBack) return Close();
    if (at.id == "mode" && (pressed & (menu::kLeft | menu::kRight | menu::kConfirm))) {
        size_t i = 0;
        for (size_t k = 0; k < at.values.size(); k++)
            if (at.values[k] == g_mode) i = k;
        i = (pressed & menu::kLeft) ? (i + at.values.size() - 1) % at.values.size() : (i + 1) % at.values.size();
        g_mode = at.values[i];
        uilink::Ask("mode", {{"value", g_mode}});
        Play(kSoundMove);
    } else if (pressed & menu::kConfirm) {
        if (at.id == "back") return Close();
        Play(kSoundConfirm);
        if (at.id == "ranked" || at.id == "casual") {
            uilink::Ask("queue", {{"kind", at.id}, {"mode", g_mode}});
            g_stay_panel = false;
            Go(Screen::Search);
        } else if (at.id == "lobbies") {
            uilink::Ask("lobbies");
            Go(Screen::Lobbies);
        } else if (at.id == "practice") {
            g_create.clear();
            g_create["mode"] = "practice";
            Go(Screen::Create);
        } else if (at.id == "settings") {
            Go(Screen::Settings);
        }
    }
    out.push_back({"ONLINE", kLeft, kTitleY, 0, kGold, 2});
    Rows(out, rows, cursor);
    Card(out, ui, usable);
    if (!why.empty()) Note(out, why, kRed);
    else Note(out, Upper(ui["server"]["notice"].Str()));
    Hint(out, rows[size_t(cursor)].id == "mode" ? "LEFT RIGHT  CHANGE      B  BACK" : "A  SELECT      B  BACK");
}

// The search, and an opponent found (2026-12-04, the owner's): OPPONENT FOUND with their rank's badge, the ping, ACCEPT
// and DECLINE (a Kasual opponent's name too; a ranked one's stays hidden), then, once accepted, OPPONENT with their
// name (a ranked one's once both accepted) and badge
void Search(uint32_t pressed, std::vector<Text>& out, Badge& badge, const Json& ui) {
    const Json& q = ui["queue"];
    const std::string state = q["state"].Str();
    const bool ranked = q["kind"].Str() == "ranked";
    const std::string what = std::string(ranked ? "RANKED" : "KASUAL") + "  " + ModeName(ui, q["mode"].Str().empty() ? g_mode : q["mode"].Str());
    const bool found = state == "found", after = state == "accepted" || state == "connecting" || state == "starting";
    std::vector<Row> rows;
    std::string title = "SEARCHING";
    if (found) {
        title = "OPPONENT FOUND";
        rows = {{"accept", "ACCEPT"}, {"decline", "DECLINE"}};
    } else if (after) {
        title = "OPPONENT";
        if (state == "accepted") rows = {{"decline", "CANCEL"}};
    } else {
        rows = {{"cancel", "CANCEL"}};
    }
    // the search runs (the launcher has said so for a moment): the game's own practice meanwhile, when the setting
    // says so, unless the player came back from it by hand. Again after a match found was declined or ran out, and
    // after a series, when the launcher searches on.
    static Clock::time_point searching_since, tried;
    if (state != "searching") searching_since = Clock::now();
    if (state == "searching" && PracticeWait(ui) && !g_stay_panel && Since(searching_since) > 0.8 &&
        Since(g_screen_since) > 0.8 && Since(tried) > 1.0) {
        tried = Clock::now();
        if (link::BeginSearchPractice()) return;
    }
    const std::string text = Upper(Plain(q["text"].Str(), 60));
    int& cursor = g_cursor[Screen::Search];
    Move(cursor, rows, pressed);
    std::string act;
    if ((pressed & menu::kConfirm) && !rows.empty()) act = rows[size_t(cursor)].id;
    if (pressed & menu::kBack) act = state == "found" || state == "accepted" ? "decline" : rows.empty() ? "" : "cancel";
    if (!act.empty()) {
        uilink::Ask(act);
        Play(act == "accept" ? kSoundConfirm : kSoundBack);
        if (act == "cancel") {
            g_left_at = Clock::now();
            Go(Screen::Top);
        }
    }
    out.push_back({title, kLeft, kTitleY, 0, kGold, 2});
    out.push_back({what, kLeft, kRowsY, 0, kSoft, 0});
    float y = kRowsY + kStep;
    std::vector<std::string> lines;
    if (found || after) {
        y = Opponent(out, badge, q, kLeft, y, 0);
        if (found && q["ping"].Int() > 0) lines.push_back("PING " + std::to_string(q["ping"].Int()) + " MS");
        lines.push_back(found ? "ACCEPT IN " + std::to_string(std::max<int64_t>(0, q["accept_left"].Int()))
                              : AfterAccept(state));
    } else {
        lines.push_back(Time(int(q["secs"].Int())));
    }
    for (const std::string& l : lines) {
        out.push_back({l, kLeft, y, 0, kLit, 0});
        y += kStep;
    }
    Rows(out, rows, cursor, y + kStep);
    Card(out, ui, true, false);
    Note(out, text);
    Hint(out, state == "found" ? "A  SELECT      B  DECLINE" : rows.empty() ? "" : "A  SELECT      B  CANCEL");
}

// a list's window follows the cursor
void Window(int cursor, int first_row, int shown, int total) {
    const int at = cursor - first_row;
    if (at < 0) {
        g_scroll = 0;
        return;
    }
    if (at < g_scroll) g_scroll = at;
    if (at >= g_scroll + shown) g_scroll = at - shown + 1;
    g_scroll = std::clamp(g_scroll, 0, std::max(0, total - shown));
}

void Lobbies(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    const std::vector<Json>& list = ui["lobbies"]["list"].a;
    std::vector<Row> rows = {{"create", "CREATE LOBBY"}, {"code", "JOIN BY CODE"}, {"refresh", "REFRESH"}};
    for (const Json& l : list) {
        Row r;
        r.id = "join";
        r.label = Upper(Plain(l["name"].Str(), 22));
        std::string v = Upper(Plain(l["text"].Str(), 30));
        if (v.empty()) {
            v = ModeName(ui, l["mode"].Str()) + "  " + std::to_string(l["players"].Int()) + "/" + std::to_string(l["max"].Int());
            if (l["koth"].Bool()) v += "  KING";
            if (l["locked"].Bool()) v += "  LOCKED";
        }
        r.value = v;
        rows.push_back(std::move(r));
    }
    int& cursor = g_cursor[Screen::Lobbies];
    Move(cursor, rows, pressed);
    constexpr int kShown = 6;
    Window(cursor, 3, kShown, int(list.size()));
    if (pressed & menu::kBack) {
        Play(kSoundBack);
        return Go(Screen::Top);
    }
    if (pressed & menu::kConfirm) {
        const Row& at = rows[size_t(cursor)];
        Play(kSoundConfirm);
        if (at.id == "create") {
            g_create.clear();
            return Go(Screen::Create);
        }
        if (at.id == "code") {
            g_code = "AAAAA";
            g_code_at = 0;
            g_code_for.clear();
            return Go(Screen::Code);
        }
        if (at.id == "refresh") {
            uilink::Ask("lobbies");
        } else {
            const Json& l = list[size_t(cursor - 3)];
            if (l["locked"].Bool()) {
                g_code = "0000";
                g_code_at = 0;
                g_code_for = l["code"].Str();
                return Go(Screen::Code);
            }
            uilink::Ask("lobby_join", {{"code", l["code"].Str()}});
        }
    }
    out.push_back({"LOBBIES", kLeft, kTitleY, 0, kGold, 2});
    const std::vector<Row> head(rows.begin(), rows.begin() + 3);
    Rows(out, head, cursor);
    const float y = kRowsY + kStep * 3.5f;
    if (list.empty()) out.push_back({"NO OPEN LOBBIES", kLeft, y, 0, kDim, 0});
    for (int i = g_scroll; i < int(list.size()) && i < g_scroll + kShown; i++) {
        const Row& r = rows[size_t(i + 3)];
        const bool on = cursor == i + 3;
        const float ry = y + kStep * float(i - g_scroll);
        out.push_back({r.label, kLeft, ry, 0, on ? kCursor : kPlain, 0});
        out.push_back({r.value, kEdge, ry, 2, on ? kGold : kSoft, 1});
    }
    Note(out, list.size() > size_t(kShown) ? std::to_string(cursor > 2 ? cursor - 2 : 1) + " OF " + std::to_string(list.size()) : "");
    Hint(out, "A  SELECT      B  BACK");
}

void Create(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    std::vector<Row> rows = Options(ui["lobby_options"], &g_create);
    rows.push_back({"create", "CREATE"});
    rows.push_back({"back", "BACK"});
    int& cursor = g_cursor[Screen::Create];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if ((pressed & menu::kBack) || ((pressed & menu::kConfirm) && at.id == "back")) {
        Play(kSoundBack);
        return Go(Screen::Top);
    }
    if (at.id == "create") {
        if (pressed & menu::kConfirm) {
            std::vector<std::pair<std::string, std::string>> keys(g_create.begin(), g_create.end());
            uilink::Ask("lobby_create", keys);
            Play(kSoundConfirm);
            g_left_at = {};
        }
    } else if (const std::string next = Turn(at, pressed); !next.empty()) {
        g_create[at.id] = next;
        rows[size_t(cursor)].value = Upper(Plain(next, 24));
    }
    out.push_back({"CREATE LOBBY", kLeft, kTitleY, 0, kGold, 2});
    Rows(out, rows, cursor, kRowsY, 0, 99, true);
    Hint(out, "LEFT RIGHT  CHANGE      A  SELECT      B  BACK");
}

void Room(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    const Json& lobby = ui["lobby"];
    // what the player can do here is the launcher's list: [{key, name, value?, values?, enabled?}]
    std::vector<Row> rows = Options(lobby["actions"]);
    if (rows.empty()) rows.push_back({"leave", "LEAVE LOBBY"});
    int& cursor = g_cursor[Screen::Room];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if (pressed & menu::kBack) {
        uilink::Ask("lobby_act", {{"what", "leave"}});
        Play(kSoundBack);
        g_left_at = Clock::now();
        uilink::Ask("lobbies");
        return Go(Screen::Lobbies);
    }
    if (at.values.size() > 1 && (pressed & (menu::kLeft | menu::kRight))) {
        g_chosen[at.id] = {Turn(at, pressed), Clock::now() + std::chrono::seconds(30)};
    } else if (pressed & menu::kConfirm) {
        Play(kSoundConfirm);
        std::vector<std::pair<std::string, std::string>> keys = {{"what", at.id}};
        if (!at.values.empty()) {
            std::string value = at.value;
            for (const std::string& v : at.values)
                if (Upper(Plain(v, 24)) == at.value) value = v;
            keys.push_back({"value", value});
        }
        uilink::Ask("lobby_act", keys);
        if (at.id == "leave") {
            g_left_at = Clock::now();
            uilink::Ask("lobbies");
            return Go(Screen::Lobbies);
        }
    }
    std::string title = Upper(Plain(lobby["name"].Str(), 24));
    out.push_back({title.empty() ? "LOBBY" : title, kLeft, kTitleY, 0, kGold, 2});
    std::string code = "CODE " + Upper(Plain(lobby["code"].Str(), 8));
    if (!lobby["password"].Str().empty()) code += "   PASSWORD " + Plain(lobby["password"].Str(), 16);
    out.push_back({code, kRight, kTitleY, 2, kSoft, 1});
    Rows(out, rows, cursor);
    // who is here, right of the rows
    const std::vector<Json>& members = lobby["members"].a;
    float y = kRowsY;
    constexpr float kMembers = 300;
    for (size_t i = 0; i < members.size() && i < 5; i++) {
        const Json& m = members[i];
        const std::string note = Upper(Plain(m["text"].Str(), 22));
        out.push_back({Upper(Plain(m["name"].Str(), 14)), kMembers, y, 0, m["me"].Bool() ? kLit : kPlain, 0});
        out.push_back({note, kMembers, y + 20, 0, m["ready"].Bool() ? kGold : kSoft, 1});
        y += 20;
        y += kStep;
    }
    if (members.size() > 5) out.push_back({"AND " + std::to_string(members.size() - 5) + " MORE", kMembers, y, 0, kDim, 1});
    // the last things said
    const std::vector<Json>& chat = lobby["chat"].a;
    float cy = kNoteY - 52;
    for (size_t i = chat.size() > 2 ? chat.size() - 2 : 0; i < chat.size(); i++) {
        out.push_back({Plain(chat[i].Str(), 70), kLeft, cy, 0, kDim, 1});
        cy += 22;
    }
    Note(out, Upper(lobby["text"].Str()));
    Hint(out, "A  SELECT      B  LEAVE");
}

void Settings(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    std::vector<Row> rows = Options(ui["settings"]);
    rows.push_back({"back", "BACK"});
    int& cursor = g_cursor[Screen::Settings];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if ((pressed & menu::kBack) || ((pressed & menu::kConfirm) && at.id == "back")) {
        Play(kSoundBack);
        return Go(Screen::Top);
    }
    if (const std::string next = Turn(at, pressed); !next.empty()) {
        g_chosen[at.id] = {next, Clock::now() + std::chrono::seconds(3)};
        uilink::Ask("set", {{"key", at.id}, {"value", next}});
        rows[size_t(cursor)].value = Upper(Plain(next, 24));
    }
    out.push_back({"ONLINE SETTINGS", kLeft, kTitleY, 0, kGold, 2});
    constexpr int kShown = 10;
    int first = std::clamp(cursor - kShown + 1, 0, std::max(0, int(rows.size()) - kShown));
    Rows(out, rows, cursor, kRowsY, first, kShown, true);
    Hint(out, "LEFT RIGHT  CHANGE      B  BACK");
}

// a lobby's code, or a locked lobby's password: UP and DOWN change the letter under the cursor, LEFT and RIGHT move
// it, A goes on and enters it after the last; the keyboard types it
void Code(uint32_t pressed, std::vector<Text>& out) {
    static const std::string kLetters = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
    const bool password = !g_code_for.empty();
    if (pressed & menu::kBack) {
        Play(kSoundBack);
        return Go(Screen::Lobbies);
    }
    for (ImWchar c : ImGui::GetIO().InputQueueCharacters) {
        if (c >= 'a' && c <= 'z') c = ImWchar(c - 32);
        if (kLetters.find(char(c)) == std::string::npos || c > 0x7F) continue;
        if (g_code_at < g_code.size()) g_code[g_code_at] = char(c);
        if (g_code_at + 1 < g_code.size()) g_code_at++;
    }
    if (g_code_at < g_code.size()) {
        const size_t at = kLetters.find(g_code[g_code_at]);
        const size_t n = kLetters.size(), i = at == std::string::npos ? 0 : at;
        if (pressed & menu::kUp) g_code[g_code_at] = kLetters[(i + 1) % n], Play(kSoundMove);
        if (pressed & menu::kDown) g_code[g_code_at] = kLetters[(i + n - 1) % n], Play(kSoundMove);
    }
    if ((pressed & menu::kLeft) && g_code_at > 0) g_code_at--, Play(kSoundMove);
    if ((pressed & menu::kRight) && g_code_at + 1 < g_code.size()) g_code_at++, Play(kSoundMove);
    if (pressed & menu::kConfirm) {
        if (g_code_at + 1 < g_code.size()) {
            g_code_at++;
            Play(kSoundMove);
        } else {
            Play(kSoundConfirm);
            if (password) uilink::Ask("lobby_join", {{"code", g_code_for}, {"password", g_code}});
            else uilink::Ask("lobby_join", {{"code", g_code}});
            g_left_at = {};
            return Go(Screen::Lobbies);
        }
    }
    out.push_back({password ? "PASSWORD" : "LOBBY CODE", kLeft, kTitleY, 0, kGold, 2});
    for (size_t i = 0; i < g_code.size(); i++)
        out.push_back({std::string(1, g_code[i]), kLeft + 20 + 30 * float(i), kRowsY + kStep, 1, i == g_code_at ? kCursor : kPlain, 0});
    out.push_back({"-", kLeft + 20 + 30 * float(g_code_at), kRowsY + kStep * 2 - 8, 1, kGold, 0});
    Hint(out, "UP DOWN  LETTER      LEFT RIGHT  MOVE      A  ENTER      B  BACK");
}

// The launcher's state moves the menu where the player's choices did not: a lobby joined or gone, a search begun by
// the launcher (after a series) or over. For a moment after the player left something the launcher still says they
// are in it, and for a moment after a screen came up it may not say so yet.
void Follow(const Json& ui, bool usable) {
    if (!usable) {
        if (g_screen != Screen::Top && g_screen != Screen::Settings) Go(Screen::Top);
        return;
    }
    const bool in_lobby = ui["lobby"].kind == Json::kObject;
    const std::string q = ui["queue"]["state"].Str();
    const bool searching = !q.empty() && q != "idle";
    const bool left_now = Since(g_left_at) < 2.5, new_screen = Since(g_screen_since) < 2.5;
    if (in_lobby && g_screen != Screen::Room && !left_now) Go(Screen::Room);
    else if (!in_lobby && g_screen == Screen::Room && !new_screen) Go(Screen::Lobbies);
    else if (searching && !in_lobby && g_screen != Screen::Search && !left_now) {
        Go(Screen::Search);
    }
    else if (!searching && g_screen == Screen::Search && !new_screen) Go(Screen::Top);
    if (!searching) g_stay_panel = false;
}

// An opponent found (the launcher's queue state turning to found), wherever the menu is (its Search, over practice):
// Scorpion's GET OVER HERE! when the launcher's Match found sound is On (its row match_sound; no row: On), which the
// launcher no longer plays over the game (2026-12-04); otherwise, over practice, the menus' confirm sound as before
void Announce(const Json& ui) {
    static std::string was;
    const std::string state = ui["queue"]["state"].Str();
    if (state == was) return;
    was = state;
    if (state != "found") return;
    if (Setting(ui, "match_sound") != "OFF") Play(kSoundFound);
    else if (g_practice.load()) Play(kSoundConfirm);
}

// Over the game's own practice while a search runs: the search in one line under the fight; an opponent found in the
// middle of the screen, where ACCEPT and DECLINE take the controllers until it is answered (OPPONENT FOUND, as the
// menu's Search); once accepted, OPPONENT there until the match takes the game (the fight dimmed, its controls the
// player's)
void OverPractice(std::vector<Text>& out, Badge& badge, const Json& ui) {
    const Json& q = ui["queue"];
    const std::string state = q["state"].Str();
    static std::string was;
    static int cursor = 0;
    static Clock::time_point idle_since;
    if (state != was) {
        if (state == "found") {
            cursor = 0;
            menu::Rearm(0.7);  // the buttons held in the fight are no answer
        }
        if (state == "idle" || state.empty()) idle_since = Clock::now();
        was = state;
    }
    const bool found = state == "found";
    const bool after = state == "accepted" || state == "connecting" || state == "starting";
    g_capture = found;
    g_panel = after;
    if (found) {
        const uint32_t pressed = menu::Pressed();
        if (pressed & (menu::kUp | menu::kDown)) cursor ^= 1, Play(kSoundMove);
        std::string act;
        if (pressed & menu::kConfirm) act = cursor ? "decline" : "accept";
        if (pressed & menu::kBack) act = "decline";
        if (!act.empty()) {
            uilink::Ask(act);
            Play(act == "accept" ? kSoundConfirm : kSoundBack);
        }
        float y = 116;
        out.push_back({"OPPONENT FOUND", 320, y, 1, kGold, 2});
        y = Opponent(out, badge, q, 320, y + 36, 1);
        std::string line = q["kind"].Str() == "ranked" ? "RANKED" : "KASUAL";
        if (q["ping"].Int() > 0) line += "   PING " + std::to_string(q["ping"].Int()) + " MS";
        out.push_back({line, 320, y, 1, kSoft, 1});
        out.push_back({"ACCEPT", 320, y + 34, 1, cursor == 0 ? kCursor : kPlain, 0});
        out.push_back({"DECLINE", 320, y + 62, 1, cursor == 1 ? kCursor : kPlain, 0});
        out.push_back({"ACCEPT IN " + std::to_string(std::max<int64_t>(0, q["accept_left"].Int())), 320, y + 100, 1,
                       kGold, 1});
    } else if (after) {
        // OPPONENT, their name once known and their badge in the middle; where the match is on the bottom line (as
        // before 2026-12-04), clear of the game's own words beside the middle (Deadly Alliance's select screen's)
        out.push_back({"OPPONENT", 320, 150, 1, kGold, 2});
        Opponent(out, badge, q, 320, 186, 1);
        out.push_back(
            {AfterAccept(state) + (state == "accepted" ? "      BACK  OPTIONS" : ""), 320, kHintY, 1, kGold, 1});
    } else if (state == "searching") {
        out.push_back({"SEARCHING FOR PLAYERS   " + Time(int(q["secs"].Int())) + "      BACK  OPTIONS", 320, kHintY, 1,
                       kGold, 1});
    } else if (Since(idle_since) > 2.0) {
        out.push_back({"THE SEARCH HAS ENDED      BACK  OPTIONS", 320, kHintY, 1, kSoft, 1});
    }
}

// The LAUNCHER OPTIONS menu on the render path: true while it is up (nothing else of the online menu this frame)
bool Options() {
    if (g_quit_at != Clock::time_point{}) {
        // CHANGE GAME / CLOSE GAME: once the launcher took the ask (it brings its game picker to the front for a
        // CHANGE GAME), or after 3 s without it, the game ends
        if (uilink::Settled() || Since(g_quit_at) > 3.0) {
            LOGR("online: the game closes (LAUNCHER OPTIONS)");
            ExitProcess(0);
        }
        menu::Menu m;
        m.title = "CLOSING";
        m.veil = 0.85f;
        menu::Draw(m);
        return true;
    }
    static Clock::time_point opened;
    if (g_opts_wanted.exchange(false) && !g_opts.load()) {
        g_opts = true;
        opened = Clock::now();
        menu::Rearm(0.3);
        Play(kSoundConfirm);
        LOGR("online: LAUNCHER OPTIONS opened");
    }
    if (!g_opts.load()) return false;
    const uilink::Reading r = uilink::Now();
    const Json& ui = *r.ui;
    const std::string q = ui["queue"]["state"].Str();
    if (q == "found" || !link::PlayerFree()) {  // a match found (or the game taken for one): it has the screen
        g_opts = false;
        LOGR("online: LAUNCHER OPTIONS closed for %s", q == "found" ? "a match found" : "a match");
        return false;
    }
    struct Row {
        const char* id;
        const char* label;
    };
    std::vector<Row> rows;
    if (q == "searching" || q == "accepted") rows.push_back({"cancel", "CANCEL SEARCH"});
    if (link::InSearchPractice() || !g_open.load()) rows.push_back({"online", "ONLINE MENU"});
    if (uilink::On() && r.fresh) rows.push_back({"change", "CHANGE GAME"});
    rows.push_back({"close", "CLOSE GAME"});
    rows.push_back({"resume", "RESUME"});
    static menu::Menu m;
    m.title = "LAUNCHER OPTIONS";
    m.veil = 0.6f;
    m.footer = {"A  SELECT      B  RESUME"};
    const std::string at = m.cursor >= 0 && m.cursor < int(m.items.size()) ? m.items[size_t(m.cursor)].label : "";
    m.items.clear();
    for (const Row& row : rows) m.items.push_back({row.label});
    m.cursor = 0;
    // on the first row while the menu comes up (CANCEL SEARCH may come with the launcher's next word), then where
    // the player moved it
    if (Since(opened) > 0.5)
        for (size_t i = 0; i < rows.size(); i++)
            if (at == rows[i].label) m.cursor = int(i);
    const uint32_t pressed = menu::Pressed();
    const int chosen = menu::Navigate(m, pressed);
    if (pressed & (menu::kUp | menu::kDown)) Play(kSoundMove);
    const bool back = (pressed & menu::kBack) || g_opts_wanted.exchange(false);  // B, Escape, or BACK again
    std::string id = chosen >= 0 ? rows[size_t(chosen)].id : back ? "resume" : "";
    if (!id.empty()) {
        Play(id == "resume" ? kSoundBack : kSoundConfirm);
        LOGR("online: LAUNCHER OPTIONS: %s", id.c_str());
        g_opts = false;
        if (id == "cancel") {
            uilink::Ask("cancel");
            g_stay_panel = true;  // no practice again from the searching panel while the launcher still says searching
        } else if (id == "online") {
            if (link::InSearchPractice()) link::LeaveSearchPractice();
            else Enter();
        } else if (id == "change" || id == "close") {
            uilink::Ask("quit", {{"then", id == "change" ? "picker" : "nothing"}});
            g_quit_at = Clock::now();
        }
        menu::Rearm(0.3);
        return true;
    }
    menu::Draw(m);
    return true;
}

// main thread, the top of a frame: the game's own text and sounds
void FrameStart(uint64_t frame) {
    if (!g_has_ui) return;
    X86Context* ctx = MainContext();
    if (!ctx) return;
    std::vector<Text> view;
    std::vector<int> sounds;
    bool fresh = false;
    Badge badge;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        sounds.swap(g_sounds);
        if (g_view_new) {
            view = g_view;
            g_view_new = false;
            fresh = true;
        }
        badge = g_badge;
    }
    for (int s : sounds) {
        if (s == kSoundFound) spear::Play(*ctx);  // GET OVER HERE!: the game's own sound, not its menu's
        else if (g_ui.sound) g_ui.sound(*ctx, s);
    }
    // an opponent found over a fight, and OPPONENT after it: the fight dimmed behind them
    g_veil_armed = g_capture.load() || g_panel.load();
    static std::vector<Text> last;  // what the game was last asked to show
    static bool backdrop = false, again = false;
    if (fresh) last = std::move(view);
    const bool open = g_open.load(), visible = (Visible() || g_practice.load()) && !g_opts.load();
    // the opponent's badge, in the game's frame: the menu's 640 lines across in the middle of its width, the badge as
    // wide as its own shape on screen (as ranks.cpp: the frame's units over the 480 lines, stretched to the window)
    BadgeDraw draw;
    uint32_t picture = 0;
    float aspect = 0;
    if (visible && !last.empty() && !badge.rank.empty() && ranks::Badge(badge.rank, picture, aspect) && aspect > 0) {
        const float fw = g_ui.frame_width ? std::clamp(g_ui.frame_width(), 640.0f, 2000.0f) : 640.0f;
        const float unit = fw / (app::FrameAspect() * 480.0f);
        float h = badge.h, w = h * aspect * unit;
        if (w > kBadgeMaxW) h *= kBadgeMaxW / w, w = kBadgeMaxW;
        const float x = badge.x + (fw - 640.0f) / 2, x0 = badge.align == 1 ? x - w / 2 : x;
        draw = {picture, {x0, badge.y, x0 + w, badge.y + h}, fw};
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_badge_draw = draw;
    }
    g_badge_armed = draw.picture != 0;
    if (!visible && g_shown) {
        g_ui.hide(*ctx);
        g_shown = false;
    }
    if (open != backdrop) {
        backdrop = open;
        again = true;  // the game's text may not outlive the change
        if (g_ui.backdrop) {
            g_ui.backdrop(*ctx, open);  // may not return
            return;
        }
    }
    // again every third of a second too: a screen the game made anew (a park) may have taken its text objects along
    if (visible && (fresh || again || !g_shown || frame % 20 == 0) && !last.empty()) {
        g_ui.show(*ctx, last);
        g_shown = true;
        again = false;
    }
}

const bool g_registered = [] {
    OnFrameStart(&FrameStart);
    return true;
}();

}  // namespace

void Install(const GameUi& ui) {
    g_ui = ui;
    g_has_ui = ui.show && ui.hide;
}

bool Enabled() {
    static const bool on = [] {
        const char* v = std::getenv("MK3D_MENUS");
        return v && *v == '1';
    }();
    return on;
}

void Enter() {
    if (g_open.exchange(true)) return;
    menu::Rearm(0.35);
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_view.clear();
        g_view_new = false;
    }
    g_screen_since = Clock::now();
    LOGR("online: the menu opened");
}

bool Open() { return g_open.load(); }

bool OptionsOpen() { return g_opts.load(); }

void TextDrawBegins() {
    if (g_veil_armed.exchange(false)) g_veil_next = true;
    if (g_badge_armed.exchange(false)) g_badge_next = true;
}

void SetDrawSpy(DrawSpy spy) { g_spy = spy; }

namespace {
// the dark picture over the whole frame (w x h of the target's pixels)
void Veil(uint32_t w, uint32_t h) {
    static const bool made = [] {
        // the picture as a file of the session's (the renderer reads pictures from files)
        std::error_code ec;
        std::filesystem::path dir;
        if (const wchar_t* d = _wgetenv(L"MK3D_SESSION_DIR"); d && *d) dir = d;
        else dir = std::filesystem::temp_directory_path(ec);
        const std::filesystem::path file = dir / "online-veil.png";
        std::ofstream(file, std::ios::binary).write(reinterpret_cast<const char*>(kVeilPng), sizeof kVeilPng);
        gpu::SetPicture(kVeilPicture, file);
        return true;
    }();
    (void)made;
    if (w && h) d3d::DrawPicture(kVeilPicture, 0, 0, float(w), float(h));
}
}  // namespace

void OnDraw(const gpu::State& s, uint32_t prim, uint32_t count, const uint8_t* vertices, uint32_t stride) {
    if (g_spy) g_spy(s, prim, count, vertices, stride);
    if (!g_veil_next.load(std::memory_order_relaxed) && !g_badge_next.load(std::memory_order_relaxed)) return;
    uint32_t w = 0, h = 0;
    gpu::SurfaceSize(s.rt, w, h);
    if (g_veil_next.exchange(false)) Veil(w, h);
    if (g_badge_next.exchange(false) && w && h) {
        BadgeDraw d;
        {
            std::lock_guard<std::mutex> lock(g_lock);
            d = g_badge_draw;
        }
        const float sx = float(w) / d.frame_width, sy = float(h) / 480.0f;
        if (d.picture) d3d::DrawPicture(d.picture, d.rect[0] * sx, d.rect[1] * sy, d.rect[2] * sx, d.rect[3] * sy);
    }
}

void SetPractice(bool on) {
    g_practice = on;
    if (!on) g_capture = g_panel = false;
}

void LeftPractice() { g_left_practice = true; }

bool InLobby() { return g_in_lobby.load(); }
// not while a match has the screen, nor under the after-match menu (rematch.h), which has the controllers then
bool Visible() { return g_open.load() && !g_match.load() && !rematch::Up(); }

void SetMatch(bool on) {
    if (g_match.exchange(on) == on) return;
    if (!on) menu::Rearm(0.5);
    LOGI("online: the menu %s", on ? "waits behind the match" : "is back");
}

namespace {
// Where BACK opens LAUNCHER OPTIONS: the game's main menu, the online menu over it, and the practice a search runs in
// (its select screen too). Everywhere else in the game (arcade, Konquest, the Krypt, the options pages, the game's
// own practice and versus) BACK stays the game's: the owner, 2026-12-01, "for other modes that use the back, just
// make it so that it doesn't work in those modes and then you have to go back to the main menu".
bool OptionsHere() {
    return link::PlayerFree() && (Visible() || link::InSearchPractice() || link::game::AtMainMenu());
}
}  // namespace

void Pad(int port, input::Pad& pad) {
    if (Enabled() && port >= 0 && port < 4) {
        const int bit = 1 << port;
        const bool back = (pad.buttons & 0x20) != 0;
        const bool was = (g_back_held.load() & bit) != 0;
        if (back) g_back_held |= bit;
        else g_back_held &= ~bit;
        // what BACK did there before stays first: while paused in practice it opens PRACTICE OPTIONS, and in the
        // practice fight it stops a recording or a playback (practice.h takes it out of the pad then)
        const bool here = (back || g_opts.load()) && OptionsHere();
        if (back && !was && !g_capture.load() && (here || g_opts.load())) g_opts_wanted = true;  // (again: closes it)
        if (back && (here || g_opts.load())) pad.buttons &= ~0x20u;
        if (g_opts.load() || g_opts_wanted.load()) {
            menu::FeedMore(port, pad);
            const bool connected = pad.connected;
            pad = input::Pad{};
            pad.connected = connected;
            return;
        }
    }
    // Practice while a search runs begins with the autopilot walking the main menu to practice's select screen, the
    // player's controller kept out of the game meanwhile (link.cpp SuppressPhysicalPads): what is in the pad then is
    // the autopilot's. Its presses are the game's, a match found or not, and never an answer to MATCH FOUND. Fed to
    // that, its A accepted the match for the player (Deception, Armageddon) and its UP and DOWN turned the choice to
    // DECLINE (Deadly Alliance); taken from the game, the walk stopped where it was, and a match's start taken
    // meanwhile waited for practice's select screen that never came (link.cpp PracticeLeavable): the game stood on its
    // main menu behind NEW CHALLENGER until its player closed it (2026-12-02).
    if (link::InSearchPractice() && link::game::AutopilotActive()) {
        menu::FeedMore(port, input::Pad{});
        return;
    }
    // the after-match menu too (rematch.h), in a game with this menu: its choice is made with the controllers, and
    // the select screen the game holds on behind it gets none of it
    // (and while a match's start waits to take the game out of practice: the curtain is up, the controls are ours)
    if (!Visible() && !g_capture.load() && !link::HandoverWaiting() && !(Enabled() && rematch::Up())) {
        menu::FeedMore(port, input::Pad{});
        return;
    }
    menu::FeedMore(port, pad);
    const bool connected = pad.connected;
    pad = input::Pad{};
    pad.connected = connected;
    // A match found while the game is paused (its pause menu, a moves list, the practice options over it): the
    // player must see it, so the game is taken out of its pause: B, then START, in turn (B leaves a page under the
    // pause menu, START resumes), until it runs again. The owner's matches found from there went unanswered.
    if (port == 0 && (g_capture.load() || link::HandoverWaiting()) && record::GamePaused()) {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
        const int step = int((ms / 220) % 4);
        if (step == 0) pad.analog[1] = 0xFF;  // B
        if (step == 2) pad.buttons |= 0x10;   // START
        static Clock::time_point told;
        if (Since(told) > 5.0) {
            told = Clock::now();
            LOGR("online: a match found while the game is paused: out of the pause for it");
        }
    }
}

void Ui() {
    if (!Enabled()) return;
    uilink::Poll(Visible() || g_practice.load() || g_opts.load());
    if (g_left_practice.exchange(false)) g_stay_panel = true;
    if (Options()) return;
    g_in_lobby = (*uilink::Now().ui)["lobby"].kind == Json::kObject;
    Announce(*uilink::Now().ui);
    if (g_practice.load()) {
        // over the game's own practice: the search's line, a match found
        const uilink::Reading r = uilink::Now();
        std::vector<Text> out;
        Badge badge;
        OverPractice(out, badge, *r.ui);
        if (!GameDraws()) {
            if (g_capture.load() || g_panel.load()) menu::Veil(0.55f);
            for (const Text& t : out)
                menu::Text(t.s, t.x, t.y, t.align, t.style == 2 ? 26.0f : t.style == 1 ? 14.0f : 19.0f, t.argb);
            std::lock_guard<std::mutex> lock(g_lock);
            g_badge = {};
            return;
        }
        std::lock_guard<std::mutex> lock(g_lock);
        g_badge = std::move(badge);
        if (out != g_view) {
            g_view = std::move(out);
            g_view_new = true;
        }
        return;
    }
    if (!Visible()) return;
    const uilink::Reading r = uilink::Now();
    const Json& ui = *r.ui;
    const std::string why = Why(r);
    const bool usable = why.empty();
    if (g_mode.empty()) g_mode = ui["mode"].Str();
    if (g_mode.empty() && !ui["modes"].a.empty()) g_mode = ui["modes"].a[0]["id"].Str();
    if (const Json& m = ui["message"]; m["id"].Int() != g_message_id) {
        const bool first = g_message_id == 0 && Since(g_screen_since) < 1.0;  // an old one, from before the menu came up
        g_message_id = m["id"].Int();
        g_message = Upper(Plain(m["text"].Str(), 64));
        g_message_error = m["kind"].Str() == "error";
        g_message_until = Clock::now() + std::chrono::seconds(first ? 0 : 6);
        if (!first && g_message_error) Play(kSoundRefuse);
    }
    Follow(ui, usable);
    const uint32_t pressed = menu::Pressed();
    std::vector<Text> out;
    Badge badge;
    switch (g_screen) {
        case Screen::Top: Top(pressed, out, ui, usable, why); break;
        case Screen::Search: Search(pressed, out, badge, ui); break;
        case Screen::Lobbies: Lobbies(pressed, out, ui); break;
        case Screen::Create: Create(pressed, out, ui); break;
        case Screen::Room: Room(pressed, out, ui); break;
        case Screen::Settings: Settings(pressed, out, ui); break;
        case Screen::Code: Code(pressed, out); break;
    }
    if (!g_open.load()) return;
    // the launcher's word on the last thing asked (refused, or done), over a screen's own note for a while
    if (!g_message.empty() && Clock::now() < g_message_until) {
        out.erase(std::remove_if(out.begin(), out.end(), [](const Text& t) { return t.y == kNoteY; }), out.end());
        out.push_back({g_message, 320, kNoteY, 1, g_message_error ? kRed : kGold, 1});
    }
    if (!g_has_ui) {
        // no drawing of the game's own: the shared menus' lettering over the darkened game
        menu::Veil(0.8f);
        for (const Text& t : out)
            menu::Text(t.s, t.x, t.y, t.align, t.style == 2 ? 26.0f : t.style == 1 ? 14.0f : 19.0f, t.argb);
        return;
    }
    std::lock_guard<std::mutex> lock(g_lock);
    g_badge = std::move(badge);
    if (out != g_view) {
        g_view = std::move(out);
        g_view_new = true;
    }
}

}  // namespace mk3d::online
