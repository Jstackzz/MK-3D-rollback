#pragma once

#include <functional>
// Drives one player's online match from queue_join to match_result (docs/PROTOCOL.md 1.7-1.9,
// section 2) and owns the game processes: the prelaunched one, single player, and the local test pair.

#include <QElapsedTimer>
#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>

class ServerClient;
class UdpRendezvous;
class GameProcess;
class FeedLink;
class MenuBridge;
class TunnelBridge;

struct QueueRequest {
    QString game;
    QString mode;
    QString region;
    QString character;
    bool ranked = false;
    bool strict = false;
    int maxPing = 0;
    int delay = 2;
    bool deathTraps = true;  // a match has them only when both players want them
};

class MatchController : public QObject {
    Q_OBJECT
public:
    // Finishing: the result is in, the game still plays the match's ending (finisher, winner's pose) until it is back
    // at its hold point; no new match meanwhile, the game still holds the game port. Watching: the game plays a lobby
    // match this player watches, from both players' feeds (docs/PROTOCOL.md 1.10.1), then finishes as above.
    enum class Phase { Idle, Searching, Found, Connecting, Starting, Playing, Reporting, Finishing, Solo, LocalTest,
                       Watching };
    Q_ENUM(Phase)

    explicit MatchController(ServerClient* server, QObject* parent = nullptr);
    ~MatchController() override;

    Phase phase() const { return phase_; }
    // a match on its way, played or watched: the game has the player's controller
    bool inMatch() const {
        return phase_ == Phase::Connecting || phase_ == Phase::Starting || phase_ == Phase::Playing ||
               phase_ == Phase::Reporting || phase_ == Phase::Finishing || phase_ == Phase::Watching;
    }
    QString phaseText() const { return phaseText_; }
    QueueRequest lastRequest() const { return request_; }
    // the server's reply to the last search (queued): the rating it searches with in ranked, `elo` and its `title`
    QJsonObject lastQueued() const { return queued_; }
    QJsonObject currentFound() const { return found_; }
    int searchSeconds() const;
    // the max ping the server raised this search's to, waiting for a match (0: not raised): the rule it gave with
    // `queued`, from the time searched
    int raisedMaxPing() const;
    // this PC's round trip to the server, ms (the rendezvous' UDP one, else the connection's; -1 unknown)
    int serverRttMs() const;
    // match_found's `connection` in words (the log), and its ping part alone (beside the link's icon)
    static QString connectionText(const QJsonObject& found);
    static QString pingText(const QJsonObject& found);
    QString gameStatus() const;
    GameProcess* game() const { return game_; }
    // every game this launcher runs now (the match's, single player's or practice's, a local test's two)
    QList<GameProcess*> runningGames() const { return {game_, solo_, localA_, localB_}; }

