// The game's own online menu (online.h).
#include "mk3d/online.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <imgui.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>

#include "app/app.h"
#include "core/input.h"
#include "gpu/backend.h"
#include "gpu/state.h"
#include "gpu/texture.h"
#include "xdk/d3d8.h"
#include "core/log.h"
#include "mk3d/framedata.h"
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
// the gold titles (Deadly Alliance's letters darken every colour); a darker yellow since 2026-12-21 (the owner's: "more
// easily readable"; 0xFFFFE600 before)
constexpr uint32_t kCursor = 0xFFD6AE00;
// the frame: the rows' column, their values', the right edge, the lines
constexpr float kLeft = 100, kValue = 330, kRight = 592, kTitleY = 62, kRowsY = 112, kStep = 27;
constexpr float kNoteY = 388, kInfoY = 418, kHintY = 446;
// The lobby and the lobbies' list are grids with lines, as the launcher's tables were (2026-12-04, the owner: "more
// like a list like a grid with lines ... a list on the left and the chat on the right"): in the lobby its players on
// the left with what the player can do under them, the chat on the right; the title and what goes on along the top.
// Their edges in the 640 frame (a wider frame's grids reach out into what it has beside it: EdgeLeft), the players'
// share of the lobby's width and the room between its two panels, the lines' heights, a cell's room beside its text
constexpr float kEdgeLeft = 16, kEdgeRight = 624, kSplit = 0.69f, kGap = 12;
constexpr float kRoomTitleY = 18, kRoomNoteY = 46, kGridTop = 74, kHeadH = 28, kRowH = 25, kPad = 6;
constexpr int kMemberRows = 7;
constexpr float kActionsY = 287, kActionStep = 24, kActionStepSix = 20.5f, kChatBottom = 414, kIndent = 10;
constexpr float kListTop = 196;  // the lobbies' grid, under CREATE LOBBY, JOIN BY CODE and REFRESH
constexpr int kListRows = 6;
constexpr int kCellStyle = 3;  // Text::style of a grid's cell and of the chat: the game's lettering for them
// the grids' colours (straight ARGB): their ground (near black, as the veil), their frame and the line under their
// heads (the menus' gold), the lines between rows and columns, the ground of the heads, and of the player's own row
// or the row under the cursor
constexpr uint32_t kGround = 0xB8060507, kEdgeLine = 0xE0F4CC6A, kRule = 0x4CF4CC6A, kHeadGround = 0x2CF4CC6A;
constexpr uint32_t kRowLit = 0x2AF4CC6A;

std::mutex g_lock;  // what the render path and the main thread share: the view, the sounds
GameUi g_ui{};
bool g_has_ui = false;
std::atomic<bool> g_open{false};
std::atomic<bool> g_match{false};  // a match's game has the screen: the menu waits behind it
std::atomic<bool> g_practice{false};  // the game's own practice while a search runs: a line of the search over it
std::atomic<bool> g_capture{false};   // ... and a match found there: its ACCEPT and DECLINE have the controllers
std::atomic<bool> g_in_lobby{false};       // the launcher's state has a lobby
// The launcher's lobby screen is in front of the game (ui.json `launcher_pad`, 2.0.12): F1 in a lobby brings it up,
// and after every match from then on, and the controller steers it there. The game reads the controllers in the
// background, so this menu takes none of their presses meanwhile (A would ready up here too, B leave the lobby), nor
// does BACK open LAUNCHER OPTIONS behind the launcher.
std::atomic<bool> g_launcher_pad{false};
// the player left that practice (LeftPractice): 1 for the panel; by hand 2 out of its fight, 3 out of its select screen
std::atomic<int> g_left_practice{0};
// The LAUNCHER OPTIONS menu: BACK (the controller's, its keyboard key) where the player's game is not in a match opens
// it, over practice, the online menu or the game's own menus: CANCEL SEARCH, ONLINE MENU, CHANGE GAME, CLOSE GAME,
// RESUME. While it is up the game gets no controls; a match found closes it.
std::atomic<bool> g_opts{false};
std::atomic<bool> g_opts_wanted{false};  // BACK went down (the pad hook): open it on the render path
std::atomic<int> g_back_held{0};         // the ports whose BACK is down (a press is one going down)
std::atomic<unsigned> g_menu_had_pad{0};     // the ports our menu took the pad of when last read (Pad)
std::atomic<unsigned> g_pad_until_let_go{0}; // the ports kept from the game until their buttons are let go (Pad)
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
// The player's own badge in the card, top right (Card, 2026-12-05) goes the same way beside it, right aligned (align 2:
// `x` its right edge) and smaller.
constexpr float kBadgeH = 60, kBadgeMaxW = 200;  // lines; frame units (the MK ranks' pictures are 3 times as wide)
struct Badge {
    std::string rank;
    float x = 0, y = 0, h = 0;
    int align = 0;
    float max_w = kBadgeMaxW;  // the widest it may be, in frame units
    bool operator==(const Badge&) const = default;
};
// the card's badge: two of the menu's lines tall (the regular pictures have room around the badge; MK God Prime's
// fills it), as wide as DA's longest (Titan's, MK God Prime's) are at that height and no wider
constexpr float kCardBadgeH = 40, kCardBadgeMaxW = 140;
Badge g_badge;                                  // with g_lock: the view's (the opponent's)
Badge g_card_badge;                             // with g_lock: the view's (the player's own, Card)
Badge g_card_next;                              // render path: what Card asked for on the screen being made
struct BadgeDraw {
    uint32_t picture = 0;  // the renderer's (ranks.h Badge), 0: none
    float rect[4] = {};    // x0 y0 x1 y1 in the frame's units across and its 480 lines down
    float frame_width = 640;
};
BadgeDraw g_badge_draw[2];                 // with g_lock: this frame's (the opponent's, the card's)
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
// a lobby invite's pop-up drawn by the game away from the online menu (practice, a fight, the main menu): the game's
// lettering and the veil, as an opponent found over practice (invite.inc)
std::atomic<bool> g_invite_over{false};
std::atomic<bool> g_veil_next{false};   // before the game's next draw

// the grids' rectangles, drawn the veil's way: pictures of one colour each (SolidPng) into the frame before the
// menu's first text of it, every frame the menu shows them
struct Box {
    float x0, y0, x1, y1;  // in the 640 x 480 frame
    uint32_t argb;         // straight
    bool operator==(const Box&) const = default;
};
std::vector<Box> g_box_view;             // with g_lock: the menu's now (render path writes, main thread takes)
std::mutex g_frame_lock;                 // between the main thread and the drawing thread:
std::vector<Box> g_frame_boxes;          //   the frame's boxes
float g_frame_width = 640;               //   the game's 2D frame's width then (GameUi::frame_width)
std::atomic<bool> g_boxes_armed{false};  // wanted this frame and not in it yet
std::atomic<bool> g_boxes_next{false};   // before the game's next draw
// the renderer's ids for their colours (0x3F0 is the veil's, 0x3F1 and 0x3F2 Deadly Alliance's ONLINE label's,
// 0x100 on the rank badges')
constexpr uint32_t kFirstBoxPicture = 0x3E0, kLastBoxPicture = 0x3EE;

// ---- render path only: the menu's state ----

