MK3D Online: player guide
=========================

Native PC versions of the original Xbox Mortal Kombat: Deadly Alliance, Deception
and Armageddon, with online play (rollback netcode): Kasual and ranked matchmaking,
lobbies, and the side modes (Chess Kombat, Puzzle Kombat, Motor Kombat) in Kasual
and lobbies (Ranked is Kombat only).

This package contains no game. You need your own legally owned copy of each game:
you build it once from your own disc image, on your PC; nothing from the games is
downloaded.


What you need
-------------

- Windows 10 or 11, 64-bit, and a graphics card with Direct3D 12.
- About 6 GB free for each game you build (its files and its compiled code).
- Your own legally owned copy of the game, as a disc image, in these releases:
    Mortal Kombat: Deception (USA)
    Mortal Kombat: Armageddon (USA)
    Mortal Kombat: Deadly Alliance (USA) (Rev 1)
  An .iso works: an XISO image or a whole-disc dump. Unpack a .7z or .zip first.
  Other releases (PAL, Japanese, the first Deadly Alliance print, the Armageddon
  Premium Edition bonus disc) are different builds of the game: the launcher tells
  you so, and the game would most likely crash with them.
- A controller (Xbox-style), or the keyboard (see Controls).


Install
-------

1. Unpack the whole zip into a folder you can write to, for example
   Documents\MK3D-Online (not Program Files).
2. Start MK3DLauncher.exe. If Windows says "Windows protected your PC" (the files
   are not signed), choose More info, then Run anyway.
3. When Windows Firewall asks about MK3DLauncher or a game (MKD, MKA, MKDA), allow
   it. Online matches need it.


Updates
-------

From 0.1.7 on, the launcher updates itself. When a new version is out, a window
says so, with what is new: press UPDATE NOW (or LATER: the footer's UPDATE
button brings it back). The launcher downloads it, checks it is exactly the
release that was published, puts it in place and starts again. It waits until
your match is over and you close any game you are playing. Your settings,
saves, built games and disc images stay. Each game you have built prepares its
code for the new version right after, one at a time, each in its own small
window (seconds to a minute or two); a game can be played once its turn is
done, and the launcher says so.


Build a game (once for each game)
---------------------------------

The first time, with no game built yet, the launcher opens on Build game. Once a
game is ready it opens on its home screen instead, where you choose a game. To
add another game later, choose it there and press PLAY ONLINE: that sets it up.

1. Choose the game at the top of the launcher and open Build game.
2. Browse to your disc image and press EXTRACT AND BUILD.
3. The launcher extracts the disc into games\<game>\assets, then starts the game
   once: a window shows it "preparing the game for this PC" (a few minutes, only
   this once). When it says "The game is ready", choose Exit (B), or Start (A)
   to try it offline.


Play
----

From 2.0.0 the launcher is where you choose a game, and playing online is
inside the game itself.

The home screen shows your three games (LB and RB, or the arrow keys, go from
one to the next) and, under them, PLAY ONLINE, OFFLINE VERSUS, CONTROLS,
OPTIONS, JUKEBOX, LEADERBOARD, PLAYERS ONLINE and QUIT. Your name, rank badge and Elo are at
the top right.

- **PLAY ONLINE** opens the game with its own menus: arcade, practice and the
  rest as on the console, and **ONLINE** in the game's main menu (where XBOX
  LIVE was in Deception and Armageddon; the last entry in Deadly Alliance).
- **OFFLINE VERSUS** is two players on this PC.
- **CONTROLS**, **OPTIONS** (picture, sound, online options, your games) and
  **JUKEBOX** are the launcher's own.
- **LEADERBOARD** (from 2.0.1 on the home again, no longer in the games) is the
  chosen game's ranked ladder: everyone's place, rank, Elo, wins and losses,
  by Elo or by Respect Points, with your own place under it.
- **PLAYERS ONLINE** shows who is on in the chosen game and what they are
  doing (in launcher, in game, searching ranked or kasual, in a ranked or
  kasual match, in lobby), with the game's chat on the right to set up matches
  or just talk. LB and RB go to another game's. You need to be signed in.
- Behind the launcher's screens is Deception's main-menu storm, with its
  music, rain and thunder, once you have Deception set up (taken from your own
  copy). It goes quiet while a game is open and comes back when you close it.
  OPTIONS, Sound, **Launcher music** sets how loud it is (0 turns it off).

ONLINE in the game opens the online menu: RANKED MATCH, KASUAL MATCH, PRIVATE
MATCH, LOBBIES, TOURNAMENT, ONLINE PRACTICE, MODE (Kombat, and Chess, Puzzle or Motor Kombat
where the game has them), ONLINE SETTINGS and BACK. At its top right are your
name, your rank and Elo, and your two records apart: RANKED wins and losses
(sets) and KASUAL wins and losses (matches). What the sections below call
the Ranked page, the Kasual page or a box to tick is in that menu now, most of
it under ONLINE SETTINGS.

- Choose RANKED MATCH or KASUAL MATCH and the search starts. With "practice
  while searching" on (ONLINE SETTINGS) you practise in the game meanwhile,
  with SEARCHING on screen. Quitting practice's fight (its pause menu's QUIT
  GAME or MAIN MENU) leaves the search too, as CANCEL SEARCH does (2.0.18),
  and takes you back to the ONLINE menu. Until the fight is up you are still
  searching: B on practice's character select (however you got there: just
  after starting the search, after a match, or PLAYER SELECT from the fight)
  takes you to the search, still running, as LAUNCHER OPTIONS' ONLINE MENU
  does. Only CANCEL SEARCH, or quitting the fight, ends it. When a match is found, ACCEPT and DECLINE come up
  over whatever you are doing, and on ACCEPT the same game goes to character
  select and the match: no second window opens. ACCEPT and DECLINE take no
  buttons until Scorpion's GET OVER HERE! is over (about two seconds) and you
  have let go of everything, so what you were pressing in practice cannot
  answer by accident.
- PRIVATE MATCH (2.0.23, all three games, Kombat): one on one with someone you
  choose, and everything after the first match is as in KASUAL MATCH. CREATE
  PRIVATE MATCH has ROUNDS (best of 1, 3 or 5) and PRIVATE: On, it is on no
  list and only someone you invite or who has its code gets in; Off, it is in
  everybody's list under PRIVATE MATCH and anyone can join. The room shows the
  code; INVITE there works as a lobby's does (below), the pop-up says HAS
  INVITED YOU TO A PRIVATE MATCH. Once you are two, both press READY and the
  match starts. After every match the screen with the score comes up, with
  REMATCH, CHARACTER SELECT and MAIN MENU. MAIN MENU leaves the match; the
  other player stays in the room and can invite somebody else. Nobody can
  watch, and death traps are as your Death traps box for Kasual says. Both
  players need 2.0.23.
- In a lobby the chat is on the right, in a plain font. Press SQUARE (X on an
  Xbox controller, J on the keyboard) or T to type a line with the PC's
  keyboard: Enter sends it, Escape (or B on the controller) cancels. While you
  type, the keys only type.
