// Game events the netplay layer keys on (research/mkda-rev1/notes.md, "Game layer"):
//   sub_0012FDE0(mode)    the game mode setter (0x42A89C): 8 front end, then the main menu's choice
//   sub_000E3CC0()        the main menu confirming an item: its selection (0x268D68 + menu * 0x1C) becomes the mode
//                         (ARCADE 0, VERSUS 1 or, with fewer than two controllers open, nothing, PRACTICE 6,
//                         KONQUEST 2, THE KRYPT 3, PLAYER PROFILE 5, OPTIONS 4, KONTENT 7). Each item's confirm
//                         callback (table 0x2371C0) marks the confirming player as taking part (state 2), VERSUS's
//                         (sub_000CD980) both players. MKDA_MODE=<mode> turns the next arcade, versus or practice
//                         confirmation into that mode (versus: both players in), for a session without a second pad.
//   sub_0006F680()        fight setup: once per match, in the fight task's last loading frame (9 frames after both
//                         fighters are loaded): round wins, winner, round number, health bars; the round loop
//                         (sub_0006E290) starts the next frame
//   sub_000CB140(priority, task)  the state switch (longjmps to the main loop)
//   sub_000E24E0()        the main menu's state task
// Each is logged (MKDA_EVENT_LOG=1) and counted; the counters are what netplay and the autopilot wait on.
#include "game/events.h"
#include "game/colours.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "core/log.h"
#include "cpu/x86_ops.h"
#include "game/frame.h"
#include "game/onlineui.h"
#include "kernel/kernel.h"

X86_EXTERN_FUNC(__imp__sub_0012FDE0);
X86_EXTERN_FUNC(__imp__sub_000E3CC0);
X86_EXTERN_FUNC(__imp__sub_0006F680);
X86_EXTERN_FUNC(__imp__sub_000CB140);
X86_EXTERN_FUNC(__imp__sub_000E24E0);
X86_EXTERN_FUNC(__imp__sub_000E25C0);
X86_EXTERN_FUNC(__imp__sub_000719C0);
X86_EXTERN_FUNC(__imp__sub_0006F7F0);
X86_EXTERN_FUNC(__imp__sub_0012FDF0);
X86_EXTERN_FUNC(__imp__sub_001112A0);
X86_EXTERN_FUNC(__imp__sub_000EC810);

