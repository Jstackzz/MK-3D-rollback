#pragma once
// The practice options menu, shared by the games: practice is set up from a menu instead of the F-keys (which still
// work, without their names on screen). With the game's own pause menu up in a practice fight, BACK (Backspace) opens
// a page of settings over it (menu.h draws it): what the dummy does (stand, crouch, jump), how it blocks, its tech
// roll, health that refills, the record slots (record, play, playback mode, clear), and what is shown (frame data,
// input history, the hint). UP and DOWN pick a row, LEFT and RIGHT change it, A takes an action, B or BACK goes back
// to the pause menu, START resumes the fight. While the page is up the game gets nothing of the controller but START,
// so its own menu underneath stays as it is.
//
// The settings live where they always did (framedata.h, record.h) and are saved beside the recordings
// (<exe dir>\practice\options.ini), so they come back the next time. The frame data's follows the launcher's own
// setting whenever that was changed since.
//
// Online Practice (sparring.h) has the page too, with the settings of what is shown alone: those only read the game.
// It opens the same way, on this PC only: BACK with the pause menu up no longer leaves the match (BACK in the fight
// and the pause menu's own PLAYER SELECT still do), and nothing pressed on the page is sent to the other game, so
// both games run as they would without it.
namespace input {
struct Pad;
}

namespace mk3d::practice {

// a game's pad hook, after its test script's presses and before anything else changes the pad: takes BACK and, with
// the page up, hides the controller from the game
void Pad(int port, input::Pad& pad);
// a game's GameInfo::ui, after the other practice overlays
void Ui(double fps);
// the game shows the players' inputs in practice by itself (Armageddon): no INPUT HISTORY row. Once, at start.
void OwnInputDisplay();
// a practice fight on this PC alone with health set to refill: sparring.h's rules keep both fighters up there too. A
// game that asks offers the setting.
bool RefillHealth();

}  // namespace mk3d::practice
