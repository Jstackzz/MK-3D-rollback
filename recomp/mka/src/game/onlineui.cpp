// Armageddon's ONLINE entry and its online menu's drawing (mk3d/online.h), for a game the launcher's PLAY started
// (MK3D_MENUS=1). As Deception's (the same screen engine a game on):
//
// The main menu's XBOX LIVE entry reads ONLINE: every text of a screen is looked up by its key in the screen's string
// table (sub_001D9780, thiscall, key on the stack), and the answer for that entry's key is ours. Confirming it runs
// the screen script's event 0x1389 with the menu action 0x13 in the screen handler sub_001D8020 (thiscall, the event
// its second argument): the action through sub_001D9530, a fade, and the screen's end, after which the main menu task
// starts Xbox Live's sign-in. For that confirmation the handler is not run at all: the main menu stays up and idle,
// and the online menu opens.
//
// Behind the menu is the main menu's own scene, made again with nothing written in it (every text its screen looks up
// is empty meanwhile). The menu's text is the game's own: text objects in its menu font (sub_000934E0 and its right
// aligned and centred twins, font 9 of the table at 0x54D708, MINIONCOND_18), in a group of ours, made again whenever
// what the menu shows changes. Its sounds are the menus' own (sub_001D9480, the UI sound table 0x55F968).
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/events.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "mk3d/online.h"

X86_EXTERN_FUNC(__imp__sub_001D9780);
X86_EXTERN_FUNC(__imp__sub_001D8020);

namespace mka {
extern int g_action_override;  // events.cpp: the autopilot's requested action (-1 none)
}

namespace mka::onlineui {
namespace {

constexpr uint32_t kTextLeft = 0x934E0, kTextRight = 0x93550, kTextCentre = 0x935C0;  // (group, font, text, x, y, priority)
constexpr uint32_t kDeleteTexts = 0x93EC0;  // (group)
constexpr uint32_t kUiSound = 0x1D9480;     // (index into the UI sound table)
constexpr uint32_t kStateSwitch = 0x19CA30;  // (priority, task)
constexpr uint32_t kScreenWidth = 0x831E1C;
constexpr uint32_t kGroup = 0x9A6C;  // our text objects
constexpr uint32_t kFontMenu = 9;
constexpr uint32_t kColour = 0x3C + 0x2D * 4;
constexpr int kLine = 22;  // the menu font's height in the 480 lines
constexpr uint32_t kSlots = 96, kSlotBytes = 192;
constexpr uint32_t kMenuConfirm = 0x1389;  // the screen script's event: a menu action
constexpr uint32_t kActionLive = 0x13;     // the XBOX LIVE entry's

std::vector<uint32_t> g_objects;  // our text objects, as made (main thread)
uint32_t g_pool = 0;     // guest memory for the texts
uint32_t g_strings = 0;  // and for the entry's label
constexpr uint32_t kLiveVariable = 0x1FA9;  // the main menu script's variable: Xbox Live can be entered
bool g_live_question = false;               // the script is asking about it now
bool g_blank = false;    // the main menu's screen is made with no text in it (the online menu's backdrop)

uint32_t Guest(uint32_t& pool, uint32_t size) {
    if (!pool) {
        pool = mem::AllocSystem(size);
        if (pool) std::memset(kernel::HostPtr(pool), 0, size);
    }
    return pool;
}

uint32_t Label(int slot, const char* text) {
    const uint32_t at = Guest(g_strings, 4 * 128);
    if (!at) return 0;
    char* p = static_cast<char*>(kernel::HostPtr(at + uint32_t(slot) * 128));
    if (!*p) std::snprintf(p, 128, "%s", text);
    return at + uint32_t(slot) * 128;
}

// the frame's width (640, or wider in 16:9), whose middle the menu's 640 lines across are in (Show): where the
// opponent's rank badge and the grids' lines go (mk3d/online.h)
float FrameWidth() {
    const uint32_t w = mem::IsCommitted(kScreenWidth) ? kernel::R32(kScreenWidth) : 640;
    return w >= 640 && w <= 2000 ? float(w) : 640.0f;
}

void Hide(X86Context& ctx) {
    kernel::CallGuest(ctx, kDeleteTexts, {kGroup});
    g_objects.clear();
}

void Show(X86Context& ctx, const std::vector<mk3d::online::Text>& lines) {
    if (!Guest(g_pool, kSlots * kSlotBytes)) return;
    // over the main menu: its idle count (0x5B894C, 60 s of frames, counted down while no controller is used: ours
    // are kept from the game) would start the attract demo behind the menu
    if (g_blank && kernel::R32(kMainTask) == kMainMenuTask) kernel::W32(0x5B894C, 0xE10);
    static const int test_flip = std::getenv("MKA_TEST_ONLINE_Y") ? std::atoi(std::getenv("MKA_TEST_ONLINE_Y")) : 1;
    kernel::CallGuest(ctx, kDeleteTexts, {kGroup});
    g_objects.clear();
    const int shift = (int(kernel::R32(kScreenWidth)) - 640) / 2;
    const size_t n = std::min<size_t>(lines.size(), kSlots);
    for (size_t i = 0; i < n; i++) {
        const mk3d::online::Text& t = lines[i];
        const uint32_t at = g_pool + uint32_t(i) * kSlotBytes;
        std::snprintf(static_cast<char*>(kernel::HostPtr(at)), kSlotBytes, "%s", t.s.c_str());
        const uint32_t make = t.align == 1 ? kTextCentre : t.align == 2 ? kTextRight : kTextLeft;
        const int y = test_flip ? 480 - int(t.y) - kLine : int(t.y);
        const uint32_t obj =
            kernel::CallGuest(ctx, make, {kGroup, kFontMenu, at, uint32_t(int(t.x) + shift), uint32_t(y), 1});
        // the object's text layout is at +0x3C; its word 0x2D (set to white as it is made, sub_00369DB0) is the colour
        if (obj && mem::IsCommitted(obj + kColour)) kernel::W32(obj + kColour, t.argb);
        if (obj) g_objects.push_back(obj);
    }
}

void Sound(X86Context& ctx, int which) {
    static const uint32_t index[] = {0, 1, 2, 2};  // move, confirm, back, refused
    kernel::CallGuest(ctx, kUiSound, {index[which & 3]});
}

void Backdrop(X86Context& ctx, bool ours) {
    g_blank = ours;
    if (kernel::R32(kMainTask) != kMainMenuTask) return;  // elsewhere (a match's end): the menu comes by itself
    kernel::CallGuest(ctx, kStateSwitch, {3, kMainMenuTask});
}

const bool g_installed = [] {
    // its menu font's size for the menu's grids: estimates of its letters' widths, its capitals' middle measured on
    // its captures
    constexpr mk3d::online::FontSize kFont{.line = float(kLine), .middle = 13.3f};
    mk3d::online::Install({.show = &Show,
                           .hide = &Hide,
                           .sound = &Sound,
                           .backdrop = &Backdrop,
                           .frame_width = &FrameWidth,
                           .menu = kFont,
                           .cells = kFont,
                           .title = kFont});
    return true;
}();

}  // namespace
}  // namespace mka::onlineui

