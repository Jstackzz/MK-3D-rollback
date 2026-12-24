// The game's border picture behind the frame (border.h).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "mk3d/border.h"

#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "gpu/backend.h"

namespace mk3d::border {
namespace {

constexpr uint32_t kPicture = 0x3EF;  // the renderer's picture id (online.cpp's boxes end at 0x3EE, its veil is 0x3F0)
bool g_shown = false;

}  // namespace

void Init() {
    if (const char* v = std::getenv("MK3D_BORDER"); v && !std::strcmp(v, "0")) {
        LOGR("border: off (MK3D_BORDER=0): the bars stay black");
        return;
    }
    const HMODULE exe = GetModuleHandleW(nullptr);  // this code is the executable's own
    const HRSRC res = FindResourceA(exe, "BORDER", MAKEINTRESOURCEA(10));  // RT_RCDATA
    const HGLOBAL data = res ? LoadResource(exe, res) : nullptr;
    const auto* bytes = static_cast<const uint8_t*>(data ? LockResource(data) : nullptr);
    const DWORD size = res ? SizeofResource(exe, res) : 0;
    if (!bytes || !size) {
        LOGR("border: no picture built in: the bars stay black");
        return;
    }
    gpu::SetPictureData(kPicture, std::vector<uint8_t>(bytes, bytes + size));
    gpu::SetBarsPicture(kPicture);
    g_shown = true;
    LOGR("border: the picture built in (%lu bytes) goes behind the frame where it does not fill the window", size);
}

void Ui() {
    if (!g_shown) return;
    const ImGuiIO& io = ImGui::GetIO();
    const float w = io.DisplaySize.x, h = io.DisplaySize.y;
    const app::Rect f = app::FrameRect(w, h);
    if (f.w > w - 1 && f.h > h - 1) return;  // the frame fills the window: no bars
    // a shadow on the picture along each edge of the frame that has a bar beside it: dark at the frame, gone a little
    // way out (26 lines of 1080)
    ImDrawList* draw = ImGui::GetBackgroundDrawList();
    const float reach = std::max(4.0f, h * 0.024f);
    const ImU32 dark = IM_COL32(0, 0, 0, 170), none = IM_COL32(0, 0, 0, 0);
    if (f.x >= 1) {
        const float left = std::max(0.0f, f.x - reach), right = std::min(w, f.x + f.w + reach);
        draw->AddRectFilledMultiColor({left, f.y}, {f.x, f.y + f.h}, none, dark, dark, none);
        draw->AddRectFilledMultiColor({f.x + f.w, f.y}, {right, f.y + f.h}, dark, none, none, dark);
    }
    if (f.y >= 1) {
        const float top = std::max(0.0f, f.y - reach), bottom = std::min(h, f.y + f.h + reach);
        draw->AddRectFilledMultiColor({f.x, top}, {f.x + f.w, f.y}, none, none, dark, dark);
        draw->AddRectFilledMultiColor({f.x, f.y + f.h}, {f.x + f.w, bottom}, dark, dark, none, none);
    }
}

}  // namespace mk3d::border
