// A small menu in the game's own picture (menu.h).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "mk3d/menu.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>

#include "app/app.h"
#include "core/input.h"
#include "mk3d/names.h"

namespace mk3d::menu {
namespace {

using Clock = std::chrono::steady_clock;

// the controllers as the games' pad hooks last gave them (Feed), a mask of the controls held on each port
std::atomic<uint32_t> g_fed[4];
std::atomic<uint32_t> g_fed_more[4];  // FeedMore's
// render path only
uint32_t g_last = 0;
bool g_armed = true;
Clock::time_point g_arm_at;
ImFont* g_font = nullptr;
ImFont* g_regular = nullptr;        // RegularFont: made at 48 pixels
ImFont* g_regular_small = nullptr;  // ... at 24

// Xbox pad words (core/input.h): the d-pad's bits, A and B as analog buttons, the left stick with y up
constexpr uint16_t kPadUp = 0x01, kPadDown = 0x02, kPadLeft = 0x04, kPadRight = 0x08;
constexpr uint8_t kPressed = 0x40;
constexpr int kStick = 16000;

uint32_t Held() {
    uint32_t held = 0;
    for (const auto& port : g_fed) held |= port.load(std::memory_order_relaxed);
    for (const auto& port : g_fed_more) held |= port.load(std::memory_order_relaxed);
    // a game whose pad hook does not feed yet: A, B and X from any controller
    const uint16_t face = input::HeldOnAnyController();
    if (face & 0x1000) held |= kConfirm;
    if (face & 0x2000) held |= kBack;
    if (face & 0x4000) held |= kSquare;
    auto key = [](ImGuiKey k) { return ImGui::IsKeyDown(k); };
    if (key(ImGuiKey_UpArrow) || key(ImGuiKey_W)) held |= kUp;
    if (key(ImGuiKey_DownArrow) || key(ImGuiKey_S)) held |= kDown;
    if (key(ImGuiKey_LeftArrow) || key(ImGuiKey_A)) held |= kLeft;
    if (key(ImGuiKey_RightArrow) || key(ImGuiKey_D)) held |= kRight;
    if (key(ImGuiKey_Enter) || key(ImGuiKey_KeypadEnter) || key(ImGuiKey_Space)) held |= kConfirm;
    if (key(ImGuiKey_Escape) || key(ImGuiKey_Backspace)) held |= kBack;
    return held;
}

ImFont* Font() { return g_font ? g_font : names::Font() ? names::Font() : ImGui::GetFont(); }

// capitals set wide apart, as the games' own menu lettering: drawn a letter at a time
float TrackedWidth(ImFont* font, float size, float tracking, const std::string& text) {
    float w = 0;
    for (size_t i = 0; i < text.size(); i++)
        w += font->CalcTextSizeA(size, FLT_MAX, 0.0f, &text[i], &text[i] + 1).x + (i + 1 < text.size() ? tracking : 0);
    return w;
}

void DrawTracked(ImDrawList* draw, ImFont* font, float size, float tracking, float x, float y, ImU32 colour,
                 const std::string& text) {
    for (size_t i = 0; i < text.size(); i++) {
        const char* c = &text[i];
        // a soft shadow first: readable over a bright picture too
        draw->AddText(font, size, ImVec2(x + size * 0.05f, y + size * 0.05f), IM_COL32(0, 0, 0, (colour >> 24) * 3 / 4), c,
                      c + 1);
        draw->AddText(font, size, ImVec2(x, y), colour, c, c + 1);
        x += font->CalcTextSizeA(size, FLT_MAX, 0.0f, c, c + 1).x + tracking;
    }
}

}  // namespace

namespace {
uint32_t HeldOn(const input::Pad& pad) {
    uint32_t held = 0;
    if ((pad.buttons & kPadUp) || pad.ly > kStick) held |= kUp;
    if ((pad.buttons & kPadDown) || pad.ly < -kStick) held |= kDown;
    if ((pad.buttons & kPadLeft) || pad.lx < -kStick) held |= kLeft;
    if ((pad.buttons & kPadRight) || pad.lx > kStick) held |= kRight;
    if (pad.analog[0] > kPressed) held |= kConfirm;
    if (pad.analog[1] > kPressed) held |= kBack;
    if (pad.analog[2] > kPressed) held |= kSquare;
    return held;
}
}  // namespace

void Feed(int port, const input::Pad& pad) {
    if (port < 0 || port > 3) return;
    g_fed[port].store(HeldOn(pad), std::memory_order_relaxed);
}

void FeedMore(int port, const input::Pad& pad) {
    if (port < 0 || port > 3) return;
    g_fed_more[port].store(HeldOn(pad), std::memory_order_relaxed);
}

uint32_t Pressed() {
    const uint32_t held = Held();
    if (!g_armed) {
        if (!held && Clock::now() >= g_arm_at) g_armed = true;
        g_last = held;
        return 0;
    }
    const uint32_t pressed = held & ~g_last;
    g_last = held;
    return pressed;
}

void Rearm(double seconds) {
    g_armed = false;
    g_arm_at = Clock::now() + std::chrono::milliseconds(int(seconds * 1000));
}

int Navigate(Menu& menu, uint32_t pressed) {
    const int n = int(menu.items.size());
    if (!n || menu.locked) return -1;
    auto step = [&](int by) {
        for (int i = 0, at = menu.cursor; i < n; i++) {
            at = (at + by + n) % n;
            if (menu.items[size_t(at)].enabled) {
                menu.cursor = at;
                return;
            }
        }
    };
    if (menu.cursor < 0 || menu.cursor >= n || !menu.items[size_t(menu.cursor)].enabled) {
        menu.cursor = -1;
        step(1);  // the first enabled item
        if (menu.cursor < 0) {
            menu.cursor = 0;
            return -1;
        }
    }
    if (pressed & kUp) step(-1);
    if (pressed & kDown) step(1);
    return (pressed & kConfirm) ? menu.cursor : -1;
}

void Draw(const Menu& menu) {
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    if (menu.veil > 0)
        draw->AddRectFilled(ImVec2(0, 0), io.DisplaySize,
                            IM_COL32(7, 7, 9, int(255 * std::clamp(menu.veil, 0.0f, 1.0f))));
    const app::Rect frame = app::FrameRect(io.DisplaySize.x, io.DisplaySize.y);
    ImFont* font = Font();
    const float size = std::max(14.0f, frame.h / 21.0f) * (menu.scale > 0 ? menu.scale : 1.0f);  // an item's letters
    const float tracking = size * 0.13f, line = size * 1.5f;
    const float small = size * 0.6f, small_line = small * 1.6f, title_size = size * 1.25f;
    // the scoreboard: big gold numbers either side of a dash, the names beside them, a small line under
    const bool score = menu.score_left >= 0 && menu.score_right >= 0;
    const float num_size = size * 1.55f, name_size = size * 0.8f, gap = size * 0.9f;
    const std::string left_num = std::to_string(menu.score_left), right_num = std::to_string(menu.score_right);
    const float score_h = !score ? 0 : num_size * 1.25f + (menu.score_note.empty() ? 0 : small_line) + size * 0.7f;
    const float height = score_h + (menu.title.empty() ? 0 : title_size * 1.9f) + line * float(menu.items.size()) +
                         (menu.footer.empty() ? 0 : size * 0.5f + small_line * float(menu.footer.size()));
    const float cx = frame.x + frame.w / 2;
    float y = std::floor(frame.y + frame.h * 0.94f - height);
    // a dark band behind the lot, fading out to the sides
    float widest = TrackedWidth(font, title_size, tracking, menu.title);
    if (score) {
        const float side = std::max(TrackedWidth(font, name_size, tracking, menu.score_left_name) +
                                        TrackedWidth(font, num_size, 0, left_num),
                                    TrackedWidth(font, name_size, tracking, menu.score_right_name) +
                                        TrackedWidth(font, num_size, 0, right_num));
        widest = std::max(widest, 2 * (side + gap + size));
    }
    for (const Item& it : menu.items)
        widest = std::max(widest, TrackedWidth(font, size, tracking, it.value.empty() ? it.label : it.label + "   " + it.value));
    const float half = widest / 2 + size * 3.5f, top = y - size * 0.6f, bottom = y + height + size * 0.5f;
    const ImU32 dark = IM_COL32(0, 0, 0, 175), clear = IM_COL32(0, 0, 0, 0);
    draw->AddRectFilledMultiColor(ImVec2(cx - half, top), ImVec2(cx, bottom), clear, dark, dark, clear);
    draw->AddRectFilledMultiColor(ImVec2(cx, top), ImVec2(cx + half, bottom), dark, clear, clear, dark);
    if (score) {
        const ImU32 gold = IM_COL32(236, 196, 96, 255), names = IM_COL32(236, 228, 210, 255);
        const float lw = TrackedWidth(font, num_size, 0, left_num), name_y = y + (num_size - name_size) * 0.55f;
        DrawTracked(draw, font, num_size, 0, std::floor(cx - gap - lw), y, gold, left_num);
        DrawTracked(draw, font, num_size, 0, std::floor(cx + gap), y, gold, right_num);
        const float dash_y = y + num_size * 0.58f, dash = size * 0.32f;
        draw->AddRectFilled(ImVec2(cx - dash, dash_y), ImVec2(cx + dash, dash_y + std::max(2.0f, size * 0.07f)), gold);
        const float ln = TrackedWidth(font, name_size, tracking, menu.score_left_name);
        DrawTracked(draw, font, name_size, tracking, std::floor(cx - gap - lw - size - ln), name_y, names,
                    menu.score_left_name);
        DrawTracked(draw, font, name_size, tracking,
                    std::floor(cx + gap + TrackedWidth(font, num_size, 0, right_num) + size), name_y, names,
                    menu.score_right_name);
        y += num_size * 1.25f;
        if (!menu.score_note.empty()) {
            const float w = TrackedWidth(font, small, small * 0.08f, menu.score_note);
            DrawTracked(draw, font, small, small * 0.08f, std::floor(cx - w / 2), y, IM_COL32(200, 192, 176, 255),
                        menu.score_note);
            y += small_line;
        }
        y += size * 0.7f;
    }
    if (!menu.title.empty()) {
        const float w = TrackedWidth(font, title_size, tracking, menu.title);
        DrawTracked(draw, font, title_size, tracking, std::floor(cx - w / 2), y, IM_COL32(236, 196, 96, 255), menu.title);
        y += title_size * 1.9f;
    }
    const float pulse = menu.locked ? 0.65f + 0.35f * float(std::sin(ImGui::GetTime() * 5.0)) : 1.0f;
    for (int i = 0; i < int(menu.items.size()); i++) {
        const Item& it = menu.items[size_t(i)];
        const bool on = i == menu.cursor && it.enabled;
        const std::string text = it.value.empty() ? it.label : it.label + "   " + it.value;
        const float w = TrackedWidth(font, size, tracking, text), x = std::floor(cx - w / 2);
        const ImU32 colour = !it.enabled ? IM_COL32(96, 93, 90, 255)
                             : on        ? IM_COL32(255, 246, 222, 255)
                                         : IM_COL32(172, 166, 156, menu.locked ? 140 : 255);
        if (on) {
            // the glowing gold line under the item: bright in the middle, gone at its ends, a soft glow above it
            const float under = y + size * 1.2f, reach = w / 2 + size * 1.4f, thick = std::max(2.0f, size * 0.07f);
            const int a = int(255 * pulse), g = int(95 * pulse);
            const ImU32 gold = IM_COL32(255, 204, 96, a), gold0 = IM_COL32(255, 204, 96, 0);
            const ImU32 glow = IM_COL32(255, 180, 60, g), glow0 = IM_COL32(255, 180, 60, 0);
            const float gh = size * 0.75f;
            draw->AddRectFilledMultiColor(ImVec2(cx - reach, under - gh), ImVec2(cx, under), glow0, glow0, glow, glow0);
            draw->AddRectFilledMultiColor(ImVec2(cx, under - gh), ImVec2(cx + reach, under), glow0, glow0, glow0, glow);
            draw->AddRectFilledMultiColor(ImVec2(cx - reach, under), ImVec2(cx, under + thick), gold0, gold, gold, gold0);
            draw->AddRectFilledMultiColor(ImVec2(cx, under), ImVec2(cx + reach, under + thick), gold, gold0, gold0, gold);
        }
        DrawTracked(draw, font, size, tracking, x, y, colour, text);
        y += line;
    }
    if (!menu.footer.empty()) y += size * 0.5f;
    for (const std::string& text : menu.footer) {
        const float w = TrackedWidth(font, small, small * 0.08f, text);
        DrawTracked(draw, font, small, small * 0.08f, std::floor(cx - w / 2), y, IM_COL32(200, 192, 176, 255), text);
        y += small_line;
    }
}

void Text(const std::string& text, float x, float y, int align, float size, uint32_t argb) {
    const ImGuiIO& io = ImGui::GetIO();
    const app::Rect frame = app::FrameRect(io.DisplaySize.x, io.DisplaySize.y);
    ImFont* font = Font();
    const float k = frame.h / 480.0f, px = size * k, tracking = px * 0.1f;
    const float w = TrackedWidth(font, px, tracking, text);
    const float left = frame.x + x * (frame.w / 640.0f) - (align == 1 ? w / 2 : align == 2 ? w : 0);
    const ImU32 colour = IM_COL32((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF, argb >> 24);
    DrawTracked(ImGui::GetForegroundDrawList(), font, px, tracking, std::floor(left), std::floor(frame.y + y * k), colour,
                text);
}

void Rect(float x0, float y0, float x1, float y1, uint32_t argb) {
    const ImGuiIO& io = ImGui::GetIO();
    const app::Rect frame = app::FrameRect(io.DisplaySize.x, io.DisplaySize.y);
    const float kx = frame.w / 640.0f, ky = frame.h / 480.0f;
    ImGui::GetForegroundDrawList()->AddRectFilled(
        ImVec2(frame.x + x0 * kx, frame.y + y0 * ky), ImVec2(frame.x + x1 * kx, frame.y + y1 * ky),
        IM_COL32((argb >> 16) & 0xFF, (argb >> 8) & 0xFF, argb & 0xFF, argb >> 24));
}

void Veil(float amount) {
    if (amount <= 0) return;
    ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2(0, 0), ImGui::GetIO().DisplaySize,
                                                  IM_COL32(7, 7, 9, int(255 * std::clamp(amount, 0.0f, 1.0f))));
}

void LoadFont() {
    // Palatino, else Georgia, else Times New Roman: serif capitals, as the newer games' menus. Windows has all three.
    ImGuiIO& io = ImGui::GetIO();
    if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();
    char dir[MAX_PATH];
    const UINT n = GetWindowsDirectoryA(dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 32) return;
    for (const char* file : {"pala.ttf", "georgia.ttf", "times.ttf"}) {
        char path[MAX_PATH];
        std::snprintf(path, sizeof path, "%s\\Fonts\\%s", dir, file);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
        if ((g_font = io.Fonts->AddFontFromFileTTF(path, 56.0f))) break;
    }
    // the regular font: Segoe UI (the old launcher's text, launcher/src/Style.cpp), else Arial, else Tahoma. Made at
    // 24 pixels (a 1080p window's chat lines are about 22) and at 48 (a 4K window's), each drawn near the size made
    for (const char* file : {"segoeui.ttf", "arial.ttf", "tahoma.ttf"}) {
        char path[MAX_PATH];
        std::snprintf(path, sizeof path, "%s\\Fonts\\%s", dir, file);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
        if ((g_regular = io.Fonts->AddFontFromFileTTF(path, 48.0f))) {
            g_regular_small = io.Fonts->AddFontFromFileTTF(path, 24.0f);
            break;
        }
    }
}

ImFont* RegularFont(float px) {
    if (px > 0 && px <= 27 && g_regular_small) return g_regular_small;
    return g_regular ? g_regular : ImGui::GetFont();
}

}  // namespace mk3d::menu
