#pragma once
// The game's side of the launcher protocol (MK3D_NET=1), shared by the games; see link.cpp, linkgame.h for what each
// game supplies, and docs/PROTOCOL.md section 3.

#include <string>

namespace mk3d::link {

namespace game {
struct Start;
}

// A game whose fights can wait on their character select screen between two matches (the launcher's `hold`), so the
// next match starts from there: no main menu, no walk through it. A game that installs none parks at its main menu
// as before. (Deception and Deadly Alliance: install theirs as Armageddon's linkgame.cpp does.)
struct SelectHold {
    // the match's end has played and the game goes back to its select screen by itself: hold there once it is up, the
    // screen's own time limit held off; false when this mode's match does not return to a select screen
    bool (*expect)(const std::string& mode);
    bool (*at)();  // holding there now, the screen up and settled
    bool (*up)();  // the select screen is on screen
    // from the hold: the next match, as linkgame.h Begin from the main menu; false when it cannot start from here
    bool (*begin)(const game::Start& start);
};
void InstallSelectHold(const SelectHold& hold);

// the launcher owns this process
bool Active();
// A game with its own online menu (online.h), a search running: the game's own practice meanwhile, in this same
// process. From the online menu the autopilot goes to practice's select screen and the player picks there; the game
// says "ready at=practice", and a match's start taken there leaves practice behind a curtain, by the main menu, for
// the match's own select screen. False when it cannot start from here.
bool BeginSearchPractice();
bool InSearchPractice();  // in that practice now (any thread)
// a match's start taken in that practice waits for a moment it can be left (not paused, not in the fight's load)
bool HandoverWaiting();
// the player's game is theirs: no match being set up, played, left or waited on between two (the after-match
// menu's hold), nothing of the autopilot's walk; the LAUNCHER OPTIONS menu (online.h) may come up (any thread)
bool PlayerFree();
// that practice left for the online menu (the LAUNCHER OPTIONS menu's ONLINE MENU): its searching panel when a search
// still runs (any thread)
void LeaveSearchPractice();
// a lobby invite accepted outside the online menu (online.cpp, 2.0.18): the online menu, where the lobby's matches are
// taken, opens once the game is at its main menu (at once when it is there). The game is never taken there: the player
// goes (a fight's own way out, B through its screens). Off: not wanted any more (the lobby was left). Any thread.
void WantOnlineMenu(bool on);
bool OnlineMenuWanted();
// ... accepted in a fight (the player's own practice, arcade, versus; practice kept after a search): the game leaves
// it for its main menu (the park) once the fight can be left, out of a pause first (online.cpp Pad), and its online
// menu opens there. Any thread.
void LeaveForLobby();
bool LeavingForLobby();
// the launcher's game is still on its way to its hold point the first time (booting): its window is black meanwhile
bool Booting();
// the player's own controller is kept from the game (menus are the autopilot's, the player plays the match)
bool SuppressPhysicalPads();
// GameInfo::init: the display the launcher's Settings chose, over the settings file's, for a game the launcher started
// (MK3D_DISPLAY windowed|borderless|fullscreen, MK3D_RESOLUTION WIDTHxHEIGHT or desktop, MK3D_VSYNC 0|1,
// MK3D_ADAPTIVE_SYNC 0|1, ...), and its changes while the game runs (MK3D_DISPLAY_FILE); its log goes to the session
// folder (MK3D_LOG)
void ApplyLauncherDisplay();

}  // namespace mk3d::link