enum class Screen {
    Top, Search, Lobbies, Create, Room, Settings, Code, Practice, Tour, TourCreate, TourRoom, Invite, Duel, DuelCreate,
    LobbyOptions, Remove
};
Screen g_screen = Screen::Top;
Clock::time_point g_screen_since;  // when this screen came up
Clock::time_point g_left_at;       // when the player last left a search or a lobby: the launcher's state lags a moment
std::map<Screen, int> g_cursor;
std::string g_room_row;            // the key of the lobby room's row under the cursor (Room: it stays on it)
std::string g_tour_row;            // the same for a tournament's room (TourRoom)
bool g_tour_had_ready = false;     // its list had READY (or NOT READY) last time
int g_scroll = 0;                  // a list's first row shown
std::string g_mode;                // the mode to search and to list ("" until the launcher said)
std::map<std::string, std::pair<std::string, Clock::time_point>> g_chosen;  // a setting just changed here, until it echoes
std::map<std::string, std::string> g_create;                                // the lobby being made: its options
std::map<std::string, std::string> g_change;                                // LOBBY OPTIONS: the ones changed there
std::string g_remove_at;           // REMOVE PLAYER: the member under the cursor (it stays on them)
std::string g_remove;              // ... and the one picked, asked about once more (empty: the list)
bool g_remove_yes = false;         // ... that question's cursor
Clock::time_point g_remove_drawn;  // ... and when the page was last up: a match in between closes it
std::atomic<bool> g_stay_panel{false};  // the player left that practice: the searching panel until the search is over
int64_t g_message_id = 0;
std::string g_message;
bool g_message_error = false;
Clock::time_point g_message_until;
// the code or password being entered
std::string g_code;
size_t g_code_at = 0;
std::string g_code_for;  // the locked lobby's code (a password is being entered), empty: a lobby's code
Screen g_code_back = Screen::Lobbies;  // where the code's screen goes back to (LOBBIES, ONLINE PRACTICE, PRIVATE MATCH)
Screen g_room_out = Screen::Lobbies;   // where leaving the lobby the player is in (or was in last) goes: the same three
bool g_code_tour = false;    // ... a tournament's (tournament.inc), not a lobby's
int g_tour_page_said = -1;   // the tournament room's page the launcher last asked for (tournament.inc)
std::vector<Box> g_boxes;  // what the screen being made draws under its text (the grids)
// The lobby's chat line being typed (2026-12-04, the owner: "make it a button like square to start typing ... it just
// uses the keyboard on the computer"): SQUARE (a controller's X; on the keyboard its SQUARE key, J unless changed) or T
// opens it in the lobby, the PC's keyboard types it (the window's typed letters, as ImGui has them), Enter sends it,
// Escape or a controller's B leaves it
bool g_typing = false;
std::string g_typed;
Clock::time_point g_typing_since;
Clock::time_point g_typed_at;  // the line last changed: its caret steady a moment
char g_typing_skip = 0;   // the letter of the key that opened the line, still to come from the window: no text
bool g_typing_b = false;  // a controller's B was down last frame
std::atomic<bool> g_typing_now{false};  // the same for the pad hook: BACK (the keyboard's Backspace) opens no menu then
constexpr size_t kTypedMax = 200;       // what the server keeps of a line (lobby_chat, P.CHAT_MAX)
// GET OVER HERE! is 1.8 s long (spear.h): a match found takes no controls until it has been said (2026-12-04, the
// owner: "when you find a match your buttons don't work until get over here is done ... so if you're doing stuff in
// practice you don't accidentally decline"), with the sound Off as well
constexpr double kFoundQuiet = 1.9;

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
    if (s == Screen::Lobbies || s == Screen::Search || s == Screen::Create || s == Screen::Code ||
        s == Screen::Practice || s == Screen::Duel || s == Screen::DuelCreate || s == Screen::LobbyOptions ||
        s == Screen::Remove)
        g_cursor[s] = 0;
    if (s == Screen::Tour || s == Screen::TourCreate || s == Screen::TourRoom) g_cursor[s] = 0;
    if (s == Screen::TourRoom) {
        g_tour_row.clear();
        g_tour_had_ready = false;
    }
    if (s == Screen::Room) {  // a lobby's room from its top row (READY for a player), not the last lobby's place
        g_cursor[s] = 0;
        g_room_row.clear();
    }
    if (s != Screen::Code) g_code_tour = false;
    g_tour_page_said = -1;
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
// `left` and `step`: the column and the lines' distance (the lobby's rows, under its grid).
void Rows(std::vector<Text>& out, const std::vector<Row>& rows, int cursor, float y = kRowsY, int first = 0,
          int shown = 99, bool values_right = false, float left = kLeft, float step = kStep) {
    for (int i = first; i < int(rows.size()) && i < first + shown; i++) {
        const Row& r = rows[size_t(i)];
        const bool on = i == cursor;
        const float ry = y + step * float(i - first);
        out.push_back({r.label, left, ry, 0, !r.enabled ? (on ? kDimLit : kDim) : on ? kCursor : kPlain, 0});
        if (!r.value.empty())
            out.push_back({on && r.values.size() > 1 ? "< " + r.value + " >" : r.value,
                           values_right ? kRight : left + (kValue - kLeft), ry, values_right ? 2 : 0,
                           !r.enabled ? kDim : on ? kGold : kSoft, 0});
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
// ... as the launcher writes it (a grid's cell)
std::string ModeTitle(const Json& ui, const std::string& id) {
    for (const Json& m : ui["modes"].a)
        if (m["id"].Str() == id) return Plain(m["name"].Str(), 24);
    return id;
}

// The player's card, top right (2026-12-05, the owner: "instead of typing out your rank it shows your rank badge ...
// the wins and losses are under each mode ... on the top keep your name and then the rank badge and then the elo"):
//   NAME
//   [badge]  ELO
//   RANKED
//   WINS 13  LOSSES 98
//   KASUAL
//   WINS 15  LOSSES 128
// RANKED and its record (a ranked mode's only; it counts sets), KASUAL and its record; all right aligned, beside the
// rows' labels; and the server's counts above the hints. The rank's name where its badge cannot be drawn (no picture
// of it, or the shared menus' lettering has the menu), as before. Without the records (a search's screens, ONLINE
// PRACTICE): the name and the badge's row only, clear of OPPONENT FOUND's title on the left.
float Width(const std::string& s, const FontSize& f);  // (the grids')

void Card(std::vector<Text>& out, const Json& ui, bool usable, bool records = true) {
    const Json& acc = ui["account"];
    if (usable) {
        out.push_back({Upper(Plain(acc["name"].Str(), 20)), kRight, 20, 2, kLit, 0});
        float y = 52;
        const std::string rank = Upper(Plain(acc["rank"].Str(), 24)), key = acc["badge"].Str();
        const std::string elo = acc["elo"].Int() ? std::to_string(acc["elo"].Int()) : std::string();
        uint32_t picture = 0;
        float aspect = 0;
        // the lettering's line (Deception's and Armageddon's small print is as tall as their items, 22; Deadly
        // Alliance's font 0, 18)
        const float tall = std::max(g_ui.menu.line, 22.0f), small = std::max(g_ui.menu.line, 20.0f);
        const float under = y + std::max(tall, kCardBadgeH / 2 + tall / 2) + 10;  // the records' top
        if (!key.empty() && GameDraws() && ranks::Badge(key, picture, aspect) && aspect > 0) {
            // the Elo right aligned, the badge left of it, their middles on one line. The Elo's width in the menu's
            // lettering (Deadly Alliance's table is its font 0's; its menu items' font 3 is a little narrower)
            const float elo_w = Width(elo, g_ui.menu);
            if (!elo.empty()) out.push_back({elo, kRight, y, 2, kGold, 0});
            g_card_next = {key, kRight - elo_w - (elo.empty() ? 0.0f : 8.0f), y + tall / 2 - kCardBadgeH / 2,
                           kCardBadgeH, 2, kCardBadgeMaxW};
            y = under;
        } else if (!rank.empty() || !elo.empty()) {
            out.push_back({rank + (rank.empty() || elo.empty() ? "" : "  ") + elo, kRight, y, 2, kGold, 0});
            y = under;
        }
        char line[64];
        if (records && acc["ranked"].Bool()) {
            out.push_back({"RANKED", kRight, y, 2, kGold, 1});
            std::snprintf(line, sizeof line, "WINS %d  LOSSES %d", int(acc["ranked_wins"].Int()),
                          int(acc["ranked_losses"].Int()));
            out.push_back({line, kRight, y + small, 2, kSoft, 1});
            y += 2 * small + 8;
        }
        if (records) {
            out.push_back({"KASUAL", kRight, y, 2, kGold, 1});
            std::snprintf(line, sizeof line, "WINS %d  LOSSES %d", int(acc["casual_wins"].Int()),
                          int(acc["casual_losses"].Int()));
            out.push_back({line, kRight, y + small, 2, kSoft, 1});
        }
        std::snprintf(line, sizeof line, "PLAYERS ONLINE %d   IN MATCHES %d", int(ui["server"]["online"].Int()),
                      int(ui["server"]["in_matches"].Int()));
        out.push_back({line, 320, kInfoY, 1, kSoft, 1});
    }
}

// ---- the grids ----

std::atomic<float> g_wide{640};  // the game's 2D frame's width (GameUi::frame_width), as the main thread last read it

// the grids' outer edges: the 640 frame's less a margin, out into what a wider frame has beside it (Deception's and
// Armageddon's online 16:9)
float Spare() { return std::clamp((g_wide.load() - 640.0f) / 2, 0.0f, 64.0f); }
float EdgeLeft() { return kEdgeLeft - Spare(); }
float EdgeRight() { return kEdgeRight + Spare(); }

// how wide a text is in a font (GameUi): by the font's own table, else by its letters' kinds
float Width(const std::string& s, const FontSize& f) {
    float w = 0;
    for (const unsigned char c : s) {
        if (f.widths) {
            w += c >= 32 && c < 127 ? float(f.widths[c - 32]) : 0;
        } else if (c == ' ' || c == '.' || c == ',' || c == ':' || c == ';' || c == '\'' || c == '!' || c == '|' ||
                   c == 'I' || c == 'i' || c == 'l' || c == 'j' || c == '(' || c == ')') {
            w += f.narrow;
        } else if (c >= 'a' && c <= 'z') {
            w += c == 'm' || c == 'w' ? f.small * 1.6f : f.small;
        } else if (c >= '0' && c <= '9') {
            w += f.digit;
        } else {
            w += c == 'M' || c == 'W' ? f.capital * 1.3f : f.capital;
        }
    }
    return w;
}

// a text with what the font has no letter for as spaces (Deadly Alliance's cells' font draws controller buttons for
// most signs)
std::string Letters(std::string s, const FontSize& f) {
    if (!f.widths) return s;
    for (char& c : s) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (u < 32 || u >= 127 || !f.widths[u - 32]) c = ' ';
    }
    return s;
}

// as much of a text as fits in `width`, cut short with a full stop
std::string Fit(const std::string& s, float width, const FontSize& f) {
    if (Width(s, f) <= width) return s;
    std::string cut = s;
    while (!cut.empty() && Width(cut + ".", f) > width) cut.pop_back();
    while (!cut.empty() && cut.back() == ' ') cut.pop_back();
    return cut.empty() ? cut : cut + ".";
}

// a text in lines no wider than `first` (the first) and `rest` (the others) as `measure` takes a text's width, broken
// between words (a word too long for a line across it)
template <class Measure>
std::vector<std::string> Wrap(const std::string& s, float first, float rest, const Measure& measure) {
    std::vector<std::string> lines;
    std::string line;
    const auto room = [&] { return lines.empty() ? first : rest; };
    size_t at = 0;
    while (at < s.size()) {
        const size_t end = std::min(s.find(' ', at), s.size());
        std::string word = s.substr(at, end - at);
        at = end + 1;
        if (word.empty()) continue;
        const std::string tried = line.empty() ? word : line + " " + word;
        if (measure(tried) <= room()) {
            line = tried;
            continue;
        }
        if (!line.empty()) lines.push_back(line);
        line.clear();
        while (word.size() > 1 && measure(word) > room()) {
            size_t fits = 1, over = word.size();  // the longest start of it that fits: between these
            while (over - fits > 1) {
                const size_t mid = (fits + over) / 2;
                (measure(word.substr(0, mid)) <= room() ? fits : over) = mid;
            }
            lines.push_back(word.substr(0, fits));
            word.erase(0, fits);
        }
        line = word;
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

// a rectangle under the screen's text
void Fill(float x0, float y0, float x1, float y1, uint32_t argb) { g_boxes.push_back({x0, y0, x1, y1, argb}); }

// The lobby's chat in the regular font (menu::RegularFont: Segoe UI, the old launcher's), not the game's lettering
// (2026-12-04, the owner: "a more regular font like the one used in the old launcher not this big huge font that the
// game uses"): drawn with ImGui over the game's picture once the screen is made (DrawPlain), in the window's pixels
struct PlainText {
    std::string s;
    ImVec2 at;  // its top left
    uint32_t argb;
};
struct PlainDraw {
    ImFont* font = nullptr;
    float px = 0;  // the letters' size
    std::vector<PlainText> texts;
    ImVec4 caret{};  // the typed line's caret, x0 y0 x1 y1 (none: x1 <= x0)
};
PlainDraw g_plain;  // render path: this frame's
// the chat's letters, in lines of the 480 the frame is tall, a line's step, and the strip at the panel's foot where a
// line is typed
constexpr float kChatLetters = 10, kChatStep = 13, kTypeH = 22;

// the menu's 640 x 480 frame in the window's pixels (ImGui's): where the game's 2D frame is on screen, as wide as its
// own units (a wider one has the 640 in its middle, g_wide; the shared menus' lettering spans the 640 alone)
struct Pixels {
    float x0 = 0, y0 = 0, kx = 1, ky = 1;
    ImVec2 At(float x, float y) const { return ImVec2(std::floor(x0 + x * kx), std::floor(y0 + y * ky)); }
};
Pixels ToPixels() {
    const ImGuiIO& io = ImGui::GetIO();
    const app::Rect frame = app::FrameRect(io.DisplaySize.x, io.DisplaySize.y);
    const float fw = g_has_ui ? std::clamp(g_wide.load(), 640.0f, 2000.0f) : 640.0f, kx = frame.w / fw;
    return {frame.x + (fw - 640.0f) / 2 * kx, frame.y, kx, frame.h / 480.0f};
}

ImU32 ImColour(uint32_t argb) { return IM_COL32((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF, argb >> 24); }

// render path, the screen made: this frame's plain text over everything (a soft shadow under each, readable over a
// bright picture too), not while the game cannot draw its own menu (GameDraws: its boxes are not there either)
void DrawPlain() {
    const PlainDraw& d = g_plain;
    if (!d.font || (d.texts.empty() && d.caret.z <= d.caret.x) || (g_has_ui && !GameDraws())) return;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    const float off = std::max(1.0f, std::floor(d.px * 0.07f));
    for (const PlainText& t : d.texts) {
        const char *b = t.s.data(), *e = b + t.s.size();
        draw->AddText(d.font, d.px, ImVec2(t.at.x + off, t.at.y + off), IM_COL32(0, 0, 0, (t.argb >> 24) * 3 / 4), b, e);
        draw->AddText(d.font, d.px, t.at, ImColour(t.argb), b, e);
    }
    // the caret blinks, steady for a moment after a letter
    if (d.caret.z > d.caret.x && std::fmod(Since(g_typed_at), 1.0) < 0.6)
        draw->AddRectFilled(ImVec2(d.caret.x, d.caret.y), ImVec2(d.caret.z, d.caret.w), ImColour(kGold));
}

ImWchar Lower(ImWchar c) { return c >= 'A' && c <= 'Z' ? ImWchar(c + 32) : c; }

// The letter of the key that opened the chat's line (T, or the keyboard's SQUARE key: J unless changed) when it is
// still to come from the window, else 0. The window gives a key's letter with its press: ImGui has the press this
// frame (its letter with it, gone with the frame, or a frame late), had it before (its letter gone then), or has
// not had it yet (the pad hook reads the keyboard itself). A controller's SQUARE has no letter.
char StillToCome() {
    if (input::HeldOnAnyController() & 0x4000) return 0;
    for (int i = 0; i < 36; i++) {
        const int vk = i < 26 ? 'A' + i : '0' + (i - 26);
        const ImGuiKey key = ImGuiKey(i < 26 ? ImGuiKey_A + i : ImGuiKey_0 + (i - 26));
        const char letter = char(i < 26 ? 'a' + i : '0' + (i - 26));
        if (ImGui::IsKeyPressed(key, false)) {
            for (const ImWchar c : ImGui::GetIO().InputQueueCharacters)
                if (Lower(c) == ImWchar(letter)) return 0;
            return letter;
        }
        if ((GetAsyncKeyState(vk) & 0x8000) && !ImGui::IsKeyDown(key)) return letter;
    }
    return 0;
}

void StartTyping() {
    g_typing = true;
    g_typing_now = true;
    g_typed.clear();
    g_typing_since = g_typed_at = Clock::now();
    g_typing_skip = StillToCome();
    g_typing_b = (input::HeldOnAnyController() & 0x2000) != 0;
    Play(kSoundMove);
    LOGI("online: chat typing");
}

void StopTyping(bool rearm = true) {
    if (!g_typing) return;
    g_typing = false;
    g_typing_now = false;
    g_typed.clear();
    if (rearm) menu::Rearm(0.3);  // Enter, Escape or B, still down, is no press in the lobby
}

// a frame of the chat's line being typed: the window's typed letters (plain ones: the game's fonts and the chat's
// have no others), Backspace rubs one out, Enter sends the line, Escape or a controller's B leaves it
void Typing() {
    const bool fresh = Since(g_typing_since) < 0.3;
    if (!fresh) g_typing_skip = 0;
    const size_t was = g_typed.size();
    for (const ImWchar c : ImGui::GetIO().InputQueueCharacters) {
        if (g_typing_skip && Lower(c) == ImWchar(g_typing_skip)) {
            g_typing_skip = 0;
            continue;
        }
        if (c >= 0x20 && c < 0x7F && g_typed.size() < kTypedMax) g_typed += char(c);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Backspace, true) && !g_typed.empty()) g_typed.pop_back();
    if (g_typed.size() != was) g_typed_at = Clock::now();
    const bool b = (input::HeldOnAnyController() & 0x2000) != 0, b_went_down = b && !g_typing_b;
    g_typing_b = b;
    if (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)) {
        const size_t from = g_typed.find_first_not_of(' '), to = g_typed.find_last_not_of(' ');
        const std::string line = from == std::string::npos ? "" : g_typed.substr(from, to - from + 1);
        if (!line.empty()) uilink::Ask(g_screen == Screen::TourRoom ? "tour_chat" : "lobby_chat", {{"text", line}});
        Play(line.empty() ? kSoundBack : kSoundConfirm);
        return StopTyping();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) || b_went_down) {
        Play(kSoundBack);
        StopTyping();
    }
}

// a grid's ground and frame
void Panel(float x0, float y0, float x1, float y1) {
    Fill(x0, y0, x1, y1, kGround);
    Fill(x0, y0, x1, y0 + 1, kEdgeLine);
    Fill(x0, y1 - 1, x1, y1, kEdgeLine);
    Fill(x0, y0 + 1, x0 + 1, y1 - 1, kEdgeLine);
    Fill(x1 - 1, y0 + 1, x1, y1 - 1, kEdgeLine);
}

// a grid's column: its head, its cells' edges, its text's alignment (0 left, 1 centred, 2 right)
struct Column {
    std::string head;
    float left = 0, right = 0;
    int align = 0;
};

// what a column needs: its head, its alignment, the width of its widest text (in the cells' lettering) and the most
// it may take
struct Want {
    std::string head;
    int align = 0;
    float text = 0;
    float most = 1e9f;
};

// a grid's columns from x0 to x1: each as wide as its head (the menu's lettering) or its widest text and the room
// beside them, the first one what the others leave
std::vector<Column> Lay(float x0, float x1, const std::vector<Want>& wants) {
    std::vector<Column> cols(wants.size());
    float right = x1;
    for (size_t i = wants.size(); i-- > 1;) {
        const Want& w = wants[i];
        const float width =
            std::min(w.most, std::ceil(std::max(Width(w.head, g_ui.menu), w.text)) + 2 * kPad);
        cols[i] = {w.head, right - width, right, w.align};
        right -= width;
    }
    cols[0] = {wants[0].head, x0, right, wants[0].align};
    return cols;
}

float CellX(const Column& c) {
    return c.align == 0 ? c.left + kPad : c.align == 2 ? c.right - kPad : (c.left + c.right) / 2;
}

// where a text in font `f` goes to stand in the middle of a line `height` tall from `top`
float Middle(float top, float height, const FontSize& f) { return top + height / 2 - f.middle; }

// a grid of `rows` rows under its heads, the lines between them all: the first row's top
float Grid(std::vector<Text>& out, const std::vector<Column>& cols, float top, int rows) {
    const float x0 = cols.front().left, x1 = cols.back().right, head = top + kHeadH;
    const float bottom = head + kRowH * float(rows);
    Panel(x0, top, x1, bottom);
    Fill(x0 + 1, top + 1, x1 - 1, head - 1, kHeadGround);
    for (int i = 1; i < rows; i++) Fill(x0 + 1, head + kRowH * float(i), x1 - 1, head + kRowH * float(i) + 1, kRule);
    for (size_t c = 1; c < cols.size(); c++) Fill(cols[c].left, top + 1, cols[c].left + 1, bottom - 1, kRule);
    Fill(x0 + 1, head - 1, x1 - 1, head + 1, kEdgeLine);  // under the heads
    for (const Column& c : cols) out.push_back({c.head, CellX(c), Middle(top, kHeadH, g_ui.menu), c.align, kGold, 1});
    return head + 1;
}

// a cell's text (the cells' lettering) in the row from `top`, cut to its width
void Cell(std::vector<Text>& out, const Column& c, float top, const std::string& s, uint32_t argb) {
    const std::string fit = Fit(Letters(s, g_ui.cells), c.right - c.left - 2 * kPad, g_ui.cells);
    if (!fit.empty())
        out.push_back({fit, CellX(c), Middle(top, kRowH - 1, g_ui.cells), c.align, argb, kCellStyle});
}

// where a screen's note goes, with the launcher's word over it for a while (Ui): under the name in the lobby, else
// above the hints
struct NoteAt {
    float x, y;
    int align;
    float width;  // cut to this (0: as it is)
};
// the lobby's note's line: under its name's, lower under a taller titles' lettering (Deadly Alliance's)
float RoomNoteY() { return kRoomTitleY + std::max(kRoomNoteY - kRoomTitleY, g_ui.title.line + 5); }

NoteAt NotePlace() {
    if (g_screen == Screen::Room || g_screen == Screen::TourRoom)
        return {EdgeLeft(), RoomNoteY(), 0, EdgeRight() - EdgeLeft()};
    return {320, kNoteY, 1, 0};
}

Text NoteText(const std::string& text, uint32_t colour) {
    const NoteAt at = NotePlace();
    const std::string plain = Plain(text, 64);
    return {at.width > 0 ? Fit(plain, at.width, g_ui.menu) : plain, at.x, at.y, at.align, colour, 1};
}

void Note(std::vector<Text>& out, const std::string& text, uint32_t colour = kGold) {
    if (!text.empty()) out.push_back(NoteText(text, colour));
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
    // tournaments, with a launcher and a server that have them (tournament.inc), and private matches
    if (ui["tournaments"].kind == Json::kObject) rows.insert(rows.begin() + 3, {"tournament", "TOURNAMENT", "", usable});
    if (ui["duel_options"].kind == Json::kArray) rows.insert(rows.begin() + 2, {"duel", "PRIVATE MATCH", "", usable});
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
        } else if (at.id == "duel") {
            uilink::Ask("lobbies");
            Go(Screen::Duel);
        } else if (at.id == "practice") {
            Go(Screen::Practice);
        } else if (at.id == "settings") {
            Go(Screen::Settings);
        } else if (at.id == "tournament") {
            Go(Screen::Tour);  // which asks for the list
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

// LOBBIES, and PRIVATE MATCH the same way (`duel`, 2.0.23, the owner's: "have a list like how you already do ... for
// lobbies"): CREATE, JOIN BY CODE, REFRESH and the list, each screen with its own kind of the launcher's list
void Lobbies(uint32_t pressed, std::vector<Text>& out, const Json& ui, bool duel) {
    const Screen here = duel ? Screen::Duel : Screen::Lobbies;
    std::vector<Json> list;
    for (const Json& l : ui["lobbies"]["list"].a)
        if (l["duel"].Bool() == duel) list.push_back(l);
    std::vector<Row> rows = {{"create", duel ? "CREATE PRIVATE MATCH" : "CREATE LOBBY"},
                             {"code", "JOIN BY CODE"},
                             {"refresh", "REFRESH"}};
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
    int& cursor = g_cursor[here];
    Move(cursor, rows, pressed);
    Window(cursor, 3, kListRows, int(list.size()));
    if (pressed & menu::kBack) {
        Play(kSoundBack);
        return Go(Screen::Top);
    }
    if (pressed & menu::kConfirm) {
        const Row& at = rows[size_t(cursor)];
        Play(kSoundConfirm);
        if (at.id == "create") {
            g_create.clear();
            return Go(duel ? Screen::DuelCreate : Screen::Create);
        }
        if (at.id == "code") {
            g_code = "AAAAA";
            g_code_at = 0;
            g_code_for.clear();
            g_code_back = here;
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
                g_code_back = here;
                return Go(Screen::Code);
            }
            uilink::Ask("lobby_join", {{"code", l["code"].Str()}});
        }
    }
    out.push_back({duel ? "PRIVATE MATCH" : "LOBBIES", kLeft, kTitleY, 0, kGold, 2});
    const std::vector<Row> head(rows.begin(), rows.begin() + 3);
    Rows(out, head, cursor);
    // the open lobbies in a grid, as the launcher listed them: their name, mode and players, and how each stands (a
    // password asked, King of the Hill's line, a match on); each column as wide as its texts in the whole list (they
    // stay as it scrolls), the names' what is left
    const FontSize& f = g_ui.cells;
    const float x0 = EdgeLeft(), x1 = EdgeRight();
    struct Line {
        std::string name, mode, players, state;
    };
    std::vector<Line> lines;
    float mode_w = 0, players_w = 0, state_w = 0;
    for (const Json& l : list) {
        Line line;
        line.name = Plain(l["name"].Str(), 32);
        // its mode by the launcher's name for it in this list (an older launcher's: the modes' list's), King of the
        // Hill's Kombat "KOTH"
        const std::string id = l["mode"].Str();
        line.mode = Plain(l["mode_name"].Str(), 24);
        if (line.mode.empty()) line.mode = ModeTitle(ui, id);
        if (l["koth"].Bool()) line.mode = id == "kombat" ? "KOTH" : line.mode + " KOTH";
        if (duel) line.mode = "Best of " + std::to_string(l["rounds"].Int());  // (Kombat, all of them)
        line.players = std::to_string(l["players"].Int()) + "/" + std::to_string(l["max"].Int());
        line.state = l["locked"].Bool()                     ? "Locked"
                     : l["in_line"].Int() > 0               ? std::to_string(l["in_line"].Int()) + " in line"
                     : l["playing"].Bool()                  ? "Playing"
                     : l["players"].Int() >= l["max"].Int() ? "Full"
                                                            : "Open";
        mode_w = std::max(mode_w, Width(Letters(line.mode, f), f));
        players_w = std::max(players_w, Width(line.players, f));
        state_w = std::max(state_w, Width(line.state, f));
        lines.push_back(std::move(line));
    }
    const float w = x1 - x0;
    const std::vector<Column> cols = Lay(x0, x1,
                                         {{"NAME"},
                                          {duel ? "ROUNDS" : "MODE", 0, mode_w, w * 0.24f},
                                          {"PLAYERS", 1, players_w, w * 0.2f},
                                          {"STATUS", 0, state_w, w * 0.2f}});
    const float top = Grid(out, cols, kListTop, kListRows);
    if (list.empty()) Cell(out, {"", x0, x1}, top, duel ? "No open matches" : "No open lobbies", kDim);
    for (int i = g_scroll; i < int(lines.size()) && i < g_scroll + kListRows; i++) {
        const Line& l = lines[size_t(i)];
        const bool on = cursor == i + 3;
        const float y = top + kRowH * float(i - g_scroll);
        if (on) Fill(x0 + 1, y, x1 - 1, y + kRowH - 1, kRowLit);
        Cell(out, cols[0], y, l.name, on ? kCursor : kPlain);
        Cell(out, cols[1], y, l.mode, on ? kCursor : kSoft);
        Cell(out, cols[2], y, l.players, on ? kGold : kSoft);
        Cell(out, cols[3], y, l.state, on ? kCursor : kSoft);
    }
    Note(out, list.size() > size_t(kListRows)
                  ? std::to_string(cursor > 2 ? cursor - 2 : 1) + " OF " + std::to_string(list.size())
                  : "");
    Hint(out, "A  SELECT      B  BACK");
}

// (`duel`: CREATE PRIVATE MATCH, the same page with ROUNDS and PRIVATE alone)
void Create(uint32_t pressed, std::vector<Text>& out, const Json& ui, bool duel) {
    std::vector<Row> rows = Options(ui[duel ? "duel_options" : "lobby_options"], &g_create);
    // Online Practice has a screen of its own (ONLINE PRACTICE, 2.0.9): never a lobby's MODE here, should a launcher
    // still offer it
    for (Row& r : rows) {
        if (r.id != "mode") continue;
        r.values.erase(std::remove(r.values.begin(), r.values.end(), std::string("practice")), r.values.end());
        if ((r.value == "PRACTICE" || g_create["mode"] == "practice") && !r.values.empty()) {
            g_create["mode"] = r.values[0];
            r.value = Upper(Plain(r.values[0], 24));
        }
    }
    rows.push_back({"create", "CREATE"});
    rows.push_back({"back", "BACK"});
    int& cursor = g_cursor[duel ? Screen::DuelCreate : Screen::Create];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if ((pressed & menu::kBack) || ((pressed & menu::kConfirm) && at.id == "back")) {
        Play(kSoundBack);
        return Go(duel ? Screen::Duel : Screen::Lobbies);
    }
    if (at.id == "create") {
        if (pressed & menu::kConfirm) {
            std::vector<std::pair<std::string, std::string>> keys(g_create.begin(), g_create.end());
            if (duel) keys.push_back({"duel", "1"});
            uilink::Ask("lobby_create", keys);
            Play(kSoundConfirm);
            g_left_at = {};
        }
    } else if (const std::string next = Turn(at, pressed); !next.empty()) {
        g_create[at.id] = next;
        rows[size_t(cursor)].value = Upper(Plain(next, 24));
    }
    out.push_back({duel ? "PRIVATE MATCH" : "CREATE LOBBY", kLeft, kTitleY, 0, kGold, 2});
    Rows(out, rows, cursor, kRowsY, 0, 99, true);
    Hint(out, "LEFT RIGHT  CHANGE      A  SELECT      B  BACK");
}

// LOBBY OPTIONS, the host's in the lobby (docs/PROTOCOL.md 1.10.5): CREATE LOBBY's rows with the lobby's values as the
// launcher has them (ui.json lobby.options, there for the host alone), changed here and sent together with SAVE (ask
// lobby_set); everyone in the lobby readies again after it. Its row in the room is greyed while a match is set up or
// runs, and the page goes back to the room by itself when one begins (both were ready) or the lobby is no longer theirs.
void LobbyOptions(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    const Json& lobby = ui["lobby"];
    if (lobby["options"].kind != Json::kArray || lobby["state"].Str() == "match") return Go(Screen::Room);
    std::map<std::string, std::string> now;
    std::vector<Row> rows = Options(lobby["options"], &now);
    for (Row& r : rows)
        if (auto it = g_change.find(r.id); it != g_change.end()) r.value = Upper(Plain(it->second, 24));
    rows.push_back({"save", "SAVE"});
    rows.push_back({"back", "BACK"});
    int& cursor = g_cursor[Screen::LobbyOptions];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if ((pressed & menu::kBack) || ((pressed & menu::kConfirm) && at.id == "back")) {
        Play(kSoundBack);
        return Go(Screen::Room);
    }
    if (at.id == "save") {
        if (pressed & menu::kConfirm) {
            std::vector<std::pair<std::string, std::string>> keys;
            for (const auto& [key, value] : g_change)
                if (now[key] != value) keys.push_back({key, value});
            if (!keys.empty()) uilink::Ask("lobby_set", keys);
            Play(kSoundConfirm);
            return Go(Screen::Room);
        }
    } else if (const std::string next = Turn(at, pressed); !next.empty()) {
        g_change[at.id] = next;
        rows[size_t(cursor)].value = Upper(Plain(next, 24));
    }
    out.push_back({"LOBBY OPTIONS", kLeft, kTitleY, 0, kGold, 2});
    Rows(out, rows, cursor, kRowsY, 0, 99, true);
    Note(out, "EVERYONE READIES AGAIN AFTER A CHANGE", kSoft);
    Hint(out, "LEFT RIGHT  CHANGE      A  SELECT      B  BACK");
}

// REMOVE PLAYER, the host's in the lobby (docs/PROTOCOL.md 1.10.6): the other members, playing or watching, in a grid
// as INVITE's; A picks one, and once more to be sure (on NO first: a press too many removes nobody), then the launcher
// is asked (lobby_kick). At any time, a match on as well; the page goes back to the room by itself once there is nobody
// to remove, the lobby is no longer theirs, or a match had the game meanwhile.
void OpenRemove() {
    g_remove_at.clear();
    g_remove.clear();
    g_remove_drawn = Clock::now();
    Go(Screen::Remove);
}

void Remove(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    constexpr int kShown = 9;
    const Json& lobby = ui["lobby"];
    bool may = false;
    for (const Json& a : lobby["actions"].a)
        may = may || (a["key"].Str() == "kick" && (a["enabled"].kind != Json::kBool || a["enabled"].Bool()));
    if (!may || Since(g_remove_drawn) > 2.0) return Go(Screen::Room);
    g_remove_drawn = Clock::now();
    std::vector<const Json*> others;
    int& cursor = g_cursor[Screen::Remove];
    bool picked_here = false;
    for (const Json& m : lobby["members"].a) {
        if (m["me"].Bool()) continue;
        if (m["name"].Str() == g_remove_at) cursor = int(others.size());
        picked_here = picked_here || m["name"].Str() == g_remove;
        others.push_back(&m);
    }
    if (others.empty()) return Go(Screen::Room);
    if (!g_remove.empty() && !picked_here) g_remove.clear();  // they left by themselves: the list again

    if (!g_remove.empty()) {
        if (pressed & (menu::kUp | menu::kDown)) g_remove_yes = !g_remove_yes, Play(kSoundMove);
        if ((pressed & menu::kBack) || ((pressed & menu::kConfirm) && !g_remove_yes)) {
            Play(kSoundBack);
            g_remove.clear();
        } else if (pressed & menu::kConfirm) {
            Play(kSoundConfirm);
            uilink::Ask("lobby_kick", {{"name", g_remove}});
            return Go(Screen::Room);
        }
        pressed = 0;
    }
    if (!g_remove.empty()) {
        out.push_back({"REMOVE PLAYER", kLeft, kTitleY, 0, kGold, 2});
        out.push_back({"REMOVE " + Upper(Plain(g_remove, 20)) + "?", kLeft, kRowsY, 0, kLit, 0});
        Rows(out, {{"no", "NO"}, {"yes", "YES"}}, g_remove_yes ? 1 : 0, kRowsY + kStep * 2);
        Note(out, "ONLY YOUR INVITE LETS THEM BACK IN", kSoft);
        Hint(out, "A  SELECT      B  BACK");
        return;
    }
    std::vector<Row> rows;
    for (const Json* m : others) rows.push_back({"member", Upper(Plain((*m)["name"].Str(), 20))});
    Move(cursor, rows, pressed);
    Window(cursor, 0, kShown, int(rows.size()));
    g_remove_at = (*others[size_t(cursor)])["name"].Str();
    if (pressed & menu::kBack) {
        Play(kSoundBack);
        return Go(Screen::Room);
    }
    if (pressed & menu::kConfirm) {
        Play(kSoundConfirm);
        g_remove = g_remove_at;
        g_remove_yes = false;
    }
    out.push_back({"REMOVE PLAYER", kLeft, kTitleY, 0, kGold, 2});
    const FontSize& f = g_ui.cells;
    const float x0 = EdgeLeft(), x1 = EdgeRight();
    float status_w = 0;
    for (const Json* m : others) status_w = std::max(status_w, Width(Letters(Plain((*m)["status"].Str(), 24), f), f));
    const std::vector<Column> cols = Lay(x0, x1, {{"PLAYER"}, {"STATUS", 0, status_w, (x1 - x0) * 0.42f}});
    const float top = Grid(out, cols, kRowsY, kShown);
    for (int i = g_scroll; i < int(others.size()) && i < g_scroll + kShown; i++) {
        const Json& m = *others[size_t(i)];
        const bool on = cursor == i;
        const float y = top + kRowH * float(i - g_scroll);
        if (on) Fill(x0 + 1, y, x1 - 1, y + kRowH - 1, kRowLit);
        Cell(out, cols[0], y, Plain(m["name"].Str(), 20), on ? kCursor : kPlain);
        Cell(out, cols[1], y, Plain(m["status"].Str(), 24), on ? kCursor : kSoft);
    }
    Hint(out, "A  REMOVE      B  BACK");
}

// ONLINE PRACTICE (2.0.9, the owner: "it's own button ... create online practice and then it'll create it give you
// your code that you could give to someone else"): no MODE, King of the Hill, rounds or password to set. CREATE ONLINE
// PRACTICE makes the room at once (two players, nobody watching, found by its code alone) and the room shows its code
// large; the friend comes in by JOIN BY CODE here or in LOBBIES.
void Practice(uint32_t pressed, std::vector<Text>& out, const Json& ui, bool usable, const std::string& why) {
    std::vector<Row> rows = {{"create", "CREATE ONLINE PRACTICE", "", usable},
                             {"code", "JOIN BY CODE", "", usable},
                             {"back", "BACK"}};
    int& cursor = g_cursor[Screen::Practice];
    Move(cursor, rows, pressed);
    const Row& at = rows[size_t(cursor)];
    if ((pressed & menu::kBack) || ((pressed & menu::kConfirm) && at.id == "back")) {
        Play(kSoundBack);
        return Go(Screen::Top);
    }
    if (pressed & menu::kConfirm) {
        Play(kSoundConfirm);
        if (at.id == "create") {
            uilink::Ask("lobby_create", {{"mode", "practice"}});
            g_left_at = {};
        } else if (at.id == "code") {
            g_code = "AAAAA";
            g_code_at = 0;
            g_code_for.clear();
            g_code_back = Screen::Practice;
            return Go(Screen::Code);
        }
    }
    out.push_back({"ONLINE PRACTICE", kLeft, kTitleY, 0, kGold, 2});
    Rows(out, rows, cursor);
    float y = kRowsY + kStep * (float(rows.size()) + 1);
    // short lines: the game's own picture stands on the right (Deception's and Armageddon's fighter)
    for (const char* line : {"A ROOM FOR YOU AND A FRIEND", "GIVE THEM ITS CODE TO JOIN", "NO TIMER  HEALTH REFILLS"}) {
        out.push_back({line, kLeft, y, 0, kSoft, 1});
        y += 22;
    }
    Card(out, ui, usable, false);
    if (!why.empty()) Note(out, why, kRed);
    Hint(out, "A  SELECT      B  BACK");
}

// the lobby's players in a grid from x0 to x1, as the launcher's table had them: their name (the player's own row lit,
// the host's marked), what they are doing (gold: ready), their ping to the server and, in King of the Hill, their
// Respect Points; each column as wide as its texts, the names' what is left
void Members(std::vector<Text>& out, const Json& lobby, float x0, float x1) {
    const FontSize& f = g_ui.cells;
    const bool hill = lobby["koth"].Bool();
    const std::vector<Json>& members = lobby["members"].a;
    const int n = int(members.size());
    const int shown = n > kMemberRows ? kMemberRows - 1 : n;  // with more, the last row says how many
    struct Line {
        std::string name, status, ping, rp;
        int ms = -1;
        bool me = false, ready = false, host = false;
    };
    std::vector<Line> lines;
    float status_w = 0, ping_w = 0, rp_w = 0;
    for (int i = 0; i < shown; i++) {
        const Json& m = members[size_t(i)];
        Line l;
        l.name = Plain(m["name"].Str(), 24);
        l.status = Plain(m["status"].Str(), 24);
        if (l.status.empty()) l.status = Plain(m["text"].Str(), 24);  // a launcher from before the grids
        if (m["ping"].kind == Json::kNumber && m["ping"].Int() >= 0) {
            l.ms = int(m["ping"].Int());
            l.ping = std::to_string(l.ms);
        }
        if (hill && m["rp"].kind == Json::kNumber) l.rp = std::to_string(m["rp"].Int());
        l.me = m["me"].Bool();
        l.ready = m["ready"].Bool();
        l.host = m["host"].Bool();
        status_w = std::max(status_w, Width(Letters(l.status, f), f));
        ping_w = std::max(ping_w, Width(l.ping, f));
        rp_w = std::max(rp_w, Width(l.rp, f));
        lines.push_back(std::move(l));
    }
    std::vector<Want> wants = {{"PLAYER"}, {"STATUS", 0, status_w, (x1 - x0) * 0.42f}, {"PING", 2, ping_w}};
    if (hill) wants.push_back({"RP", 2, rp_w});
    const std::vector<Column> cols = Lay(x0, x1, wants);
    const float top = Grid(out, cols, kGridTop, kMemberRows);
    for (size_t i = 0; i < lines.size(); i++) {
        const Line& l = lines[i];
        const float y = top + kRowH * float(i);
        if (l.me) Fill(x0 + 1, y, x1 - 1, y + kRowH - 1, kRowLit);
        std::string name = l.name;
        if (l.host) {
            const std::string host = " (host)";
            name = Fit(Letters(name, f), cols[0].right - cols[0].left - 2 * kPad - Width(host, f), f) + host;
        }
        Cell(out, cols[0], y, name, l.me ? kLit : kPlain);
        Cell(out, cols[1], y, l.status, l.ready ? kGold : kSoft);
        if (!l.ping.empty()) Cell(out, cols[2], y, l.ping, l.ms > 150 ? kRed : kSoft);
        if (hill && !l.rp.empty()) Cell(out, cols[3], y, l.rp, kSoft);
    }
    if (n > shown) Cell(out, cols[0], top + kRowH * float(shown), std::to_string(n - shown) + " more", kDim);
}

// the lobby's chat (the launcher's last lines, oldest first) in its panel from x0 to x1, as tall as the players' grid
// and the rows under it, in the regular font (PlainDraw): as many of the newest said lines as it holds whole, each
// broken where it is too wide (its lines after the first set in a little), who said it in gold; what the lobby itself
// says ("-- ...") dimmer. At its foot the strip where the player's own line is typed (SQUARE or T: Typing).
void Chat(std::vector<Text>& out, const Json& chat, float x0, float x1) {
    const float head = kGridTop + kHeadH, type_top = kChatBottom - kTypeH;
    Panel(x0, kGridTop, x1, kChatBottom);
    Fill(x0 + 1, kGridTop + 1, x1 - 1, head - 1, kHeadGround);
    Fill(x0 + 1, head - 1, x1 - 1, head + 1, kEdgeLine);
    Fill(x0 + 1, type_top, x1 - 1, type_top + 1, kEdgeLine);
    if (g_typing) Fill(x0 + 1, type_top + 1, x1 - 1, kChatBottom - 1, kRowLit);
    out.push_back({"CHAT", x0 + kPad + 2, Middle(kGridTop, kHeadH, g_ui.menu), 0, kGold, 1});

    const Pixels p = ToPixels();
    const float px = std::max(8.0f, std::round(kChatLetters * p.ky));
    ImFont* font = menu::RegularFont(px);
    g_plain.font = font;
    g_plain.px = px;
    const auto width = [&](const std::string& s) {
        return font->CalcTextSizeA(px, FLT_MAX, 0.0f, s.data(), s.data() + s.size()).x;
    };
    const float left = x0 + kPad + 2, room_px = (x1 - x0 - 2 * kPad - 4) * p.kx, indent_px = kIndent * p.kx;
    const float top = head + 6;
    const size_t room = size_t(std::max(1.0f, (type_top - 3 - top) / kChatStep));
    struct Said {
        std::vector<std::string> lines;
        size_t name = 0;  // the first line's letters that are who said it ("name:"), 0: none
        uint32_t colour;
    };
    // a line's breaking is worked out once (a long word is measured many times), again when the panel's width or
    // the letters' size changes
    static std::map<std::string, std::vector<std::string>> broken;
    static float broken_for[3] = {};
    if (broken_for[0] != room_px || broken_for[1] != indent_px || broken_for[2] != px || broken.size() > 120) {
        broken.clear();
        broken_for[0] = room_px, broken_for[1] = indent_px, broken_for[2] = px;
    }
    std::vector<Said> said;
    for (const Json& s : chat.a) {
        const std::string text = Plain(s.Str(), 240);
        if (text.find_first_not_of(' ') == std::string::npos) continue;
        Said one;
        const bool lobby = text.rfind("--", 0) == 0;
        one.colour = lobby ? kDimLit : kSoft;
        auto it = broken.find(text);
        if (it == broken.end()) it = broken.emplace(text, Wrap(text, room_px, room_px - indent_px, width)).first;
        one.lines = it->second;
        if (one.lines.empty()) continue;
        if (const size_t at = text.find(": "); !lobby && at != std::string::npos && at > 0 && at < one.lines[0].size())
            one.name = at + 1;
        said.push_back(std::move(one));
    }
    // the newest that fit whole (the newest at least, as much of it as fits)
    size_t first = said.size(), used = 0;
    while (first > 0 && (used + said[first - 1].lines.size() <= room || first == said.size())) {
        used += said[first - 1].lines.size();
        first--;
    }
    float y = top;
    for (size_t i = first; i < said.size(); i++) {
        const Said& one = said[i];
        for (size_t j = 0; j < one.lines.size() && y + kChatStep <= type_top - 1; j++, y += kChatStep) {
            const ImVec2 at = p.At(left + (j ? kIndent : 0), y);
            if (j == 0 && one.name) {
                const std::string who = one.lines[0].substr(0, one.name);
                g_plain.texts.push_back({who, at, kGold});
                g_plain.texts.push_back({one.lines[0].substr(one.name), ImVec2(at.x + width(who), at.y), one.colour});
            } else {
                g_plain.texts.push_back({one.lines[j], at, one.colour});
            }
        }
    }
    if (said.empty()) g_plain.texts.push_back({"Nothing said yet", p.At(left, top), kDim});
    // the strip: the line being typed (its end, where it is longer than the strip) and its caret, else how to begin
    const ImVec2 at = p.At(left, type_top + (kTypeH - kChatLetters) / 2 - 1);
    if (g_typing) {
        const float caret = std::max(1.0f, std::round(p.kx * 0.8f));
        std::string shown = g_typed;
        if (width(shown) > room_px - caret - 2) {
            size_t few = 0, enough = shown.size();  // letters left out at the front: too few, enough
            while (enough - few > 1) {
                const size_t mid = (few + enough) / 2;
                (width(shown.substr(mid)) <= room_px - caret - 2 ? enough : few) = mid;
            }
            shown.erase(0, enough);
        }
        if (!shown.empty()) g_plain.texts.push_back({shown, at, kLit});
        const float cx = at.x + width(shown) + 1;
        g_plain.caret = ImVec4(cx, at.y + px * 0.12f, cx + caret, at.y + px * 1.08f);
    } else {
        g_plain.texts.push_back({"Press SQUARE or T to chat", at, kDimLit});
    }
}

#include "mk3d/invite.inc"

void Room(uint32_t pressed, std::vector<Text>& out, const Json& ui) {
    const Json& lobby = ui["lobby"];
    const bool practice = lobby["mode"].Str() == "practice", duel = lobby["duel"].Bool();
    const Screen out_to = practice ? Screen::Practice : duel ? Screen::Duel : Screen::Lobbies;  // where leaving it goes
    g_room_out = out_to;
    // the chat's line: SQUARE or T opens it, and while it is open the keyboard types there and nothing in the lobby is
    // pressed (the keyboard's letters are its controller's buttons as well)
    if (g_typing) {
        Typing();
        pressed = 0;
    } else if ((pressed & menu::kSquare) ||
               (ImGui::IsKeyPressed(ImGuiKey_T, false) && Since(g_screen_since) > 0.3 && g_invite_words.empty())) {
        StartTyping();
        pressed = 0;
    }
    // F1 (2.0.12, the owner's "make it so that F1 shows the launcher lobby"): the launcher's lobby comes up in front of
    // the game, and from then on after every match of this lobby, until it is left (the launcher's; ask lobby_front).
    // F1 on the launcher's lobby puts it away again and turns that off (2.0.18, the owner's "toggle between the
    // launcher and not the launcher as many times as you want"): F1 here always brings it up, and turns it on; the hint
    // says which (ui.json lobby_popups). The key was pressed in this window, the one in front, which may hand the
    // front to the launcher: Windows lets a process in the background take it only then (SetForegroundWindow's rules)
    if (!g_typing && g_invite_words.empty() && ImGui::IsKeyPressed(ImGuiKey_F1, false)) {
        Play(kSoundConfirm);
        AllowSetForegroundWindow(ASFW_ANY);
        uilink::Ask("lobby_front");
    }
    // what the player can do here is the launcher's list: [{key, name, value?, values?, enabled?}]
    std::vector<Row> rows = Options(lobby["actions"]);
    if (rows.empty()) rows.push_back({"leave", "LEAVE LOBBY"});
    int& cursor = g_cursor[Screen::Room];
    // The cursor stays on its row (by its key) when the launcher's list changes under it, as it does when the
    // player's place does: a King of the Hill line's first becomes a player ([LEAVE LINE, LEAVE] -> [READY, WATCH,
    // LEAVE]), and a match's spectators have GIVE RESPECT on top for a moment after it. Kept by its place in the list,
    // the cursor went from READY onto WATCH by itself when GIVE RESPECT went, and the next A (READY, as the player
    // saw it a moment before) stepped them aside for the next in line (2.0.18, the owner's "in mka koth player two
    // sometimes gets randomly chosen as spectator"). A row that is gone: READY (NOT READY) where there is one.
    if (!g_room_row.empty() && (size_t(cursor) >= rows.size() || rows[size_t(cursor)].id != g_room_row)) {
        int to = -1;
        for (size_t i = 0; i < rows.size() && to < 0; i++)
            if (rows[i].id == g_room_row) to = int(i);
        for (size_t i = 0; i < rows.size() && to < 0; i++)
            if (rows[i].id == "ready" || rows[i].id == "unready") to = int(i);
        cursor = std::max(to, 0);
    }
    Move(cursor, rows, pressed);
    g_room_row = rows[size_t(cursor)].id;
    const Row& at = rows[size_t(cursor)];
    if (pressed & menu::kBack) {
        uilink::Ask("lobby_act", {{"what", "leave"}});
        Play(kSoundBack);
        g_left_at = Clock::now();
        uilink::Ask("lobbies");
        return Go(out_to);
    }
    if (at.values.size() > 1 && (pressed & (menu::kLeft | menu::kRight))) {
        g_chosen[at.id] = {Turn(at, pressed), Clock::now() + std::chrono::seconds(30)};
    } else if ((pressed & menu::kConfirm) && at.id == "invite" && at.enabled) {
        Play(kSoundConfirm);
        return OpenInvite();  // the host's INVITE: its screen (invite.inc)
    } else if ((pressed & menu::kConfirm) && at.id == "options" && at.enabled) {
        Play(kSoundConfirm);
        g_change.clear();
        return Go(Screen::LobbyOptions);
    } else if ((pressed & menu::kConfirm) && at.id == "kick" && at.enabled) {
        Play(kSoundConfirm);
        return OpenRemove();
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
            return Go(out_to);
        }
    }
    // the lobby's name and code along the top, what goes on under them (Note: NotePlace), its players' grid on the
    // left with what the player can do under it, the chat on the right
    const float x0 = EdgeLeft(), x1 = EdgeRight();
    const float split = std::round(x0 + (x1 - x0 - kGap) * kSplit);
    std::string code = "CODE " + Upper(Plain(lobby["code"].Str(), 8));
    if (!lobby["password"].Str().empty()) code += "   PASSWORD " + Plain(lobby["password"].Str(), 16);
    // the name in the titles' lettering, or in the menu's where that is too wide for it beside the code (Deadly
    // Alliance's titles are bigger), the code's capitals level with the name's. Online Practice's room is found by its
    // code alone: ONLINE PRACTICE, and its code in the titles' lettering, lit, to read out to the friend; a private
    // match's the same
    const bool by_code = practice || duel;
    std::string title = practice ? "ONLINE PRACTICE" : duel ? "PRIVATE MATCH" : Upper(Plain(lobby["name"].Str(), 24));
    if (title.empty()) title = "LOBBY";
    const FontSize& code_font = by_code ? g_ui.title : g_ui.menu;
    const float room = x1 - x0 - Width(code, code_font) - 24;
    const bool big = Width(title, g_ui.title) <= room;
    const FontSize& lettering = big ? g_ui.title : g_ui.menu;
    out.push_back({code, x1, kRoomTitleY + lettering.middle - code_font.middle, 2, by_code ? kLit : kSoft,
                   by_code ? 2 : 1});
    out.push_back({Fit(title, room, lettering), x0, kRoomTitleY, 0, kGold, big ? 2 : 1});
    Note(out, Upper(lobby["text"].Str()));
    Members(out, lobby, x0, split);
    // (a host's six rows are set closer: the lobby's settings are written under them)
    Rows(out, rows, cursor, kActionsY, 0, 99, false, x0 + kPad + 2, rows.size() > 5 ? kActionStepSix : kActionStep);
    Chat(out, lobby["chat"], split + kGap, x1);
    // how the lobby is set, for everyone in it, under the chat (LOBBY OPTIONS changes it under them)
    if (const std::string set = Upper(Plain(lobby["settings"].Str(), 80)); !set.empty())
        out.push_back({Fit(set, x1 - x0, g_ui.menu), x1, kInfoY, 2, kGold, 1});
    if (g_typing) {
        Hint(out, "ENTER  SEND      ESC  CANCEL");
        return;
    }
    // F1's switch, ON or OFF (ui.json lobby_popups): the launcher's lobby after every match. The line is closer set
    // where it would not fit the screen (Deadly Alliance's lettering is wide: 2.0.12's line lost its A  SELECT there)
    const std::string f1 =
        (*uilink::Now().ui)["lobby_popups"].Bool() ? "F1  LAUNCHER LOBBY: ON" : "F1  LAUNCHER LOBBY: OFF";
    std::string hint;
    for (const char* gap : {"      ", "    ", "   "}) {
        hint = std::string("A  SELECT") + gap + "SQUARE  CHAT" + gap + "B  LEAVE" + gap + f1;
        if (Width(hint, g_ui.menu) <= EdgeRight() - EdgeLeft()) break;
    }
    if (Width(hint, g_ui.menu) > EdgeRight() - EdgeLeft()) hint = "SQUARE  CHAT   B  LEAVE   " + f1;  // A is plain
    out.push_back({hint, 320, kHintY, 1, kSoft, 1});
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
    const bool tour = g_code_tour;  // a tournament's code or password (tournament.inc)
    const Screen from = tour ? Screen::Tour : g_code_back;  // or LOBBIES / ONLINE PRACTICE / PRIVATE MATCH, where it was asked
    const char* join = tour ? "tour_join" : "lobby_join";
    if (pressed & menu::kBack) {
        Play(kSoundBack);
        return Go(from);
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
            if (password) uilink::Ask(join, {{"code", g_code_for}, {"password", g_code}});
            else uilink::Ask(join, {{"code", g_code}});
            g_left_at = {};
            return Go(from);
        }
    }
    out.push_back({password ? "PASSWORD" : tour ? "TOURNAMENT CODE"
                   : g_code_back == Screen::Duel ? "MATCH CODE" : "LOBBY CODE", kLeft, kTitleY, 0, kGold, 2});
    for (size_t i = 0; i < g_code.size(); i++)
        out.push_back({std::string(1, g_code[i]), kLeft + 20 + 30 * float(i), kRowsY + kStep, 1, i == g_code_at ? kCursor : kPlain, 0});
    out.push_back({"-", kLeft + 20 + 30 * float(g_code_at), kRowsY + kStep * 2 - 8, 1, kGold, 0});
    Hint(out, "UP DOWN  LETTER      LEFT RIGHT  MOVE      A  ENTER      B  BACK");
}

