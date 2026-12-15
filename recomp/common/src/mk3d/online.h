#pragma once
// The game's own online menu (MK3D_MENUS=1, a game the launcher's PLAY started): the main menu's ONLINE entry opens
// it, and the player does everything online from there: ranked and kasual searches, lobbies, Online Practice, the
// online settings (the leaderboard is the launcher's own screen). The launcher keeps the server connection behind the game; the two meet in two
// files (uilink.h, docs/PROTOCOL.md 3.6): what the launcher knows comes in ui.json, what the player chose goes out in
// ask.txt.
//
// The menu is text only, as the games' own menus are: a game draws it with its own menu font and plays its own menu
// sounds (GameUi, installed by the game's layer); a game that installs none gets the lettering of menu.h. Its logic
// runs on the render path (Ui), where the controllers and the keyboard are read (menu.h Pressed); what it shows goes
// to the game's main thread at the top of a frame, where the game's text can be made.
#include <cstdint>
#include <string>
#include <vector>

struct X86Context;

namespace gpu {
struct State;
}

namespace input {
struct Pad;
}

namespace mk3d::online {

// one piece of text in a 640 x 480 frame (y down): its top, and its left, centre or right edge by `align`
struct Text {
    std::string s;
    float x = 0, y = 0;
    int align = 0;  // 0 left, 1 centre, 2 right
    uint32_t argb = 0xFFFFFFFF;
    int style = 0;  // 0 a menu item, 1 small print, 2 a title, 3 a grid's cell or the chat (GameUi::cells)
    bool operator==(const Text&) const = default;
};

// kSoundFound: an opponent found, Scorpion's GET OVER HERE! from the game's own sounds (spear.h), not the game's
enum Sound { kSoundMove, kSoundConfirm, kSoundBack, kSoundRefuse, kSoundFound };

// a font's size in the 640 x 480 frame: to fit text into the grids' cells and to stand it in their middle
struct FontSize {
    float line = 22;    // a line's height
    float middle = 11;  // its capitals' middle under the text's top
    // its letters' widths: estimates by their kind, or the font's own table from ' ' to '~' (0: no such letter, it is
    // written as a space)
    float capital = 13, small = 11.4f, digit = 11.6f, narrow = 5.6f;
    const uint8_t* widths = nullptr;
};

// a game's own drawing and sounds, called on its main thread at the top of a frame
struct GameUi {
    void (*show)(X86Context& ctx, const std::vector<Text>& lines);  // these lines, instead of the ones shown before
    void (*hide)(X86Context& ctx);                                  // nothing of the menu on screen
    void (*sound)(X86Context& ctx, int which);
    // the menu came up (true) or went away: the game puts its own scene behind it, without what its main menu
    // writes there, or the main menu back. May leave the frame and not return (a state switch). Optional.
    void (*backdrop)(X86Context& ctx, bool ours);
    // the game can write text now (any thread); false while it cannot (Deadly Alliance between two screens): what
    // must be seen all the same (a match found) is drawn in the shared menus' lettering meanwhile. Optional.
    bool (*ready)();
    // the game's 2D frame's width in its own units, the menu's 640 x 480 lines in its middle (Deception and
    // Armageddon lay out a wider one in 16:9), main thread: where the opponent's rank badge and the grids' lines go.
    // Optional: 640.
    float (*frame_width)() = nullptr;
    // the menu's lettering (styles 0 and 1), the grids' cells' and the chat's (style 3: Deadly Alliance writes them in
    // a font with small letters, its menu font has none) and the titles' (style 2: Deadly Alliance's are bigger)
    FontSize menu, cells, title;
};
void Install(const GameUi& ui);

// the launcher started this game with its own online menu (MK3D_MENUS=1)
bool Enabled();
// the main menu's ONLINE entry was confirmed (the game's hook, main thread)
void Enter();
// the menu is up (a match started from it may be on screen meanwhile: the menu waits behind it)
bool Open();
// the menu is on screen and has the controllers: the game gets none
bool Visible();
// the launcher link: a match started from the menu has the screen (true) until the game is parked again (false)
void SetMatch(bool on);
// a game's pad hook, last thing, with the pad as the game would get it (a test's presses too): while the menu is up
// its controls are the menu's and the game gets a controller at rest
void Pad(int port, input::Pad& pad);
// the launcher link: the game's own practice while a search runs (link.h BeginSearchPractice) began or ended; over it
// the menu shows the search in one line, and a match found with ACCEPT and DECLINE
void SetPractice(bool on);
// ... ended by the player's own leaving (not by a match). Not `by_hand` (LAUNCHER OPTIONS' ONLINE MENU): the searching
// panel, not practice again, and nothing else. `by_hand` (practice left in the game, 2.0.18): out of its fight once it
// was up (`from_fight`: its pause menu's QUIT GAME or MAIN MENU) leaves the queue as CANCEL SEARCH does and shows the
// ONLINE menu (the owner's "if someone is waiting in practice for a match queue and they leave practice back to the
// main menu it counts as them leaving the queue"); out of its select screen or before its fight was up the searching
// panel, still searching ("character select should keep searching ... wait for the player to be fully in training"),
// or the ONLINE menu's first screen where no search runs
void LeftPractice(bool by_hand, bool from_fight = false);
// ... and the searching panel is where the player stays until the search is over (any thread)
bool StaysOnPanel();
// the LAUNCHER OPTIONS menu (BACK, when the player's game is not in a match): up now
bool OptionsOpen();
// the player is in a lobby whose matches end at the main menu, where its room is: not a private match, which ends as
// Kasual's do (the launcher's word, as last read; any thread)
bool InLobby();
// A game's hook on its text drawing: one of the menu's own texts is about to be drawn (main thread). A match found
// over a fight has the picture behind it dimmed: a dark picture goes into the frame before the menu's first text
// of the frame (OnDraw), so what was drawn until then is under it and the menu's text over it. The lobby's and the
// lobbies' grids (their grounds and lines, pictures of one colour each) go in there the same way, and the opponent's
// rank badge (OPPONENT FOUND, OPPONENT: ranks.h Badge) over them.
void TextDrawBegins();
// the renderer's draw filter (ranks.cpp's, the one a game can install), before each of the game's draws
void OnDraw(const gpu::State& s, uint32_t prim, uint32_t count, const uint8_t* vertices, uint32_t stride);
// a game's own look at each of its draws, from there (Deadly Alliance: its ONLINE label, made of its labels' art)
using DrawSpy = void (*)(const gpu::State& s, uint32_t prim, uint32_t count, const uint8_t* vertices, uint32_t stride);
void SetDrawSpy(DrawSpy spy);
// render path, once a frame (names.cpp Ui)
void Ui();

}  // namespace mk3d::online
