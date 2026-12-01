// The practice options menu (practice.h).
#include "mk3d/practice.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/input.h"
#include "core/log.h"
#include "mk3d/framedata.h"
#include "mk3d/game.h"
#include "mk3d/menu.h"
#include "mk3d/record.h"

namespace mk3d::practice {
namespace {

using Clock = std::chrono::steady_clock;

// Xbox pad words (core/input.h)
constexpr uint16_t kPadUp = 0x01, kPadDown = 0x02, kPadLeft = 0x04, kPadRight = 0x08, kPadStart = 0x10, kPadBack = 0x20;
constexpr int kStick = 16000;

// the settings of its own (the others are framedata's and record's)
std::atomic<bool> g_health{false}, g_history{false}, g_hint{true};
std::atomic<bool> g_health_offered{false};  // the game keeps health up when asked (RefillHealth)
std::atomic<bool> g_own_inputs{false};      // the game shows the inputs itself (OwnInputDisplay)

// from the pad hook (main thread) to the render path
std::atomic<int> g_where{0};          // 0 no practice fight, 1 one on this PC alone, 2 Online Practice
std::atomic<bool> g_paused{false};    // the game's pause menu is up
std::atomic<int> g_backs{0};          // BACK presses with the pause menu up
std::atomic<bool> g_open{false};      // the page is up: the game gets no controls but START
std::atomic<uint32_t> g_release{0};   // ports whose controls stay hidden until they are let go (the page just closed)

// ---- input history: player 1's controller as the game got it, a step for each change ----
struct Step {
    uint8_t dir = 0;      // kPadUp | kPadDown | kPadLeft | kPadRight
    uint8_t buttons = 0;  // a bit for each of A B X Y black white LT RT
    uint32_t frames = 0;  // pad updates it was held
};
constexpr size_t kSteps = 24;
std::mutex g_steps_lock;
std::vector<Step> g_steps;

void History(const input::Pad& pad) {
    Step now;
    if ((pad.buttons & kPadUp) || pad.ly > kStick) now.dir |= kPadUp;
    if ((pad.buttons & kPadDown) || pad.ly < -kStick) now.dir |= kPadDown;
    if ((pad.buttons & kPadLeft) || pad.lx < -kStick) now.dir |= kPadLeft;
    if ((pad.buttons & kPadRight) || pad.lx > kStick) now.dir |= kPadRight;
    for (int i = 0; i < 8; i++)
        if (pad.analog[i] > (i >= 6 ? 0x20 : 0x40)) now.buttons |= uint8_t(1u << i);
    std::lock_guard<std::mutex> lock(g_steps_lock);
    if (!g_steps.empty() && g_steps.back().dir == now.dir && g_steps.back().buttons == now.buttons) {
        if (g_steps.back().frames < 999) g_steps.back().frames++;
        return;
    }
    if (g_steps.size() >= kSteps) g_steps.erase(g_steps.begin());
    now.frames = 1;
    g_steps.push_back(now);
}

bool Idle(const input::Pad& pad) {
    if (pad.buttons & ~kPadStart) return false;
    for (uint8_t a : pad.analog)
        if (a > 0x20) return false;
    return std::abs(pad.lx) < kStick && std::abs(pad.ly) < kStick;
}

void Hide(input::Pad& pad, bool keep_start) {
    const bool connected = pad.connected;
    const uint16_t start = keep_start ? uint16_t(pad.buttons & kPadStart) : uint16_t(0);
    pad = input::Pad{};
    pad.connected = connected;
    pad.buttons = start;
}

// ---- the saved settings ----
struct Saved {
    int pose = 0, block = 0, tech = 0, health = 0, slot = 0, mode = 0, framedata = 1, history = 0, hint = 1;
    bool operator==(const Saved&) const = default;
};
Saved g_saved;
bool g_have_saved = false;
int g_launcher = -1;  // the launcher's frame data setting as this game was started (MK3D_FRAMEDATA), -1 none
Clock::time_point g_next_save;

std::filesystem::path File() { return app::ExeDir() / "practice" / "options.ini"; }

Saved Snapshot() {
    Saved s;
    const record::Status rec = record::Now();
    s.pose = record::Pose();
    s.block = int(framedata::BlockSetting());
    s.tech = int(framedata::TechSetting());
    s.health = g_health.load();
    s.slot = rec.slot;
    s.mode = rec.mode;
    s.framedata = framedata::IsShown();
    s.history = g_history.load();
    s.hint = g_hint.load();
    return s;
}

void Save(const Saved& s) {
    const std::filesystem::path path = File();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::trunc);
    if (!f) {
        LOGE("practice: cannot write %s", path.string().c_str());
        return;
    }
    f << "pose=" << s.pose << "\nblock=" << s.block << "\ntech=" << s.tech << "\nhealth=" << s.health
      << "\nslot=" << s.slot << "\nmode=" << s.mode << "\nframedata=" << s.framedata << "\nlauncher=" << g_launcher
      << "\nhistory=" << s.history << "\nhint=" << s.hint << "\n";
    g_saved = s;
    g_have_saved = true;
}

void Load() {
    if (const char* v = std::getenv("MK3D_FRAMEDATA")) g_launcher = std::atoi(v) != 0;
    std::ifstream f(File());
    if (!f) return;
    Saved s;
    int launcher = -2;
    bool has_framedata = false;
    std::string line;
    while (std::getline(f, line)) {
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = line.substr(0, eq);
        const int v = std::atoi(line.c_str() + eq + 1);
        if (key == "pose") s.pose = std::clamp(v, 0, 2);
        else if (key == "block") s.block = std::clamp(v, 0, 4);
        else if (key == "tech") s.tech = std::clamp(v, 0, 4);
        else if (key == "health") s.health = v != 0;
        else if (key == "slot") s.slot = std::clamp(v, 0, 7);
        else if (key == "mode") s.mode = std::clamp(v, 0, 2);
        else if (key == "framedata") s.framedata = v != 0, has_framedata = true;
        else if (key == "launcher") launcher = v;
        else if (key == "history") s.history = v != 0;
        else if (key == "hint") s.hint = v != 0;
    }
    record::SetPose(s.pose);
    record::Restore(s.slot, s.mode);
    if (!framedata::TestPinned()) {
        framedata::SetBlock(framedata::Block(s.block));
        framedata::SetTech(framedata::Tech(s.tech));
    }
    // the launcher's own setting wins when it was changed since these were saved
    if (has_framedata && (g_launcher < 0 || launcher == g_launcher)) framedata::SetShown(s.framedata != 0);
    g_health = s.health != 0;
    g_history = s.history != 0;
    g_hint = s.hint != 0;
    LOGR("practice: saved options loaded (dummy %d, block %d, tech roll %d, health %d, slot %d, playback %d, frame data "
         "%d, input history %d, hint %d)",
         s.pose, s.block, s.tech, s.health, s.slot + 1, s.mode, int(framedata::IsShown()), s.history, s.hint);
}

// ---- the page ----
enum Id { kPose, kBlock, kTech, kHealth, kSlot, kRecord, kPlay, kMode, kClear, kFrameData, kHistory, kHint };
struct Row {
    Id id;
    std::string label, value, help;
    bool enabled = true;
};
const char* const kPoses[] = {"STAND", "CROUCH", "JUMP"};
const char* const kBlocks[] = {"OFF", "ALL", "LOW", "AFTER FIRST HIT", "RANDOM"};
const char* const kTechs[] = {"OFF", "UP", "DOWN", "BACK", "RANDOM"};
const char* const kModes[] = {"ONCE", "REPEAT", "RANDOM SLOT"};
const char* OnOff(bool on) { return on ? "ON" : "OFF"; }

menu::Menu g_menu;
Id g_cursor = kBlock;
char g_note[64] = {};  // under the pause menu's hint after an action ("RECORDING STARTS WHEN YOU RESUME")

std::vector<Row> Rows(int where, const record::Status& rec) {
    std::vector<Row> rows;
    if (where == 1) {
        if (record::CanPose())
            rows.push_back({kPose, "DUMMY", kPoses[record::Pose()], "WHAT THE DUMMY DOES WHEN LEFT ALONE"});
        rows.push_back({kBlock, "BLOCK", kBlocks[int(framedata::BlockSetting())],
                        "AFTER FIRST HIT: ONLY A REAL COMBO KEEPS HITTING.  LOW: IT CROUCHES AND BLOCKS"});
        rows.push_back({kTech, "TECH ROLL", kTechs[int(framedata::TechSetting())],
                        "HOW THE DUMMY ROLLS OUT OF A KNOCKDOWN"});
        if (g_health_offered.load())
            rows.push_back({kHealth, "HEALTH", g_health.load() ? "REFILL" : "NORMAL",
                            "REFILL: BOTH FIGHTERS ARE FULL AGAIN A MOMENT AFTER A COMBO"});
        char slot[32];
        if (rec.length[rec.slot]) std::snprintf(slot, sizeof slot, "%d  (%.1f S)", rec.slot + 1, rec.length[rec.slot] / 60.0);
        else std::snprintf(slot, sizeof slot, "%d  (EMPTY)", rec.slot + 1);
        rows.push_back({kSlot, "RECORDING SLOT", slot, "EIGHT SLOTS OF UP TO 30 SECONDS, KEPT FOR THIS DUMMY FIGHTER"});
        rows.push_back({kRecord, rec.state == 1 ? "STOP RECORDING" : "RECORD THE DUMMY", "",
                        "YOUR CONTROLLER MOVES THE DUMMY WHILE IT RECORDS.  BACK STOPS IT"});
        bool any = false;
        for (uint32_t n : rec.length) any = any || n;
        rows.push_back({kPlay, rec.state == 2 ? "STOP PLAYBACK" : "PLAY RECORDING", "",
                        "THE DUMMY DOES WHAT WAS RECORDED.  BACK STOPS IT",
                        rec.state == 2 || rec.length[rec.slot] || (rec.mode == 2 && any)});
        rows.push_back({kMode, "PLAYBACK", kModes[rec.mode % 3], "ONCE, AGAIN AND AGAIN, OR ANY RECORDED SLOT AT RANDOM"});
        rows.push_back({kClear, "CLEAR SLOT", "", "EMPTIES THE CHOSEN SLOT", rec.state == 0 && rec.length[rec.slot] > 0});
    }
    rows.push_back({kFrameData, "FRAME DATA", OnOff(framedata::IsShown()),
                    "STARTUP, ACTIVE AND RECOVERY FRAMES OF YOUR LAST ATTACK, AND ITS ADVANTAGE"});
    if (!g_own_inputs.load())
        rows.push_back({kHistory, "INPUT HISTORY", OnOff(g_history.load()), "YOUR LAST INPUTS AT THE LEFT OF THE SCREEN"});
    rows.push_back({kHint, "MENU HINT", OnOff(g_hint.load()), "THE LINE THAT SAYS HOW TO OPEN THIS MENU"});
    return rows;
}

void Close(const char* why) {
    if (!g_open.exchange(false)) return;
    LOGR("practice: options closed (%s)", why);
    Save(Snapshot());
}

// LEFT, RIGHT or A on a row; true when the page closes for it
bool Change(const Row& row, int step, bool confirmed, const record::Status& rec) {
    const auto turn = [&](int now, int count) { return (now + step + count) % count; };
    switch (row.id) {
        case kPose: record::SetPose(turn(record::Pose(), record::CanJump() ? 3 : 2)); break;
        case kBlock: framedata::SetBlock(framedata::Block(turn(int(framedata::BlockSetting()), 5))); break;
        case kTech: framedata::SetTech(framedata::Tech(turn(int(framedata::TechSetting()), 5))); break;
        case kHealth: g_health = !g_health.load(); break;
        case kSlot: record::Do(step > 0 ? record::Ask::NextSlot : record::Ask::PrevSlot); break;
        case kMode: record::Do(step > 0 ? record::Ask::NextMode : record::Ask::PrevMode); break;
        case kFrameData: framedata::SetShown(!framedata::IsShown()); break;
        case kHistory: g_history = !g_history.load(); break;
        case kHint: g_hint = !g_hint.load(); break;
        case kRecord:
            if (!confirmed) return false;
            record::Do(rec.state == 1 ? record::Ask::Stop : record::Ask::Record);
            std::snprintf(g_note, sizeof g_note, "%s", rec.state == 1 ? "" : "RECORDING STARTS WHEN YOU RESUME");
            LOGR("practice: %s", rec.state == 1 ? "STOP RECORDING" : "RECORD THE DUMMY");
            return true;
        case kPlay:
            if (!confirmed) return false;
            record::Do(rec.state == 2 ? record::Ask::Stop : record::Ask::Play);
            std::snprintf(g_note, sizeof g_note, "%s", rec.state == 2 ? "" : "PLAYBACK STARTS WHEN YOU RESUME");
            LOGR("practice: %s", rec.state == 2 ? "STOP PLAYBACK" : "PLAY RECORDING");
            return true;
        case kClear:
            if (confirmed) record::Do(record::Ask::Clear);
            if (confirmed) LOGR("practice: CLEAR SLOT %d", rec.slot + 1);
            return false;
    }
    // the row's new value, for the log (tests read it)
    for (const Row& r : Rows(g_where.load(), record::Now()))
        if (r.id == row.id) LOGR("practice: %s = %s", r.label.c_str(), r.id == kSlot || r.id == kMode ? "(next)" : r.value.c_str());
    return false;
}

void Page(int where, int backs) {
    const record::Status rec = record::Now();
    const std::vector<Row> rows = Rows(where, rec);
    g_menu.title = "PRACTICE OPTIONS";
    g_menu.scale = rows.size() > 6 ? 0.6f : 0.8f;
    g_menu.veil = 0.9f;
    g_menu.items.clear();
    g_menu.cursor = 0;
    for (size_t i = 0; i < rows.size(); i++) {
        g_menu.items.push_back({rows[i].label, rows[i].enabled, rows[i].value});
        if (rows[i].id == g_cursor) g_menu.cursor = int(i);
    }
    // a row that just greyed out under the cursor (CLEAR SLOT, done): the nearest row above that can be chosen
    while (g_menu.cursor > 0 && !rows[size_t(g_menu.cursor)].enabled) g_menu.cursor--;
    const uint32_t pressed = menu::Pressed();
    const int chosen = menu::Navigate(g_menu, pressed);
    const Row& row = rows[size_t(std::clamp(g_menu.cursor, 0, int(rows.size()) - 1))];
    g_cursor = row.id;
    // the row under the cursor shows that LEFT and RIGHT change it
    if (!row.value.empty()) g_menu.items[size_t(g_menu.cursor)].value = "<  " + row.value + "  >";
    g_menu.footer = {row.help, "LEFT / RIGHT  CHANGE        A  SELECT        B  BACK        START  RESUME"};
    bool close = false;
    if (row.enabled) {
        if (chosen >= 0) close = Change(row, 1, true, rec);
        else if (pressed & menu::kRight) close = Change(row, 1, false, rec);
        else if (pressed & menu::kLeft) close = Change(row, -1, false, rec);
    }
    if (close) Close("an action");
    else if (backs || (pressed & menu::kBack)) Close("back");
    else menu::Draw(g_menu);
}

// ---- the small overlays ----
void Line(const char* text, float y_part, bool above) {
    const ImGuiIO& io = ImGui::GetIO();
    ImFont* font = framedata::OverlayFont() ? framedata::OverlayFont() : ImGui::GetFont();
    const float size = std::max(13.0f, io.DisplaySize.y / 38.0f);
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    const float x = std::floor((io.DisplaySize.x - extent.x) / 2);
    const float y = std::floor(io.DisplaySize.y * y_part - (above ? extent.y : 0));
    const float pad = size * 0.4f;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(ImVec2(x - pad, y - pad / 2), ImVec2(x + extent.x + pad, y + extent.y + pad / 2),
                        IM_COL32(0, 0, 0, 140), pad / 2);
    draw->AddText(font, size, ImVec2(x, y), IM_COL32(215, 210, 200, 255), text);
}

void DrawHistory() {
    std::vector<Step> steps;
    {
        std::lock_guard<std::mutex> lock(g_steps_lock);
        steps = g_steps;
    }
    const ImGuiIO& io = ImGui::GetIO();
    const app::Rect frame = app::FrameRect(io.DisplaySize.x, io.DisplaySize.y);
    ImFont* font = framedata::OverlayFont() ? framedata::OverlayFont() : ImGui::GetFont();
    const float size = std::max(13.0f, frame.h / 34.0f), line = size * 1.25f;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    static const char* const names[8] = {"A", "B", "X", "Y", "BK", "WH", "LT", "RT"};
    float y = frame.y + frame.h * 0.30f;
    const float x = frame.x + frame.w * 0.02f;
    int shown = 0;
    for (size_t i = steps.size(); i-- > 0 && shown < 12;) {
        const Step& s = steps[i];
        if (!s.dir && !s.buttons) continue;  // nothing held: only parts the steps
        draw->AddRectFilled(ImVec2(x - size * 0.3f, y), ImVec2(x + size * 8.5f, y + line), IM_COL32(0, 0, 0, 120));
        char frames[8];
        std::snprintf(frames, sizeof frames, "%u", s.frames);
        draw->AddText(font, size, ImVec2(x, y + size * 0.1f), IM_COL32(150, 150, 150, 255), frames);
        float at = x + size * 2.2f;
        if (s.dir) {
            // an arrow the way the stick or the d-pad points
            const float dx = float(!!(s.dir & kPadRight) - !!(s.dir & kPadLeft)), dy = float(!!(s.dir & kPadDown) - !!(s.dir & kPadUp));
            const float len = (dx != 0 && dy != 0) ? 0.7071f : 1.0f, ux = dx * len, uy = dy * len, r = size * 0.42f;
            const ImVec2 c(at + size * 0.5f, y + line * 0.5f), tip(c.x + ux * r, c.y + uy * r);
            const ImU32 white = IM_COL32(240, 240, 240, 255);
            draw->AddLine(ImVec2(c.x - ux * r, c.y - uy * r), tip, white, std::max(1.5f, size * 0.12f));
            draw->AddTriangleFilled(ImVec2(tip.x + ux * r * 0.35f, tip.y + uy * r * 0.35f),
                                    ImVec2(tip.x - ux * r * 0.6f - uy * r * 0.55f, tip.y - uy * r * 0.6f + ux * r * 0.55f),
                                    ImVec2(tip.x - ux * r * 0.6f + uy * r * 0.55f, tip.y - uy * r * 0.6f - ux * r * 0.55f), white);
        }
        at += size * 1.4f;
        std::string held;
        for (int b = 0; b < 8; b++)
            if (s.buttons & (1u << b)) held += (held.empty() ? "" : "+") + std::string(names[b]);
        if (!held.empty()) draw->AddText(font, size, ImVec2(at, y + size * 0.1f), IM_COL32(255, 228, 150, 255), held.c_str());
        y += line;
        shown++;
    }
}

}  // namespace

