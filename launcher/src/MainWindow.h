#pragma once
// The launcher window. Two looks around the same pages:
// - the new layout, once a game is set up (cfg::gameReady), after MK Arcade Online's launcher: a home with the three
//   games as a carousel and one row of pills (HomeScreen), and from there screens of rows in a centred panel (Rows.h)
//   under a big gold title, with the account chip top right and the button hints along the bottom (Shell.h), and
//   behind every screen Deception's menu storm with its music, rain and thunder (Storm.h). The pills are PLAY ONLINE
//   and OFFLINE VERSUS (the chosen game with its own menus: playGame), CONTROLS, OPTIONS (the settings' groups, the
//   account, the games' set-up, the update, the support links), JUKEBOX, LEADERBOARD (the server's ladder for the
//   chosen game) and QUIT. Online play is reached from the games' own menus; the launcher's own screens for it
//   (Ranked, Kasual, the lobbies) are still here for the command line's tests and behind a developer switch
//   (cfg::devOnlinePages), not in the layout. B (Esc) goes back a screen, LB / RB (Page Up / Page Down) change the
//   game. Every popup is an overlay in it (Scene.h);
// - the classic launcher, while no game is set up (a first run), looking as it always did (style::sheet): the header
//   with the game selector and the tab row, opened on BUILD GAME. The moment a game is ready the new layout takes over,
//   and opens from then on.

#include <QHash>
#include <QJsonObject>
#include <QMainWindow>
#include <QPointer>
#include <QTimer>

#include <functional>

class QButtonGroup;
class QLabel;
class QPushButton;
class QStackedWidget;
class Backdrop;
namespace storm {
class Storm;
}
class GamepadNav;
class HomeScreen;
class OnlinePage;
class PageHolder;
class PromptBar;
class Toast;
class TopBar;
class LobbyPage;
class MatchController;
class MatchFoundDialog;
class RematchDialog;
class Page;
class QueuePage;
class BuildPage;
class SinglePlayerPage;
class ServerClient;
class SettingsPage;
class UpdateDialog;
class Updater;