- TOURNAMENT (all three games, Kombat): a bracket of 2 to 16 players, played
  to a winner in one sitting. QUICK TOURNAMENT puts you in the open one nearest
  to full (it says so when there is none: create one), the list under it shows the tournaments of
  this game (name, format, players, status: press A on an open one to join),
  CREATE TOURNAMENT makes yours (up to 16 players, single or double
  elimination, best of 1, 3 or 5 rounds, public or private) and JOIN BY CODE
  takes a friend's code. A private tournament shows its code and password in
  its room: give both to the people you want in it.
  - The room has the bracket on the left, one round a page (LEFT and RIGHT
    turn the pages; the last pages list the players), and the chat on the
    right, where the tournament also says who plays whom and who went
    through. SQUARE or T types a line, as in a lobby.
  - Its creator chooses START TOURNAMENT once two players or more are in
    it (it starts by itself when the sixteenth joins). When the players
    do not fill the bracket, the empty places become byes (a
    player drawn against one goes through without playing). Before the
    start the creator can SHUFFLE DRAW; the draw is random either way.
  - When your match is up, the room says who you play: choose READY. With
    both ready the match starts in the same game, picked on the character
    select screen like a lobby match, and afterwards you are back in the
    room. You have 90 seconds to ready: one who does not forfeits that
    match. Matches of the same round run at the same time.
  - Single elimination: lose once and you are out. Double elimination: the
    first loss moves you to the losers bracket, the second puts you out; the
    winners of both brackets meet in the Grand Final, and if the one from
    the losers bracket wins it, a second match (Grand Final Reset) decides.
  - While you wait, or once you are out, WATCH shows a match being played,
    in your own game. You can stay to the end or leave: LEAVE TOURNAMENT (A
    twice while it runs) forfeits the matches you still had, and the
    tournament goes on for the others. If your connection drops, you have a
    minute to come back to your place. The tournament never depends on its
    creator: they can leave too.
  - At the end the room shows the results, every player's place, and stays
    open for ten minutes. There are no rewards. Tournament matches count as
    Kasual: your Kasual record moves, your Elo does not. Death traps are
    off.
- After a match the game shows REMATCH, CHARACTER SELECT and MAIN MENU with the
  score between you. A rematch shows the character select screen while the
  same fighters are picked again (from 2.0.1; a black screen before). In a ranked set the loser of the last match chooses; in
  Kasual either player may take CHARACTER SELECT.
- A search goes on until you stop it: after MAIN MENU, or after you decline a
  match, the game keeps searching (two players who just declined each other are
  not matched again for a minute and a half).
- **BACK** (Backspace) on the game's main menu, in the online menu, or in
  practice while a search runs opens LAUNCHER OPTIONS: CANCEL SEARCH, ONLINE
  MENU, CHANGE GAME, CLOSE GAME, RESUME.
- Every online fight in Deadly Alliance has rounds of 60 seconds.
- Draws, in every online Kombat match of all three games (Kasual, Ranked,
  lobbies, King of the Hill, tournaments; spectators see the same): a round
  that ends in a double KO, or with the time out and both fighters on the same
  health (nobody hurt included), is a draw, and a draw counts as a round won by
  both players. If one of you was one round from winning, that wins you the
  match (from 1-0 a draw ends it 2-1). If both of you were (1-1), nobody gets
  the round and one more round decides the match. If that round is a draw too,
  both fighters fall and nobody wins: the match counts for nobody (no win or
  loss, no Elo, no set won, no King of the Hill crown), and you both go back
  to character select and both pick again, as after any match (a Kasual
  rematch, a Ranked set's next match); King of the Hill plays the same two
  again, a tournament plays the match again. Single player (arcade, versus,
  practice) and Online Practice keep the game's own draws.

The launcher connects to the server this package was made for. The first time, it
opens a window to create your account: a name and a password, kept on that
server. If you close it, SIGN IN at the top right opens it again.

If the launcher cannot connect (a package made without a server, or the host's
address changed): open Settings, type the address your host gave you under
Server (name-or-address:7777) and the fingerprint they gave you, then Connect.
With the fingerprint left empty, the launcher shows the server's and asks
whether to trust it: compare it with your host's.

- Kasual and Ranked: choose the mode, then Find match. With "Pick my fighter on
  the game's own select screen" ticked (the default) you choose your fighter in
  the game when the match starts, with your own controller, while your opponent
  does the same on their PC; the game shows their pick once they made it. Untick
  it to choose your fighter in the launcher instead. Motor Kombat's kart is
  picked the same way (player 1 chooses first, then player 2 from the karts still
  free). Puzzle Kombat's fighter and Chess Kombat's team (leader, champion,
  sorcerer, shifter, grunt) are always picked on the game's own select screen, by
  each player, at every match (rematches and lobbies too): nobody picks them for
  you. Ranked is Kombat only; Chess, Puzzle and Motor Kombat are played in Kasual
  and lobbies, and the Leaderboard is Kombat's. Your record (wins, losses,
  and Elo and rank in Ranked) is on the right of the page: in Ranked it counts the
  sets you won and lost (a set won 3-2 is one win), in Kasual each match. Above it how many play the
  game right now: searching (and how many of them in the mode you picked, the
  ones you can meet), in matches and in lobbies, then who is searching right
  now in each of the three games (point at the line to see whether each one
  searches Kasual or Ranked, and which mode). When a match is found, a short
  chime plays and its ACCEPT window comes up over the game; once you accept,
  you are back in the game. Untick "Play a sound when a match is found" in
  Settings (Online) for no chime.
- After a Kasual match, once the game has played its ending, a window comes up
  over the game with the score between you: REMATCH (when you both press it)
  takes you both back to character select, same sides, no search, where you
  each pick your fighter again. You have 60 seconds from the match's end.
  Kasual rematches never run out: the series goes on until one of you presses
  LEAVE (or Find match), or lets the 60 seconds pass. The Kasual page shows the
  same choice.
- Ranked looks for an opponent near your Elo first, and further away the
  longer you wait. When only two players search Ranked in a game, they are
  matched at once, whatever their ranks (a player with Strict ranked queue on
  still meets nobody more than 600 Elo away, and your max ping still holds).
