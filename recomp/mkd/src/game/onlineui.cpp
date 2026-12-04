// Deception's ONLINE entry and its online menu's drawing (mk3d/online.h), for a game the launcher's PLAY started
// (MK3D_MENUS=1).
//
// The main menu's XBOX LIVE entry reads ONLINE: the screen engine looks every text up by its key in the screen's
// string table (sub_0014F0D0, thiscall, key on the stack), and the answer for that entry's keys is ours. Confirming it
// would run the screen script's event 0x1389 in the screen handler sub_0014DE20: the menu action 0x15 through
// sub_0014EF20, a fade (sub_001BD340) and the screen's unloading (sub_00287E50), after which the main menu task
// starts Xbox Live's sign-in. All three are left out for that confirmation, so the main menu stays up and idle, and
// the online menu opens over it.
//
// The menu's text is the game's own: text objects in its menu font (sub_0007EE40 and its left and right aligned
// twins, font 9 of the table at 0x3EA0C8, MINIONCOND_18), tagged with an id of ours and made again whenever what the
// menu shows changes; a colour goes in the text itself (<COLOR_0xAARRGGBB>). Its sounds are the main menu's buttons'
// (sub_0014EE70, the UI sound table 0x3F7548).
#include "game/onlineui.h"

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

X86_EXTERN_FUNC(__imp__sub_0014F0D0);
X86_EXTERN_FUNC(__imp__sub_0014DE20);
X86_EXTERN_FUNC(__imp__sub_001BD340);
X86_EXTERN_FUNC(__imp__sub_00287E50);