#include "mk3d/tournament.inc"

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
    const bool in_tour = ui["tournament"].kind == Json::kObject;
    const bool in_room = g_screen == Screen::Room || g_screen == Screen::Invite || g_screen == Screen::LobbyOptions ||
                         g_screen == Screen::Remove;  // the lobby's room and its pages
    if (in_tour && g_screen != Screen::TourRoom && !left_now) Go(Screen::TourRoom);
    else if (!in_tour && g_screen == Screen::TourRoom && !new_screen) Go(Screen::Tour);
    else if (in_tour) {}
    else if (in_lobby && !in_room && !left_now) Go(Screen::Room);
    else if (!in_lobby && in_room && !new_screen) {
        // the room went without this menu leaving it (MAIN MENU after a private match, the host removed the player:
        // the launcher's message says so): the list as it is now, as when the player leaves the room here
        if (g_room_out != Screen::Practice) uilink::Ask("lobbies");
        Go(g_room_out);
    }
    else if (searching && !in_lobby && g_screen != Screen::Search && !left_now) {
        Go(Screen::Search);
    }
    else if (!searching && g_screen == Screen::Search && !new_screen) Go(Screen::Top);
    if (!searching) g_stay_panel = false;
}

// An opponent found (the launcher's queue state turning to found), wherever the menu is (its Search, over practice):
// Scorpion's GET OVER HERE! when the launcher's Match found sound is On (its row match_sound; no row: On), which the
// launcher no longer plays over the game (2026-12-04); otherwise, over practice, the menus' confirm sound as before.
// Either way no control counts for ACCEPT or DECLINE until GET OVER HERE! is over and all were let go (kFoundQuiet).
void Announce(const Json& ui) {
    static std::string was;
    const std::string state = ui["queue"]["state"].Str();
    if (state == was) return;
    was = state;
    if (state != "found") return;
    menu::Rearm(kFoundQuiet);  // no answer until GET OVER HERE! has been said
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
            menu::Rearm(kFoundQuiet);  // the buttons pressed in the fight are no answer (Announce)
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
    const uint32_t read = menu::Pressed();
    const uint32_t pressed = g_launcher_pad.load() ? 0u : read;  // the launcher's lobby in front: its presses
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

// a picture of one colour (straight ARGB), 1 x 1, as a PNG file's bytes (what the renderer decodes): its one row
// stored as it is in zlib's wrapping
std::vector<uint8_t> SolidPng(uint32_t argb) {
    static const std::array<uint32_t, 256> crc_table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t n = 0; n < 256; n++) {
            uint32_t c = n;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[n] = c;
        }
        return t;
    }();
    std::vector<uint8_t> png = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const auto be32 = [&png](uint32_t v) {
        for (int shift = 24; shift >= 0; shift -= 8) png.push_back(uint8_t(v >> shift));
    };
    const auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        be32(uint32_t(data.size()));
        const size_t from = png.size();
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), data.begin(), data.end());
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = from; i < png.size(); i++) c = crc_table[(c ^ png[i]) & 0xFF] ^ (c >> 8);
        be32(c ^ 0xFFFFFFFFu);
    };
    chunk("IHDR", {0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0});  // 1 x 1, 8 bits a channel, RGBA
    // the row (no filter, then R G B A) in one stored deflate block, zlib's header before and its Adler-32 after
    const uint8_t row[5] = {0, uint8_t(argb >> 16), uint8_t(argb >> 8), uint8_t(argb), uint8_t(argb >> 24)};
    std::vector<uint8_t> z = {0x78, 0x01, 0x01, 5, 0, 0xFA, 0xFF};
    z.insert(z.end(), std::begin(row), std::end(row));
    uint32_t a = 1, b = 0;
    for (const uint8_t v : row) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    for (int shift = 24; shift >= 0; shift -= 8) z.push_back(uint8_t((b << 16 | a) >> shift));
    chunk("IDAT", z);
    chunk("IEND", {});
    return png;
}