// a screen's text by its key
X86_FUNC(sub_001D9780) {
    const uint32_t key = kernel::R32(ctx.esp + 4);
    __imp__sub_001D9780(ctx, base);
    if (!mk3d::online::Enabled() || !ctx.eax || !key) return;
    // Xbox Live's own "Signing In" over the main menu (from 0x516F58): nothing signs in
    static const bool no_live_text = (*static_cast<char*>(kernel::HostPtr(0x516F58)) = 0, true);
    (void)no_live_text;
    if (mka::onlineui::g_blank && kernel::R32(mka::kMainTask) == mka::kMainMenuTask) {
        ctx.eax = mka::onlineui::Label(3, " ") + 1;  // an empty text
        return;
    }
    const std::string k = kernel::ReadCString(key, 40);
    static const bool log_keys = std::getenv("MKA_TEST_STRING_KEYS") != nullptr;
    if (log_keys) LOGR("string: %s = %s", k.c_str(), kernel::ReadCString(ctx.eax, 60).c_str());
    if (k == "XBOX_LIVE") {
        if (const uint32_t ours = mka::onlineui::Label(0, "ONLINE")) ctx.eax = ours;
    }
}

// a text object is drawn: ours tells the menu, which may want the picture dimmed behind it (the object comes on
// the stack or in a register: whichever is one of ours)
X86_EXTERN_FUNC(__imp__sub_00093F50);
X86_FUNC(sub_00093F50) {
    const std::vector<uint32_t>& ours = mka::onlineui::g_objects;
    if (!ours.empty()) {
        const uint32_t seen[] = {kernel::R32(ctx.esp + 4), ctx.ecx, ctx.esi, ctx.eax, ctx.edi};
        for (uint32_t obj : seen)
            if (obj && std::find(ours.begin(), ours.end(), obj) != ours.end()) {
                mk3d::online::TextDrawBegins();
                break;
            }
    }
    __imp__sub_00093F50(ctx, base);
}