namespace mkd::onlineui {
namespace {

constexpr uint32_t kTextLeft = 0x7ED80, kTextCentre = 0x7EE40, kTextRight = 0x7EDE0;  // (id, font, text, x, y, layer)
constexpr uint32_t kLoadFont = 0x7EBF0;     // (font)
constexpr uint32_t kDeleteTexts = 0x7F380;  // (id): every text object with that id
constexpr uint32_t kUiSound = 0x14EE70;     // (index into the UI sound table)
constexpr uint32_t kScreenWidth = 0x6212D4;
constexpr uint32_t kTextId = 0x6F6C;  // our text objects
constexpr uint32_t kSetColour = 0x24F020;  // (the text object's colour at +0x3C, a D3DCOLOR's address)
constexpr uint32_t kFontMenu = 9, kFontTitle = 9;
constexpr int kLine = 22;  // the menu font's height in the 480 lines
constexpr uint32_t kSlots = 96, kSlotBytes = 192;
constexpr uint32_t kMenuConfirm = 0x1389;  // the screen script's event: a menu action
constexpr uint32_t kActionLive = 0x15;     // the XBOX LIVE entry's

uint32_t g_pool = 0;      // guest memory for the texts
uint32_t g_strings = 0;   // and for the entry's label and description
bool g_blank = false;       // the main menu's screen is made with no text in it (the online menu's backdrop)
constexpr uint32_t kStateSwitch = 0xE0190;  // (priority, task): ends the state's task and starts this one
bool g_in_confirm = false;  // inside the screen handler's menu action event
bool g_taken = false;       // and the action was the online menu's: no fade, no unloading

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

void Hide(X86Context& ctx) { kernel::CallGuest(ctx, kDeleteTexts, {kTextId}); }

void Show(X86Context& ctx, const std::vector<mk3d::online::Text>& lines) {
    if (!Guest(g_pool, kSlots * kSlotBytes)) return;
    // over the main menu: its idle count (0x46CDA8, 60 s of frames, counted down while no controller is used: ours
    // are kept from the game) would start the attract demo behind the menu
    if (g_blank && kernel::R32(kMainTask) == kMainMenuTask) kernel::W32(0x46CDA8, 0xE10);
    kernel::CallGuest(ctx, kDeleteTexts, {kTextId});
    kernel::CallGuest(ctx, kLoadFont, {kFontMenu});
    kernel::CallGuest(ctx, kLoadFont, {kFontTitle});
    const int shift = (int(kernel::R32(kScreenWidth)) - 640) / 2;
    const size_t n = std::min<size_t>(lines.size(), kSlots);
    for (size_t i = 0; i < n; i++) {
        const mk3d::online::Text& t = lines[i];
        // a slot: the colour, then the text
        const uint32_t at = g_pool + uint32_t(i) * kSlotBytes;
        kernel::W32(at, t.argb);
        std::snprintf(static_cast<char*>(kernel::HostPtr(at + 8)), kSlotBytes - 8, "%s", t.s.c_str());
        const uint32_t make = t.align == 1 ? kTextCentre : t.align == 2 ? kTextRight : kTextLeft;
        // the game's text stands on its y, counted from the bottom of 480 lines
        const int y = 480 - int(t.y) - kLine;
        const uint32_t obj = kernel::CallGuest(
            ctx, make, {kTextId, t.style == 2 ? kFontTitle : kFontMenu, at + 8, uint32_t(int(t.x) + shift), uint32_t(y), 0});
        if (obj) kernel::CallGuest(ctx, kSetColour, {obj + 0x3C, at});
    }
}

void Sound(X86Context& ctx, int which) {
    static const uint32_t index[] = {7, 8, 21, 21};  // move, confirm, back, refused
    kernel::CallGuest(ctx, kUiSound, {index[which & 3]});
}

// The scene behind the menu: the main menu's own (its sky and temple, the banner, the fighter on show), made again
// with nothing written in it: while `g_blank` is set every text the main menu's screen looks up is empty. The same
// switch brings the main menu back when the menu closes.
void Backdrop(X86Context& ctx, bool ours) {
    g_blank = ours;
    if (kernel::R32(kMainTask) != kMainMenuTask) return;  // elsewhere (a match's end): the menu comes by itself
    kernel::CallGuest(ctx, kStateSwitch, {6, kMainMenuTask});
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

bool TakeConfirm(uint32_t action) {
    if (!g_in_confirm || action != kActionLive || !mk3d::online::Enabled()) return false;
    g_taken = true;
    mk3d::online::Enter();
    return true;
}

}  // namespace mkd::onlineui

// a screen's text by its key
X86_FUNC(sub_0014F0D0) {
    const uint32_t key = kernel::R32(ctx.esp + 4);
    __imp__sub_0014F0D0(ctx, base);
    if (!mk3d::online::Enabled() || !ctx.eax || !key) return;
    // Xbox Live's own "Signing In" over the main menu (sub_0027C270 writes it from 0x462858): nothing signs in
    static const bool no_live_text = (*static_cast<char*>(kernel::HostPtr(0x462858)) = 0, true);
    (void)no_live_text;
    if (mkd::onlineui::g_blank && kernel::R32(mkd::kMainTask) == mkd::kMainMenuTask) {
        ctx.eax = mkd::onlineui::Label(3, " ") + 1;  // an empty text
        return;
    }
    const std::string k = kernel::ReadCString(key, 40);
    static const bool log_keys = std::getenv("MKD_TEST_STRING_KEYS") != nullptr;
    if (log_keys) LOGR("string: %s = %s", k.c_str(), kernel::ReadCString(ctx.eax, 60).c_str());
    uint32_t ours = 0;
    if (k == "Xbox_Live") ours = mkd::onlineui::Label(0, "ONLINE");
    else if (k == "button5_text_xbox") ours = mkd::onlineui::Label(1, "Ranked and kasual matches, lobbies and online practice.");
    if (ours) ctx.eax = ours;
}

// the screen handler: one event of a screen's script (screen, event, ...)
X86_FUNC(sub_0014DE20) {
    const uint32_t event = kernel::R32(ctx.esp + 8);
    mkd::onlineui::g_in_confirm = event && kernel::R32(event + 0x1C) == mkd::onlineui::kMenuConfirm;
    mkd::onlineui::g_taken = false;
    __imp__sub_0014DE20(ctx, base);
    mkd::onlineui::g_in_confirm = false;
    mkd::onlineui::g_taken = false;
}

// a text object is drawn (object): ours tells the menu, which may want the picture dimmed behind it
X86_EXTERN_FUNC(__imp__sub_0007F410);
X86_FUNC(sub_0007F410) {
    const uint32_t obj = kernel::R32(ctx.esp + 4);
    if (obj && mem::IsCommitted(obj + 8) && kernel::R32(obj + 8) == mkd::onlineui::kTextId) mk3d::online::TextDrawBegins();
    __imp__sub_0007F410(ctx, base);
}

// the fade a confirmed menu action starts (cdecl)
X86_FUNC(sub_001BD340) {
    if (mkd::onlineui::g_taken) {
        ctx.esp += 4;
        return;
    }
    __imp__sub_001BD340(ctx, base);
}

// the screen's unloading after a confirmed menu action (thiscall, one argument)
X86_FUNC(sub_00287E50) {
    if (mkd::onlineui::g_taken) {
        ctx.esp += 8;
        return;
    }
    __imp__sub_00287E50(ctx, base);
}