    // The search, for any front end (a launcher page, the --queue test options, or a game's own ONLINE menu over the
    // command link): findMatch starts it, cancelSearch is the only thing that ends it (a declined or timed-out match
    // and every series end go back into it by themselves), accept / decline answer a match found. searchState() and
    // searchStateChanged say where it stands.
    // holdForPractice: not in the server's queue yet, until the player's game is in its practice fight (heldJoin_)
    bool findMatch(const QueueRequest& req, QString* error, bool holdForPractice = false);
    void cancelSearch();
    void accept();
    void decline();
    // After a queue match the two players stay together in a series (docs/PROTOCOL.md, series): a casual rematch
    // whenever both choose one, a ranked set until one has won its matches. Its last state ({} when none).
    QJsonObject series() const { return series_; }
    // ready for the series' next match (sent once this launcher is idle again, its game back at its hold point), or
    // leaving it (which loses a ranked set once a match of it counted). Casual, the choice: "rematch" (in kombat both go
    // back to the select screen, as a ranked set's matches do; other modes keep the fighters) or "select" (both pick
    // again: what an older launcher could ask for, and the --rematch-choice tests); a ranked set ignores it.
    void seriesReady(bool ready, const QString& choice = QStringLiteral("rematch"));
    // Between two matches of a series the players choose on a menu in the game's own picture (REMATCH, CHARACTER
    // SELECT, MAIN MENU: the game's `ask`, docs/PROTOCOL.md 3.3): the launcher passes the choice on by itself and
    // its own rematch prompt stays away. True while the game shows that menu.
    bool choiceInGame() const;
    bool prepareGame(const QString& gameId, QString* error);
    // the whole game with its own menus, no match. A search can run alongside it (standby): accepting a match freezes
    // it (winutil::freezeProcess) and starts or thaws the match's game; once the match, and the rematches or the set
    // after it, are over (or the match never started), that game is frozen in turn and single player runs on where
    // it stood. `practice`: the game goes to its practice's select screen by itself (MK3D_TRAINING), where the player
    // picks both fighters; a Ranked or Kasual search starts it once the match's game waits at its hold point
    // (cfg::practiceWhileWaiting), to play while the search runs.
    // `versus`: the game goes to its versus select screen with everything unlocked (MK3D_VERSUS), two players on
    // their own controllers; it steps aside for a match as single player does
    bool startSolo(const QString& gameId, QString* error, bool practice = false, bool versus = false);
    // One game for everything (docs/PROTOCOL.md 3.6): THE game, started with MK3D_NET=1 and MK3D_MENUS=1, is the
    // match's game too. The player plays single player in it and goes online from its ONLINE menu (MenuBridge); it is
    // never frozen, parked from elsewhere or closed by the launcher, and nothing starts in it while it is `away`.
    bool startPlayerGame(const QString& gameId, QString* error);
    bool playerGameRunning() const;
    // a game the player has on screen is open: their own game, single player or practice, a local versus pair. The
    // controllers are the game's alone then (MainWindow's GamepadNav), whichever window is in front.
    bool gameOpen() const;
    // The player's own game (startPlayerGame) was used in this launcher session: online happens in it alone. Its
    // closing ends the search and the series, and the launcher never starts a game of its own for a match, never
    // answers an after-match choice, never searches without it (the developer switch cfg::devOnlinePages lifts it).
    bool playerSession() const;
    bool gameAway() const;  // the player's game runs away from its online menu
    MenuBridge* menuBridge() const { return bridge_; }
    void stopSolo();
    bool soloRunning() const { return solo_ != nullptr; }
    bool soloIsPractice() const { return solo_ && soloPractice_; }
    bool soloIsVersus() const { return solo_ && soloVersus_; }
    GameProcess* solo() const { return solo_; }
    bool startLocalTest(const QString& gameId, const QString& mode, const QString& p1, const QString& p2,
                        QString* error);
    void stopLocalTest();
    void stopGame();
    // a lobby left: its game is closed once nothing needs it any more (a lobby match it plays or watches ends first),
    // so the player need not close it; a search, a lobby's Ready or a match to watch wanting a game before then keeps it
    void closeGameWhenIdle();
    void shutdown();
    // An update leaves each game built before with code for its old executable: it builds that again now, one game
    // at a time (the game's --prepare, behind its own progress window), so the next match or single player finds it
    // ready. A game waiting for it does not start meanwhile. False when no game needs it.
    bool prepareStaleCode();
    bool preparingCode() const { return !prepQueue_.isEmpty(); }
    // a spectator in a lobby: each of its matches comes to this game as the server passes it on (one at a time, the
    // next once the game is back at its hold point); stopWatching drops what waits and parks a match being watched
    bool watching() const { return !watch_.isEmpty(); }
    QJsonObject watchedMatch() const { return watch_; }
    void stopWatching();