namespace mkda {
namespace {

constexpr uint32_t kMenuStack = 0x2D4C98, kMenuDepth = 0x2D4CFC, kMenuActive = 0x2CE63C;
constexpr uint32_t kMenuPlayer = 0x2D4CF8;  // the player whose press confirmed the item
constexpr uint32_t kSelectCursor[2] = {0x2EA660, 0x2EA65C};
constexpr uint32_t kPadHandle = 0x2EFD9C, kPadCaps = 0x2EFD80, kPadStride = 0x78;

std::atomic<uint32_t> g_fights{0};
std::atomic<uint32_t> g_menus{0};
std::atomic<uint32_t> g_actions{0};
std::atomic<uint32_t> g_switches{0};
std::atomic<uint64_t> g_fight_frame{0};
std::atomic<uint32_t> g_actions_at_menu{0};  // g_actions as the main menu task last started
std::atomic<int64_t> g_action_ms{0};         // when a menu item was last confirmed

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool Logging() {
    static const bool on = std::getenv("MKDA_EVENT_LOG") != nullptr;
    return on;
}

unsigned long long F() { return (unsigned long long)Frame(); }

std::vector<FightSetupHook>& SetupHooks() {
    static std::vector<FightSetupHook> v;
    return v;
}

float Health(int player) {
    uint32_t v = kernel::R32(kHealth[player]);
    float f;
    std::memcpy(&f, &v, 4);
    return f;
}

// the fight as it goes, in the log: health and round wins whenever they change, and the pause flag with the counters
void WatchFight(uint64_t frame) {
    static float health[2] = {-1, -1};
    static uint32_t wins[2] = {~0u, ~0u};
    static uint32_t paused = 0;
    if (kernel::R32(kPaused) != paused) {
        paused = kernel::R32(kPaused);
        LOGI("event: frame %llu paused %u, counters %u %u", (unsigned long long)frame, paused,
             kernel::R32(kFrameCounter), kernel::R32(kGameCounter));
    }
    if (kernel::R32(kMainTask) != kFightTask) return;
    float h[2] = {Health(0), Health(1)};
    uint32_t w[2] = {kernel::R32(kRoundWins[0]), kernel::R32(kRoundWins[1])};
    if (h[0] == health[0] && h[1] == health[1] && w[0] == wins[0] && w[1] == wins[1]) return;
    LOGI("event: frame %llu health %.3f %.3f, round wins %u %u, round %u, time %u, winner %d", (unsigned long long)frame,
         h[0], h[1], w[0], w[1], kernel::R32(kRound), kernel::R32(kRoundTime), int32_t(kernel::R32(kMatchWinner)));
    for (int i = 0; i < 2; i++) {
        health[i] = h[i];
        wins[i] = w[i];
    }
}

const bool g_watch = [] {
    if (Logging()) OnFrameStart(&WatchFight);
    return true;
}();

}  // namespace

int TopMenu() {
    if (!kernel::R32(kMenuActive)) return -1;
    int depth = int(kernel::R32(kMenuDepth));
    if (depth < 1 || depth > 10) return -1;
    return int(kernel::R32(kMenuStack + uint32_t(depth - 1) * 4));
}

int OpenPads() {
    int n = 0;
    for (uint32_t port = 0; port < 4; port++) {
        if (!kernel::R32(kPadHandle + port * kPadStride)) continue;
        uint8_t subtype = *static_cast<const uint8_t*>(kernel::HostPtr(kPadCaps + port * kPadStride));
        if (subtype == 1 || subtype == 2 || subtype == 0x20 || subtype == 0x21) n++;
    }
    return n;
}

int ModeByName(const char* name) {
    if (!name || !*name) return -1;
    if (std::isdigit(static_cast<unsigned char>(name[0]))) return int(std::strtol(name, nullptr, 0));
    struct {
        const char* name;
        int mode;
    } modes[] = {{"arcade", int(kModeArcade)},     {"versus", int(kModeVersus)},   {"kombat", int(kModeVersus)}, {"sparring", int(kModeVersus)},
                 {"practice", int(kModePractice)}, {"konquest", int(kModeKonquest)}, {"krypt", int(kModeKrypt)},
                 {"options", int(kModeOptions)},   {"profile", int(kModeProfile)}, {"kontent", int(kModeKontent)}};
    for (auto& m : modes)
        if (_stricmp(name, m.name) == 0) return m.mode;
    return -1;
}

std::atomic<int> g_mode_override{ModeByName(std::getenv("MKDA_MODE"))};

void RequestMode(int mode) { g_mode_override = mode; }

uint32_t FightSetups() { return g_fights.load(); }
uint64_t LastFightSetupFrame() { return g_fight_frame.load(); }
uint32_t MainMenus() { return g_menus.load(); }
uint32_t MenuActions() { return g_actions.load(); }
uint32_t StateSwitches() { return g_switches.load(); }
uint32_t GameMode() { return kernel::R32(kGameMode); }

// the main menu took an item (a mode) a moment ago and is on its way to that mode's screen: its task stays the main
// menu's, with its menus off, for about 2.6 s more (5 s at most here)
bool MainMenuLeaving() {
    return kernel::R32(kMainTask) == kMainMenuTask && !kernel::R32(kMenuActive) &&
           g_actions.load() != g_actions_at_menu.load() && NowMs() - g_action_ms.load() < 5000;
}

bool InFrontEnd() {
    uint32_t task = kernel::R32(kMainTask);
    return task == kMainMenuTask || task == kSelectTask;
}

std::atomic<int> g_next_arena{-1};
void SetNextArena(int arena) { g_next_arena = arena; }

void BeforeFightSetup(FightSetupHook hook) { SetupHooks().push_back(hook); }

}  // namespace mkda

X86_FUNC(sub_0012FDE0) {
    uint32_t mode = kernel::R32(ctx.esp + 4);
    if (mkda::Logging())
        LOGI("event: frame %llu game mode %u -> %u (from %08X)", mkda::F(), mkda::GameMode(), mode, kernel::R32(ctx.esp));
    __imp__sub_0012FDE0(ctx, base);
}

