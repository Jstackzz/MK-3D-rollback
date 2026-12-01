// The after-match menu, drawn over the game (rematch.h).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "mk3d/rematch.h"

#include <imgui.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <mutex>

#include "core/log.h"
#include "mk3d/menu.h"

namespace mk3d::rematch {
namespace {

using Clock = std::chrono::steady_clock;

enum { kRematch, kSelect, kLeave };
const char* const kChoices[] = {"rematch", "select", "leave"};

std::mutex g_lock;
bool g_asked = false, g_visible = false, g_curtain = false;
Prompt g_prompt;
Clock::time_point g_asked_at, g_visible_at;
std::string g_choice;
int g_cursor = kRematch;
// a choice with a fallback (a ranked set's) counts its seconds from when the menu is first seen: the match's end
// plays before it. One without (Kasual's) counts the server's time, which runs from the ask.
bool g_count_waits = false;

void Choose(int item, const char* how) {
    g_choice = kChoices[item];
    g_cursor = item;
    LOGR("rematch: %s (%s)", kChoices[item], how);
}

std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

const char* Label(const std::string& choice) {
    return choice == "rematch" ? "REMATCH" : choice == "select" ? "CHARACTER SELECT" : "MAIN MENU";
}

}  // namespace

void Ask(const Prompt& prompt) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_asked && !prompt.id.empty() && prompt.id == g_prompt.id) {  // news of the same wait: what the other took
        g_prompt.them = prompt.them;
        return;
    }
    g_prompt = prompt;
    g_asked = true;
    g_asked_at = Clock::now();
    g_count_waits = !prompt.fallback.empty() && !g_visible;
    g_choice.clear();
    g_cursor = kRematch;
    g_visible_at = Clock::now();
    LOGR("rematch: the after-match menu%s, %d s%s", prompt.can_select ? "" : " (no character select)", prompt.seconds,
         prompt.fallback.empty() ? "" : (", then " + prompt.fallback).c_str());
}

void Clear() {
    std::lock_guard<std::mutex> lock(g_lock);
    g_asked = false;
    g_prompt = Prompt{};
    g_choice.clear();
}

void SetVisible(bool visible) {
    std::lock_guard<std::mutex> lock(g_lock);
    if (visible && !g_visible) {
        g_visible_at = Clock::now();
        if (g_asked && g_count_waits) {
            g_asked_at = g_visible_at;
            g_count_waits = false;
        }
    }
    g_visible = visible;
}

std::string Choice() {
    std::lock_guard<std::mutex> lock(g_lock);
    return g_asked ? g_choice : std::string();
}

void Curtain(bool on) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_curtain = on;
}

void Ui() {
    static bool was_up = false;
    std::lock_guard<std::mutex> lock(g_lock);
    if (g_curtain) {  // the rematch: the select screen the autopilot picks on stays out of sight
        menu::Menu m;
        m.title = "REMATCH";
        m.veil = 1.0f;
        menu::Draw(m);
        was_up = false;
        return;
    }
    if (!g_asked || !g_visible) {
        was_up = false;
        return;
    }
    // a press counts once the menu has been up a moment and every button was let go: nobody chooses with the button
    // they were still mashing as the match ended
    if (!was_up) menu::Rearm(1.2);
    was_up = true;
    const auto now = Clock::now();
    const double shown = std::chrono::duration<double>(now - g_visible_at).count();
    const int left = g_prompt.seconds > 0
                         ? std::max(0, g_prompt.seconds - int(std::chrono::duration<double>(now - g_asked_at).count()))
                         : -1;
    menu::Menu m;
    m.items = {{"REMATCH"}, {"CHARACTER SELECT", g_prompt.can_select}, {"MAIN MENU"}};
    m.cursor = g_cursor;
    m.veil = 0.72f;
    const uint32_t pressed = menu::Pressed();
    if (g_choice.empty()) {
        const int taken = menu::Navigate(m, pressed);
        g_cursor = m.cursor;
        if (taken >= 0) Choose(taken, "the player's button");
        if (g_choice.empty()) {
            if (!g_prompt.test.empty() && g_prompt.test != "none" && shown > 2.0) {
                for (int i = 0; i < 3; i++)
                    if (g_prompt.test == kChoices[i] && (i != kSelect || g_prompt.can_select)) Choose(i, "test");
                if (g_choice.empty()) Choose(kRematch, "test, as it may not take character select");
            } else if (left == 0 && !g_prompt.fallback.empty()) {
                Choose(g_prompt.fallback == "select" && g_prompt.can_select ? kSelect : kRematch, "the time ran out");
            }
        }
    }
    m.cursor = g_cursor;
    m.locked = !g_choice.empty();
    const std::string them = g_prompt.opponent.empty() ? std::string("THE OTHER PLAYER") : Upper(g_prompt.opponent);
    char buf[32];
    if (g_choice == "leave") {
        m.footer.push_back("LEAVING...");
    } else {
        if (!g_prompt.them.empty()) m.footer.push_back(them + ":  " + Label(g_prompt.them));
        else m.footer.push_back(g_choice.empty() ? them + " IS CHOOSING" : "WAITING FOR " + them);
        if (g_choice.empty() && g_prompt.ranked && g_cursor == kLeave) m.footer.push_back("LEAVING NOW LOSES THE SET");
        if (left >= 0 && (g_choice.empty() || g_prompt.them.empty())) {
            std::snprintf(buf, sizeof buf, "%d", left);
            m.footer.push_back(buf);
        }
    }
    menu::Draw(m);
}

}  // namespace mk3d::rematch