    // "idle", "searching", "found" (accept or decline), "declined" (searching on), "requeued" (the match fell
    // through: searching on), "series_over" (the next search starts once the game is back), "searching_again",
    // "cancelled", "stopped" (out of the queue for another reason)
    QString searchState() const { return searchState_; }

signals:
    void phaseChanged(MatchController::Phase phase, const QString& text);
    void searchStateChanged(const QString& state, const QString& detail);  // see searchState()
    void matchFound(const QJsonObject& found);
    void matchCancelled(const QString& reason, bool requeued);
    void matchStarted(const QJsonObject& go);
    void matchFinished(const QJsonObject& result);
    void seriesChanged(const QJsonObject& series);
    void gameStatusChanged(const QString& text);
    void logLine(const QString& text);
    void soloResumed();  // standby: single player runs again, its window wants the front
    void soloStarted();  // single player's game was started, its window (once it has one) wants the front
    void gameShown();    // standby: the match's game started for an accepted match has its window up
    void codePrepChanged(const QString& text, bool done);  // prepareStaleCode: the game it is on, or all done
    void playerGameChanged(bool running);  // the player's own game started, or ended (not when started again for a match)
    void notice(const QString& text);       // what the launcher did by itself, for the player (MenuBridge's message)

private:
    void setPhase(Phase p, const QString& text);
    void onServerMessage(const QJsonObject& msg);
    // the signed-in player's Kombat rank in a game as their matches show it (its badge's key, "chosen-one"), for
    // practice's badge; "" when not signed in
    QString ownRankKey(const QString& gameId) const;
    void onGameStatus(const QString& line);
    void onGameExited();
    void onPunchDone(bool ok, int rtt, const QString& remote, const QString& via);
    void onLocalStatus();
    GameProcess* ensureGame(const QString& gameId, QString* error);
    // the player's game, started (again: `openOnline` has it open its online menu by itself, MK3D_ONLINE_OPEN=1)
    GameProcess* launchPlayerGame(const QString& gameId, bool openOnline, QString* error);
    void onGameAway();  // the player's game went from `ready` to `away`: nothing starts in it, a search stops
    // Puzzle, Chess and Motor Kombat load their match from what the game already holds: a game that has played or
    // watched another match loads it differently from one just started, and the two part as it loads (one fight before
    // was enough for Puzzle and Motor Kombat, and the computer's karts differed after another race). So such a match
    // gets a freshly started game, unless this game's last match was the same mode against the same opponent (a series
    // or rematch: both games have played the same)
    bool needsFreshGame(const QJsonObject& found) const;
    GameProcess* matchGame(const QJsonObject& found, QString* error);  // ensureGame, fresh when needsFreshGame
    bool codeReady(const QString& gameId, QString* error) const;  // not waiting for prepareStaleCode
    // a game that crashes is reported to the server: what it was doing (`during`, else the phase), where it crashed
    void watchForCrash(GameProcess* g, const QString& during = QString());
    void prepareNext();
    QString startLine(const QJsonObject& go) const;
    void tryStart();
    void reportResult(QJsonObject fields);
    void reportLeft();  // the game ended during the match: "left", with how it ended
    void reportDesync(int frame);  // the match went out of step: the game's log of it to the server
    void finishMatch();
    void sendSeriesReady();
    void askInGame();                          // the after-match menu, put up in the game
    void onGameChoice(const QString& choice);  // what the player took there: "rematch", "select" or "leave"
    bool gameAtSelect() const;                 // the game waits on its character select screen ("ready at=select")
    void releaseUdp();
    void sendKeepaliveHello();
    QString lanEndpoint() const;
    QString reachableFromHere(const QString& endpoint) const;
    bool openUdp(QString* error);
    // openUdp, tried again every 0.1 s for a while when the game still holds the port (it lets go at its next frame
    // after a park); then `next` runs, or the match is declined
    void openUdpThen(std::function<void()> next, int tries);
    QString opponentName() const;
    void log(const QString& text);
    void freezeSolo();
    void thawSolo();
    void closeSolo(const QString& why);  // practice, once its search's match is accepted (or the search cancelled)
    void closeGame(const QString& why);  // the match's game, once nothing wants it
    void freezeGame();
    void thawGame();
    void maybeBackToSolo();    // standby: nothing more to play online, single player again
    void maybeStartPractice();  // a search waits with the match's game at its hold point: practice meanwhile
    void maybePracticeAfterSeries();  // a Kasual series or ranked set over: back to practice once the game parked
    void maybeSearchAfterSeries();    // or the same search again (cfg::searchAgain), which brings its practice
    void maybeCloseIdleGame();  // closeGameWhenIdle, once idle
    void openFeed(const QJsonObject& go);  // a lobby match: what its spectators need, from the game to the server
    // no UDP from here reaches the server: the match goes through its connection (docs/PROTOCOL.md 2.4.1)
    void requestTunnel(const QString& match);
    void closeTunnel();
    void closeFeed();
    void closeWatchFeed();
    void startWatch();
    void endWatch(const QString& text);
    void onWatchStatus(const QString& state);
    QString watchStartLine(const QJsonObject& info) const;