void Pad(int port, input::Pad& pad) {
    if (port < 0 || port > 3) return;
    static bool back_was[4] = {};
    const bool alone = framedata::PracticeFight();
    const bool online = !alone && framedata::OnlinePractice();
    if (!alone && !online) {
        if (port == 0) g_where = 0;
        back_was[port] = false;
        return;
    }
    const bool paused = record::GamePaused();
    if (port == 0) {
        g_where = alone ? 1 : 2;
        g_paused = paused;
    }
    const bool back = (pad.buttons & kPadBack) != 0, back_new = back && !back_was[port];
    back_was[port] = back;
    const uint32_t bit = 1u << port;
    if (!paused) {
        g_release &= ~bit;
        // in the fight BACK stops a recording or a playback (a recording gives the dummy everything but START and BACK)
        // (and BACK stays taken until it is let go: held on, it is no LAUNCHER OPTIONS press, online.h)
        static bool used[4] = {};
        if (alone && back_new && record::Now().state) {
            record::Do(record::Ask::Stop);
            used[port] = true;
        }
        if (!back) used[port] = false;
        if (used[port]) pad.buttons &= ~kPadBack;
        if (port == 0) History(pad);
        return;
    }
    // The pause menu is up. The page is steered by the pad as it is here, a test's scripted presses with it (the
    // menu's own feed at the top of the pad hook has the controller alone); BACK is the page's, never the game's.
    menu::Feed(port, pad);
    if (back_new) g_backs++;
    pad.buttons &= ~kPadBack;
    if (g_open.load()) {
        g_release |= bit;
        Hide(pad, true);  // START goes through: the game resumes, and the page closes with its pause menu
    } else if (g_release.load() & bit) {
        // the button that closed the page is still down: not the pause menu's until it is let go
        if (Idle(pad)) g_release &= ~bit;
        else Hide(pad, false);
    }
}