// the main menu confirmed its selected item; the redirect replaces the mode it set
X86_FUNC(sub_000E3CC0) {
    int menu = mkda::TopMenu();
    int item = menu >= 0 && menu < 10 ? int(kernel::R32(mkda::kMenuSelection + uint32_t(menu) * mkda::kMenuStride)) : -1;
    int to = mkda::g_mode_override.load();
    // only between the modes of the first three items, ARCADE, VERSUS and PRACTICE (they share the select screen)
    bool target_ok = to == int(mkda::kModeArcade) || to == int(mkda::kModeVersus) || to == int(mkda::kModePractice);
    bool redirect = target_ok && menu == int(mkda::kMainMenu) && item >= 0 && item <= 2;
    if (menu == int(mkda::kMainMenu) && mkda::onlineui::TakeConfirm(ctx, item)) {  // the ninth row, ONLINE
        ctx.esp += 4;
        return;
    }
    __imp__sub_000E3CC0(ctx, base);
    mkda::g_action_ms = mkda::NowMs();
    uint32_t n = ++mkda::g_actions;
    if (redirect) {
        uint32_t player = kernel::R32(mkda::kMenuPlayer) ? 1 : 0;
        kernel::CallGuest(ctx, mkda::kSetGameMode, {uint32_t(to)});
        kernel::CallGuest(ctx, mkda::kSetPlayerState, {player, 2});
        // versus takes both players; the others start with the confirming one alone
        kernel::CallGuest(ctx, mkda::kSetPlayerState, {player ^ 1, uint32_t(to) == mkda::kModeVersus ? 2u : 0u});
        LOGI("event: main menu item %d redirected to mode %d (players %u %u)", item, to,
             kernel::R32(mkda::kPlayerState[0]), kernel::R32(mkda::kPlayerState[1]));
    }
    if (mkda::Logging())
        LOGI("event: frame %llu menu confirm #%u: menu %d item %d by player %u, mode %u, players %u %u", mkda::F(), n,
             menu, item, kernel::R32(mkda::kMenuPlayer), mkda::GameMode(), kernel::R32(mkda::kPlayerState[0]),
             kernel::R32(mkda::kPlayerState[1]));
}

X86_FUNC(sub_0006F680) {
    for (mkda::FightSetupHook hook : mkda::SetupHooks()) hook(ctx);
    __imp__sub_0006F680(ctx, base);
    mkda::g_fight_frame = mkda::Frame();
    uint32_t n = ++mkda::g_fights;
    if (mkda::Logging())
        LOGI("event: frame %llu fight setup #%u, mode %u, characters %u vs %u, counters %u %u", mkda::F(), n,
             mkda::GameMode(), kernel::R32(mkda::kCharacter[0]), kernel::R32(mkda::kCharacter[1]),
             kernel::R32(mkda::kFrameCounter), kernel::R32(mkda::kGameCounter));
}

// the state switch: counted first, since it leaves the frame through the engine's longjmp to the main loop
X86_FUNC(sub_000CB140) {
    mkda::g_switches++;
    if (mkda::Logging())
        LOGI("event: frame %llu state switch to %08X (priority %u) from %08X", mkda::F(), kernel::R32(ctx.esp + 8),
             kernel::R32(ctx.esp + 4), kernel::R32(mkda::kMainTask));
    __imp__sub_000CB140(ctx, base);
}

// the main menu's state task (title, a match or a select screen switch to it); it sets the menu up, then hands over
// to the menu page loop sub_000E25C0
X86_FUNC(sub_000E24E0) {
    mkda::g_actions_at_menu = mkda::g_actions.load();
    uint32_t n = ++mkda::g_menus;
    if (mkda::Logging()) LOGI("event: frame %llu main menu #%u", mkda::F(), n);
    __imp__sub_000E24E0(ctx, base);
}

X86_FUNC(sub_000E25C0) {
    if (mkda::Logging()) LOGI("event: frame %llu main menu page", mkda::F());
    __imp__sub_000E25C0(ctx, base);
}

// the fight task saw both fighters loaded (9 frames before the fight setup)
X86_FUNC(sub_000719C0) {
    if (mkda::Logging())
        LOGI("event: frame %llu fighters loaded, counters %u %u", mkda::F(), kernel::R32(mkda::kFrameCounter),
             kernel::R32(mkda::kGameCounter));
    __imp__sub_000719C0(ctx, base);
}