// drawing thread: a colour's picture, named to the renderer the first time; 0 once the ids are all taken
uint32_t ColourPicture(uint32_t argb) {
    static std::map<uint32_t, uint32_t> ids;
    if (auto it = ids.find(argb); it != ids.end()) return it->second;
    const uint32_t id = kFirstBoxPicture + uint32_t(ids.size());
    if (id > kLastBoxPicture) return 0;
    gpu::SetPictureData(id, SolidPng(argb));
    ids[argb] = id;
    return id;
}

// drawing thread, before the game's draw of the menu's first text: the frame's boxes into the bound target, `w` x `h`
// of its own pixels, which span the game's 2D frame (its width, the menu's 640 in its middle) and the 480 lines
void DrawBoxes(uint32_t w, uint32_t h) {
    static std::vector<Box> boxes;
    float width = 640;
    {
        std::lock_guard<std::mutex> lock(g_frame_lock);
        boxes = g_frame_boxes;
        width = g_frame_width;
    }
    if (!w || !h || width < 320 || width > 2048) return;
    const float sx = float(w) / width, sy = float(h) / 480.0f, shift = (width - 640.0f) / 2;
    for (const Box& b : boxes)
        if (const uint32_t id = ColourPicture(b.argb))
            d3d::DrawPicture(id, (b.x0 + shift) * sx, b.y0 * sy, (b.x1 + shift) * sx, b.y1 * sy);
}