// The screen engine's text fields are text objects too: made by sub_000936A0 (group, font record, text, x, y, ...),
// their text set again by sub_00093A90 (object, font record, text). While the main menu's screen is made with
// nothing written in it (the online menu's backdrop), what its script writes by itself is empty as well: the
// profile's name stood under the menu otherwise.
X86_EXTERN_FUNC(__imp__sub_000936A0);
X86_FUNC(sub_000936A0) {
    if (mka::onlineui::g_blank && mk3d::online::Enabled() && kernel::R32(mka::kMainTask) == mka::kMainMenuTask &&
        kernel::R32(ctx.esp + 4) != mka::onlineui::kGroup)
        kernel::W32(ctx.esp + 12, mka::onlineui::Label(3, " ") + 1);
    __imp__sub_000936A0(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00093A90);
X86_FUNC(sub_00093A90) {
    const std::vector<uint32_t>& ours = mka::onlineui::g_objects;
    if (mka::onlineui::g_blank && mk3d::online::Enabled() && kernel::R32(mka::kMainTask) == mka::kMainMenuTask &&
        std::find(ours.begin(), ours.end(), kernel::R32(ctx.esp + 4)) == ours.end())
        kernel::W32(ctx.esp + 12, mka::onlineui::Label(3, " ") + 1);
    __imp__sub_00093A90(ctx, base);
}

// the scripts' comparison (a, how, b; cdecl): 0 equal, 1 not, 2 greater, 3 not less, 4 less, 5 not greater
X86_EXTERN_FUNC(__imp__sub_00337D20);
X86_FUNC(sub_00337D20) {
    const uint32_t a = kernel::R32(ctx.esp + 4), how = kernel::R32(ctx.esp + 8), b = kernel::R32(ctx.esp + 12);
    __imp__sub_00337D20(ctx, base);
    if (mka::onlineui::g_live_question) {
        static int told = 0;
        if (told++ < 6) LOGR("online: the menu script asks about Xbox Live: %u (how %u) %u = %u, answered %u", a, how, b,
                             ctx.eax, ctx.eax ? 0u : 1u);
        ctx.eax = ctx.eax ? 0 : 1;
    }
}

// the screen handler: one event of a screen's script (this, ?, event)
X86_FUNC(sub_001D8020) {
    const uint32_t event = kernel::R32(ctx.esp + 8);
    static const bool test_events = std::getenv("MKA_TEST_EVENTS") != nullptr;
    if (test_events && event && mem::IsCommitted(event + 0x3C)) {
        static uint32_t last = 0;
        const uint32_t id = kernel::R32(event + 0xC);
        if (id != 0x2AFA && id != 0x7DB && (void(last), true)) {
            last = id;
            const uint32_t list = kernel::R32(event + 0x34);
            LOGR("event: id %X  args %X: %08X %08X %08X | esp+4 %08X esp+8 %08X", id, list,
                 list && mem::IsCommitted(list + 8) ? kernel::R32(list) : 0,
                 list && mem::IsCommitted(list + 8) ? kernel::R32(list + 4) : 0,
                 list && mem::IsCommitted(list + 8) && kernel::R32(list + 4) && mem::IsCommitted(kernel::R32(list + 4) + 8)
                     ? kernel::R32(kernel::R32(list + 4) + 4) : 0,
                 kernel::R32(ctx.esp + 4), event);
        }
    }
    // the script's question before it lets the XBOX LIVE entry be confirmed: a comparison (event 0x2AF9) of its
    // variable 0x1FA9, which never passes without Xbox Live. For our entry it does (the comparison's hook below).
    if (mk3d::online::Enabled() && event && kernel::R32(event + 0xC) == 0x2AF9) {
        const uint32_t list = kernel::R32(event + 0x34);
        const uint32_t first = list && mem::IsCommitted(list + 4) ? kernel::R32(list + 4) : 0;
        if (first && mem::IsCommitted(first + 4) && kernel::R32(first + 4) == mka::onlineui::kLiveVariable) {
            mka::onlineui::g_live_question = true;
            __imp__sub_001D8020(ctx, base);
            mka::onlineui::g_live_question = false;
            return;
        }
    }
    if (mk3d::online::Enabled() && event && kernel::R32(event + 0xC) == mka::onlineui::kMenuConfirm) {
        const uint32_t list = kernel::R32(event + 0x34);
        const uint32_t first = list && mem::IsCommitted(list + 4) ? kernel::R32(list + 4) : 0;
        const uint32_t action = first && mem::IsCommitted(first + 4) ? kernel::R32(first + 4) : ~0u;
        LOGI("event: menu confirm, action %u", action);
        // the autopilot's own confirmation (a match being started) goes on, redirected to its mode (events.cpp)
        if (action == mka::onlineui::kActionLive && mka::g_action_override < 0) {
            LOGR("event: the ONLINE entry confirmed: the online menu");
            mk3d::online::Enter();
            ctx.eax = 1;
            ctx.esp += 12;
            return;
        }
    }
    __imp__sub_001D8020(ctx, base);
}
