#pragma once
// Drives the front end to a mode and characters on its own (MKD_AUTOPILOT, or the launcher); see autopilot.cpp.
#include <string>

#include "core/input.h"

namespace mkd::autopilot {

struct Request {
    int action = -1;           // front end menu action: 7 versus, 8 chess, 9 puzzle, 6 arcade, 0xB practice
    std::string names[2];      // characters by name or index, empty for whatever the cursor starts on
    int characters[2] = {-1, -1};
    bool unlock_all = false;
    bool handover = false;     // practice: stop at its select screen, where the player picks both fighters
    int local_side = -1;       // online: this PC's player, 0 (P1) or 1 (P2)
    bool watch = false;        // a spectator's game: no player here, both picks come from the players' games
    bool by_player[2] = {};    // online: that side's player picks on the select screen (this PC's player with their
                               // own controller, the other one on their PC: their pick comes over netplay)
    int64_t costumes[2] = {-1, -1};  // online, a side the launcher picked with its costume flags (the fighter a
                                     // ranked set's winner keeps): both games give it those once it is picked
};

// the port this PC's player steers their own side's cursor with now (they pick on the select screen), -1 otherwise
int LocalPickPort();
// online, a side its player picked on the select screen (Kombat's and Puzzle Kombat's fighter): the pick both games
// fight with (this PC's player's as it went to the other game, the other player's as it came; a spectator's game: both
// as they came), its costume flags and the arena that player chose on the select screen (-1 none); a side the launcher
// picked with its costume flags: those, no arena; false before the pick, or for a side the launcher picked otherwise
bool AgreedPick(int side, int& character, uint32_t& costume, int& arena);

// still pressing buttons
bool Active();
// every character's every move open, Shujinko's Konquest-learned specials and fatalities included (once unlocked,
// everywhere but in Konquest, where he learns them): the move gate's override answers yes for them all
bool MovesOpen();
// called from the pad hook for every controller read
void Apply(int port, input::Pad& pad);

// launcher control: boot to the main menu and wait there (the hold point) until Begin
void WaitForRequest();
bool AtHoldPoint();
bool Begin(const Request& req);
// the same picks again from character select (Versus and Puzzle Kombat return there after a match)
void Rematch();
// between two online Kombat matches: wait on the select screen the fight returns to, pressing nothing, until
// BeginFromSelect or ExpectMenu; false when the last request was not a Kombat fight
bool ExpectSelect();
bool AtSelectHold();    // holding there, the screen up and faded in
bool SelectScreenUp();  // the select screen is the game's screen now
// a request from the select hold: the picks, without the walk through the main menu
bool BeginFromSelect(const Request& req);
// the same request again from the main menu (Chess Kombat returns there after a game)
void Restart(const Request& req);
// the game is being sent back to the main menu: hold there once it is up
void ExpectMenu();
// the park found the game at the main menu already (Online Practice: a pause menu's MAIN MENU or QUIT GAME, 1.0.14):
// no new one comes, the one up is where to hold
void MenuIsUp();
int ActionForMode(const std::string& mode);  // "kombat"/"versus", "chess", "puzzle", "arcade", "practice"; -1 if unknown

}  // namespace mkd::autopilot