// main thread, the top of a frame: the game's own text and sounds
void FrameStart(uint64_t frame) {
    if (!g_has_ui) return;
    X86Context* ctx = MainContext();
    if (!ctx) return;
    std::vector<Text> view;
    std::vector<int> sounds;
    std::vector<Box> boxes;
    bool fresh = false;
    Badge badges[2];
    {
        std::lock_guard<std::mutex> lock(g_lock);
        sounds.swap(g_sounds);
        if (g_view_new) {
            view = g_view;
            g_view_new = false;
            fresh = true;
        }
        badges[0] = g_badge;
        badges[1] = g_card_badge;
        boxes = g_box_view;
    }
    for (int s : sounds) {
        if (s == kSoundFound) spear::Play(*ctx);  // GET OVER HERE!: the game's own sound, not its menu's
        else if (g_ui.sound) g_ui.sound(*ctx, s);
    }
    // an opponent found over a fight, and OPPONENT after it: the fight dimmed behind them
    g_veil_armed = g_capture.load() || g_panel.load() || g_invite_over.load();
    static std::vector<Text> last;  // what the game was last asked to show
    static bool backdrop = false, again = false;
    if (fresh) last = std::move(view);
    const bool open = g_open.load(),
               visible = (Visible() || g_practice.load() || g_invite_over.load()) && !g_opts.load();
    const float fw = g_ui.frame_width ? std::clamp(g_ui.frame_width(), 640.0f, 2000.0f) : 640.0f;
    // the grids' boxes into this frame, under the menu's text (TextDrawBegins, OnDraw)
    {
        std::lock_guard<std::mutex> lock(g_frame_lock);
        g_frame_boxes = visible ? std::move(boxes) : std::vector<Box>();
        g_frame_width = fw;
        g_wide = fw;
        g_boxes_armed = !g_frame_boxes.empty();
    }
    // the opponent's badge, in the game's frame: the menu's 640 lines across in the middle of its width, the badge as
    // wide as its own shape on screen (as ranks.cpp: the frame's units over the 480 lines, stretched to the window)
    // (and the player's own in the card: right aligned, its height lessened about its middle when it is too wide)
    BadgeDraw draws[2];
    for (int i = 0; i < 2; i++) {
        const Badge& badge = badges[i];
        uint32_t picture = 0;
        float aspect = 0;
        if (visible && !last.empty() && !badge.rank.empty() && ranks::Badge(badge.rank, picture, aspect) && aspect > 0) {
            const float unit = fw / (app::FrameAspect() * 480.0f);
            float h = badge.h, w = h * aspect * unit, y = badge.y;
            if (w > badge.max_w) {
                const float was = h;
                h *= badge.max_w / w, w = badge.max_w;
                if (badge.align == 2) y += (was - h) / 2;
            }
            const float x = badge.x + (fw - 640.0f) / 2;
            const float x0 = badge.align == 1 ? x - w / 2 : badge.align == 2 ? x - w : x;
            draws[i] = {picture, {x0, y, x0 + w, y + h}, fw};
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_lock);
        g_badge_draw[0] = draws[0];
        g_badge_draw[1] = draws[1];
    }
    g_badge_armed = draws[0].picture != 0 || draws[1].picture != 0;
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
        g_box_view.clear();
    }
    g_screen_since = Clock::now();
    LOGR("online: the menu opened");
}

