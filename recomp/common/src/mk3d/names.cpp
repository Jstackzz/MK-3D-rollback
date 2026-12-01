// The players' names over an online fight (names.h). The game's adapter says at the top of every frame, on the main
// thread, whether the fight's HUD is up and where its bars are; the overlay draws from that copy on the render path with
// the runtime's UI lock held, in the frame's place in the window (app::FrameRect: the whole window when the picture is
// stretched to fill the screen, else centred at 16:9 when app::Widescreen(), at 4:3 when not).
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "mk3d/names.h"

#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "app/app.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/game.h"
#include "mk3d/link.h"
#include "mk3d/menu.h"
#include "mk3d/ranks.h"
#include "mk3d/online.h"
#include "mk3d/rematch.h"

namespace mk3d::names {
namespace {

constexpr float kFontPixels = 64.0f;  // the atlas' size: sharp up to a 4K frame
// the names' line height in the frame's 480 lines: capitals 10 lines tall, as the games' own fighter names
constexpr float kTextHeight = 19.0f;
// A fight's HUD comes in with its bars growing out from the timer (Deception's wait there a moment first): the names
// show once each has room beside the timer and their place has held still a few frames, then fade in.
constexpr float kMinRoom = 40.0f;  // frame pixels
constexpr int kSettleFrames = 3;
constexpr int kFadeInFrames = 15;

Adapter g_game{};
std::mutex g_lock;
std::string g_match[2], g_test[2];  // the match's (the link's), the test switch's
bool g_up = false;                  // the names show this frame (main thread, copied under g_lock)
Place g_place;
ImFont* g_font = nullptr;
// main thread only
Place g_last;
int g_still = 0;  // frames the place has held still
int g_shown = 0;  // frames since the names came up, 0: not up

bool Near(float a, float b) { return std::fabs(a - b) < 0.25f; }

void FrameStart(uint64_t) {
    Place p;
    bool up = g_game.place && g_game.place(p);
    if (up && (p.p1_end - p.p1_start < kMinRoom || p.p2_end - p.p2_start < kMinRoom)) up = false;
    if (!up) {
        g_still = g_shown = 0;
    } else {
        const bool still = Near(p.p1_start, g_last.p1_start) && Near(p.p1_end, g_last.p1_end) &&
                           Near(p.p2_start, g_last.p2_start) && Near(p.p2_end, g_last.p2_end) && Near(p.y, g_last.y);
        g_still = still ? g_still + 1 : 0;
        if (g_shown || g_still >= kSettleFrames) g_shown = std::min(g_shown + 1, kFadeInFrames);
        up = g_shown > 0;
        p.shade *= float(g_shown) / kFadeInFrames;
    }
    g_last = p;
    std::lock_guard<std::mutex> lock(g_lock);
    g_up = up;
    if (up) g_place = p;
}

float F32(uint32_t address) {
    const uint32_t v = kernel::R32(address);
    float f;
    std::memcpy(&f, &v, sizeof f);
    return f;
}

}  // namespace

void Install(const Adapter& adapter) {
    g_game = adapter;
    if (const char* v = Env("TEST_NAMES"); v && *v) {
        const char* bar = std::strchr(v, '|');
        g_test[0] = bar ? std::string(v, bar) : std::string(v);
        g_test[1] = bar ? std::string(bar + 1) : std::string();
    }
    OnFrameStart(&FrameStart);
}

bool PlaceAboveBars(const BarQuads& bars, Place& out) {
    const float width = float(kernel::R32(bars.hud_width));
    if (width < 320 || width > 2048) return false;
    float x[2] = {}, top = -FLT_MAX;
    for (int side = 0; side < 2; side++) {
        const uint32_t obj = kernel::R32(bars.back[side]);
        if (!obj || !mem::IsCommitted(obj) || kernel::R32(obj + 4) != kernel::R32(bars.back[side] + 4)) return false;
        const uint32_t quad = kernel::R32(obj + 0x34);
        if (!quad || !mem::IsCommitted(quad) || !mem::IsCommitted(quad + 0x40)) return false;
        float lo = FLT_MAX, hi = -FLT_MAX, high = -FLT_MAX;
        for (uint32_t corner = 0; corner < 4; corner++) {
            const float cx = F32(quad + corner * 0x14), cy = F32(quad + corner * 0x14 + 4);
            lo = std::min(lo, cx);
            hi = std::max(hi, cx);
            high = std::max(high, cy);
        }
        const float ox = float(int32_t(kernel::R32(obj + 0x14))), oy = float(int32_t(kernel::R32(obj + 0x18)));
        x[side] = (side == 0 ? lo + bars.inset : hi - bars.inset) + ox;
        top = std::max(top, high + oy);
    }
    const float k = 640.0f / width;
    out.p1_start = x[0] * k;
    out.p1_end = (width / 2 - bars.clear) * k;
    out.p2_start = (width / 2 + bars.clear) * k;
    out.p2_end = x[1] * k;
    out.y = 480.0f - (top + bars.above);
    return out.y > 0;  // slid off the top with the HUD
}

float ShadeUnder(const FadeBoxes& boxes) {
    constexpr uint32_t kFifty = 0x42480000, kForty = 0x42200000;  // 50.0f, 40.0f
    int darkest = 0;
    for (const uint32_t head : boxes.lists) {
        if (!head) continue;
        uint32_t node = kernel::R32(head);
        for (int n = 0; node && n < 4096; n++) {
            if (!mem::IsCommitted(node) || !mem::IsCommitted(node + 0x13)) break;
            const uint32_t obj = kernel::R32(node);
            if (obj && mem::IsCommitted(obj) && mem::IsCommitted(obj + boxes.scale + 7) &&
                kernel::R32(node + 0x10) == kernel::R32(obj + 4) && int32_t(kernel::R32(obj + 0x14)) == -50 &&
                int32_t(kernel::R32(obj + 0x18)) == -50 && kernel::R32(obj + boxes.scale) == kFifty &&
                kernel::R32(obj + boxes.scale + 4) == kForty) {
                const uint32_t corners = kernel::R32(obj + boxes.corners);
                if (corners && mem::IsCommitted(corners) && mem::IsCommitted(corners + boxes.alpha))
                    darkest = std::max<int>(darkest, kernel::G<uint8_t>(corners + boxes.alpha));
            }
            node = kernel::R32(node + 4);
        }
    }
    return 1.0f - float(darkest) / 255.0f;
}

void SetPlayers(const std::string& p1, const std::string& p2) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_match[0] = p1;
    g_match[1] = p2;
}

