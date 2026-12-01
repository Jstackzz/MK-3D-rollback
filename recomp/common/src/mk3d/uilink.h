#pragma once
// The game's end of the online menu's contract with the launcher (docs/PROTOCOL.md 3.6), for a game the launcher's
// PLAY started (MK3D_NET=1 MK3D_MENUS=1), in its session folder (MK3D_SESSION_DIR):
//
//   ui.json  (launcher -> game) one JSON object with everything the menu shows (the account, the server's counts, the
//            search, the series, the lobbies and the lobby the player is in, the leaderboard, the settings, a
//            message), replaced whole whenever anything in it changes and at least once a second: its `t` moves on,
//            and a game that sees no new `t` for 5 s knows the launcher does not answer;
//   ask.txt  (game -> launcher) what the player chose, one line at a time, `ask n=<count> <verb> key=value ...`, from
//            a queue of the game's own: the next is written once the launcher took the last (renamed it away).
//
// The reading is kept as the JSON it came as: the menu takes what it shows by name, and a field the launcher does not
// send reads as empty, 0 or false.
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace mk3d::uilink {

struct Json {
    enum Kind { kNull, kBool, kNumber, kString, kArray, kObject } kind = kNull;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::map<std::string, Json> o;

    const Json& operator[](const char* key) const;  // a member of an object; of anything else, or missing: null
    std::string Str() const;
    int64_t Int() const;
    bool Bool() const;
};

struct Reading {
    std::shared_ptr<const Json> ui;  // the last ui.json read (an empty one before the first)
    bool seen = false;               // a ui.json was read at all
    bool fresh = false;              // its `t` moved on within the last 5 s: the launcher answers
};

bool On();
// any one thread, every frame: ui.json read again (ten times a second while `often`, once a second otherwise), the
// next ask written once the launcher took the last one
void Poll(bool often);
Reading Now();  // any thread

// one ask: `verb` and its keys (a value's bytes other than [A-Za-z0-9_.-] go as %XX), queued and written in turn
void Ask(const std::string& verb, const std::vector<std::pair<std::string, std::string>>& keys = {});
int AsksSent();
// every ask queued so far has been written and taken by the launcher (any thread)
bool Settled();
std::string Encode(const std::string& text);

}  // namespace mk3d::uilink
