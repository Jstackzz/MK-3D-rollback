#pragma once
// The game's own online menu (MK3D_MENUS=1, a game the launcher's PLAY started): the main menu's ONLINE entry opens
// it, and the player does everything online from there: ranked and kasual searches, lobbies, Online Practice, the
// leaderboard, the online settings. The launcher keeps the server connection behind the game; the two meet in two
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
    int style = 0;  // 0 a menu item, 1 small print, 2 a title
    bool operator==(const Text&) const = default;
};

enum Sound { kSoundMove, kSoundConfirm, kSoundBack, kSoundRefuse };

// a game's own drawing and sounds, called on its main thread at the top of a frame
struct GameUi {
    void (*show)(X86Context& ctx, const std::vector<Text>& lines);  // these lines, instead of the ones shown before
    void (*hide)(X86Context& ctx);                                  // nothing of the menu on screen
    void (*sound)(X86Context& ctx, int which);
    // the menu came up (true) or went away: the game puts its own scene behind it, without what its main menu
    // writes there, or the main menu back. May leave the frame and not return (a state switch). Optional.
    void (*backdrop)(X86Context& ctx, bool ours);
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
// ... ended by the player's own leaving (not by a match): the searching panel, not practice again
void LeftPractice();
// the player is in a lobby (the launcher's word, as last read; any thread)
bool InLobby();
// render path, once a frame (names.cpp Ui)
void Ui();

}  // namespace mk3d::online
