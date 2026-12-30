# MK3D Online: server and launcher

Milestone N6 of [ROADMAP.md](ROADMAP.md): the lobby/matchmaking server, the Qt
launcher, and the launcher <-> game file protocol. The wire formats are
specified in [PROTOCOL.md](PROTOCOL.md); this page is about building, running
and hosting.

```
server/                  Python 3.13 package, asyncio + standard library only
  __main__.py            python -m server ...
  app.py                 sessions, queue, matches, lobbies, UDP rendezvous
  matchmaking.py         pairing rules (pure functions)
  db.py, auth.py, elo.py SQLite storage, scrypt passwords / tokens, Elo
  makecert.py            python -m server.makecert (self-signed certificate + fingerprint)
  client.py              python -m server.client (test client / scripted player / notices)
  tests/                 pytest suite (python -m pytest server/tests)
launcher/                Qt 6 Widgets, C++20, CMake + Ninja + MSVC
  data/{mkda,mkd,mka}.json  rosters and modes (compiled into the exe)
  data/sounds/match-found.wav  the match-found chime (compiled in; tools/py/make_chime.py makes it)
  src/                   MainWindow, pages, ServerClient (TLS), UdpRendezvous, GameProcess, MatchController
  tools/fake_game.py     development stand-in for a game executable (speaks cmd.txt/status.txt)
  tools/aqt_split_layout.py  aqtinstall shim for the Qt 6.11+ repository layout
  build.cmd              configure + build + windeployqt
```

