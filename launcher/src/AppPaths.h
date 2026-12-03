#pragma once
// Where the launcher keeps its settings, logs and per-session folders, and typed settings access.

#include <QSettings>
#include <QString>
#include <QStringList>
#include <QVariant>

namespace paths {
void init(const QString& configOverride);  // call once, before anything else
QString configFile();                        // mk3d-launcher.ini
QString dataDir();                           // folder of the ini: sessions\, mk3d-launcher.log
QString sessionsDir();
QString logFile();
QString detectedRepoRoot();                  // walks up from the exe looking for tools\py\xiso.py
bool isPackage();                            // a player package: games\ beside the launcher
QString packagedGameFolder(const QString& gameId);  // games\<id> beside the launcher (a player package), or empty
QString toolchainDir();                      // toolchain\ beside the launcher: clang and lld, once for every game
QString displayFile();                       // display.txt beside the ini: the display settings for running games
}  // namespace paths

namespace cfg {
QSettings& store();
QVariant get(const QString& key, const QVariant& fallback = {});
void set(const QString& key, const QVariant& value);

QString serverAddress();
QString fingerprint();
QString repoRoot();
QString python();
QString gameFolder(const QString& gameId);
QString gameExe(const QString& gameId);
// the game is set up on this PC: its executable is there and its disc is extracted (or its image is) where the game
// looks for it (its code may still build on the first start). A stand-in game (a .py, launcher/tools/fake_game.py) needs no disc. With one game ready
// the app opens the new launcher; with none, the classic one for setting up (MainWindow)
bool gameReady(const QString& gameId);
QString region();
int maxPing();
bool strict();
// the player picks their fighter on the game's own select screen in online matches, not in the launcher
bool pickInGame();
// a Ranked or Kasual search starts the game's practice to play while it waits (MatchController::maybeStartPractice)
bool practiceWhileWaiting();
// once a Ranked set or a Kasual series is over (not left by this player), the same search starts again by itself
// (MatchController::maybeSearchAfterSeries)
bool searchAgain();
bool deathTraps();  // the arenas' death traps in Kasual matches (a search meets only the same choice; Ranked never)
bool matchSound();  // a chime when a Ranked or Kasual match is found (the MATCH FOUND window comes up)
// the launcher's own sound, 0 to 150 percent (100: as Deception's menu sounds): its music, rain and thunder (Storm.h)
int stormVolume();
int inputDelay();
// a match's delay raised for its ping (MatchController autoDelayFor: about the one-way trip's frames but one, 6 at
// most), so a laggy match rolls back less; both games play the larger of their two
bool autoDelay();
int gamePort();
QString displayMode();
QString resolution();
bool vsync();
bool adaptiveSync();  // with vsync, a G-SYNC or FreeSync monitor: the games' frames may tear for it to follow them
// the games' picture fills the screen whatever its shape (else each keeps its own between bars): all three games, the
// key's name from when it was Deadly Alliance's 4:3 stretch alone
bool stretch4x3();
int brightness();   // percent, 100 as the games draw it
// the games' sound levels, percent of the game's own (100), 0 to 150: "master", "music", "environment", "announcer",
// "effects", "voices" (MK3D_VOLUME_<NAME>; the display file's volume_<name>)
QStringList volumeNames();
int volume(const QString& name);
// paths::displayFile() written again from the display settings: a running game follows it (MK3D_DISPLAY_FILE). set()
// does it for every display/ key.
void writeDisplayFile();
int localTestPort(int instance);
bool udpLoopback();  // development: matches on loopback only (one-PC tests, no firewall prompt)
bool udpBlocked();   // development: nothing goes to the server's UDP port, as from a PC whose UDP never gets there
// development: the launcher's own online screens (Ranked, Kasual, the lobbies, the leaderboard, single player's
// page) get a pill on the home again; the new layout leaves them out, online play being in the games' own menus.
// dev/online_pages in the settings, or MK3D_ONLINE_PAGES in the environment
bool devOnlinePages();
bool devBackground();  // development: tests on a PC in use: games start minimized, no window comes to the front
bool upnp();         // open the game UDP port on the router (UPnP)
bool hideIp();       // matches through the server's relay: no opponent learns this player's address
bool hideIpAlways(); // ... even when the ping that way is high (else such a match tries a direct connection)
}  // namespace cfg

namespace applog {
void write(const QString& line);  // timestamped line in mk3d-launcher.log
}
