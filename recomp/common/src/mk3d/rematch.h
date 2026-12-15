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
// Above the items: the scoreboard (both names, the series' wins). Under them: what the other player took, and the time
// left. Nothing here touches the game's state: it runs while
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
    bool private_match = false;  // a private match's series (2.0.23): the scoreboard names it
    std::string test;       // tests: taken by itself after two seconds on screen ("": no)
    bool they_wait = false;  // the other player has no say (a ranked winner): they wait for this player's choice
    bool can_choose = true;  // false: no say (a ranked set's winner, server/app.py _may_choose): REMATCH and
                             // CHARACTER SELECT greyed while the other player chooses; MAIN MENU still leaves
    // the scoreboard over the menu: both names and the series' wins (`need` > 0: a ranked set, first to `need`)
    std::string me;
    int my_wins = -1, their_wins = -1, need = 0;
};

// link thread: the launcher's `ask`, and its end
void Ask(const Prompt& prompt);
void Clear();
// link thread, every look: the game is out of its match, so the menu shows and takes buttons
void SetVisible(bool visible);
// the menu is asked and on screen now (any thread)
bool Up();
// link thread: "rematch", "select" or "leave" (MAIN MENU) once taken, "" before
std::string Choice();
// link thread: a black curtain with a title over the game (the way from practice into a match found there, NEW
// CHALLENGER; a rematch's select screen had one too until 2.0.1, it is shown now)
void Curtain(bool on, const char* title = "REMATCH");
// render path (names.cpp Ui)
void Ui();

}  // namespace mk3d::rematch