bool Open() { return g_open.load(); }

bool OptionsOpen() { return g_opts.load(); }

void TextDrawBegins() {
    if (g_veil_armed.exchange(false)) g_veil_next = true;
    if (g_boxes_armed.exchange(false)) g_boxes_next = true;
    if (g_badge_armed.exchange(false)) g_badge_next = true;
}

void SetDrawSpy(DrawSpy spy) { g_spy = spy; }

// The veil, the grids' boxes, then the opponent's badge over them, before the menu's first text of the frame
void OnDraw(const gpu::State& s, uint32_t prim, uint32_t count, const uint8_t* vertices, uint32_t stride) {
    if (g_spy) g_spy(s, prim, count, vertices, stride);
    const bool veil = g_veil_next.load(std::memory_order_relaxed), boxes = g_boxes_next.load(std::memory_order_relaxed),
               badge = g_badge_next.load(std::memory_order_relaxed);
    if (!veil && !boxes && !badge) return;
    uint32_t w = 0, h = 0;
    gpu::SurfaceSize(s.rt, w, h);
    if (veil) {
        g_veil_next = false;
        static const bool made = [] {
            gpu::SetPictureData(kVeilPicture, std::vector<uint8_t>(std::begin(kVeilPng), std::end(kVeilPng)));
            return true;
        }();
        (void)made;
        if (w && h) d3d::DrawPicture(kVeilPicture, 0, 0, float(w), float(h));
    }
    if (boxes) {
        g_boxes_next = false;
        DrawBoxes(w, h);
    }
    if (badge) {
        g_badge_next = false;
        BadgeDraw ds[2];
        {
            std::lock_guard<std::mutex> lock(g_lock);
            ds[0] = g_badge_draw[0];
            ds[1] = g_badge_draw[1];
        }
        for (const BadgeDraw& d : ds) {
            const float sx = float(w) / d.frame_width, sy = float(h) / 480.0f;
            if (d.picture && w && h)
                d3d::DrawPicture(d.picture, d.rect[0] * sx, d.rect[1] * sy, d.rect[2] * sx, d.rect[3] * sy);
        }
    }
}