// a round starts (health refilled, round timer)
X86_FUNC(sub_0006F7F0) {
    __imp__sub_0006F7F0(ctx, base);
    if (mkda::Logging())
        LOGI("event: frame %llu round %u starts, wins %u %u", mkda::F(), kernel::R32(mkda::kRound),
             kernel::R32(mkda::kRoundWins[0]), kernel::R32(mkda::kRoundWins[1]));
}

X86_FUNC(sub_0012FDF0) {
    if (mkda::Logging())
        LOGI("event: frame %llu player %u state %u -> %u (from %08X)", mkda::F(), kernel::R32(ctx.esp + 4),
             kernel::R32(ctx.esp + 4) < 2 ? kernel::R32(mkda::kPlayerState[kernel::R32(ctx.esp + 4)]) : 0xFFFFFFFFu,
             kernel::R32(ctx.esp + 8), kernel::R32(ctx.esp));
    __imp__sub_0012FDF0(ctx, base);
}

// character select: a player's pick (sets the character from the cursor's slot, state 3; practice's second pick, the
// dummy's, leaves the states to its caller: events.h kPracticePicker)
X86_FUNC(sub_001112A0) {
    uint32_t player = kernel::R32(ctx.esp + 4);
    const uint32_t before = player < 2 ? kernel::R32(mkda::kPlayerState[player]) : 0;
    const uint32_t p1_in = kernel::R32(mkda::kPlayerState[0]);
    // practice's second pick, the dummy's: DOWN held on RAIDEN's or CYRAX's square (BLAZE, MOKAP) is asked of the
    // controller that picks, as its START is (events.h g_hidden_pick_side)
    const bool dummys = player < 2 && kernel::R32(mkda::kGameMode) == mkda::kModePractice &&
                        kernel::R32(mkda::kPracticePicker[player]) != ~0u;
    if (dummys) {
        mkda::g_hidden_pick_side = int(player);
        mkda::g_hidden_pick_from = p1_in ? 0 : 1;
    }
    __imp__sub_001112A0(ctx, base);
    mkda::g_hidden_pick_side = mkda::g_hidden_pick_from = -1;
    // the pick's buttons as the game read them (sub_001112A0 at 0x1113AC): practice's second pick, a side another
    // player picks with its fighter now in, from P1's controller while P1 is in (P2's otherwise)
    bool second = kernel::R32(mkda::kGameMode) == mkda::kModePractice;
    if (second) {
        second = false;
        for (int s = 0; s < 2; s++)
            second = second || (kernel::R32(mkda::kPracticePicker[s]) != ~0u &&
                                kernel::R32(mkda::kCharacter[s]) != mkda::kNoCharacter);
    }
    // LT held as the pick is taken: the costume's other colours (colours.h); SQUARE or TRIANGLE: a look (costumes.h)
    if (player < 2 && second)
        mkda::colours::Picked(ctx, player, p1_in ? 0u : 1u);
    else if (player < 2 && before != 3 && kernel::R32(mkda::kPlayerState[player]) == 3)
        mkda::colours::Picked(ctx, player, player);
    if (mkda::Logging() && player < 2)
        LOGI("event: frame %llu player %u picks slot %u: character %u, state %u", mkda::F(), player,
             kernel::R32(mkda::kSelectCursor[player]), kernel::R32(mkda::kCharacter[player]),
             kernel::R32(mkda::kPlayerState[player]));
}

// the fight task picks the arena it loads (sub_0006F570): a requested one goes where the engine takes a chosen arena
X86_EXTERN_FUNC(__imp__sub_0006F570);
X86_FUNC(sub_0006F570) {
    int arena = mkda::g_next_arena.load();
    if (arena >= 0) kernel::W32(mkda::kNextArena, uint32_t(arena));
    __imp__sub_0006F570(ctx, base);
    if (mkda::Logging())
        LOGI("event: frame %llu arena %u%s", mkda::F(), kernel::R32(mkda::kArena), arena >= 0 ? " (requested)" : "");
}

// the engine's random generator is seeded once, from main (0xCACFB)
X86_FUNC(sub_000EC810) {
    if (mkda::Logging()) LOGI("event: frame %llu rng seed %08X", mkda::F(), kernel::R32(ctx.esp + 4));
    __imp__sub_000EC810(ctx, base);
}
