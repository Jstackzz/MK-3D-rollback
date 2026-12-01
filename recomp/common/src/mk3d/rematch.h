#pragma once
// The after-match menu, in the game's own picture (docs/PROTOCOL.md 3.3 `ask`): REMATCH, CHARACTER SELECT and
// MAIN MENU over the darkened game, drawn with the shared menu piece (menu.h) and steered with the player's own
// controller or keys. It stands in for the launcher's rematch prompt: after a match of a series the game waits at a
// hold with the player's controller kept from it (link.h), the launcher's `ask` brings the menu up, and what the
// player takes goes back to the launcher in the game's status (link.cpp), which tells the server.
//   REMATCH           the same two fighters again, straight into the fight, once both players took it
//   CHARACTER SELECT  the next match goes to the select screen; greyed out for a player who may not ask for it (the
//                     server's rule: server/app.py _may_select, the last match's loser)
//   MAIN MENU         leaves the series
// Under the items: what the other player took, and the time left. Nothing here touches the game's state: it runs while
// no match is in sync.
#include <string>

namespace mk3d::rematch {

struct Prompt {
    std::string id;         // the series' match this is asked after: an `ask` with the same id only brings news
    bool can_select = true;  // CHARACTER SELECT can be taken
    std::string opponent;   // the other player's name
    std::string them;       // what they took so far: "rematch", "select", "" not yet
    int seconds = 0;        // the time left to choose, counted down (0: none shown)
    std::string fallback;   // what is taken when the time runs out ("": nothing, the server ends the wait)
    bool ranked = false;    // a ranked set: leaving loses it, and the menu says so
    std::string test;       // tests: taken by itself after two seconds on screen ("": no)
};

// link thread: the launcher's `ask`, and its end
void Ask(const Prompt& prompt);
void Clear();
// link thread, every look: the game is out of its match, so the menu shows and takes buttons
void SetVisible(bool visible);
// link thread: "rematch", "select" or "leave" (MAIN MENU) once taken, "" before
std::string Choice();
// link thread: a rematch runs through the select screen behind a curtain (the autopilot picks both fighters)
void Curtain(bool on);
// render path (names.cpp Ui)
void Ui();

}  // namespace mk3d::rematch