void SetPractice(bool on) {
    g_practice = on;
    if (!on) g_capture = g_panel = false;
}

void LeftPractice(bool by_hand, bool from_fight) { g_left_practice = !by_hand ? 1 : from_fight ? 2 : 3; }

bool StaysOnPanel() { return g_stay_panel.load(); }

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
        if (g_typing_now.load()) {
            // a line of the lobby's chat being typed: Backspace (the keyboard's BACK) rubs out a letter there
            pad.buttons &= ~0x20u;
        } else {
            // what BACK did there before stays first: while paused in practice it opens PRACTICE OPTIONS, and in the
            // practice fight it stops a recording or a playback (practice.h takes it out of the pad then)
            const bool here = (back || g_opts.load()) && OptionsHere();
            if (back && !was && !g_capture.load() && !g_launcher_pad.load() && !g_invite_up.load() &&
                (here || g_opts.load()))
                g_opts_wanted = true;  // (again: closes)
            if (back && (here || g_opts.load())) pad.buttons &= ~0x20u;
        }
        if (g_opts.load() || g_opts_wanted.load()) {
            // the press that closes it (A on CANCEL SEARCH) stays out of the game until it is let go, as our menu's
            // (below): the rest of that A picked a fighter on practice's select screen, so the B after it only took
            // the pick back and the player stayed in practice (2.0.18)
            g_menu_had_pad |= 1u << port;
            menu::FeedMore(port, pad);
            const bool connected = pad.connected;
            pad = input::Pad{};
            pad.connected = connected;
            return;
        }
        // a lobby invite's pop-up (invite.inc): its ACCEPT and DECLINE have the controllers, and what is still held
        // once it is answered stays from the game until let go
        if (g_invite_up.load()) {
            g_menu_had_pad |= 1u << port;
            menu::FeedMore(port, pad);
            const bool connected = pad.connected;
            pad = input::Pad{};
            pad.connected = connected;
            // a fight under it: the game's own pause, START in short presses until it is paused
            if (port == 0 && g_invite_pause.load() && !record::GamePaused() && framedata::FightOnScreen()) {
                const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
                if ((ms / 120) % 3 == 0) pad.buttons |= 0x10;  // START
            }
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
    const unsigned port_bit = port >= 0 && port < 4 ? 1u << port : 0u;
    if (link::InSearchPractice() && link::game::AutopilotActive()) {
        g_menu_had_pad &= ~port_bit;
        g_pad_until_let_go &= ~port_bit;
        menu::FeedMore(port, input::Pad{});
        return;
    }
    // the after-match menu too (rematch.h), in a game with this menu: its choice is made with the controllers, and
    // the select screen the game holds on behind it gets none of it
    // (and while a match's start waits to take the game out of practice: the curtain is up, the controls are ours;
    // so while a lobby invite accepted in a fight waits to leave it)
    if (!Visible() && !g_capture.load() && !link::HandoverWaiting() && !link::LeavingForLobby() &&
        !g_invite_resume.load() && !(Enabled() && rematch::Up())) {
        menu::FeedMore(port, input::Pad{});
        // A press that began on our menu stays ours until it is let go. The game behind the menu saw none of it, so
        // the rest of the B that closed the menu was a new B to the game: Deadly Alliance's main menu went on to its
        // title screen (2026-12-05). The sticks are left out: a stick at rest is never quite in the middle.
        if (g_menu_had_pad.load() & port_bit) {
            g_menu_had_pad &= ~port_bit;
            g_pad_until_let_go |= port_bit;
        }
        if (g_pad_until_let_go.load() & port_bit) {
            bool held = (pad.buttons & 0xFFu) != 0;
            for (const uint8_t a : pad.analog) held = held || a > 0x30;
            if (!held) {
                g_pad_until_let_go &= ~port_bit;
            } else {
                const bool connected = pad.connected;
                pad = input::Pad{};
                pad.connected = connected;
            }
        }
        return;
    }
    g_menu_had_pad |= port_bit;
    menu::FeedMore(port, pad);
    const bool connected = pad.connected;
    pad = input::Pad{};
    pad.connected = connected;
    // A match found while the game is paused (its pause menu, a moves list, the practice options over it): the
    // player must see it, so the game is taken out of its pause: B, then START, in turn (B leaves a page under the
    // pause menu, START resumes), until it runs again. The owner's matches found from there went unanswered.
    if (port == 0 && (g_capture.load() || link::HandoverWaiting() || link::LeavingForLobby() || g_invite_resume.load()) &&
        record::GamePaused()) {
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
    g_plain = {};
    uilink::Poll(Visible() || g_practice.load() || g_opts.load() || g_invite_up.load());
    if (const int left = g_left_practice.exchange(0)) {
        const std::string q = (*uilink::Now().ui)["queue"]["state"].Str();
        const bool searching = q == "searching" || q == "accepted";
        if (left == 1 || (left == 3 && searching)) {
            g_stay_panel = true;
        } else {
            // out of practice's fight: out of the queue as CANCEL SEARCH takes the player out of it (the server's too,
            // so nobody is matched with a player who left), and the ONLINE menu's first screen, not the main menu's
            // (the menu stayed open under practice); the first screen too where the search was over already
            if (left == 2 && searching) {
                uilink::Ask("cancel");
                LOGR("online: practice left while searching: the search cancelled");
            }
            g_stay_panel = false;
            g_left_at = Clock::now();
            Go(Screen::Top);
            Enter();
        }
    }
    g_launcher_pad = (*uilink::Now().ui)["launcher_pad"].Bool();
    if (Options()) return;
    if (Invited()) return;  // a lobby invite's pop-up (invite.inc)
    // a tournament's room is a lobby's to the game: its matches end at the main menu, where the room is. A private
    // match's end as Kasual's, on the select screen under the after-match menu (REMATCH, CHARACTER SELECT, MAIN MENU)
    const Json& room = (*uilink::Now().ui)["lobby"];
    g_in_lobby = (room.kind == Json::kObject && !room["duel"].Bool()) ||
                 (*uilink::Now().ui)["tournament"].kind == Json::kObject;
    Announce(*uilink::Now().ui);
    if (g_practice.load()) {
        // over the game's own practice: the search's line, a match found
        const uilink::Reading r = uilink::Now();
        std::vector<Text> out;
        Badge badge;
        OverPractice(out, badge, *r.ui);
        if (!g_invite_words.empty()) out = g_invite_words, badge = {};  // a lobby invite's pop-up over it
        if (!GameDraws()) {
            if (g_capture.load() || g_panel.load()) menu::Veil(0.55f);
            for (const Text& t : out)
                menu::Text(t.s, t.x, t.y, t.align, t.style == 2 ? 26.0f : t.style == 0 ? 19.0f : 14.0f, t.argb);
            std::lock_guard<std::mutex> lock(g_lock);
            g_badge = {};
            g_card_badge = {};
            return;
        }
        std::lock_guard<std::mutex> lock(g_lock);
        g_badge = std::move(badge);
        g_card_badge = {};
        g_box_view = g_invite_boxes;
        if (out != g_view) {
            g_view = std::move(out);
            g_view_new = true;
        }
        return;
    }
    if (!Visible()) {
        StopTyping(false);
        std::lock_guard<std::mutex> lock(g_lock);
        g_box_view = g_invite_boxes;  // a lobby invite's pop-up, the game's to draw (invite.inc), or nothing
        if (!g_invite_words.empty()) {
            g_badge = {};
            g_card_badge = {};
            if (g_invite_words != g_view) {
                g_view = g_invite_words;
                g_view_new = true;
            }
        }
        return;
    }
    g_boxes.clear();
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
    // the launcher's lobby in front: the presses are its own (read all the same, so none is left over for later)
    const uint32_t read = menu::Pressed();
    // (a lobby invite's pop-up up: its own, Invited)
    const uint32_t pressed = g_launcher_pad.load() || !g_invite_words.empty() ? 0u : read;
    std::vector<Text> out;
    Badge badge;
    g_card_next = {};
    switch (g_screen) {
        case Screen::Top: Top(pressed, out, ui, usable, why); break;
        case Screen::Search: Search(pressed, out, badge, ui); break;
        case Screen::Lobbies: Lobbies(pressed, out, ui, false); break;
        case Screen::Create: Create(pressed, out, ui, false); break;
        case Screen::Duel: Lobbies(pressed, out, ui, true); break;
        case Screen::DuelCreate: Create(pressed, out, ui, true); break;
        case Screen::Room: Room(pressed, out, ui); break;
        case Screen::Settings: Settings(pressed, out, ui); break;
        case Screen::Code: Code(pressed, out); break;
        case Screen::Practice: Practice(pressed, out, ui, usable, why); break;
        case Screen::Tour: Tour(pressed, out, ui); break;
        case Screen::TourCreate: TourCreate(pressed, out, ui); break;
        case Screen::TourRoom: TourRoom(pressed, out, ui); break;
        case Screen::Invite: Invite(pressed, out, ui); break;
        case Screen::LobbyOptions: LobbyOptions(pressed, out, ui); break;
        case Screen::Remove: Remove(pressed, out, ui); break;
    }
    if (g_screen != Screen::Room && g_screen != Screen::TourRoom) StopTyping(false);  // the lobby left (or gone): its line with it
    if (!g_invite_words.empty()) {  // a lobby invite's pop-up in place of the screen (invite.inc)
        out = g_invite_words;
        g_boxes = g_invite_boxes;
        badge = {};
        g_card_next = {};
    }
    if (!g_open.load()) return;
    // the launcher's word on the last thing asked (refused, or done), over a screen's own note for a while
    if (!g_message.empty() && Clock::now() < g_message_until) {
        const NoteAt at = NotePlace();
        out.erase(std::remove_if(out.begin(), out.end(), [&at](const Text& t) { return t.y == at.y; }), out.end());
        out.push_back(NoteText(g_message, g_message_error ? kRed : kGold));
    }
    if (!g_has_ui) {
        // no drawing of the game's own: the shared menus' lettering over the darkened game
        menu::Veil(0.8f);
        for (const Box& b : g_boxes) menu::Rect(b.x0, b.y0, b.x1, b.y1, b.argb);
        for (const Text& t : out)
            menu::Text(t.s, t.x, t.y, t.align, t.style == 2 ? 26.0f : t.style == 0 ? 19.0f : 14.0f, t.argb);
        DrawPlain();
        return;
    }
    DrawPlain();
    std::lock_guard<std::mutex> lock(g_lock);
    g_badge = std::move(badge);
    g_card_badge = g_card_next;
    if (g_boxes != g_box_view) g_box_view = g_boxes;
    if (out != g_view) {
        g_view = std::move(out);
        g_view_new = true;
    }
}

}  // namespace mk3d::online