- Ranked is played in sets against one opponent: the first to win 3 matches
  takes the set, and your Elo changes once, when it ends: winning a set gains
  twice the Elo that losing it costs. The set's next match starts by itself
  once both games are ready, at character select. The winner of the last
  match keeps their fighter (and costume): the game picks it for them. The
  loser picks again (nobody picks for them, and they may choose the arena
  where the game's select screen offers it). Leaving a set after one of its
  matches has counted (LEAVE SET, searching again, quitting, or not being
  back within 90 seconds) loses it: one match won and gone gains nothing.
- Your rank comes from your Elo, held back while you have few ranked set wins:
  3 or fewer show Beginner, whatever your Elo, and 4 to 10 show your Elo's rank
  up to Fighter (Learner from 575 Elo, Beginner under it). From your 11th set
  won your Elo alone gives your rank. Each rank has its badge. The Ranked page shows
  yours (with the next one and the wins or Elo it starts at), the Leaderboard
  everyone's, a lobby each member's by their name, and every online fight each
  player's beside the timer, above their health bar (player 1's on the left,
  player 2's on the right). Practice from the launcher shows yours there too,
  alone or while a search waits (from 1.0.20; signed in). The Leaderboard is in
  Elo order, so a player with few wins and a high Elo can sit above an MK God
  while showing Beginner. In Deadly Alliance only, in its fights, its online
  menus and on its pages of the launcher, the badges from Warrior to Titan are
  longer (Warrior to Commander 1.2 times as wide, Grandmaster to Demi God 1.4
  times, God, Elder God and Titan 1.45 times, never taller; in every game in
  2.0.8). In Deadly Alliance Eldest God has a larger badge than
  the ranks below it, in its fights and on its pages of the launcher. The three
  MK ranks above it (MK King, MK Emperor and MK God) have large wide badges in
  Deadly Alliance, in its fights and on its pages of the launcher: standing on
  the health bars, so none of them goes behind them. In Deception and
  Armageddon their badges cover as much of the screen as every other rank's, in
  their own wide shape. MK God Prime, above them, is Deadly Alliance's only:
  its top rank, with a large wide badge like theirs. In Deception and
  Armageddon MK God is the top rank, from 2335 up.
  Launchers from before them show these ranks by name without a badge, and
  games from before them show no badge for them. Each game has its own: your
  rank in Deadly Alliance comes from your
  Deadly Alliance wins and Elo. New players start at 475, a Beginner, and show
  as one until they play ranked. Each rank is 100 Elo above the one before it,
  except Elder God, Titan and Eldest God, 120 above theirs:

  | Rank | Elo |
  |---|---|
  | Beginner | below 575 |
  | Learner | 575 to 674 |
  | Fighter | 675 to 774 |
  | Expert | 775 to 874 |
  | Warrior | 875 to 974 |
  | Gladiator | 975 to 1074 |
  | Master | 1075 to 1174 |
  | Commander | 1175 to 1274 |
  | Grandmaster | 1275 to 1374 |
  | Warlord | 1375 to 1474 |
  | Chosen One | 1475 to 1574 |
  | Demi God | 1575 to 1674 |
  | God | 1675 to 1794 |
  | Elder God | 1795 to 1914 |
  | Titan | 1915 to 2034 |
  | Eldest God | 2035 to 2134 |
  | MK King | 2135 to 2234 |
  | MK Emperor | 2235 to 2334 |
  | MK God | 2335 to 2434 (2335 and up in Deception and Armageddon) |
  | MK God Prime | 2435 and up (Deadly Alliance only) |

  A set against a player with your Elo gains you 32 if you win it and costs
  you 16 if you lose it; against a better player a win gains more and a loss
  costs less, against a weaker one the other way round. A set won never gains
  less than 16, however far below you the loser is (half of what an even set
  gains): it used to gain nothing from about 720 Elo above them.
- When a ranked set or a Kasual series is over, the launcher searches again by
  itself, the same search as before (with practice while you wait, if that is
  on), unless you left it yourself. Untick "Search again when a set or series
  ends" on the Ranked or Kasual page to stop after each one instead. With
  practice while you wait, nobody can find you until your practice fight is
  up again (or a minute has passed, or you went back to the searching panel),
  so a match never comes the moment the last set ended.
- Closing your game during a match (Alt+F4, or it crashes) ends the match for
  both of you at once. In Kasual that match does not count and the rematch
  window comes up again (your game starts again for it; LEAVE if you are done);
  in Ranked it loses you the set, whatever the score. If the connection between
  the two games breaks instead, the match does not count: Kasual offers the
  rematch again, and a ranked set ends there with no rating change. A game
  closed before it even started the match (while it loads, after you accepted)
  costs nothing as long as nothing of the set has counted yet: the set ends
  with no rating change. While the match's game loads after you accept, it
  shows "Loading the game for your match": give it a few seconds, it starts by
  itself.
- CANCEL SEARCH closes what the search opened: the game that waited for the
  match, or practice while you wait. A single-player game you started yourself,
  or the game a lobby you are ready in waits with, stays open.
- Lobby, to play someone you know: one of you presses Create lobby and gives the
  other the 5-letter code; the other presses Join code and types it. Both choose
  a fighter (or "Pick in the game") and press Ready. Once both are ready the
  match starts by itself after a 3-2-1 countdown (un-ready to stop it). After
  every lobby match your game goes back to the lobby room in its ONLINE menu,
  where you press READY for the next one.
  Once your game is open the launcher stays out of the way (minimized), with
  one exception (2.0.12): in a lobby, press F1 in the game (its lobby room
  says F1  LAUNCHER LOBBY: OFF) and the launcher's Lobby screen comes up in
  front of the game, Ready chosen; from then on it comes up again after every
  match of that lobby, as it used to, and the line says ON. F1 on the
  launcher's Lobby screen (2.0.18) puts it away: you are back in the game,
  still in the lobby, it no longer comes up after a match, and the line says
  OFF again. So F1 flips between the two as often as you like: in the game it
  always brings the Lobby screen up, on the Lobby screen it always takes you
  back to the game. Making or joining a lobby brings nothing up, and a new
  lobby starts with it off until you press F1 there. Ready (A, or
  START), Watch, the chat and Leave work on the Lobby screen with the
  controller, the mouse or the keyboard; B, Esc or L (the keyboard's B in the
  games, or the key you gave B in CONTROLS) just minimizes the launcher: you
  are back in the game and still in the lobby, and it still comes up after
  the next match (F1 on the Lobby screen is what turns that off). When a match
  starts the game comes to the front by itself. While the line says ON the
  launcher does not minimize by itself (2.0.22): it stays open behind your
  game, or beside it, during matches too, and your controller is the game's
  alone then. You can minimize it whenever you like, in a match too (its
  minimize button, the taskbar, or B, Esc or L on the Lobby screen): it stays
  down until a match is over. With the line OFF, or once you leave the lobby,
  it is minimized as before. In the game's lobby room B (L) leaves the lobby,
  as before. The launcher comes back when you close the game.
  If your connection drops, sign back in within a minute (the launcher does it
  by itself) and you are put back in your lobby. Leave closes the game the
  lobby started at once, even in the middle of a match (which then counts as
  left; a lobby match keeps no record of it), so there is nothing left to close
  by hand; a dropped connection keeps it.
- Online Practice, to train with a friend (all three games): ONLINE PRACTICE
  in the game's ONLINE menu, then CREATE ONLINE PRACTICE. The room is made at
  once (there is nothing to set: no King of the Hill, rounds or password) and
  its 5-letter CODE stands large at its top right: give it to your friend,
  who chooses ONLINE PRACTICE, JOIN BY CODE (or LOBBIES, JOIN BY CODE) and
  enters it. It is never in the list, and nobody else can join or watch it:
  two players only. LOBBIES, CREATE LOBBY no longer offers it as a mode. Both
  of you pick on the game's own select screen. There is no timer, health fills
  up again a moment after a combo (and before anyone could be knocked out),
  and nothing is recorded; the lobby shows each of you with your Kombat rank.
  **START** pauses the game for both of you, with the game's own pause menu
  (both of you see it): **MOVES LIST** shows the moves of the fighter of
  whoever opens it, **PLAYER SELECT** (after its "are you sure") goes back to
  character select. In Deception and Armageddon only the player who paused
  can use the menu; in Deadly Alliance either of you can.
  **BACK** (Backspace on a keyboard) also goes back to character select: both
  games go there and the next fight starts once you have both picked again.
  The frame data panel (below) follows your own fighter on either side there;
  **F7** shows or hides it.
- Watching a lobby: select it in the list and press Watch selected (or join it,
  then press Watch). In the game's ONLINE menu, pick it in LOBBIES (or enter
  its code in JOIN BY CODE): a lobby whose two places are taken is joined to
  watch, also when you come after its match began (2.0.12: a list left open
  for a minute no longer stops that). Each of its matches plays in your own game, a moment
  behind the players, select screen and ending included; a match already under
  way comes on where the players are (your game catches up without showing it,
  holding its last picture for a few seconds), and one that ends early (a
  player left) is dropped. If your connection drops for a moment, your game keeps watching.
  Up to eight people can watch a lobby.
  Press Play to take a free place to play between matches, Watch to step aside.