void Window(void*) {
    // before the renderer builds the font atlas: Segoe UI Black Italic, heavy and slanted like the games' own HUD
    // lettering, else Bold Italic, else Bold; the runtime's default kept first
    ImGuiIO& io = ImGui::GetIO();
    if (io.Fonts->Fonts.empty()) io.Fonts->AddFontDefault();
    menu::LoadFont();  // the in-game menus' lettering (menu.h)
    char dir[MAX_PATH];
    const UINT n = GetWindowsDirectoryA(dir, MAX_PATH);
    if (!n || n >= MAX_PATH - 32) return;
    for (const char* file : {"seguibli.ttf", "segoeuiz.ttf", "segoeuib.ttf"}) {
        char path[MAX_PATH];
        std::snprintf(path, sizeof path, "%s\\Fonts\\%s", dir, file);
        if (GetFileAttributesA(path) == INVALID_FILE_ATTRIBUTES) continue;
        if ((g_font = io.Fonts->AddFontFromFileTTF(path, kFontPixels))) break;
    }
}

namespace {

// F3 in a game a launcher runs (captures on): for a few seconds, a line saying that what is on screen was saved and goes
// to the developers (the runtime's capture saves it under the session, the launcher's ReportSender sends it)
void ReportNotice() {
    static const bool captures = [] {
        const char* dir = std::getenv("XBE_CAPTURE_DIR");
        return dir && *dir;
    }();
    static double until = 0;
    if (!captures) return;
    const double now = ImGui::GetTime();
    if (ImGui::IsKeyPressed(ImGuiKey_F3, false)) until = now + 5.0;
    if (now >= until) return;
    const char* text = "F3: what is on screen was saved; the launcher sends it to the developers with your log";
    const ImGuiIO& io = ImGui::GetIO();
    ImFont* font = g_font ? g_font : ImGui::GetFont();
    const float size = std::max(14.0f, io.DisplaySize.y / 40.0f);
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    const float pad = size / 3, x = std::floor((io.DisplaySize.x - extent.x) / 2), y = std::floor(size);
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(ImVec2(x - pad, y - pad), ImVec2(x + extent.x + pad, y + extent.y + pad), IM_COL32(0, 0, 0, 190),
                        pad);
    draw->AddText(font, size, ImVec2(x, y), IM_COL32(255, 255, 255, 255), text);
}

// A game the launcher started for a match, while it boots: its window stays black until the game's main menu is up (some
// 11 s on a fast PC, more on a slow one or from a cloud folder), and players closed it for a broken one (2026-11-23).
// A line in the middle says it is loading and that the match starts by itself.
void LoadingNotice() {
    if (!link::Booting()) return;
    const char* text = "Loading the game for your match... it starts by itself";
    const ImGuiIO& io = ImGui::GetIO();
    ImFont* font = g_font ? g_font : ImGui::GetFont();
    const float size = std::max(16.0f, io.DisplaySize.y / 30.0f);
    const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    const float x = std::floor((io.DisplaySize.x - extent.x) / 2), y = std::floor((io.DisplaySize.y - extent.y) / 2);
    // the dots after "Loading" come and go, so it plainly runs; on a dark box, readable over the game's boot screens
    const int dots = int(ImGui::GetTime() * 2.0) % 4;
    std::string shown = std::string("Loading the game for your match") + std::string(size_t(dots), '.');
    shown += std::string(size_t(3 - dots), ' ') + " it starts by itself";
    const float pad = size / 2;
    ImDrawList* draw = ImGui::GetForegroundDrawList();
    draw->AddRectFilled(ImVec2(x - pad, y - pad), ImVec2(x + extent.x + pad, y + extent.y + pad), IM_COL32(0, 0, 0, 200),
                        pad / 2);
    draw->AddText(font, size, ImVec2(x, y), IM_COL32(235, 235, 235, 255), shown.c_str());
}

}  // namespace