void Ui(double) {
    static const bool loaded = (Load(), true);
    (void)loaded;
    static int was_where = 0;
    static Clock::time_point fight_since;
    const int where = g_where.load();
    const bool paused = g_paused.load();
    const int backs = g_backs.exchange(0);
    if (where && !was_where) fight_since = Clock::now();
    was_where = where;
    if (!where || !paused) {
        Close(!where ? "the fight is over" : "the game resumed");
        if (!paused) g_note[0] = 0;
    } else if (!g_open.load() && backs) {
        g_open = true;
        g_note[0] = 0;
        menu::Rearm(0.15);
        LOGR("practice: options opened (%s)", where == 1 ? "practice" : "Online Practice");
        return;
    }
    if (!where) return;
    if (g_open.load()) {
        Page(where, backs);
        return;
    }
    if (paused) {
        if (g_note[0]) Line(g_note, 0.90f, true);
        if (g_hint.load()) Line("BACK: PRACTICE OPTIONS", 0.95f, true);
        return;
    }
    if (g_hint.load() && Clock::now() - fight_since < std::chrono::seconds(8))
        Line("START, THEN BACK: PRACTICE OPTIONS", 0.225f, false);
    if (g_history.load() && !g_own_inputs.load()) DrawHistory();
    // what a key changed (F6 to F12) is saved too, a moment later
    if (Clock::now() >= g_next_save) {
        g_next_save = Clock::now() + std::chrono::seconds(2);
        const Saved now = Snapshot();
        if (!g_have_saved) g_saved = now, g_have_saved = true;
        else if (!(now == g_saved)) Save(now);
    }
}

void OwnInputDisplay() { g_own_inputs = true; }

bool RefillHealth() {
    g_health_offered = true;
    return g_health.load() && framedata::PracticeFight();
}

}  // namespace mk3d::practice