- Inviting (2.0.18): the host of a lobby has INVITE in the lobby room of their
  game (between WATCH and LEAVE LOBBY; nobody else has it). It lists the
  players you can invite, each with their rank: those signed in whose game is
  open and is the lobby's game, and who are not searching, in no lobby and in
  no match (a launcher open without its game does not count). A invites the
  one under the cursor, B goes back to the room; if nobody can be invited, the
  list says so; a player in practice (or any fight of their own, not
  searching) can be invited. The invited player hears Scorpion's GET OVER
  HERE! (as for a match found; with Match found sound off, a plain beep) and
  their game shows NAME, their rank, HAS INVITED YOU TO THEIR LOBBY, with
  ACCEPT and DECLINE and the seconds left, over whatever they are doing: the
  ONLINE menu, the main menu, a pause menu, practice or a fight. A fight
  (practice, arcade, versus) is paused while it is up, so nobody is hit
  meanwhile, and the controls are the invite's until it is answered (no
  button counts until GET OVER HERE! is over). DECLINE leaves you where you
  were, the fight going on as it was. ACCEPT joins the
  lobby as its code does, password or not: a free place to play, King of the
  Hill's line, or to watch when both places are taken; from practice or a
  fight the game goes to its main menu and on to the lobby room by itself;
  from another screen the lobby room opens once you are back at the main menu
  (a line says so until then). An invite is open for 45
  seconds; the host's room says when it is accepted, declined, ran out, or
  was withdrawn because the player started a search, joined another lobby or
  closed their game meanwhile. A player has one invite at a time, and a host
  whose invite was declined or ran out can invite that player again after 30
  seconds.
- Changing a lobby: its host has LOBBY OPTIONS in the lobby room of their game
  (above LEAVE LOBBY; nobody else has it), with the rows of CREATE LOBBY as the
  lobby is now: the mode (Deception and Armageddon), King of the Hill, death
  traps and the rounds. LEFT and RIGHT change them, SAVE sets them for
  everyone, B goes back without changing anything. It works between matches
  only, and after a change both players press READY again. What the lobby is
  set to is written under the chat for everyone in it, and the chat says what
  the host changed. A private match has its rounds there, until its first match
  begins. Online Practice has nothing to set. The launcher's Lobby screen has the
  same as rows of its own: the host turns them there and they are set at once,
  everyone else sees them greyed out. It does not matter which of the two the
  host uses, the other one follows.
  Turning King of the Hill on puts everyone who is watching in line to play, in
  the order they came (LEAVE LINE to only watch); turning it off ends the line,
  and those who waited watch and can take a free place with PLAY. The two
  players keep their places either way.
- Removing a player: the host of a lobby has REMOVE PLAYER in the lobby room of
  their game (above LEAVE LOBBY; nobody else has it, and it is grey while the
  host is alone). It lists everyone else in the lobby, players and those who
  watch; A picks one, the game asks once more, and YES removes them (B or NO
  goes back). The launcher's Lobby screen has the same as Remove a player. It
  works at any time, during a match too, and is the same for everyone as if that
  player had left: a match they play in ends, King of the Hill goes on with the
  next in line. They are told "The host removed you from the lobby." and are
  back where LEAVE LOBBY goes; the lobby's chat says who was removed. They cannot
  join that lobby again, unless its host invites them (INVITE); any other lobby
  is open to them.
- King of the Hill: tick King of the Hill when you create a lobby (any mode but
  Online Practice, which is for two players alone). Two players
  fight; the winner is the king and stays on as player 1, the loser goes to the
  back of the line, and the next in line plays the king. When the king loses,
  the one who beat them is the new king. Everyone not fighting watches the match
  in their own game, as spectators do. Join a full King of the Hill lobby (Join
  selected, or a double click) to wait in line; the lobby shows who is king,
  who is next and your place. Leave line to only watch, Get in line to play
  again. While you wait you can pick the fighter for your turn. When it is your
  turn, READY is in the lobby room once your game has shown the last match.
  With someone waiting in line, the two players have 90
  seconds to press Ready; one who has not goes to the back of the line (a king
  loses the crown), so nobody who stepped away holds the line up. With only two
  in the lobby, the loser plays the king again.
- Respect Points: after each King of the Hill match, everyone who watched it
  finds GIVE RESPECT at the top of the lobby room's list in their game, to rate
  the winner's fight from 0 to 10 (whole numbers; it starts at 5, LEFT and
  RIGHT choose, A gives it; 0 gives no points but still counts as your
  rating). The ratings add up to the winner's Respect Points in that game
  and mode; the lobby's chat stays free of them. The rating opens once everyone
  in the lobby is back in it after the match (the lobby says who it waits for;
  60 seconds at most, whoever is not back), and stays open for 5 seconds. The
  next match starts once the spectators have rated, or the 5 seconds are over. Each
  player's Respect Points show in the lobby and on the Leaderboard (its Respect
  column, and By Respect Points to list everyone by them). King of the Hill
  matches count as Kasual like every lobby match: your Kasual record moves, your
  Elo does not.
- Death traps: the arenas' death traps (Deception and Armageddon: the Dead
  Pool's acid, the Lower Mines' spikes and the others) kill on the spot. The
  Death traps box under Matchmaking on the Kasual page says whether you want
  them. It never keeps you from meeting anyone: a Kasual match has death traps
  only when both of you ticked the box. Ranked matches never have them. A
  lobby's host chooses for its matches when creating it, and can switch it in
  the lobby (LOBBY OPTIONS in the game, the Death traps row on the
  launcher's Lobby screen) between matches; both players
  then press Ready again. Online matches also play with the game's default
  round time and blood, whatever your own game's options say, so both players
  play the same fight. Deadly Alliance's Acid Bath never sprays its acid
  (since 1.0.4), online and offline.
- Everything is unlocked in all three games, whatever your profile has
  unlocked: every fighter, alternate costume and arena, in single player
  (arcade, versus, practice, Puzzle and Chess Kombat, Konquest) and in every
  online match alike. Your profile's own unlocks (what its Krypt or Konquest
  gave it) stay saved as they are, and the Krypt works as before.
  - The hidden fighters: Deadly Alliance's Blaze and Mokap have no square of
    their own: hold DOWN as you pick Raiden (Blaze) or Cyrax (Mokap). In
    practice the dummy can be one of them the same way.
    Deception's Noob-Smoke and Shujinko and Armageddon's Blaze, Daegon, Meat
    and Taven have their squares on the grid. Shujinko fights with all his
    moves (outside Konquest, where he learns them as on the Xbox).
  - Alternate costumes: in Deadly Alliance pick with START for the second
    costume (hold LT as you pick for the other colours); in Deception and
    Armageddon hold START as you confirm with A. Armageddon's Blaze, Chameleon,
    Daegon, Onaga, Meat, Mokap and Moloch have no alternate costume.
  - Arenas: in Deadly Alliance and Armageddon choose one on the select screen
    before you confirm your fighter (below); Deception has no arena choice
    outside Xbox Live, so its fights go through all its arenas in turn (a
    lobby's host can name one).
- Online, the alternate costume you pick shows in your opponent's game too.
  Armageddon's kreated fighters stay out of online matches (your opponent's
  game has no copy of yours).
- Choosing the arena online (0.1.18): on the select screen, before you confirm
  your fighter, choose an arena the game's own way (Armageddon: BLACK opens the
  arena list, LEFT and RIGHT go through it, A takes one, B closes it without
  one; Deadly Alliance: BLACK opens it, LEFT and RIGHT go through it, START
  takes one, and it closes only with one; Deception's select screen has no arena
  choice of its own outside Xbox Live). Your choice goes to your opponent's game
  with your pick: if only one of you chose, you both fight there; if you both
  chose, the game takes one of the two (the same on both PCs); if nobody did,
  the match's own arena. Spectators see the same arena.
- Single player, then PLAY, starts the whole game with its own menus, as on the
  console: arcade, its practice mode and the rest, with everything unlocked
  (above). Your profiles and what you set are saved in the game's folder
  (games\<game>\hdd).
- Single player, then PRACTICE, goes straight to practice's character select
  with every fighter, costume and arena unlocked: pick yours, then the dummy,
  with one controller.
  What your profile has unlocked stays as it is. You can search for a match
  while you practice, as below: accepting a match closes practice.