ImFont* Font() { return g_font; }

void Ui(double) {
    ReportNotice();
    LoadingNotice();
    rematch::Ui();  // between two matches of a series: the after-match menu, over the game (rematch.h)
    online::Ui();   // the game's own online menu (online.h)
    std::string names[2];
    Place p;
    {
        std::lock_guard<std::mutex> lock(g_lock);
        const std::string* source = g_match[0].empty() && g_match[1].empty() ? g_test : g_match;
        if (!g_up || (source[0].empty() && source[1].empty())) return;
        names[0] = source[0];
        names[1] = source[1];
        p = g_place;
    }
    ranks::KeepClear(p.p1_end, p.p2_start);  // the rank badges beside the timer (ranks.h)
    const ImGuiIO& io = ImGui::GetIO();
    // the frame's place in the window, as the runtime's blit puts it (gpu/d3d12.cpp BlitFrame): the whole window when the
    // picture is stretched to fill it
    const app::Rect frame = app::FrameRect(io.DisplaySize.x, io.DisplaySize.y);
    const float fw = frame.w, fh = frame.h, fx = frame.x, fy = frame.y;
    const float sx = fw / 640.0f, sy = fh / 480.0f;
    ImFont* font = g_font ? g_font : ImGui::GetFont();
    const int alpha = int(std::lround(255.0f * std::clamp(p.shade, 0.0f, 1.0f)));
    if (alpha == 0) return;
    ImDrawList* draw = ImGui::GetBackgroundDrawList();  // under any ImGui window (the frame data panel)
    for (int side = 0; side < 2; side++) {
        if (names[side].empty()) continue;
        const char* text = names[side].c_str();
        float size = kTextHeight * sy;
        ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
        // a long name (16 wide letters) shrinks to its room rather than run into the timer
        const float room = (side == 0 ? p.p1_end - p.p1_start : p.p2_end - p.p2_start) * sx;
        if (extent.x > room) {
            size *= room / extent.x;
            extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
        }
        const float outline = std::max(1.0f, size / 12.0f);
        const float x = std::floor(side == 0 ? fx + p.p1_start * sx : fx + p.p2_end * sx - extent.x);
        const float y = std::floor(fy + p.y * sy - extent.y);  // standing on the line
        // a dark outline, then the letters: readable over any arena, like the games' own outlined HUD lettering; both
        // fade with the game's screen
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                if (dx || dy)
                    draw->AddText(font, size, ImVec2(x + dx * outline, y + dy * outline),
                                  IM_COL32(0, 0, 0, alpha * 230 / 255), text);
        draw->AddText(font, size, ImVec2(x, y), IM_COL32(245, 245, 245, alpha), text);
    }
}

}  // namespace mk3d::names