    ServerClient* server_;
    QJsonObject ownStats_;  // the signed-in player's stats (the server's profile: at sign-in, then after each match)
    UdpRendezvous* udp_;
    bool playerSession_ = false;  // startPlayerGame was used (playerSession)
    GameProcess* game_ = nullptr;
    bool gamePlayed_ = false;  // game_ has started or watched a match since it started
    QString gamePlayedKey_;    // the last one's "<mode>|<opponent>" (empty: watched)
    MenuBridge* bridge_ = nullptr;
    bool playerFresh_ = false;
    bool accepting_ = false;    // accept() asks matchGame for the player's game started again  // the player's game was started again for a side mode's match and has played nothing
    QString playerState_;       // its last status word (a `ready` to `away` change is the player leaving the menu)
    GameProcess* solo_ = nullptr;
    bool soloPractice_ = false;  // solo_ was started for practice while a search waits
    bool soloVersus_ = false;    // solo_ was started as the offline versus
    bool soloFrozen_ = false, gameFrozen_ = false;
    QList<quintptr> soloHidden_, gameHidden_;  // the windows freezing hid, shown again by thawing
    bool showWhenReady_ = false;  // standby: the match's game started on accepting; to the front once it is up
    bool closeWhenIdle_ = false;  // a lobby was left: game_ goes once idle (closeGameWhenIdle)
    bool leaveQuit_ = false;  // game_ quit as its player left the lobby during its match (reported as such)
    QPointer<GameProcess> lobbyGame_;  // the game a lobby's Ready wants (prepareGame): a cancelled search leaves it be
    bool practiceForSearch_ = false;   // practice the search opened (maybeStartPractice): a cancelled search closes it
    QString practiceAfterSeries_;      // the game of a series just over, to practise in once idle (empty: none)
    bool searchAfterSeries_ = false;
    // The search again after a series, held back from the server (the owner, 2026-12-05: "don't allow peole to find you
    // until your fully in tarining since you cuold get a match the second the match just ended"): its queue_join goes
    // out once the player's game says its practice fight is up ("ready at=practice fight=1"), or the player stays on
    // the searching panel instead ("panel=1"), or after holdTimer_ at the latest. {}: none held
    QJsonObject heldJoin_;
    QTimer holdTimer_;
    void checkHeldJoin(const QString& status);   // the player's game's status: the held search goes out now?
    void releaseHeldJoin(const QString& why);
    QString searchState_ = QStringLiteral("idle");
    void setSearchState(const QString& state, const QString& detail = QString());   // a series just over: request_ again once idle
    GameProcess* localA_ = nullptr;
    GameProcess* localB_ = nullptr;
    Phase phase_ = Phase::Idle;
    QString phaseText_;
    QueueRequest request_;
    QJsonObject found_, go_, pendingResult_, series_;
    QString pendingStart_;
    // the start the game was given, and how often it went out again: a game still at its hold point (status "ready") a
    // few seconds after its start had not taken it (startCheck_)
    QString sentStart_;
    int startResends_ = 0;
    QTimer startCheck_;
    bool resultSent_ = false;
    bool holdNext_ = false;      // the last match_result's `hold`: the game waits on character select, not at its menu
    bool parkingForStart_ = false;  // the game was sent from its select screen to its main menu for a start
    QString askedKey_;           // the series' match ("<series>/<played>") whose after-match menu the game shows
    QString askedLine_;          // the `ask` the game last got (again only when it changes: what the other took)
    QString askedTest_;          // tests: what the menu takes by itself this time
    int askedSecs_ = 0;          // the time on the menu
    QString choiceSentKey_;      // the one whose choice went to the server
    int asks_ = 0;               // choices asked of the game so far (tests: MK3D_TEST_GAME_CHOICE's place)
    bool wantNext_ = false;  // ready for the series' next match, not sent yet (the game still plays the last one's end)
    QString nextChoice_ = QStringLiteral("rematch");
    QElapsedTimer searchClock_;
    QJsonObject pingWiden_;  // the server's rule for raising the max ping ({} when it is not raised)
    QJsonObject queued_;     // the server's reply to the last search
    QTimer parkTimer_, keepaliveTimer_, startTimeout_, finishTimeout_, watchTimeout_;
    QTimer watchEndTimeout_;  // the watched match ended early: the watching game's while to be in it, else it parks
    bool watchInMatch_ = false;  // the watching game plays the watched match (it was at its meeting point)
    QString localStartA_, localStartB_, localResultA_, localResultB_;
    FeedLink* feed_ = nullptr;       // this player's lobby match's feed
    TunnelBridge* tunnel_ = nullptr;  // the match's stand-in for the relay, until the game is back at its hold point
    QString tunnelAsked_;            // the match the tunnel was asked for
    bool udpBlocked_ = false;        // the last hello to the server's UDP port got no answer
    FeedLink* watchFeed_ = nullptr;  // the watched match's, to the game, until it is back at its hold point (it plays
    QString watchFeedMatch_;         // the match's end after its result, from the rest of the feed)
    QJsonObject watch_;              // the lobby match being watched (its spectate message), {} when none
    QList<QJsonObject> watchQueue_;  // lobby matches to watch next
    QHash<QString, QByteArray> watchData_;  // their feeds so far, by match
    QString finishText_;             // what the phase says once the game is back at its hold point
    QStringList prepQueue_;          // games whose code prepareStaleCode builds again, the first one's running
    QStringList prepFailed_;         // the ones it could not (their next start builds it)
    int prepTotal_ = 0;
};