struct LaunchOptions {
    QString server;
    QString fingerprint;
    QString user;
    QString passwordEnv = QStringLiteral("MK3D_DEV_PASSWORD");
    bool registerAccount = false;
    QString queue;  // "casual" or "ranked"
    QString game;
    QString mode;
    QString character;
    QString page;
    int autoAcceptSeconds = -1;
    int cancelSearchSeconds = -1;  // --queue: cancel the search after this many seconds (what it opened closes)
    bool localTest = false;  // start the two-instance loopback test right away
    QString extractImage;    // open "Build game" and extract this disc image right away
    QString lobby;           // "host": create a lobby and start it once both are ready; "join": join it by name
    QString lobbyName;
    QString lobbyCodeFile;   // the host writes its lobby's code here, a joiner reads it (lobbies the list leaves out)
    int lobbyMatches = 1;    // matches to play there, one after the other
    bool leaveLobby = false; // once they are played, leave the lobby (its game closes once idle)
    int leaveLobbyInMatch = 0;  // seconds into its first match: leave the lobby then (its game closes at once)
    bool koth = false;       // --lobby host: a King of the Hill lobby (join: one that is full puts you in line)
    bool duel = false;       // --lobby host: a private match, on the list (--rematches and --rematch-choice: its series')
    int rate = -1;           // King of the Hill: rate each match watched, 0 to 10, once the game showed it (-1: never)
    QString snapDir;         // development: pictures of the window as the lobby changes, and of the leaderboard
    int rematches = 0;       // --queue casual: rematches to choose after the first match
    QStringList rematchChoices;  // what each of them chooses, "rematch" or "select" (the last one repeats)
    bool leaveSeries = false;    // once those are chosen, leave the series at once instead of letting it run out
    bool solo = false;           // --queue: single player first, the search running alongside it (standby)
    QString practice;            // "on" / "off": practice while a search waits, saved (cfg::practiceWhileWaiting)
    QString searchAgain;         // "on" / "off": search again once a set or series is over, saved (cfg::searchAgain)
    QString deathTraps;          // "on" / "off": the arenas' death traps, saved (cfg::deathTraps)
    bool upnpProbe = false;  // find the router and its public address, open nothing
    QString updatedFrom;     // --updated: the version this launcher just replaced (Updater)
    bool autoUpdate = false; // development: an update offered installs at once, without asking
};

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(const LaunchOptions& opts, QWidget* parent = nullptr);
    // PLAY ONLINE (and OFFLINE VERSUS) for a game: started with its own menus, the launcher staying open behind it,
    // connected and signed in. The one place the new layout starts a game: the games' own ONLINE menu links to the
    // launcher here.
    bool playGame(const QString& gameId, bool versus = false);

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;  // the player goes to the launcher, F1's setting on
    // the keyboard's B of the games' controls (L unless changed) on the lobby up over the player's game: B there too
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* buildHeader();
    void updateGameLogos();  // each game button's logo, from that game's own files once extracted (TitleImage.h)
    QWidget* buildNav();
    void applyShell();       // which look shows (setupMode_), and what of it the page shown needs
    // the classic launcher's first game became ready: the new launcher from here (goHome: on its home)
    void checkSetupDone(bool goHome);
    void openFromHome(const QString& what);      // a pill of the home
    void openFromOnline(const QString& what);    // a row of ONLINE
    void openFromSettings(const QString& what);  // a row of SETTINGS that leads elsewhere
    void openPage(int index);                    // forward to a screen: B comes back from it
    void goBack();
    void stepGame(int step);
    void pressStart();
    void onPrompt(int glyph);
    void updatePlayerCard();  // the top bar's account chip
    void updateActivity();
    void sendPresence();  // PLAYERS ONLINE: the game shown here and the one open on this PC, to the server
    void ensureChoice();
    void openActivity();
    void updateTitles();
    void updatePrompts();
    QWidget* buildFooter();
    void selectGame(const QString& id);
    void selectPage(int index);
    bool wasInMatch_ = false;  // the last phase change was during a match (MatchController::inMatch)
    void connectServer();
    void updateFooter();
    void updateAccountButton();
    void onAccountButton();
    void openAccountDialog(bool firstTime);
    void askForAccount();
    void warnSmartAppControl();  // it blocks the games: what it is and where to switch it off
    void onServerMessage(const QJsonObject& msg);
    void onMatchFound(const QJsonObject& found);
    // the Kasual series card's state: the rematch prompt over the game once its match's end has played
    void onKasualSeries(const QJsonObject& series, const QString& title, const QString& score, const QString& info,
                        bool canChoose);
    void popUp(QWidget* dialog);  // in front of the game, the launcher's window restored first when minimized
    // The player's own game is open (PLAY ONLINE): everything online is in its menu, the lobbies, their chat, Ready and
    // the respect too, and the launcher never comes up over it (2.0.10): popUp does nothing, the taskbar does not
    // flash, and what has to ask the player waits for the game to close (afterGame). The one exception is the lobby
    // made or joined in the game (showLobbyOverGame, 2.0.12).
    bool behindGame() const;
    void afterGame(const QString& what, std::function<void()> fn);  // now, or once the player's game has closed
    void alertTaskbar();  // QApplication::alert, but never while behindGame
    void focusGame();             // the game's window in front again: the player is back in it
    // F1 in a lobby in the player's game (2.0.12, the owner's "make it so that F1 shows the launcher lobby ... once you
    // press F1 it works like it used to like after every match the lobby pops up"): the launcher's lobby comes up in
    // front of the game, Ready chosen, and the controller steers it (lobbyHasPad); from then on it comes up again
    // after every match of that lobby, until it is left. Creating or joining a lobby brings nothing up. It steps aside,
    // the game in front and the launcher minimized as 2.0.10 keeps it, when a match begins (played or watched), when
    // the lobby is left, and on B, Esc or the keyboard's B, L ("if you press L ... it just minimizes it": back to the
    // game, still in the lobby).
    // (2.0.22: while it is on a match leaves it open behind the game, not minimized: stepAsideToGame.)
    // F1 again (2.0.15) turns the after-every-match off, and the page up over the game steps aside; F1 then turns it
    // on again, and so on. F1 on the launcher's lobby up over the game does the same (eventFilter). Leaving the lobby
    // turns it off. The game's lobby hint says which (ui.json lobby_popups), and so does the page (updateLobbyKeys).
    void showLobbyOverGame();
    void lobbyF1(bool onPage);            // F1: in the player's game (ask lobby_front), or on the launcher's lobby
    void setLobbyPopUps(bool on);         // lobbyPopUps_, and ui.json and the page's line with it
    void updateLobbyKeys();               // the launcher's lobby's line on its keys, while the player's game runs
    // While that is on the launcher never minimizes by itself (2.0.22, the owner's "it actually never minimizes ...
    // always stays on even when a match starts"): a match begins with the game in front and the launcher's window left
    // open where it is, behind the game or beside it, with no controller (lobbyAside_). The player still minimizes it
    // ("the person could still minimize the launcher if they wanted to"): B, Esc or L (asked), or the window's own
    // ways, in a match too, and it stays down until the next match is over. F1 on the page, the setting off or the
    // lobby left: minimized, as before. Not Online Practice's lobby, which has no page after every match.
    void stepAsideToGame(const QString& why, bool asked = false);
    bool staysOpen() const;        // stepping aside leaves the window open, unless the player asked
    void putAway(bool asked = false);  // minimized, or with staysOpen() left open and aside
    void keepGameFront();     // gameFrontTimer_'s: the match's game in front of the launcher left open, once
    bool lobbyShown() const;  // the launcher's lobby is open (not minimized) while the player's game runs
    bool lobbyHasPad() const;  // ... and up over the game, not aside: the controller is the launcher's
    bool lobbyAside_ = false;         // the launcher stepped aside and stayed open: the game has the controller
    bool lobbyEnterPending_ = false;  // F1, or a match over after it: the lobby comes up once nothing is played
    bool lobbyPopUps_ = false;        // F1 turned on in this lobby: its lobby in front after every match
    bool lobbyOverGame_ = false;      // the launcher came up over the game with the lobby, and has not stepped aside
    bool lobbyForGame_ = false;       // ... and the player is still in that lobby (left: the home, not the lobby list)
    bool padToLobby_ = false;         // the controller steers the launcher's lobby, the game's menu leaving it alone
    void frontSoloWhenUp();       // single player's (practice's) new game window in front once it has one
    void showNotice(const QString& text, bool warn);
    // a release newer than this launcher (welcome, an update push, or the reply turning away a launcher too old)
    void offerUpdate(const QJsonValue& release, bool required);
    void showUpdateDialog(bool required);
    void startUpdate();
    void installUpdateWhenFree();
    // what keeps the games in use (an update waits for it: no window over a match or a game, no install under one),
    // as the end of "once ..."; empty when nothing does
    QString gamesBusy() const;
    void cliLogin();
    void cliQueue();
    void cliLobby();
    void cliLobbyMessage(const QJsonObject& msg);

    LaunchOptions opts_;
    ServerClient* server_;
    MatchController* controller_;
    QStackedWidget* stack_ = nullptr;
    QList<Page*> pages_;
    QueuePage* ranked_ = nullptr;
    QueuePage* casual_ = nullptr;
    SettingsPage* settings_ = nullptr;
    class UpnpMapper* upnp_ = nullptr;
    BuildPage* build_ = nullptr;
    HomeScreen* home_ = nullptr;
    OnlinePage* onlinePage_ = nullptr;
    Backdrop* backdrop_ = nullptr;        // behind everything: Deception's storm, else the game's picture (Shell.h)
    storm::Storm* storm_ = nullptr;       // that storm and its music, rain and thunder (Storm.h)
    TopBar* top_ = nullptr;
    PromptBar* prompts_ = nullptr;
    Toast* toast_ = nullptr;
    QWidget* footer_ = nullptr;           // the classic launcher's
    QList<PageHolder*> holders_;          // the pages that keep their own layout, each in its panel
    QHash<int, int> parent_;              // a screen -> the one it was opened from
    QHash<int, QPointer<QWidget>> focusMemo_;  // a screen -> where the choice stood when it was left
    QTimer resheet_;                      // the sheet again once a resize rests
    int sheetFor_ = -1;                   // the look the application's sheet is for: 1 the classic, 0 the scene's
    QWidget* classicHeader_ = nullptr;
    QWidget* nav_ = nullptr;
    QJsonObject stats_;                   // the account's records, for the card's rank and Elo
    bool setupMode_ = false;              // the classic launcher shows: no game is set up yet
    QTimer setupPoll_;                    // ... watched for a game folder set in Settings
    QButtonGroup* navGroup_ = nullptr;
    QButtonGroup* gameGroup_ = nullptr;
    QPushButton* account_ = nullptr;
    QLabel* notice_ = nullptr;
    QLabel* connDot_ = nullptr;
    QLabel* connText_ = nullptr;
    QLabel* onlineText_ = nullptr;
    QLabel* gameText_ = nullptr;
    QLabel* phaseText_ = nullptr;
    QTimer noticeTimer_;
    GamepadNav* pad_ = nullptr;  // the launcher with a controller
    QTimer soloFrontTimer_;  // frontSoloWhenUp's tries, 30 s at most
    QTimer presenceTimer_;
    QString presenceSent_;  // "<game shown>|<game open>" the server last heard ("" not since the login)
    int soloFrontTries_ = 0;
    QString gameId_;
    QString lastError_;
    QJsonObject online_;
    QPointer<MatchFoundDialog> matchDialog_;
    QPointer<RematchDialog> rematchDialog_;
    Updater* updater_ = nullptr;
    QPointer<UpdateDialog> updateDialog_;
    QPushButton* updateButton_ = nullptr;  // the footer's, once a release is offered (LATER leaves it)
    QJsonObject update_;                   // the release offered
    QString updateDismissed_;              // the version LATER was chosen for this run
    bool installPending_ = false;          // downloaded, waiting for the match or the game to be over
    QList<std::function<void()>> afterGame_;  // afterGame's, in order
    QTimer gameFrontTimer_;       // a match on with the launcher left open: its game in front once (keepGameFront)
    int gameFrontTries_ = 0;
    qint64 gameFrontPid_ = 0;     // ... the game that was: a player who goes to the launcher after that stays there
    QTimer stepAsideTimer_;                   // the player's game just started: the launcher minimized once it has a window
    int stepAsideTries_ = 0;
    bool offerPending_ = false;            // offered during a match or a game: its window comes once that is over
    bool offerRequired_ = false;
    QString rematchShownFor_;  // the series and matches played the prompt last came up for (once each)
    bool askedForAccount_ = false;  // the account window opened by itself this run
    int cliLoginId_ = -1;
    bool cliTriedRegister_ = false;
    bool cliQueued_ = false;
    int cliRematches_ = 0;  // rematches chosen
    bool cliLobbyBegun_ = false, cliLobbyJoined_ = false, cliLobbyInMatch_ = false, cliLobbyLeft_ = false;
    bool cliLobbyCodeWritten_ = false;  // --lobby host --lobby-code-file: written
    int cliLobbyDone_ = 0, cliLobbyReadyFor_ = -1, cliLobbyStarts_ = 0;  // matches over, ready sent for, starts sent
    QTimer* cliLobbyPoll_ = nullptr;
    QJsonObject cliLastLobby_;  // the lobby's last state, looked at again once the controller is idle
    QString cliRatedMatch_;     // --rate: the last match rated
    QString snapKey_;           // --snap-dir: what the last lobby picture showed
    int snaps_ = 0;
    void snap(const QString& name);
    void snapCreateLobby();  // --snap-dir on the Lobby page: the Create lobby window, then the leaderboard
    bool darkApplied_ = false;
};
