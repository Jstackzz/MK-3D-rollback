#pragma once
// A small menu drawn in the game's own picture, for the screens the games never had (the after-match menu, rematch.h;
// a practice options menu): a column of items at the bottom centre in spaced serif capitals, the one under the cursor
// lit with a glowing gold line, greyed ones passed over, the game's picture darkened behind it.
//
// It is drawn with ImGui on the render path and steered from the players' controllers as they are before the game
// sees them (Feed, from each game's pad hook) and from the keyboard, so it works while the game itself gets no input
// (a launcher's game at a hold, link.h). It reads and writes nothing of the game's memory: whoever shows a menu
// decides what a choice does, and must keep that out of a match in sync (rollback would not know of it).
//
// Use, each frame on the render path (a game's GameInfo::ui):
//     static mk3d::menu::Menu m{.items = {{"REMATCH"}, {"CHARACTER SELECT", false}, {"MAIN MENU"}}};
//     const uint32_t pressed = mk3d::menu::Pressed();      // once a frame
//     const int chosen = mk3d::menu::Navigate(m, pressed);  // moves the cursor; the item confirmed, or -1
//     mk3d::menu::Draw(m);
// and mk3d::menu::Rearm() when the menu comes up, so the button a player still holds from the game is not a choice.
#include <cstdint>
#include <string>
#include <vector>

namespace input {
struct Pad;
}

struct ImFont;

namespace mk3d::menu {

struct Item {
    std::string label;
    bool enabled = true;  // false: greyed out, the cursor passes over it
    std::string value;    // an options menu's setting, right of the label ("ON", "3"); LEFT and RIGHT are the caller's
};

struct Menu {
    std::vector<Item> items;
    int cursor = 0;
    std::string title;                // above the items, empty: none
    std::vector<std::string> footer;  // small lines under the items (a hint, who chose what, a countdown)
    float veil = 0.7f;                // how dark the game's picture is behind the menu, 0 (as it is) to 1 (black)
    bool locked = false;              // a choice was made: the cursor stays, its item pulses
    float scale = 1.0f;               // the lettering's size against the after-match menu's (a long options list: less)
    // a scoreboard above the title and items (the after-match menu: the series so far): two names, each with a number
    // beside it facing the other's, and a small line under them. Shown when `score_left` >= 0.
    std::string score_left_name, score_right_name, score_note;
    int score_left = -1, score_right = -1;
};

// what was pressed: one bit a control, set on the frame it went down. kSquare: the controller's X (its left face
// button, SQUARE on a PlayStation pad; J on the keyboard's default controls, which play as the controller on port 0)
enum : uint32_t { kUp = 1, kDown = 2, kLeft = 4, kRight = 8, kConfirm = 16, kBack = 32, kSquare = 64 };

// each game's pad hook, first thing, with the controller as it came (before the game's own filters, the launcher's
// suppression and the autopilot): the d-pad or the left stick moves, A confirms, B goes back. Any thread.
void Feed(int port, const input::Pad& pad);
// the same from a second place in the pad hook (the pad as the game would get it, a test's presses with it): a menu
// takes what either gave
void FeedMore(int port, const input::Pad& pad);
// render path, once a frame: the controls that went down since the last call, on any controller (Feed; a game that
// does not feed yet still gives A and B) or the keyboard (arrows or W/S/A/D, Enter or Space, Escape or Backspace)
uint32_t Pressed();
// nothing counts until every control was let go and `seconds` have passed: a menu that just came up
void Rearm(double seconds = 0.5);
// UP and DOWN move the cursor over the enabled items (wrapping); returns the item A confirmed, else -1. A locked
// menu takes nothing.
int Navigate(Menu& menu, uint32_t pressed);
// render path: the veil over the whole window, then the menu at the bottom centre of the game's frame
void Draw(const Menu& menu);
// render path: one piece of text in the menus' lettering, in a 640 x 480 frame laid over the game's (y down): its top
// at y, its left, centre or right edge at x (`align` 0, 1, 2), letters `size` frame pixels tall
void Text(const std::string& text, float x, float y, int align, float size, uint32_t argb);
// render path: a rectangle of one colour (straight ARGB) in that frame, from x0,y0 to x1,y1
void Rect(float x0, float y0, float x1, float y1, uint32_t argb);
// render path: the game's picture darkened, 0 (as it is) to 1 (black)
void Veil(float amount);
// the window is up (names.cpp Window, before the renderer builds the font atlas): the menu's serif font, and the
// regular one
void LoadFont();
// the menus' plain text (the lobby's chat, online.cpp): Segoe UI, the old launcher's text (2026-12-04, the owner: "a
// more regular font like the one used in the old launcher"), else Arial or Tahoma; ImGui's own before LoadFont. The
// one made nearest `px` pixels, the size it will be drawn at.
ImFont* RegularFont(float px = 0);

}  // namespace mk3d::menu