- Single player, then OFFLINE VERSUS, goes straight to the two-player select screen
  with every fighter, costume and arena unlocked: player 1 on the first
  controller (and the keyboard), player 2 on the controller chosen under the
  buttons ("Player 2's controller": a controller by name, or the second one
  plugged in). Like PLAY, a versus game is set aside, frozen, for an online
  match you accept, and goes on afterwards.
- JUKEBOX (from 1.0.6): other Mortal Kombat music on each game's stages, main
  menu and select screen, like Tekken 8's jukebox. Put each soundtrack you have
  in a folder of its own inside Music\MK3D Jukebox (m4a, mp3, wav or flac files;
  the page shows the folder and opens it), press Rescan, and pick what the game
  plays at the top of the page: Original (its own music), a soundtrack as its
  Preset (each stage gets the song that fits it best) or Shuffled (new songs
  each time the game starts), Every soundtrack shuffled, or My Playlist 1, 2 or
  3 (a song of your choice for each stage and menu, the "finish him" music of
  every stage, and in Deadly Alliance and Deception the fatality's; Edit, then
  click a song or its play button to hear it first). Each game is set up on
  its own. The songs
  play as loud as the game's own music and loop as game music does: the intro
  once, then the loop forever (a song that never repeats runs to its end and
  blends into its beginning). Nothing is downloaded: the music is yours, and
  the launcher keeps its converted copies in Music\MK3D Jukebox\cache (at most
  3 GB; deleting it is always safe). Online only you hear your choice: the
  fight is the same whatever each player listens to.
- Play while you wait: search for a match (Kasual or Ranked) and play single
  player meanwhile, in either order. When a match is found, its ACCEPT window
  comes up over your game. Accept it and your single-player game is set aside,
  frozen exactly where it is, while the online game takes you into the match.
  When the match is over (with its rematches, or the whole ranked set), you are
  back in your single-player game where you left it. Decline, or let the match
  go, and you just play on.
- Practice while you wait (the box under Matchmaking on the Ranked and Kasual
  pages, on by default): once you search, the game opens its practice mode by
  itself, at the character select screen, where you pick your fighter and then
  the dummy with your controller (everything is unlocked there, as with
  PRACTICE). Only that one game runs while you wait. A match found comes up
  over it; accept it and practice closes while the match's game opens (it
  takes a few seconds to start). If the match falls through (your opponent
  declines or does not answer), you are back in the queue and in practice.
  Once the Kasual series or the ranked set is over (you or your opponent
  left, the rematch timed out, or the set was won), the match's game plays its
  ending, then closes and practice opens again, with the next search running
  (see "Search again" above). Untick the box to wait at the game's menu
  instead.
- Frame data in practice (all three games): a small panel at the bottom of the
  screen, in the middle, shows player 1's last attack, counted in frames (60 a
  second) from the press as frame 1. **Startup** is the frame the attack can
  first hit, **Active** how many frames it can hit (a move that hits more than
  once lists each hit's frames, with the gap between them in brackets),
  **Recovery** the frames after that until you can act again, **Total** the
  whole move. After a hit or a block it shows the frame advantage, **On hit**
  or **On block**: how many frames before (+, green) or after (-, red) the
  dummy you can act again. A hit that lands on a later active frame than the
  first (from further away) gives more advantage, so the panel names that
  frame. Your block and your next attack often come back at different frames
  (in Deception and Armageddon after almost every move), so the number is the
  one that matters next: how far ahead your next attack is when you are ahead,
  else how far behind your block is (**-9** means an attack of 9 frames or
  faster still hits you while you hold block), with the other in brackets. In
  Deadly Alliance, Jax's Piston Punch is **On block -9 (-27 to attack)**: he
  can block 18 frames before he can attack again, and the push back keeps the
  blocker out of reach of anything that fast. Scorpion's B is **On block -25
  (-20 to attack)**: he can attack before he can block. A blocked projectile
  counts as blocked. The dummy stands still in every game's practice; **F8**
  steps through its block: all (it blocks everything, low attacks too, from
  2.0.1; it crouches to block a low one, as a player would, and stands to
  block the rest), low (it crouches and blocks: what must be blocked
  standing hits it), after first hit (it blocks once a hit has landed, so
  only a real combo keeps hitting), random (it stands until your attack
  starts and then blocks about one attack in two, so you cannot see which
  is coming), then off again. After first hit
  and random crouch for lows as all does. In Deception and Armageddon the
  dummy goes down at the last moment (their standing block braces for each
  attack first), or as the low lands. **F6** makes it tech roll when it lands from a knockdown
  it can roll out of: up, then down, then back (away from you), then one of
  the three at random, then not at all again (the game's own rolls, as a
  player holding that direction as they land). The panel is on whenever
  practice starts (from 2.0.1; the launcher's *Frame data in practice* box is
  gone); **F7** hides it, or shows it again, until the game closes. All of
  this is in the game's own PRACTICE too (from its main menu or KOMBAT menu),
  not only in the practice a search runs in (from 2.0.1). Online it is only in
  Online Practice, for your own fighter
  (the other player has their own), without F8 and F6: there is no dummy.
- The other colours of a costume (all three games): every fighter's costume
  has a second set of colours, which the games themselves only give the
  second player of a mirror match. Hold **LT** (L2 on a PlayStation
  controller) while you pick: LT and A for the first costume's other colours,
  LT and START for the second costume's. Online your opponent sees them too.
  When both players end up with the same fighter in the same costume and
  colours, player 2 gets the other colours, so you can always tell the two
  apart. In practice the dummy's pick takes them the same way (in Deadly
  Alliance from 1.0.20).