The jukebox (page JUKEBOX) and the offline versus (Single Player's OFFLINE VERSUS button, player 2's controller) are
described in [JUKEBOX.md](JUKEBOX.md): `launcher/src/Jukebox.cpp` and `JukeboxPage.cpp`, `data/jukebox.json` (each
game's stages and music banks), `data/soundtracks/*.json`, the games' `MK3D_JUKEBOX` map file and `MK3D_VERSUS`.

## Server

### Run it locally

Python 3.11 or newer, nothing else for the server itself. The certificate
helper uses the `cryptography` package (`python -m pip install --user
cryptography`) or falls back to the `openssl` command.

```
python -m server.makecert                 # writes server-cert.pem + server-key.pem, prints the fingerprint
python -m server --host 0.0.0.0 --port 7777 --udp-port 7778 --db server.sqlite
```

The server looks for `server-cert.pem` / `server-key.pem` next to the
database unless `--cert/--key` say otherwise, and prints the SHA-256
fingerprint at start-up. Useful options:

| option | meaning |
|---|---|
| `--motd TEXT` | message of the day shown in every launcher |
| `--admins a,b` | accounts allowed to broadcast notices (`python -m server.client notice ...`) |
| `--min-client 0.1.0` | refuse older launchers |
| `--allow-same-ip` | let ranked pair two players behind one public IP (LAN events, testing) |
| `--accept-timeout 20` | seconds to accept a found match |
| `--upnp` | open the server's TCP and UDP ports on this network's router (a server on a home PC; `tools/host-server.ps1` passes it) |
| `--no-relay` | cancel a match whose players cannot reach each other instead of relaying it through the server |
| `--relay-only` | development: relay every match (tests the relay on one PC; `tools/online-e2e.ps1 -Relay`) |
| `--log-file server.log`, `--log-level DEBUG` | logging; disputes are logged as `DISPUTE` lines |
| `--plain` | development only: no TLS (launcher address `tcp://host:port`) |

State that survives restarts lives in the SQLite file (accounts, login tokens
as SHA-256, per game/mode ranked Elo and wins/losses, casual wins/losses, the
match log, every result report and the ranked sets). Queues, lobbies, series
(casual rematches, ranked sets in progress) and matches in progress are in
memory and are lost on restart.

### Tests

```
python -m pip install --user pytest pytest-asyncio
python -m pytest server/tests
```

The suite starts a real TLS server on ephemeral ports with a throw-away
certificate and database and covers accounts, pinning, rate limiting, queue
pairing (pure rules and over the wire), accept/decline/timeouts, the UDP
rendezvous and punching on 127.0.0.1, wins on agreement, no change on
disagreement, desync/unconfirmed results, lobbies, casual rematches (the same
fighters, or both picking again) and ranked sets (Elo once per set, the one who
leaves a set loses it).

### Scripted players

```
python -m server.client demo --fingerprint <fp>             # two throw-away accounts play one match
set MK3D_PASSWORD=...                                        # never on the command line
python -m server.client play --fingerprint <fp> --name tester2 --register --game mkd --mode kombat --udp-port 7002
```

`python -m server.tourbots --fingerprint <fp> --players 8` plays a whole
tournament (PROTOCOL.md 1.15) with that many scripted players: the first
creates it, the others join, each readies for its bracket matches and reports
the result derived from the match's seed; it prints the tournament's
announcements and the results, and exits 0 when every player who stayed saw
the same ones. `--size 16 --double` for the other formats, `--drop N` and
`--leave N` for players whose connection drops at their first match or who
leave at the start, `--join CODE --leave-at-start` to fill a real player's
tournament with players who forfeit at once (the real players' matches are
then the only ones played).

`play` behaves like a launcher with a simulated game: it queues, accepts,
punches, answers the stand-in game's heartbeats and reports a result derived
from the match seed, so it agrees with a launcher running
`launcher/tools/fake_game.py`.

## Launcher

### Build

Qt 6 is installed into `external/qt` with aqtinstall:

```
python -m pip install --user aqtinstall
python -m aqt list-qt windows desktop
```

Up to Qt 6.10 the plain `python -m aqt install-qt windows desktop <version>
win64_msvc2022_64 -O external/qt` works. From Qt 6.11 the online repository
keeps desktop packages in per-toolchain folders
(`qt6_6120/qt6_6120_msvc2022_64/`), which aqtinstall 3.3.0 does not find
("Failed to locate XML data for Qt version"). For 6.11 and newer, run aqt
through the shim, which only maps the architecture to the new folder name:

```
python launcher/tools/aqt_split_layout.py install-qt windows desktop 6.12.0 win64_msvc2022_64 -O external/qt
```

This repository uses Qt **6.12.0** (`external/qt/6.12.0/msvc2022_64`); MSVC
2022 binaries are ABI compatible with the VS 2026 Build Tools (MSVC 14.50).
Then:

```
launcher\build.cmd
```

or by hand:

```
tools\vsenv.cmd cmake -S launcher -B build/launcher -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=%CD%/external/qt/6.12.0/msvc2022_64
tools\vsenv.cmd cmake --build build/launcher
external\qt\6.12.0\msvc2022_64\bin\windeployqt.exe --release --no-translations --no-system-d3d-compiler --no-opengl-sw build\launcher\MK3DLauncher.exe
```

`build\launcher` is then a self-contained folder (TLS goes through the
Windows Schannel backend; no OpenSSL DLLs are needed).

### Use it

**The layout and the first run** (`src/HomeScreen.cpp`, `src/Rows.cpp`,
`src/Shell.cpp`, `src/Theme.cpp`, `MainWindow::applyShell`). The window has
two looks around the same pages:

- **No game set up yet** (a first run; `cfg::gameReady` is false for every
  game: no executable, or no extracted disc where the game looks for it): the
  classic launcher exactly as it was (`style::sheet`, its header, the game
  selector and the tab row), opened on *Build game* with a line saying what to
  do (`docs/img/launcher-first-run.png`). The moment a game is ready (its
  build finishes, or its folder is set in Settings:
  `MainWindow::checkSetupDone`, the log's `launcher: <game> is set up, the new
  launcher from here`) the new layout takes over, and every later start opens
  it directly.
- **A game is ready**: the new layout, after the launcher of MK Arcade Online
  (the same owner's; its QML was the reference, its colours and sizes are in
  `Theme.h`). It is built in Qt Widgets, painted by the launcher itself, so
  the package gains no Qt module.
  - The **home** (`docs/img/launcher-home-mkd.png`, `-mkda`, `-mka`): the
    brand top left, the account chip top right; the chosen game's title in
    gold, its year, a line about it and whether it is READY (with the
    server's count of who plays it); the three games as a **carousel**, the
    chosen one in the middle in a gold frame, its neighbours dimmed at the
    sides; and one row of **pills**: PLAY ONLINE, OFFLINE VERSUS, CONTROLS,
    OPTIONS, JUKEBOX, LEADERBOARD, PLAYERS ONLINE, QUIT. You choose the game,
    then PLAY ONLINE. LEADERBOARD opens the Leaderboard page for the chosen game
    (connecting first when offline; it needs no account), B goes back to the
    home. PLAYERS ONLINE (`PlayersPage`) opens the chosen game's players on the
    left, each with what they are doing (in launcher, in game, searching
    ranked / kasual, in ranked / kasual match, in lobby), and the game's chat
    room on the right (`ChatPanel`, shared with the Lobby page); LB / RB go to
    another game's. It needs an account (docs/PROTOCOL.md 1.14).
    `MainWindow::sendPresence` tells the server which game the home shows and
    which is open, once a second when either changed. Development: `MK3D_TEST_CHAT="line|line"` says those lines once the room is
    open (`MK3D_TEST_CHAT_GAP` ms apart, 1500 by default).
  - **PLAY ONLINE** starts the chosen game with its own menus, as on the console
    (practice is in the game); **OFFLINE VERSUS** goes straight to its two-player
    select screen. Both go through `MainWindow::playGame`, the one place the
    layout starts a game. The launcher stays open behind the game, connected
    and signed in: online play is reached from the games' own main menu, and
    that link goes in at `playGame`. A game not set up yet opens its set-up.
  - **Every other screen** is a small line over a big gold title top left, the
    account chip top right (the server's state, the player's rank badge, name
    and Elo, how many are online; a press signs in or out), and a centred dark
    **panel of rows**: label on the left, value in gold on the right, the
    chosen row in a gold outline, a help line under the panel. CONTROLS
    (`launcher-controls.png`) is player 2's controller for versus, the
    keyboard's keys and what each controller button presses (the same
    controls file as before). OPTIONS (`launcher-options.png`,
    `launcher-options-sound.png`) leads to Display, Sound (the games' volume
    sliders and the launcher's music), Online (region, max ping, input delay,
    the game port, hiding the IP address), Account (sign in, create an
    account, sign out), Set up games, Game folders, Server, Update and
    Support. The Jukebox
    (`launcher-jukebox.png`) and the set-up screen keep their own layout, in a
    panel.
  - The launcher's own online screens (Ranked, Kasual, the lobbies, King of
    the Hill, Online Practice, single player's page) are not
    in the layout: they are still in the launcher for the command line's tests
    (`--queue`, `--lobby` ...), and a developer switch shows an ONLINE pill on
    the home that opens them (`dev/online_pages=true` in the settings, or
    `MK3D_ONLINE_PAGES=1`).
  - **Behind the player's game** (2.0.10): once the game PLAY ONLINE started
    has a window, the launcher minimizes itself and nothing of it comes up
    until that game closes (`MainWindow::behindGame`). Lobbies, their chat,
    READY / WATCH / LEAVE, the line, the respect rating and the tournament
    bracket are the game's ONLINE menu's alone (`MenuBridge`); `popUp` does
    nothing then, the taskbar never flashes, an update's window and the
    certificate question wait for the game to close (`afterGame`), and the
    Lobby page no longer comes back in front after a lobby match (it did after
    every King of the Hill match in 2.0.9, over the game).
  - **F1 in a lobby in the game** (2.0.12, the owner: "make it so that it
    doesn't pop up automatically in the launcher the lobbies ... make it so
    that F1 shows the launcher lobby ... once you press F1 it works like it used
    to like after every match the lobby pops up"): the one exception. Making or
    joining a lobby brings nothing up. F1 in the game's lobby room (its hint
    line says `F1  LAUNCHER LOBBY: OFF`) asks `lobby_front` (`MenuBridge::
    lobbyFrontAsked`); the launcher restores itself, shows the Lobby page in
    front of the game with Ready chosen (`MainWindow::showLobbyOverGame`), and
    from then on does so again after every match of that lobby, Online
    Practice's excepted, as 2.0.9 did (`lobbyPopUps_`, off once the lobby is
    left). F1 flips between the two (2.0.18, the owner: "make it so that you
    could toggle between the launcher and not the launcher as many times as
    you want in lobbies with the F1 key"; `MainWindow::lobbyF1`): pressed in
    the game it always brings the Lobby page up and turns `lobbyPopUps_` on;
    pressed on the Lobby page up over the game (`eventFilter`) it always puts
    the page away (`stepAsideToGame`) and turns `lobbyPopUps_` off. 2.0.15's
    F1 was a switch for `lobbyPopUps_` alone: pressed in the game while on, it
    turned it off and brought nothing up, so F1 seemed to work every other
    time. The game's F1 also calls `AllowSetForegroundWindow` before its ask:
    the key went to the window in front, so the launcher in the background may
    take the front (Windows' rules for `SetForegroundWindow`). ui.json's
    `lobby_popups` carries it to the game, whose hint line ends `: ON` or
    `: OFF` (set closer where it would not fit; Deadly Alliance's wide
    lettering leaves out `A  SELECT`, which 2.0.12's line already lost off the
    screen's edge), and the Lobby page has a line on it while the player's game runs
    (`updateLobbyKeys`: "This page after every match: ON, the launcher stays
    open. B, Esc or L minimizes it until the next match is over; F1 minimizes
    it and turns it off.";
    off: "... OFF. B, Esc or L or F1 puts it away; F1 in the game brings it up
    and turns it on."). The controller steers it
    there: `GamepadNav` is not paused on that page, and ui.json's
    `launcher_pad` keeps the game's menu from taking the same presses (A would
    ready up behind it, B leave the lobby). It steps aside again, the game in
    front and the launcher minimized (`stepAsideToGame`), when a match begins
    (played or watched), when the lobby is left (its Leave here or in the game;
    the home is underneath then), and on B, Esc or the keyboard's B of the
    games' controls, L unless changed in CONTROLS (back to the game, still in
    the lobby, and the pop-ups stay on; the owner: "if you press L ... it just
    minimizes it"). While `lobbyPopUps_` is on it never minimizes by itself
    (2.0.22, the owner: "it actually never minimizes ... always stays on even
    when a match starts"; `staysOpen`): a match that begins puts the game in
    front and leaves the launcher's window open behind or beside it
    (`lobbyAside_`), with no controller (`lobbyHasPad` is false, so
    `launcher_pad` is too); it keeps the mouse and the keyboard only. The player
    can still minimize it (the owner: "the person could still minimize the
    launcher if they wanted to"): B, Esc or L on the page, or the window's
    button, the taskbar and Win+Down at any time, in a match too. It then stays
    down, through the next match's start as well, until a match is over, and
    the setting stays on. Going to it between matches (a click, Alt+Tab,
    restored) makes it the lobby up over the game again (`changeEvent`).
    A side mode's match can start the game again: the old window's closing
    gives Windows' foreground to the launcher left open, so for each game of a
    match `keepGameFront` takes it back once, from the launcher's window alone.
    F1 on the page, leaving the lobby and Online Practice's lobby (no page
    after every match) minimize it as before. The backdrop holds still while a
    game runs (`Backdrop::quiet`). L is
    taken before the widget with the focus (`MainWindow::eventFilter`), never
    from typing (an overlay up, a text box such as the chat's) nor when the
    keyboard does not play in the games; the game reads its keys only while its own window is in
    front, so the press is the launcher's alone. In the game's lobby room B (L)
    leaves the lobby as before and nothing of the launcher comes up. Nothing
    comes up after a match without F1, as in 2.0.10, and LB / RB do not change
    the game while it is up. F1 just as a match begins brings the Lobby page
    up once that match is over.
  - **Lobby invites** (2.0.18) are the game's alone: the host's INVITE in the
    game's lobby room and the invited player's pop-up (docs/PLAYING.md,
    PROTOCOL.md 1.10.3 and 3.6). The launcher's part is `MenuBridgeInvite.cpp`
    (the server's list and invites kept for ui.json's `invite`, the game's
    asks sent on) and its `hello` feature `invite`; its own Lobby page has no
    INVITE. What it says of the game open on the PC (`presence` `playing`)
    is what makes a player invitable.
  - Text is typed on an **on-screen keyboard** (`launcher-signin-keyboard.png`):
    the d-pad moves over the keys, A types, Y deletes, START is done, B
    cancels; a real keyboard types into it directly (Ctrl+V pastes). A value
    with many choices (a fighter, a resolution) opens as a list. The one
    exception is the **chat**, PLAYERS ONLINE's and the lobby's, one widget
    (`ChatPanel`): a panel titled CHAT with the log, and under it a real text
    box with SEND beside it, typed on the keyboard with no on-screen keyboard.
    Enter in the box or SEND sends the line (`submitted`). A click in the log
    puts the cursor in the box (`LogView::clicked`); the log stays read only,
    scrolls with the wheel and the scroll bar, and a drag still selects its
    text to copy. The d-pad reaches the box as it reaches any control and A
    sends what the keyboard typed in it: a controller alone cannot type a
    line there.
  - Every **popup is an overlay** in the same style
    (`launcher-signin.png`): MATCH FOUND, the rematch prompt, sign-in and
    create account, an update, Create lobby, every message and question.
    `scene::install` dresses each dialog as it is first shown (no frame, a
    gold-edged panel, the launcher dimmed under it); MATCH FOUND still comes
    up in front of a running game as before.
  - Along the bottom, the **prompt bar** says what the buttons do for what is
    chosen, as the controller in hand names them (or the keys when none is
    plugged in); a click on a hint presses it. While something is going on (a
    search, a match, a game running) a chip beside the account says so on
    every screen; a press opens its screen.
  - **Behind every screen** stands Deception's main-menu storm
    (`src/Storm.cpp`): its sky, clouds and lightning moving as the game's do
    (no temple, fighter, menu or DECEPTION banner), with its music (the intro
    once, then its loop), rain and thunder at the game's own levels. All of it
    is read from the player's own Deception (`assets\art\screen_engine.ssf`'s
    main menu, `assets\sndsxbox\shell_music.msx` and `shell.msx`) and kept
    beside the launcher's settings (`storm\`, made again when those files
    change); none of it ships. Without Deception the backdrop is the chosen
    game's picture over stone and embers, and the launcher is silent. The
    sound fades out while any game is open (the player's game, versus, a
    match's game: `GameProcess::anyOpen`) or a jukebox song is previewed, and
    comes back where it was when the last one closes (the log's `storm: sound
    paused` and `storm: sound back`). OPTIONS, Sound, *Launcher music* sets
    its level (0 turns it off); `MK3D_STORM_VOLUME=0` silences it for tests,
    and the offscreen platform and `dev/background` never play it.

**How the screens are made** (`Rows.h`). The pages keep the controls and the
logic they always had (`PlayPages.cpp`, `LobbyPage.cpp`, `ToolPages.cpp`,
`ControlsPage.cpp`, `Dialogs.cpp`): a combo box, a check box, a button, a line
edit, a label. None of them is shown. A **row** stands for one control: it
shows what the control says and does what a press on it would, and looks at it
again every 120 ms, so whatever a page does to a control (its text, enabled,
hidden) shows without the page knowing about rows. Pills and status panels
stand for buttons and labels the same way. Nothing in `MatchController`,
`ServerClient` or the server changed for the layout.

**Controller, keyboard, mouse.** The d-pad or the stick moves the choice (left
and right change a row's value), A presses, B goes back a screen, LB / RB
change the game from anywhere, START finds a match on a queue's screen and
readies up in a lobby, Y opens OPTIONS from the home (`GamepadNav`). The
arrow keys, Enter, Esc, Page Up / Page Down, F5 and F2 do the same on a
keyboard; the mouse chooses what it points at.

**Game pictures** (`GameArt.h`). Each game's card shows one picture of the
game with its logo, and the backdrop is the chosen one across the whole
window, blurred and darkened, over a drawn dark scene with embers (Deception's
storm once it is set up). The pictures are the owner's, one a game, shipped in
the launcher (`launcher/data/art/<game>.jpg`). A game without one would show the
logo from its `default.xbe` (`TitleImage`), else its short name.
Up to 2.0.9 the launcher took pictures of the games' windows while they ran (`art\<game>\still-*.jpg`
beside its settings); it no longer does, and deletes those it kept.

**Type.** Bahnschrift, the typeface Windows 10 and 11 ship, asked for by name
(`theme::family`; Segoe UI where it is missing). No font file is in the
repository or the package.

For tests: `MK3D_SNAP_EVERY=<ms>` with `--snap-dir` saves a picture of the
window that often (`tick-NN.png`, a popup open over it drawn in its place),
`MK3D_SNAP_SIZE=1120x720` sizes the window first, and
`MK3D_PAD_SCRIPT=down,right,a,b,lb,rb,start,y,...` presses those controller
buttons one every 800 ms from 5 s after the start (with
`MK3D_PAD_ANY_WINDOW=1` on the offscreen platform, where the script goes on
through popups too), the log saying where each press left the choice
(`pad: ...`). `--page home`, `--page online` and the other page names open a
screen directly.

The notes below describe each part of the launcher. In the new layout Ranked,
Kasual and the Lobby are reached from the games' own menus
(and the developer switch above); Build game and Support are under OPTIONS; a page's own *Refresh* or log may be a row or a
line of the panel instead of a button or a box.

1. **Settings**: server address (`host:7777`) and the fingerprint the server
   operator published, then *Connect*. With an empty fingerprint the launcher
   shows the presented one and asks whether to trust it. Set each game's
   folder and executable (defaults: `games\<game>` and the executable in it
   beside the launcher of a player package, else `recomp/<game>` and
   `recomp/<game>/out/build/release/<MKD|MKA|MKDA>.exe`), input delay (0-4, 1
   unless changed; a match takes the larger of the two players'), *More delay
   when the ping is high* (0.1.18, cfg `online/auto_delay`, on by default:
   `MatchController::matchDelay` raises `match_go`'s delay to `autoDelayFor`
   its `rtt_ms`, the frames of the one-way trip but one, 6 at most; both games
   play the larger of their two, netplay `AgreeDelay`), region, max ping, the
   game UDP port (default 7001), *Hide my IP address from opponents* (cfg
   `online/hide_ip`: `relay` in `queue_join` and `lobby_ready`, PROTOCOL.md
   1.7; while ticked, a line under it says what it costs from here: twice the
   ping to the server at least; a match relayed for it says so in the log,
   `relay_why` in `match_peer`; past the server's `direct_above_ms` such a
   match tries a direct connection, and the log says so and why: `direct_why`,
   `relay_rtt`, `back`), under it *Even when the ping through the server is
   high* (0.1.18, cfg `online/hide_ip_always`: `hide_always`, never tried
   directly), *Play a sound when a match is found*
   (`online/match_sound`, on unless unticked: the MATCH FOUND window comes with
   a one-second chime, `data/sounds/match-found.wav`, which
   `tools/py/make_chime.py` makes, played from memory with `winutil::playWav`;
   the log says `sound: match found chime`; `tools/online-e2e.ps1` turns it off)
   and the display (window
   mode, resolution (the main monitor's own, `desktop`, the default, then every
   size its display modes offer, `winutil::displaySizes`; a window at the
   monitor's resolution is as large as fits on the screen), *V-sync* (*On*:
   frames never tear, whatever a graphics driver forces; *On, G-SYNC or FreeSync
   monitor*, `display/adaptive_sync`: frames may tear, which such a monitor needs
   to follow the game; *Off*), *Brightness* (`display/brightness`, 100 % unless
   changed: the runtime's `brightness`, a gamma curve over the game's own ramp,
   blacks and whites kept), *Stretch the picture to fill the screen*
   (`display/stretch_4x3`, on unless unticked; the runtime's `stretch_4x3`, all
   three games: the picture over the whole screen or window whatever its shape,
   Deadly Alliance's 4:3 one too, else each game's own shape between bars,
   runtime patch 0050; the key's name is from when it was Deadly Alliance's
   alone; a game for online play of Deception or Armageddon is 16:9 on every
   screen, between bars above and below on a narrower one, stretch or not:
   runtime patch 0051, `mk3d::link::ApplyLauncherDisplay`; until 2.0.1 a *Frame data in practice*
   box too, `display/frame_data`: the panel is on at every start now,
   `recomp/common/src/mk3d/framedata.h`; F7 in
   the game hides or shows it, F8 steps through the dummy's block; the practice record,
   `recomp/common/src/mk3d/record.h`, is always on in practice: F9 records the
   dummy, F10 plays it, F11 picks the slot, F12 the playback mode): borderless at the
   monitor's own resolution unless changed; a game takes them over its
   `settings.toml` when it starts, through `MK3D_DISPLAY`, `MK3D_RESOLUTION`,
   `MK3D_VSYNC`, `MK3D_ADAPTIVE_SYNC`, `MK3D_BRIGHTNESS` and `MK3D_STRETCH_4X3`,
   and follows later changes while it runs: `cfg::set` writes
   every `display/` key into `display.txt` beside the settings file
   (`cfg::writeDisplayFile`, `MK3D_DISPLAY_FILE`, PROTOCOL.md 3.1), the window's
   mode and size taking effect the next time the game is in front). A
   `defaults.ini` beside the launcher (a player package's server) supplies
   any setting the settings file does not have.
2. **Sign in** (top right): create an account or sign in; "remember me" keeps
   a 30-day login token in the settings file. A launcher that never signed in
   on this PC opens the window by itself, on *create account*, once a run when
   it first connects (not with `--user`, `--local-test` or `--extract`).
3. **Game selector** (Deadly Alliance / Deception / Armageddon) switches every
   page; modes and rosters come from `launcher/data/<game>.json`. Each button
   shows the game's own logo once the game is extracted: the title image its
   `default.xbe` carries for the Xbox dashboard (`TitleImage.cpp`, read again
   when a build finishes), the same the game's window shows as its icon
   (runtime patch 0034), so the release ships none of it. The header's logo
   and the launcher's icon (window and `MK3DLauncher.exe`) are the MK3D logo,
   `launcher/data/logo` (`style::logo`, `style::appIcon`, `MK3DLauncher.rc`),
   which `tools/py/make_logo.py` makes from the logo art.
4. **Ranked / Kasual** (Kasual is the casual queue, `casual` in the protocol and
   the settings): pick the mode and fighter, *Find match*. With *Pick my
   fighter on the game's own select screen* (`[online] pick_in_game`, on by
   default) the launcher sends no fighter and the player picks in the game when
   the match starts (docs/PROTOCOL.md 3.3). The game is
   started in the background and boots to its hold point while you search.
   When a match is found you have 20 s to accept (the MATCH FOUND window stays
   on top, and takes the front back when a game window opens over it: the
   match's game starting the moment a waiting player's search began did); then
   the launcher punches
   the opponent on the game port, measures the ping, writes the `start` line
   into the game's `cmd.txt`, reports the result the game writes to
   `status.txt`, and parks the game again. *Your record* shows the wins and
   losses of that game and mode (and the Elo in Ranked). After the match a
   series card shows the score against that opponent (docs/PROTOCOL.md
   1.9.1; in Ranked also the opponent's rank, and who keeps their fighter for
   the next match): Kasual offers *Rematch* (0.1.18: in kombat both go back to
   the select screen and pick again, when both press it; the *Select* button is
   gone) and *Leave* for 60 s, after every match, one that did not count
   included (0.1.14: a Kasual series ends only when a player leaves it or lets
   that time run out); the game reports the fighters with its result. A ranked
   set (first to 3; first to 2 before 0.1.21) asks for its next match by itself
   once the game is back at its hold point, its matches after the first at the
   select screen too, where only the last match's loser picks (the winner's
   fighter and costume are picked by the game), and *Leave set* asks first when
   leaving would lose the set. The Ranked page's record shows the rank the
   server gives it (by its set wins while they are few, then by its Elo:
   `welcome.rank_wins` and `welcome.ranks`), with its badge, and the next one
   (the record's `next`, with the wins or Elo that reach it; the whole ladder
   and the wins rule in its tooltip), the Leaderboard a Rank column with each
   rank's badge and yours by your place, the ranked *Match found* window your
   rank, and a set's end the rank change (up or down by the ladder's order, so
   a set won that ends the wins rule's Fighter at an Elo under 675 reads as
   down). The MK ranks' (MK King, MK Emperor, MK God, MK God Prime) larger
   pictures (`-big`, Deadly Alliance's pages) are 0.85 of Eldest God's height
   and 1.5 x 0.85 of its width, their regular ones (the other games' pages, the
   top bar's name) keep their art's shape (about 3 to 1) with Eldest God's area
   (`tools/py/make_ranks.py`); both drawn at their own shape. MK God Prime is
   Deadly Alliance's rank only (the server's `ranks_by_game`; the Ranked page's
   and leaderboard's ladder tooltips show the game's own). The badges
   (`style::rankBadge`, built in from `launcher/data/ranks`, by the title in
   lower case with dashes for spaces; on Deadly Alliance's pages Warrior to
   Titan longer, their `-long` pictures, `style::rankLonger`) show in a lobby
   by each member's name too, and the start line names both players'
   (`p1_rank`, `p2_rank`) for the games' own, beside the timer
   above each player's health bar (`ranks/` beside the launcher). `[dev] background`
   (`cfg::devBackground`, tests on a PC someone uses, `tools/online-e2e.ps1
   -Background`): games start minimized and no window is brought to the front.
   *Search again when a set or series ends* (0.1.18, cfg
   `online/search_again`, on by default,
   `--search-again on|off`): once a series is over, not left by this player,
   the same search starts again by itself (`MatchController::
   maybeSearchAfterSeries`, `searchesAgain`), practice while you wait with it.
   *CANCEL SEARCH* (`MatchController::cancelSearch`; while a match is offered
   it declines it first) closes what the search opened (0.1.14): practice it
   started and the match's game, unless a lobby's *Ready* wants that game
   (`prepareGame`); single player, or practice opened with *PRACTICE* before
   the search, stays. A match's game frozen behind single player is resumed
   hidden for its quit (`MatchController::closeGame`). `--cancel-search N`
   presses it in tests.
5. **Lobby**: create (optional password, best of 1/3/5, death traps), join from
   the list or by 5-letter code, pick a fighter (or *Pick in the game*), chat
   (the same CHAT panel as PLAYERS ONLINE's, on the right under the players:
   type in its box, Enter or SEND sends; no on-screen keyboard), *Ready*:
   both players ready start the match after the server's 3-2-1 countdown
   (`starts_in`, shown under the controls; no START). The rows
   *Mode*, *King of the Hill*, *Death traps* and *Rounds* are the lobby's
   options: the host turns them between matches (`lobby_settings`,
   docs/PROTOCOL.md 1.10.5; one message 0.4 s after the last press, or with
   Ready before that; both ready again), everyone else sees them greyed out.
   With a server without `lobby_options` the host changes death traps alone.
   *Remove a player*, the host's alone (hidden for everyone else and with a
   server without `lobby_kick`, grey while nobody else is in): a list of the
   others, then *Remove NAME?* with *No* chosen first, then `lobby_kick`
   (docs/PROTOCOL.md 1.10.6), at any time. *Watch selected* (or *Watch* in the
   lobby) makes you a spectator: each lobby match plays in your game from both
   players' feeds (docs/PROTOCOL.md 1.10.1; `FeedLink` passes them between game
   and server: a player's game writes to a TCP port of the launcher's on
   127.0.0.1, a spectator's reads from one). A watched match that ends early
   (`spectate_end` not `agreed`) is dropped from what waits to be watched, and
   one being set up parks its game after 15 s if the game is not in it (the
   players' games may never have met: the watching game would wait for that
   meeting for two minutes); a game reports `starting` once it took a start, so
   the next one is never sent into it. A spectator whose connection drops keeps
   watching: the server puts them back in the lobby at the next login within
   60 s and sends the feed again (the page waits 70 s before it stops the
   watching). *Play* takes a free place again. *Leave* (the server's
   `lobby_left`, which a player's own leave gets, and one the host removed: its
   `message` is then shown, over the launcher and in the game) closes the game the lobby
   started (`MatchController::closeGameWhenIdle`): at once in the middle of its
   match too, or of the last match's ending (1.0.8: the game quits, the match is
   reported as left, which a lobby match keeps no record of; before, the game
   waited for the match to end, which Online Practice never does by itself and a
   side mode only after minutes); a watched match ends first; a search, a
   lobby's *Ready* or a match to watch wanting the game before then keeps it, and
   a dropped connection never closes it.
   **King of the Hill** (*Create lobby*'s box, greyed out when the server's
   `welcome` does not list `koth`, and not for Online Practice; docs/PROTOCOL.md
   1.10.2): the members' table lists the two
   players (the king first, *KING*), then the line (*NEXT*, *IN LINE, n*), then
   who watches only, with a *Respect* column; the role button is *Watch* for a
   player, *Leave line* for one waiting and *Get in line* for one who watches
   only, and a member in line keeps the fighter box (`lobby_character` is
   allowed to a spectator while a match runs). The server calls a spectator up
   while their game may still show the match just played: the page never stops
   that watch, and *Ready* stays off while `MatchController::inMatch()` (the
   game watches, or plays a match's end) and comes on with the phase change. A
   rater of the last match gets a row of buttons, 0 to 10, with the rating's
   seconds (`lobby_rate`); after a match the window comes back in front with
   the focus on its middle button, then on *Ready*. The rating's window opens
   only once everyone in the lobby is back in it (2.0.26): until then the
   lobby's `rating_wait` has it (`rating` is `null`), there are no buttons and
   the status line says who the window waits for and the seconds it waits at
   most (the server's 60 s cap). `MenuBridge::reportBack` (the one place, page
   or game) sends `lobby_back` for that match when this launcher's game shows
   no match any more (`MatchController::inMatch()` false: the phase change
   that also turns *Ready* on), at once when it already does not, and it
   sends it once per match; the hello's `features` lists `lobby_back`. The
   status line says where the member stands, the rating's time and the
   players' ready deadline (`ready_by`). The Leaderboard page has *By Elo* and *By Respect Points*
   (`leaderboard` with `by`) and a *Respect* column, both only on a server
   with `koth`.
6. **Single player**: *PLAY* starts the game plainly (no `MK3D_NET`), so it
   runs its own menus as on the console, its practice mode included, with
   every fighter, costume and arena unlocked as in every game the launcher
   starts (each game's autopilot sets the built-in unlock masks, which every
   unlock check ORs in and nothing saves, at every frame from the first:
   `Unlock` in each `autopilot.cpp`; `<GAME>_UNLOCK_ALL=0` keeps the Xbox
   game's own locks outside launcher matches and practice, for tests);
   *PRACTICE* starts it with `MK3D_TRAINING=1` (below), straight to practice's
   character select;
   *Close the game* closes its window as the player would. One game runs at a time,
   but a queue search can run alongside it (standby): no match game boots
   while it is open (one that was waiting is frozen), the match-found prompt
   comes up over it, and accepting freezes it (`winutil::freezeProcess`: its
   windows hidden, then `NtSuspendProcess` on it and any process it started)
   and starts or thaws the match's game. Once nothing more is to be played
   online (the match, its rematches or its set are over, or it was cancelled
   before it started) the match's game is frozen at its hold point and single
   player is thawed and brought to the front, where it stood (runtime patch
   0020 keeps the frozen minutes out of its clock). Lobby matches still wait
   for single player to close. *Practice while you wait* (Ranked and Kasual,
   `cfg::practiceWhileWaiting`, on by default): the search starts practice
   alone (`MK3D_TRAINING=1`: the autopilot takes it to practice's character
   select, only player 1 taking part, and hands it over), no match game beside
   it (one still up from before closes); accepting a match closes practice
   (`MatchController::closeSolo`) and starts the match's game, brought to the
   front once it is at its hold point, and a match that falls through puts the
   search back, which starts practice again and closes the match's game. A
   series that ends (the server's `series` with state `over`: Kasual or a
   ranked set) starts practice again too, in the series' game, once the
   match's game parked (`MatchController::maybePracticeAfterSeries`, 0.1.17;
   not with single player set aside, a lobby's game or a match to watch; from
   0.1.18 the search that starts again brings practice instead, when *Search
   again* is on).
   Practice opened with *PRACTICE* before a search goes the same way; single
   player is frozen as above. In a source build the **Local test** box
   starts two instances on this PC (UDP 7001/7002) with matching start lines,
   no server needed; a player package hides it.
7. **Leaderboard**: top 100 by Elo per game and mode.
8. **Build game**: pick your disc image (`.iso` / `.xiso.iso`), *EXTRACT AND
   BUILD*. The launcher reads the image's Xbox file system itself
   (`src/Xiso.cpp`, the reader `tools/py/xiso.py` also is: an XISO or a whole
   disc dump, no Python), checks the disc's `default.xbe` against the release
   the build is made for (`xbe_sha1` in `launcher/data/<game>.json`) and the
   free space, extracts into `<game
   folder>/assets` on a worker thread with a progress bar, then starts the
   game once so it compiles its code library (*Launch once to compile* does
   that again by hand). Before any game start, a player package's
   `toolchain\` (clang and lld, kept once) is hard-linked into the game's
   compiler folder, and a game without its files is not started. Another
   release (`Game::otherRelease`: the xbe's header time stamp and certificate
   title ID, region and version against `xbe_time` / `xbe_version` /
   `title_id`) is named for the player (an earlier or later print, the PAL or
   Japanese release, another game) and neither extracted nor started: its code
   is laid out differently, so the game would crash. A modified copy of the
   right release (the same header time stamp) asks before extracting and
   starts.
9. **Controls**: which keys press each button of the original Xbox controller
   (two at most; click one and press the new key, Esc cancels, *No key*
   clears it; a key given to another button leaves the one that had it) and
   what each button of a PC controller presses, named by where it sits (the
   bottom face button is Xbox A, PlayStation cross, Switch B). The Xbox
   buttons are named by what they do in the selected game's default layout,
   then the button (`controls::controlText`: "Attack 1 (X)", "Block (Right
   trigger)", Deadly Alliance's "Throw / special (Black button)"), listed
   moves, attacks 1 to 4, block, stance change, throw, the rest. Saved at each
   change to `controls.toml` beside the settings file; the launcher hands its
   path to every game it starts (`XBE_CONTROLS`), and a running game reads it
   again within a second (runtime patch 0016). Without the file the games keep
   the layout of patch 0013.
10. **Socials** (`SupportPage`; SUPPORT before 2.0.7): where to follow
   ImTheBlindGuy: a card each for YouTube (`youtube.com/@lmTheBIindGuy`, its videos)
   and Twitch (`twitch.tv/imtheblindguy`), whose button opens it in the
   browser. The tab row's buttons keep their names whole (fixed width, 10 px
   padding, letter spacing 1.5): all ten fit the narrowest window (1120).

Files next to the exe (or `%LOCALAPPDATA%\MK3D\MK3D Online` when that folder
is read-only): `mk3d-launcher.ini`, `controls.toml`, `mk3d-launcher.log` and
`sessions\`, one folder per game process with its `cmd.txt`, `status.txt`,
`game.log` and a `net-<match>.log` for each online match (every frame's
inputs); the newest 30 sessions are kept.

Matches bind the game UDP port on every interface, so a player across the
internet reaches this one even when the server runs on this PC; `[dev]
udp_loopback=true` keeps one-PC tests on loopback (`tools\online-e2e.ps1`
sets it). A peer the server sees at a loopback or private address plays on the
server's own network: from outside, the launcher reaches it at the server's
address (its own port), and a punch that arrives from a port the server did
not see becomes one more address to punch.

The player package for friends (launcher, Qt, the three games, no game data,
no Python): `tools\package.ps1`, see [HOSTING.md](HOSTING.md); what a player
does with it: [PLAYING.md](PLAYING.md).

A controller steers the launcher (`src/GamepadNav.cpp`, SDL3 static at the
games' version and hints, so the same pads work): only while the foreground
window is one of the launcher's, since the games read the controllers in the
background too. The d-pad or left stick moves the focus to the nearest control
that way (a list or table moves its own current item first, to its edge), A
clicks (a combo box opens its list, which then takes up / down / A / B), B is
Esc in a dialog except MATCH FOUND and the rematch prompt
(`GamepadNav::keepFromBack`), LB / RB step the pages, START presses FIND MATCH
on a queue page and Ready on the Lobby page (`LobbyPage::pressReady`); with the
developer switch's pages and no game of the player's own, after every lobby
match the main window comes back in front on the Lobby page with Ready focused
(`MainWindow`, on the phase going back to Idle from a match).
Buttons held when a launcher window comes to the front (a
prompt over the game) count only once let go, after 250 ms of quiet. While a
match is connecting, played, reported or watched (`MatchController::inMatch`),
and from 2.0.1 while any game the player has on screen is open
(`MatchController::gameOpen`: their own game, single player, a local pair),
the controller does nothing in the launcher at all (`GamepadNav::paused`): a
launcher left as the foreground window by a game that could not take the focus
used to act on a fight's presses, and a player's buttons once reached the
account menu's Sign out mid-match (Sign out is disabled during a match too).
The exception (2.0.12) is the Lobby page brought up in front of the player's
game by F1 in its lobby, or after a match until F1 on it put it away
(`MainWindow::lobbyHasPad`): the
controller steers it while it is in front, and `GamepadNav::frontChanged`
rewrites ui.json at once so its `launcher_pad` keeps the game's menu from
taking the same presses. The focus
shows gold (`Style.cpp`). `MK3D_PAD_ANY_WINDOW=1` takes any active launcher
window as in front, for tests on Qt's offscreen platform with an SDL virtual
gamepad.

**Players right now** (0.1.13, `QueuePage::updatePlayers`): the Matchmaking card
shows the server's counts for the page's game (`online.games`, PROTOCOL.md
1.6) and how many of the searches are in this page's queue (`online.queues`:
the mode, Kasual or Ranked, a Kasual search's death traps), this player's own
search left out while it runs; under them, who searches right now (`online.searchers`),
game by game, this page's game first and five names a game at most, what each
one searches for in the tooltip (0.1.14). Region and max ping share a row, so
the card fits at the window's smallest.

**Crash reports** (0.1.12, `MatchController::watchForCrash`): a game that ends
with an exception's exit code (`0x8...`/`0xC...`, never the launcher's own kill,
`0xF291`, nor `0xFFFFFFFF`), or whose log ends with the crash line every game
writes on a crash (runtime `app/main.cpp` `LogCrashLine`: `crash: C0000005 at
MKA.exe+1A2B3C on a game thread`), is reported to the server (PROTOCOL.md 1.13)
with what was going on, and logged here. An abort (exit code `C0000409`) names
where abort was called and, in brackets, the calls that led there (0.1.14,
runtime patch 0030): `crash: abort at MKD.exe+1459A4 (MKD.exe+147ABC
MKD.dll+5F21C) on a game thread`; the report carries everything after ` at `.
The one abort every game had through 0.1.15 (`MKD.dll+2E01CE`, `MKA.dll+4361C6`,
`MKDA.dll+2169D5`: death traps, fatalities, Quan Chi) is fixed in 0.1.16
(recompiler patch 0033, `recomp/README.md`); a game logs `sfiber: switch to
fiber N inside a catch block` if what caused it ever comes back.
`tools/online-e2e.ps1 -CrashA N` crashes A's game N seconds into its match (a
thread at address 0). From 0.1.18 a game that cannot start its renderer (no
Direct3D 12 on any of the PC's graphics cards: an old card, or no driver for
it) tells its player so, logs `crash: fatal at no Direct3D 12 device (<card>)
on a game thread` and ends with exit code 3, reported like a crash (runtime
`app::Fatal`; before, it went on and crashed at its first draw, `C0000005 at
<G>.exe+688C9`). A game whose window stopped answering for 5 s (runtime
`WatchWindow`: a line `hang: ...`, the guest threads' stacks, a dump in
CrashDumps `<G>.hang.<time>.dmp`) and was then ended from outside or by the
launcher is reported as `hang: the game window stopped answering`.

**Desync reports** (0.1.15, `MatchController::reportDesync`): a match whose
games went out of step (the game's `desync` status) is reported with what the
game logged of it, 1.5 s later so the failed check's own line is written:
Windows, the processor and the game's executable from the log's start, the
match's lines from the link's `start` line (picks, the setup both games agreed
on or the lines saying it differs, the check; not the per-second stats), and the
game's extracted files (count, bytes, a hash of names and sizes: `gameFiles`,
once a run), IP addresses and user folders taken out (PROTOCOL.md 1.13.1).
`MK3D_FAKE_RESULT=desync` makes `launcher/tools/fake_game.py` write such a log.

**Frame captures for players** (0.1.15, `GameProcess::start`): every game gets
`XBE_CAPTURE_DIR=<session>\captures`, so F3 in the game saves a capture there
(`<HHMMSS>\`: `frame.txt` with every draw, its shaders and textures, the render
targets as the frame moved between them, `final.bmp`, then `next_00.bmp` to
`next_19.bmp`, the next 20 frames' pictures, runtime `d3d12.cpp` `cap_next_`),
and the game's log says so. What a player who sees textures flicker or drawn
wrong sends; the session folders are kept 30 starts, as before. Every game's
log also carries a `gpu:` line every two minutes (runtime patch 0032,
`LogGpuStatus`: textures held, colour and depth render targets and their free
views, video memory used of the budget; `XBE_GPU_STATUS_EVERY=<presents>`
changes how often), and says when a texture or render target could not be made.
Render targets the game no longer uses give their views back once every view
is taken (`EvictTargets`): before, a long session could run out, and what the
game drew into a new target was lost without a word.

**F3 reports** (0.1.18, `ReportSender`, PROTOCOL.md 1.13.2): every two seconds
the launcher looks in its running games' sessions (`MatchController::
runningGames`) for a new capture; once its last picture is saved (or 15 s on)
it sends it to the server: the pictures as JPEG (the frame at most 1920 wide,
the next ones 1280), the textures as PNG within 4 MB, the frame's draws, the end
of the game log (256 KB, IP addresses and user folders taken out) and an
`info.txt`, two parts of 11,400 bytes every 0.1 s, and says so in its notice
line. The game shows a line at the top of its screen for 5 s once F3 is
pressed (`mk3d::names` ReportNotice). The server keeps reports under
`/var/lib/mk3d/reports/<day>/`; `scp -r` that folder to look at them.

**How a game ended** (0.1.14, `MatchController::reportLeft`): a game that ends
during a match reports `left` with `exit` and `exit_code` (PROTOCOL.md 1.9),
the server logging both with the abandoned match. `exit` comes from the last
lines of the session's `game.log` before its `Exit (` line (runtime patches
0027 and 0029): `crash`, `asked to leave N` (the game called
`HalReturnToFirmware`, as a console going back to its dashboard), `shut down`,
`relaunched`, `window closed` (a clean end the game said nothing about) or
`ended from outside` (no `Exit (` line at all: killed, or its PC's doing).
`tools/online-e2e.ps1 -CloseA N` closes A's game window N seconds into its
match (a clean end; `-QuitA N` kills it).

**A match's opening** (0.1.12, `recomp/common/src/mk3d/netplay.cpp`
`kIntroFrames`): its first 120 frames (the load and the first round's intro,
where nobody can move) are no input on both sides, known before they run, so
neither game waits on the other's input there; the load's lockstep used to
cost a frame per one-way trip (about 5 s of slow motion at the start of every
match at 180 ms of ping, one frame of delay). Each game logs how long its
opening took and any 60 frames that took over 1.5 s. Launcher matches take
`<GAME>_NET_LAG`/`_JITTER`/`_LOSS` (simulated network, tests), and
`<GAME>_NET_NO_INTRO=1` (both games) waits as before.

**No UDP to the server** (0.1.12, `src/TunnelBridge.cpp`, PROTOCOL.md 2.4.1):
a match whose hellos get no answer within 4 s (and every match after a hello
that went unanswered, until one is answered again) asks the server for the
tunnel. Its packets then go through the server's relay over the launcher's TLS
connection: a UDP port on 127.0.0.1 stands in for the relay, the punch and then
the game send to it, and the launcher passes them on both ways. The log says
`The server did not answer on UDP` and, at the end, how many packets went
through the connection. `[dev] udp_blocked=true` keeps everything from the
server's UDP port as a blocked network would (`tools\online-e2e.ps1 -NoUdpA`;
with `-Exe launcher\tools\fake_game.py` and `QT_QPA_PLATFORM=offscreen` the
whole path runs without a window).

**Updates** (from 0.1.7, `src/Updater.cpp`). The server names the latest
release, and every release is required (the owner, 2026-12-03): the server
turns an older launcher away with it (PROTOCOL.md 1.3, the `client_outdated`
reply) at its hello, or, connected when the release comes out, once its match
or set is over. A player package then shows it in a window (UPDATE NEEDED:
UPDATE NOW, LATER, the notes and a link to the release page; after LATER a
footer button brings it back, and the launcher stays off the server), every
time the server turns it away. (`welcome.update` and an `update` push, which
it offers as UPDATE AVAILABLE, are no longer sent.) UPDATE
NOW downloads the zip into `update\` beside the launcher, checks its size and
SHA-256 against the server's (whose certificate is pinned; the download host is
not trusted), unpacks it with Windows' `tar` (PowerShell's `Expand-Archive` if
that fails) and checks its `VERSION.txt`. It goes in once nothing uses the
games: no match, search or watched match, no single-player game open (the game
waiting at its hold point is closed). Each file the release has is renamed to
`<name>.mk3d-old` (a running program's file can be renamed, not replaced) and
the new one moved in; a failure moves every file back and says which file
stopped it. Then the new launcher starts with `--updated <old version>
--config <the same settings>` and this one closes; the new one waits for the
settings' instance lock, says what it is now, and deletes the files listed in
`update\old-files.txt` once they are free (at every start, retried for 20 s
after an update). Only the release's files change: settings, saves, sessions,
the disc images and the games' built code stay. At every start the launcher
looks for games whose code no longer matches their executable
(`GameProcess::codeStale`: `compiler\work\<EXE>\built.txt` against the
executable's size and time) and has each build it again, one at a time, with
the game's `--prepare` (its own progress window, no Start page; exit code 0
once ready), so the next match or single player finds it ready; meanwhile that
game does not start (`MatchController::prepareStaleCode`). A game the launcher
starts for online play goes on by itself once its code is built
(`--autostart`). A source build, or a folder the launcher cannot write to, only
links to the release page.

Making a release that installs itself: `tools\package.ps1 -Build`, publish
the zip on GitHub as `MK3D-Online-<version>-windows.zip` under the tag
`v<version>`, then `tools\deploy-server.ps1 ... -Release <the zip> -Notes "..."`
(add `-ReleaseOnly` to leave the server running as it is): it checks that the
link serves that zip and writes the server's `update.json`. From then on
every older launcher must take it: no `-MinClient` is needed.

### Without the game

Until the game side of PROTOCOL.md section 3 lands in `recomp/`, point a
game's executable at `launcher/tools/fake_game.py` (Settings, *Game folders*).
The launcher runs `.py` files with the configured Python. The stand-in goes
`booting` -> `ready`, binds the start line's `local_port`, exchanges
heartbeats with `remote`, writes `in_match`, and after `MK3D_FAKE_SECONDS`
(default 6) writes a result computed from the seed, so both sides agree.

Command-line options for development and automation:

| option | effect |
|---|---|
| `--config <ini>` | use another settings file (two launchers on one PC need two) |
| `--server host:port`, `--fingerprint <hex>` | override and store the server settings |
| `--user NAME [--register]` | sign in (or create) with the password from `MK3D_DEV_PASSWORD` (`--password-env` picks another variable) |
| `--queue casual\|ranked --game mkd --mode kombat --character Scorpion` | search right after signing in |
| `--auto-accept N` | accept a found match after N seconds |
| `--cancel-search N` | with `--queue`: cancel the search N seconds after it starts, as CANCEL SEARCH does (the games it opened close) |
| `--rematches N` | with `--queue casual`: choose a rematch after each match, N times (a ranked set plays on by itself) |
| `--rematch-choice rematch,select` | what each of those choices is: `rematch` (the same fighters) or `select` (both pick again); the last one repeats (default `rematch`; `tools/online-e2e.ps1 -RematchChoice`) |
| `--leave-series` | once those are chosen, leave the series at once instead of letting its time run out |
| `--leave-lobby` | with `--lobby host\|join`: once the `--lobby-matches` are played, leave the lobby, which closes its game (`tools/online-e2e.ps1 -LeaveLobbyA`) |
| `--leave-lobby-in-match <s>` | with `--lobby host\|join`: leave the lobby that many seconds into its first match, which ends it (reported as left) and closes its game at once (1.0.8; `tools/online-e2e.ps1 -LeaveLobbyAInMatch <s>`) |
| `--solo` | with `--queue`: start single player first and search alongside it, standby (`tools/online-e2e.ps1 -StandbyA`) |
| `--practice on\|off` | practice while a search waits, saved like the queue pages' box (`tools/online-e2e.ps1 -PracticeA` writes it into launcher A's ini) |
| `--lobby host\|join\|watch --lobby-name NAME --game mkd --mode kombat --character Scorpion` | host a lobby of that name and mark ready (its match starts by itself once both are), join it by name and mark ready, or watch it as a spectator (`tools/online-e2e.ps1 -Watch`) |
| `--koth` | with `--lobby host`: a King of the Hill lobby; `--lobby join` then also joins one whose places are taken (into the line) and readies only while it is one of the two players |
| `--duel` | with `--lobby host`: a private match, on the list (2.0.23); `--rematches` and `--rematch-choice` on both sides answer its after-match menu |
| `--rate N` | in a King of the Hill lobby: rate each match watched, N from 0 to 10, once the game has shown its end |
| `--snap-dir <folder>` | save pictures of the window there as the lobby changes (`lobby-NN.png`) and, on the Leaderboard page, of both orders (`leaderboard-elo.png`, `leaderboard-respect.png`); started on the Lobby page without `--lobby`, first the Create lobby window (`create-lobby.png`, and `create-lobby-practice.png` as the Online Practice window), then the leaderboard's; with `--page <name>`, a picture of that page once the window is up (`page-<name>.png`) |
| `--death-traps on\|off` | the arenas' death traps this player searches for or hosts, saved like the Kasual page's box (`tools/online-e2e.ps1 -DeathTraps`) |
| `--page home\|ranked\|casual\|lobby\|single\|leaderboard\|build\|controls\|settings` | start page (`practice`, its old name, opens `single`); without it the home, or *Build game* while no game is set up |
| `--local-test` | start the two-instance loopback test |
| `--extract <image>` | open *Build game* and extract that image |
| `--auto-update` | install an update the server offers at once, without asking (tests) |
| `--updated <version>` | given by an update to the launcher it starts: wait for the old one to close, then delete what it set aside |
| `--play mkda\|mkd\|mka` | start the player's own game at once, with its online menu (`MatchController::startPlayerGame`, PROTOCOL.md 3.6); the sign-in goes on as usual |

A complete local round trip: start a server on 127.0.0.1, run the launcher
with `--user tester1 --register --queue casual --auto-accept 3` and the stand-in
game, and `python -m server.client play --name tester2 --register --udp-port
7002` as the opponent. With real games, `tools\online-e2e.ps1` runs the whole
chain on one PC: the server, two launchers and the two games they start
(`-Game mkd|mka|mkda`, `-Mode kombat|chess|puzzle|motor`, `-Queue
casual|ranked|lobby`; ranked starts the server with `--allow-same-ip` and runs
until the set is over; `-Rematches N` plays a casual series;
`-Launcher <folder>\MK3DLauncher.exe` runs an unpacked player package with
its own games). `tools\koth-e2e.ps1 -Game mkda|mkd|mka` runs a King of the
Hill lobby with three launchers and their games (one waits in line), the
line rotating and every spectator rating each win, then the leaderboard
(`-Snaps` saves pictures of the lobby and both leaderboard orders;
`-Checkout <folder>` takes the games, Qt and the dev certificate from another
checkout, as a worktree has none of them).

### The game's own online menu

PROTOCOL.md 3.6. `MatchController::startPlayerGame(gameId, &error)` starts
the player's own game (`MK3D_MENUS=1`) and makes it the match's game: no
single-player or practice process beside it, nothing frozen, never closed or
parked from elsewhere, nothing started in it while it says `away`. Side-mode
matches start it again with `MK3D_ONLINE_OPEN=1` (`needsFreshGame`). The old
pages' paths (the prelaunched match game, PLAY's single player, practice,
local test, watching) are unchanged while it is not used.

`launcher/src/MenuBridge` (created and owned by `MatchController`) writes
`ui.json` into that game's session folder and takes its `ask.txt`: searches
through the controller's `findMatch` / `cancelSearch` / `accept` /
`decline` / `seriesReady`, lobbies and the leaderboard as the server messages
the Lobby and Leaderboard pages send, keeping its own copy of the lobby's
state. The pages keep working beside it. The launcher's MATCH FOUND window
still comes up for a match found from the game's menu (MainWindow is left as
it is); the game's menu answers it.

`launcher/tools/fake_game.py` has a menus mode for tests without games: with
`MK3D_MENUS=1` it says `away`, then `ready`, reads `ui.json`, and writes asks
from `MK3D_FAKE_ASKS` (steps `<condition>[+<seconds>]:<ask>`, documented at
the top of the file), practises during a search (`ready at=practice`) when
the `practice_wait` setting is On, and answers the after-match menu from
`MK3D_FAKE_CHOICE`. `tools\online-e2e.ps1 -Menus -Exe
launcher\tools\fake_game.py` runs two launchers with `--play` that search,
accept, play and leave the series (`-Queue casual|ranked`), or create a
lobby, join it from the list (`-MenusJoin code`: by the code; `-Mode
sparring`: Online Practice) and play its match (`-Queue lobby`); the run ends
once both games are back at their online menu. Every ask and ui.json change
shows as `menu:` lines in each game's `game.log`.

Tournaments (PROTOCOL.md 1.15, the server feature `tournament`) are in the
game's menu only: `launcher/src/MenuBridgeTournament.cpp` holds all of it. It
keeps the server's `tournament` state and writes three more objects into
`ui.json` while the server has the feature: `tournaments` (the list, asked
again every few seconds while the game shows it), `tournament_options` (the
CREATE TOURNAMENT rows) and `tournament` (the room: the texts, the actions
the player has now, the chat, and `pages`, the bracket laid out as tables of
at most seven rows, one round a page, then the players, with RESULTS first
once it is over, so the games only draw them). The asks are `tournaments`,
`tour_create`, `tour_join`, `tour_quick`, `tour_act what=start|shuffle|ready|
unready|watch|stop_watch|leave` and `tour_chat`. A bracket match reaches the
launcher as a lobby's match does (`match_found` without accept, `lobby` set to
the tournament's code), so `MatchController` plays it unchanged: the game is
parked at its online menu between matches, where the room is. READY and WATCH
call `prepareGame` first, as a lobby's do.

## Hosting a public server

**Machine.** Any always-on PC or a small VPS (1 vCPU and 512 MB are plenty;
the server is one process with a SQLite file). Install Python 3.11+, copy the
`server/` folder, create a working folder for the database and certificate.

**Certificate and fingerprint.**

```
python -m server.makecert --out-dir /srv/mk3d --host lobby.example.org --host 203.0.113.7
```

Keep `server-key.pem` private (it is written with mode 0600 on Linux) and
back up both files: a new certificate has a new fingerprint and every player
would have to update theirs. Publish the printed fingerprint where players
get the server address (the project page, the Discord); players paste it
into Settings or compare it with the trust-on-first-use prompt.

**Ports.** Open inbound **TCP 7777** (lobby, TLS) and **UDP 7778**
(rendezvous). Players need nothing inbound unless their NAT is strict; then
they forward the game port (UDP 7001) to their PC.

- Home server: give the PC a fixed LAN address, forward TCP 7777 and UDP 7778
  on the router to it, and use a dynamic-DNS name if the public IP changes.
- Windows firewall (elevated PowerShell on the server):
  `New-NetFirewallRule -DisplayName "MK3D lobby" -Direction Inbound -Protocol TCP -LocalPort 7777 -Action Allow`
  and the same with `-Protocol UDP -LocalPort 7778`.
- Linux: `ufw allow 7777/tcp` and `ufw allow 7778/udp` (or the cloud
  provider's security group).

**Run as a service** (Linux, systemd):

```
[Unit]
Description=MK3D Online server
After=network-online.target

[Service]
WorkingDirectory=/srv/mk3d
ExecStart=/usr/bin/python3 -m server --host 0.0.0.0 --port 7777 --udp-port 7778 --db /srv/mk3d/server.sqlite --log-file /srv/mk3d/server.log
Environment=PYTHONPATH=/opt/mk3d
Restart=on-failure
User=mk3d

[Install]
WantedBy=multi-user.target
```

On Windows, a Task Scheduler task "at startup" running the same command, or
NSSM, does the same job.

**Backups.** `sqlite3 server.sqlite ".backup server-backup.sqlite"` works
while the server runs (WAL mode).

**Notices.** Start the server with `--admins yourname`, then
`python -m server.client notice --host lobby.example.org --fingerprint <fp> --name yourname --text "Restart in 10 minutes" --level warn`
(password in `MK3D_PASSWORD`).

## Known limitations (v1)

- The three games speak the game side of the protocol (hold point,
  `start`/`park`/`rematch`, status lines, rollback netplay on `local_port`:
  `recomp/common/src/mk3d`); `launcher/tools/fake_game.py` still stands in for
  a game in launcher-only tests.
- NAT traversal: UPnP on each player's router, UDP hole punching, then the
  server's relay (PROTOCOL.md 2.4, 2.5), over the player's TLS connection when
  no UDP of theirs reaches the server (2.4.1). No NAT-PMP / PCP; IPv4 only. A
  relayed match costs the detour through the server in delay, and a tunnelled
  one the odd hitch when its connection loses a packet.
- Addresses: the launcher never shows or logs another player's address (or its
  own public one); the game's start line in the log says `remote=(hidden)`. A
  direct match still lets the two PCs see each other's address at the network
  level; *Hide my IP address* (or a server run with `--relay-only`) relays the
  match so neither does, unless its ping that way is over the server's limit
  (100 ms) and a direct connection is faster: then the two connect directly,
  and say so, unless the player also ticked *Even when the ping through the
  server is high*.
- Results are self-reported: agreement counts, disagreement voids the match,
  a single report counts for nothing, and two colluding accounts can trade
  wins. Closing the game during a match loses a ranked set (PROTOCOL.md 1.9);
  a network failure between the two games voids the match.
- Elo per game and mode (K = 32), no per-character ratings, seasons, rank
  tiers or match history page; the launcher shows the top 100.
- Lobbies hold two players and up to eight spectators; no replays, blocks or
  reports; chat is limited only by length and rate. Queue matches have no
  spectators.
- No rematch negotiation for queue matches (the `rematch` command exists for
  the game; lobbies rematch by starting again).
- One server process with in-memory queues and lobbies; a restart drops
  searches and matches in progress. No password change or account recovery.
- Region is self-declared, and the ping estimate used for ordering is the sum
  of both players' round trips to the server; the real ping is measured by
  the punch and cached per pair for 10 minutes.
- *Build game* extracts the disc and starts the game once; it does not check
  the disc's XBE identity and does not run the recompiler/compiler pipeline
  (the executable must come from the `recomp/` build).
- The launcher is Windows only and not code-signed (Windows warns about it at
  first start), updates itself only from 0.1.7 on (Updates, above), and does
  not clean up old `sessions\` folders. Binding the game port on all
  interfaces makes Windows Firewall ask once whether the launcher may accept
  connections; allow it for private (and, if you play over the internet,
  public) networks.