- Deadly Alliance's new looks, picked on the select screen with a button of
  their own: **Square** or **Triangle** on the fighter (on an Xbox
  controller X and Y). X, START and L2 with either pick the game's own two
  costumes and their other colours as ever (from 1.0.19; before, some looks
  took the place of the game's own colours, and L1 held with the pick, which
  opens the game's HANDICAP outside practice, gave costume 3).
  - Raiden: Square, a deeper blue; Triangle, red.
  - Scorpion: Square, black with his own costume's gold; Triangle, black and
    orange; and LT with Square (hold LT as you press Square), his second
    costume with a black gi, its outline and studs yellow. LT with START is
    the game's yellow gi and teal trousers again (the black gi was there in
    2.0.23, and on L1 with START in 2.0.24).
  - Bo' Rai Cho, on his second costume: Square, Crimson / Black (a crimson
    vest and gourd, the game's light grey fur round his neck and shoulders,
    black trousers, bracer and boots, the band round his waist and the one
    round his hips the brown of the strap over his shoulder, the brown straps
    across his back and chest kept, and every yellow part in Shang Tsung's
    gold: the trim, buckles and medallion, the gourd's bands, the wraps round
    his boots and his hair tie); Triangle, Rust / Burgundy / Charcoal (a rust
    red vest and gourd, the gourd's designs and outline gold; trousers and
    the band round his hips the very dark brown of his trousers in Deception,
    with the band's outline, the designs inside it and the medallion on his
    hip in the gourd's gold; boots the mid brown of the cloth wrapped round
    his lower legs in Deception, and the same brown for the band round his
    waist with the cloth hanging from it, the strap over his shoulder, the
    strip down his vest and (from 2.0.23) the buckled belt across his
    stomach and chest; the boots' laces the red brown of its leather
    straps, with their yellow buckle and studs; a jet black studded bracer
    and wrist straps, and the game's grey fur and the gold buckles and
    medallion on his chest). Two on Triangle: the second to pick wears
    Crimson / Black (from 2.0.29; before, both wore Rust / Burgundy /
    Charcoal). From 2.0.18 to 2.0.20 it was on L2 and Square, with charcoal
    black trousers with grey outlines and medallion, a deep burgundy sash
    (the band round his waist with the cloth hanging from it, the strap over
    his shoulder and the strip down his vest) and the game's own brown boots
    a touch darker, and Triangle was Hot Pink / Black (a hot pink vest and
    trousers, a black gourd with hot pink designs, a black sash and jet black
    boots with hot pink laces). Until 2.0.17 Triangle was Navy / Desert
    (until 2.0.8 Square was black pants; until 2.0.12 it kept the game's
    yellow gold; until 2.0.16 it had a black band round his waist, and the
    band round his hips was the vest's colour).
  - Jax, on his first costume's camouflage: Square, Crimson / Charcoal
    (black, burgundy and charcoal camouflage, a deep red beret, dark gunmetal
    arms with their silver joints, a dark charcoal belt, black knee pads and
    boots); Triangle, Desert / Bronze (sand, tan and dark brown camouflage, a
    tan beret, bronze arms with dark joints, a dark brown belt, black knee
    pads and boots). Until 2.0.8 his looks were on his second costume:
    Square, a yellow jacket with gold gloves, and Triangle, his red jacket
    with dark red gloves.
  - Johnny Cage: Square, White (a white suit with black lapels and collar, a
    black shirt, a white bow tie); Triangle, Red/Black (a red suit, black
    inside the jacket's front edges, black trim, a black shirt, a red bow
    tie; it was Red/Gold before); both on his second costume.
  - Drahmin: Square, Bronze (black wraps, a bronze club and shoulder pads, a
    red banner, a white mask with black markings; before, his green mask);
    Triangle, Crimson.
  - Shang Tsung (from 2.0.2), on his second costume: Square, Gold Vest (a
    vest in his belt's gold with a black dragon on its back and every rope
    black: the closures across his chest, the trims round his armholes and
    the trim round his neck and down the vest's opening; a black line along
    the top of the belt, his arm bands edged in gold, jet black trousers with
    their gold emblem, black hair, his cap black like his hair); Triangle,
    Yellow Pants (trousers in Gold Vest's gold with a black emblem; a black
    vest with a gold dragon on its back, a black belt, cap and bracelets;
    every rope gold, a gold line along the top of the belt, his arm bands
    edged in gold, white calf wraps; a brighter yellow before). His looks
    from 1.0.21 are on his first costume with LT (L2) held as you press
    Square or Triangle: Square, black and gold; Triangle, white and gold.
  - Frost: Square, All Black; Triangle, Sky Blue (Sub-Zero's sky blue, Deep
    Blue before); neither has the medallion on her strap any more. LT and
    Square: her own costume with a black gi, leg strap and mask and black
    embroidery on her boots and gloves, the designs on the gi and the mask's
    top edge along the cheeks blue.
  - Sonya: Square, Blue (a jacket in the blue of Nightwolf's trousers in
    Mortal Kombat 3 with white sleeves, blue cuffs, a white collar and
    inside, a blue top, the eagle on its back white with a bright red
    outline, the band at its hem blue with its gold buckle, her brass belt;
    a deep green jacket and a black top until 2.0.23);
    Triangle, Black (a black jacket, a light grey top and cuffs, silver belt
    pieces); both on her first costume (from 1.0.21).
  - Reptile: Square, dark green and black on his first costume, with its
    gold (a deep green gi, black scales, his tan throat; from 1.0.22);
    Triangle, the same on its other colours, with grey metal (on Square in
    1.0.21).
  - Nitara: Square, black and red (her first costume: a black jacket, a
    crimson top and lining, deep red wings with a black outline); Triangle,
    the same in dark purple and crimson (from 1.0.21).
  - Kenshi: Square, Red (a very deep red: red armour and blindfold, a red
    pad on his left shoulder, a white sash with a red dragon and a red
    outline, red shorts, his pants jet black in front and red at the back,
    jet black knee pads and plate over his crotch); Triangle, Deep Blue (the
    same in deep blue); both on his first costume (Deep Blue was on Square
    before).
  - Mavado: Square, Deep Purple (a deep purple coat and trousers with the red
    emblem on the coat's back, his long glove, chest strap, shoulder armour
    and boots black, the dark red lining); Triangle, Deep Red (a deep red
    coat with a black emblem on its back and a black lining, his trousers,
    long glove, chest strap, shoulder armour and boots black); both on his
    first costume, with black grips on his Hookswords.
  - Kung Lao: Square, Blue (deep blue trousers, sash and hat band, a black
    shirt, front panel and boots); Triangle, Dark Yellow (the same in dark
    yellow, the front panel too); both on his second costume.
  - Hsu Hao: Square, Red/Black on his first costume (a cap and trousers in
    Kenshi's very deep red, a black harness, belt and boots); Triangle,
    Black/Red on his second (jet black trousers like his knee pads and boots,
    with a red graphic; the thigh band and the spiked strap round it silver
    all the way round).
  - Sub-Zero: Square, Deep Blue (a black gi with a deep blue sash, belt, arm
    bands, knee pads, boot plates and mask); Triangle, Sky Blue (the same in
    sky blue); both on his second costume.
  - Quan Chi: Square, Purple/Black (a purple shirt and trousers, black armour
    and boots); Triangle, Blue/Black (a deep blue shirt and trousers, black
    armour and boots); both on his second costume.
  - Cyrax: Square, Yellow/Black; Triangle, Amber Orange/Black (the colour on
    his helmet, chest, wrist guards, knee pads and boots; black arms, hands,
    mask, shoulders, stomach and thighs); both on his first costume (Amber
    Orange was on Square before).
  - Kitana: Square, Deep Blue/Black (a deep blue bodice, shorts, boots and
    mask, black leggings); Triangle, White/Black (the same in white); both on
    her first costume (White was on Square before).
  - Li Mei: Square, Deep Blue/White; Triangle, Deep Red/White (her top,
    trousers and sash, the white flowers and trims as they are); both on her
    first costume.
  - Kano: Square, Red/Black; Triangle, Blue/Black (bald and clean-shaven, a
    black outfit with red or cobalt trims); both on his second costume.

  When both players pick one fighter, a look stays as picked and a plain
  costume of that fighter takes whichever of its two colours the look does
  not use. When both pick the same look of a fighter that has two, the
  second to pick wears the other one (Square for Triangle, Triangle for
  Square, and the same with L2 held; when both picks cross online, player 2
  does), but for Frost's L2 and Square and Scorpion's, which have no L2 and
  Triangle beside them and both wear; a fighter with a Square look only
  wears it on both (from 1.0.21; before, both wore the same look; until
  2.0.29 two on Bo' Rai Cho's Triangle both wore it). Hsu Hao's two looks
  are on his two costumes: the second to pick his look gets the other one
  and its costume (when both picks cross online, player 2 does, from
  2.0.29; before, both kept the same look). In
  practice the dummy gets a look the same way: Square or Triangle as you
  pick it (from 1.0.20).
- Sound: **Settings → SOUND** has a slider for the master level and for the
  music, sound effects, fighter voices, announcer and the arenas' own sounds
  (environment), each a percent of the game's own level (100 %: as the game
  sounds on its own). A running game follows a change at once; a sound that
  already plays keeps its level until it starts again (a fight's music starts
  again every round). **Launcher music** is the launcher's own storm music,
  rain and thunder (0 turns it off).
- Practice options (all three games):
  practice is set up from a menu. Pause with START, then press **BACK**
  (Backspace): PRACTICE OPTIONS opens over the pause menu. UP and DOWN pick a
  row, LEFT and RIGHT change it, A takes an action, B or BACK returns to the
  pause menu and START resumes the fight. The rows: **DUMMY** (Deadly
  Alliance: stand or crouch), **BLOCK** (off, all, low,
  after first hit: the dummy blocks once a hit has landed, so only a real
  combo keeps hitting; random; all, after first hit and random block low
  attacks too, from 2.0.1, crouching for them and standing for the rest),
  **TECH ROLL** (off, up, down, back, random),
  **HEALTH** (normal, or refill: both fighters are full again a moment after
  a combo), **RECORDING SLOT** (1 to 8), **RECORD THE DUMMY**, **PLAY
  RECORDING**, **PLAYBACK** (once, repeat, random slot), **CLEAR SLOT**,
  **FRAME DATA** (on, off) and **MENU HINT** (the line that says how to open
  the menu). RECORD and PLAY start when you resume; **BACK** in the fight
  stops a recording or a playback. The settings are kept for the next time
  (`practice\options.ini` beside the game). F6 to F12 below still work. In
  Online Practice the menu has FRAME DATA and MENU HINT only, for your own
  screen, and BACK with the pause menu up opens it instead of leaving the
  match (BACK in the fight still leaves).
- Record the dummy (all three games): practice records what the dummy does
  and plays it back, as the training modes of today's fighting games do.
  Press **F9**: your controller now moves the dummy (your own fighter stands
  still) and a red REC line at the top counts the seconds, up to 30. Do the
  string, the throw, the wake-up you want to practise against, then press F9
  again. **F10** plays it back: the dummy does exactly that, with you on your
  own fighter again, so you can block it, punish it or find the gap in it.
  A recording and each playback start once the dummy stands free in its
  stance, facing you (a dummy turned away turns round first), and a playback
  puts the dummy back in the fighting style the recording began in.
  F10 stops it early. **F11** picks one of 8 slots (each keeps its own
  recording; the line names the slot and how long it is), and **F12** sets
  how a slot plays: **once**, **repeat** (again and again, a moment after the
  dummy is free each time) or **random slot** (one of the recorded slots
  each time, so you cannot know which is coming). Forward and back are kept
  as recorded, towards you and away from you, so a recording made on one side
  plays the same from the other: a back + 2 stays a back + 2. Between repeats and when nothing plays, the dummy
  is the game's own again: standing, or blocking with F8. START and BACK stay
  yours while recording (the pause menu), and a paused game records and plays
  nothing. The slots are saved per dummy fighter in the game's `practice`
  folder, so they are there the next time that fighter is the dummy. The
  keys are shown at the top for the first seconds of a practice fight. None
  of it is ever in an online match.
- Player names (all three games): in an online match, and in a lobby match you
  watch, each player's account name stands just above their health bar,
  player 1's at the left and player 2's at the right. They come and go with
  the bars and fade with the screen, and a long name is drawn a little smaller
  so it never reaches the timer.

Both players need the same package: VERSION.txt lists fingerprints of its programs
to compare.

Matches connect by themselves: the launcher opens its game port (UDP 7001) on
your router when the router allows it (UPnP; Settings shows it on the Router
line and can turn it off), and when two PCs cannot reach each other directly the
match runs through the server, with a little more delay. Nothing to set up on
your router. A network that lets no UDP through to the server (some firewalls,
VPNs, school or work networks) is fine too: the launcher notices and plays
those matches through its own connection to the server, no VPN needed.

Your IP address is never shown in the launcher, its pages or its logs, nor in
the games' logs, and a game only listens to its own match's opponent (or the
server), so nobody else can send it anything. A match normally connects your PC
straight to your opponent's, for the lowest ping; like any direct connection,
their PC can see the address it talks to (with network tools). To keep it from
everyone you play, tick **Settings → Hide my IP address from opponents**: your
matches then go through the server, and nobody you play learns your address.
That costs ping the farther you and your opponent are from the server (in
Virginia, USA): little on the US east coast, a lot for two players far from it
(two players on the west coast: about 20 ms straight, about 140 ms through the
server; two in the UK about 25 ms straight, about 180 ms through it). Settings
shows how much it costs from where you are while it is ticked, and when a match
goes through the server because a player hides their address, the launcher
says so. Since 0.1.17 almost every match that went through the server did so
for that reason, not because the two could not reach each other.

Since 0.1.18 a match that goes through the server only because a player hides
their address, and whose ping that way is over 100 ms, tries a direct
connection between the two instead: if that is faster (by 20 ms or more), the
match is played that way, and your opponent's PC can then see your address as
in any direct match; if not, or if it does not get through, the match goes
back through the server. The launcher says when it tries. To keep your address
hidden however high the ping, also tick **Even when the ping through the server
is high** under it: every match then stays on the server.

When the ping is high, the game rolls back more often: it runs the last few
frames again with your opponent's real input. Since 0.1.18 it no longer draws
those frames (nobody sees them), only the one it shows after them, so a rollback
costs less and the picture stays smooth at a high ping, above all on a slower
graphics card.

Since 0.1.25 an analog stick at rest no longer counts as input. A controller's
sticks are never quite still, and each tiny change made the other player's game
roll back, for nothing (the games read a stick that close to the middle as
centred): that could slow a whole match down at any ping. Now it goes out as
centred until you really push the stick, and a match no longer waits for your
monitor before a rollback. A match still runs at the speed of the slower of the
two PCs (never above 60 frames a second); the faster game now eases off sooner
instead of running far ahead and rolling back further.

When a game crashes, the launcher tells the server which game, the crash's code
and where in the program it happened (nothing else: no files, nothing about
you), so crashes many players have can be found and fixed.

When a match is found, the MATCH FOUND window shows your opponent's connection:
the Wi-Fi symbol in orange (wireless drops and delays packets now and then) or
green bars for a wired (Ethernet) connection, and their ping to the server, or
the ping between the two of you when it is known (from a match you played in the
last ten minutes). Ranked shows it too, without who it is. A lobby's Connection
column shows every member's the same way.

A search that finds nobody raises your Max ping by itself: after 30 s by 25 ms,
and again every 15 s, up to 250 ms (the Kasual and Ranked pages say "Max ping
raised to ... ms"), so two players a little too far apart for their settings
still meet.

Searching and nobody shows up? Kasual and Ranked are separate searches, and so
are Kasual with death traps on and with them off; the Region you search in
waits 20 s for your own region first; and your **Max ping** (Settings, 150 ms
unless you change it) keeps out anyone whose connection to you would be
slower. Two players far apart (Europe and South America, say) only meet with a
higher Max ping or none.


Controls
--------

A controller works as on the Xbox: Xbox (360, One, Series), PlayStation and
Switch controllers, and fight sticks in their Xbox/PC or PlayStation mode, with
LB and RB (L1 and R1) as the Xbox's white and black buttons; the d-pad, both
sticks and the triggers reach the game as on the console. Online one controller
plays for you: with several plugged in, it is the one the game found first, so
unplug the ones you do not use. The left stick moves like the d-pad in all
three games (Deadly Alliance on the console took the d-pad alone), so a stick
that drifts (reads as pushed while you do not touch it) can walk or crouch your
fighter by itself. (Up to 0.1.6, in Deception and Armageddon, the left
player's stick also moved the right player's fighter online; fixed in 0.1.7.)

The launcher works with a controller too, while its window or one of its
prompts is in front: the d-pad or the left stick moves the gold highlight, A
(Cross) presses, B (Circle) closes a window (never MATCH FOUND or the rematch
prompt), LB and RB switch pages and START finds a match on the Ranked and Kasual
pages, or presses Ready on the Lobby page. A prompt that comes up over the game waits for the buttons you were
holding in the game to be let go, so a combo cannot accept or decline anything.
While a match is played or watched, and (from 2.0.1) whenever a game is open,
the launcher ignores the controller altogether, even if its window is the one
in front: what you press is the game's alone. The mouse and the keyboard still
work in the launcher then. The one exception (2.0.12) is the Lobby screen that
F1 in a lobby brings up in front of your game (after every match too, until F1
on it puts it away): while it is in front the
controller is the launcher's, and the game's menu behind it leaves your presses
alone.
Typing (sign in, lobby names, chat) still takes the keyboard. The keyboard plays as player 1
while the game window is in front: arrows or WASD move, J I K L are X Y A B,
Space is the right trigger, O the left trigger, U and P are white and black,
Enter is START and Backspace is BACK.

To change them, open Controls in the launcher: click a key to give a button
another one (two keys each at most), and choose what each button of your
controller presses. The page names each button by what it does in the game
chosen at the top, then the Xbox button: Attack 1 (X), Attack 2 (Y), Attack 3
(A), Attack 4 (B), Block (right trigger), Stance change (left trigger), Throw
(black button; Throw / special in Deadly Alliance), Jump and Crouch (d-pad up
and down), Pause (START). A game that is running picks up the change at once,
and it works the same in online matches: it only changes what your own keys
and buttons press. That is each game's default layout; its own controller
options can move them, and online Armageddon plays with its default one.


Settings
--------

The Settings page has the server address, region, maximum ping, input delay (1
frame unless you change it: rollback covers the rest of a match's ping; with
"More delay when the ping is high", on by default, a laggy match gets more:
about the frames of its ping each way but one, 4 frames at 180 ms, 6 at most,
so the game rolls back less and fighters stop jumping around; both games play
the larger delay of the two), the
game's UDP port, and the display: borderless (fills the screen), fullscreen or
a window; the resolution, your monitor's own unless you pick another of its
sizes from the list (a window at your monitor's resolution is as large as fits
on the screen); v-sync; brightness (100 % is the picture as the game draws it;
more lifts the dark tones, blacks and whites stay); and whether the games'
picture is stretched to fill your screen, as it is unless you untick it, or
keeps its own shape, with the game's border picture in the bars where it does
not fill. Deadly Alliance
has no widescreen mode, so stretched it is a little wider than drawn;
Deception and Armageddon are drawn 16:9, so the stretch only shows on a
monitor of another shape (16:10, ultrawide) or at a 4:3 resolution, which
gives them their original 4:3 picture. Online, Deception and Armageddon are
always 16:9, whatever your screen: both games of a match have to be drawn
alike, or a 4:3 player and a 16:9 player go out of sync. On a 4:3 screen or in
a 4:3 window that picture keeps its shape between bars above and below,
stretched or not; at a 4:3 resolution in fullscreen on a 16:9 monitor it fills
the screen. Offline they stay as above. A resolution of another shape than your
monitor's never switches the monitor to it in fullscreen: the game draws at
that size and the picture is stretched, or kept to its shape, the same on
every PC. A game that is running takes a change at once, its window's mode and
size the next time you switch to it.

V-sync has three choices. On, the default: every frame waits for your monitor,
so the picture never tears, even when your graphics driver is set to force
v-sync off. On, G-SYNC or FreeSync monitor: a monitor with a variable refresh
rate follows the game's 60 frames a second, the smoothest there is (G-SYNC or
FreeSync has to be on in your graphics driver). Off: each frame is shown at
once and may tear.


Support
-------

The Support page has ImTheBlindGuy's YouTube and Twitch: each card's button opens the channel in your
browser.

When something goes wrong
-------------------------

- "Could not start ...MKD.exe: An Application Control policy has blocked this
  file", right after extracting a disc or when a match starts, or Windows
  refuses to start the launcher and offers no "Run anyway": Smart App Control
  (Windows 11) runs only programs signed by a publisher it knows, and it has no
  exception list. The games can never be signed: every PC builds its own copy
  of the game's code from its own disc. The launcher warns at startup when it is
  on. To play, switch it off in Windows Security > App & browser control > Smart
  App Control settings; on some versions of Windows 11 it can only be switched
  back on by resetting Windows, so that choice is yours.
- "The game's files are not there yet": build that game first (Build game).
- The launcher says the disc is a different release (an earlier print, the PAL
  or Japanese release, another game): it names what your disc is. Each game
  here is built from one release only, the one listed above; another release's
  code is laid out differently, so the game would crash with it. Extract a disc
  image of the listed release over it (Build game). A modified copy of the right
  release (patched for a modded console) may work: the launcher asks.
- Windows Security (or another antivirus) reports a threat in a game's files, or
  a game stops at start saying its code was blocked or removed: a false alarm.
  Every PC builds its own copy of each game's code (MKD.dll and the others) and
  a new release brings new files, so no antivirus has seen them before. Open
  Windows Security > Virus & threat protection > Protection history, pick the
  entry, choose Actions > Restore (or Allow on device), then start again.
- "This is not an Xbox disc image": the .iso is a broken or padded conversion
  without the Xbox file system (some downloads carry one beside the good image).
  Use the XISO version of the disc, often named .xiso.iso.
- Click into the game window after accepting a match in the launcher if you
  play on the keyboard: it only reaches the window in front (controllers work
  either way).
- The launcher says "The server did not answer on UDP": something between your
  PC and the server blocks UDP (a firewall, an antivirus's network protection,
  some VPNs, your network or internet provider). Matches still work, through
  your connection to the server, with a little more delay and a hitch now and
  then when that connection loses a packet. When a firewall on your PC is the
  cause, allowing the launcher and the games through it brings the usual way
  back.
- The picture tears (a line across it, the parts above and below it from
  different moments): choose V-sync On in Settings, which never tears whatever
  your graphics driver says. With On, G-SYNC or FreeSync monitor, tearing means
  the monitor is not following the game: turn G-SYNC or FreeSync on in your
  graphics driver (and leave its v-sync to the application, AMD's Enhanced Sync
  off), or choose On.
- Movement looks uneven on a 144 Hz or 165 Hz monitor: the games run at 60
  frames a second, which such a monitor cannot show evenly. Use its G-SYNC or
  FreeSync (V-sync: On, G-SYNC or FreeSync monitor), or set it to 120 Hz or
  60 Hz in Windows' display settings.
- Something drawn wrong (textures flickering, a floor or wall in the wrong
  colours, missing health bars, an invisible move): press F3 while it is on
  screen. The game saves what it drew that frame (every texture and draw, and
  the picture), then the pictures of the next 20 frames, into a captures folder
  inside that game's session folder (sessions, below; the game stutters for a
  moment while it saves), and says so at the top of the screen. The launcher
  then sends it to the developers by itself, with the end of the game's log
  (no IP addresses, no folder names), and says when it has gone. A video shows
  what happened around it; an F3 report shows how the game drew it, which is
  what fixing it takes: both help, send a video along if you have one.
- A game window that turns white and stops answering: its log now says so
  (`hang:`) and a dump of where it stood goes into CrashDumps beside the game;
  the launcher reports it when the game is then closed. Send the newest
  session folder and that dump.
- Logs: mk3d-launcher.log and the sessions folder beside the launcher: one
  folder each time the launcher starts a game, with the game's own game.log and,
  for each online match, a net-<match>.log with every frame's inputs. When a
  match plays wrong, send these along with what happened.


Legal
-----

Mortal Kombat is a trademark of Warner Bros. Entertainment Inc. This project is not
affiliated with Warner Bros., NetherRealm Studios, Midway or Microsoft. Play with
your own copies of the games. The licenses of the software in this package are in
the LICENSES folder.
