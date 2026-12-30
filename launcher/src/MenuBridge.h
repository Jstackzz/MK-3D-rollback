#pragma once
// The launcher's side of the game's own online menu (docs/PROTOCOL.md 3.6). The player does everything online in the
// game PLAY ONLINE started (MatchController::startPlayerGame); the launcher keeps the connection, the matchmaking, the
// lobbies and the matches in the background, and this class is where the two meet:
//
//  - ui.json: the launcher's state for the game's menu (the account, the server's counts, the modes and settings, the
//    search, the series, the lobbies and the lobby the player is in, a message, an update), written
//    into the game's session folder whenever it changes and once a second;
//  - ask.txt: what the player chose in that menu, one line at a time, taken (renamed to ask.txt.taken) and done
//    through what the launcher's own pages do: the match controller, and the lobby messages to the server.
//
// Every ask is safe in any state: one that does not fit (a search while searching, Ready outside a lobby) is left
// undone, and ui.json's message says why in one short sentence. The launcher's pages keep working beside it: this
// class keeps its own copy of the lobby's state, from the same server messages.

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <functional>

class MatchController;
class ServerClient;

class MenuBridge : public QObject {
    Q_OBJECT
public:
    MenuBridge(ServerClient* server, MatchController* controller, QObject* parent = nullptr);

    // the game the player's game is (its ui.json says so while it is not running too)
    void setGame(const QString& gameId) { gameId_ = gameId; }
    // One ask, as the game writes it ("ask n=3 queue kind=casual mode=kombat"; "ask n=<count>" may be left out).
    void ask(const QString& line);
    QJsonObject state() const;  // what ui.json says now
    // the release the server offers: ui.json's update, so the game says so too
    void setUpdate(const QString& version, const QString& text);
    // ui.json's message: shown once by the game (a new id each time)
    void showMessage(const QString& text, bool error = false);
    // ui.json's launcher_pad, asked at each write: the launcher's lobby is in front of the player's game and the
    // controller steers it there (MainWindow), so the game's menu leaves the controller's presses to it
    std::function<bool()> launcherPad;
    // ui.json's lobby_popups, asked at each write: F1 turned on the launcher's lobby in front of the player's game
    // after every match of this lobby (MainWindow); the game's lobby hint says ON or OFF
    std::function<bool()> lobbyPopUps;
    void refresh() { markDirty(); }  // ui.json again at once: what launcherPad or lobbyPopUps answers changed

signals:
    void changed();  // something in state() changed
    // F1 in the player's game, in a lobby (ask lobby_front, 2.0.12): MainWindow brings the launcher's lobby up in front
    // of the game, and again after every match of that lobby until it is left; F1 again turns that off (2.0.15)
    void lobbyFrontAsked();

private:
    void onServerMessage(const QJsonObject& msg);
    void onGameStatus();
    void refuse(const QString& verb, const QString& why);
    void markDirty();
    void writeUi();
    void pollAsk();
    QString gameId() const;
    QString sessionDir() const;  // the player's own game's, empty while it does not run
    void onGameEnded();          // the player's game closed: out of the search, the series and the lobby

    // the asks (3.6's table)
    void askQueue(const QHash<QString, QString>& keys);
    void askCancel();
    void askAccept(bool accept);
    void askLeave();
    void askMode(const QString& value);
    void askSet(const QString& key, const QString& value);
    void askLobbies();
    void askLobbyCreate(const QHash<QString, QString>& keys);
    void askLobbyJoin(const QHash<QString, QString>& keys);
    bool watchInstead(const QJsonObject& msg);  // the server's answer to that join: taken now, it goes to watch
    void askLobbyAct(const QString& what, const QString& value);
    void askLobbySet(const QHash<QString, QString>& keys);  // LOBBY OPTIONS: what differs from the lobby's now
    void askLobbyKick(const QString& name);  // REMOVE PLAYER: that member, out of the lobby
    void askLobbyChat(const QString& text);
    void sendJoin(const QJsonObject& msg);  // a search running is cancelled first: the server takes no lobby from it
    void sendReady(bool ready);
    void leftLobby();

    QString mode() const;  // the player's chosen mode in this game
    QJsonArray modesJson() const;
    QJsonArray settingsJson() const;
    // CREATE LOBBY's rows with what the next lobby starts from; `lobby`: LOBBY OPTIONS', with that lobby's values
    QJsonArray lobbyOptionsJson(const QJsonObject& lobby = {}) const;
    QJsonArray duelOptionsJson() const;  // PRIVATE MATCH's CREATE (2.0.23)
    QJsonObject accountJson() const;
    QJsonObject serverJson() const;
    QJsonObject queueJson() const;
    QJsonObject seriesJson() const;
    QJsonObject lobbyJson() const;
    QJsonArray lobbyActions() const;
    QString lobbyText() const;
    QString seriesText() const;
    QString seriesOverText(const QJsonObject& s) const;
    QJsonObject me() const;  // this player's entry in the lobby's members
    QString lobbyOpponent() const;
    bool mayRate() const;    // the lobby's rating is open to this player (a King of the Hill spectator)
    // the server holds a match's rating back until everyone is back in the lobby (rating_wait): this player's game is,
    // once it shows no match any more, and the server is told (docs/PROTOCOL.md 1.10.2, lobby_back)
    void reportBack();
    bool lobbyOnly() const;  // the lobby is Online Practice
    bool duel() const;       // the lobby is a private match's room (2.0.23)
    bool mayChange() const;  // LOBBY OPTIONS: this player hosts it and the server changes one (feature lobby_options)
    bool mayKick() const;    // REMOVE PLAYER: this player hosts it and the server has it (feature lobby_kick)
    QString lobbySettingsText() const;  // how the lobby is set, in one line, for everyone in it
    void addChat(const QString& line);

    // tournaments (MenuBridgeTournament.cpp): the game's TOURNAMENT screens
    void setupTournaments();
    bool askTournament(const QString& verb, const QHash<QString, QString>& keys);  // false: not a tournament ask
    bool onTournamentMessage(const QJsonObject& msg);                              // false: not a tournament message
    void leftTournament();
    void addTourChat(const QJsonObject& line);
    QJsonObject tourMe() const;     // this player's entry in the tournament's members
    QJsonObject tourMatch() const;  // the bracket match this player is to play or plays
    int tourLeft(const QJsonValue& seconds) const;
    QJsonArray tournamentOptionsJson() const;
    QJsonObject tournamentsJson() const;
    QString tournamentText() const;
    QJsonArray tournamentActions() const;
    QJsonValue tournamentJson() const;
    // lobby invites (MenuBridgeInvite.cpp, 2.0.18): the host's INVITE list, the invite this player got
    void setupInvites();
    void refreshInvitable();
    bool askInvite(const QString& verb, const QHash<QString, QString>& keys);  // false: not an invite ask
    bool onInviteMessage(const QJsonObject& msg);                             // false: not only an invite's
    QJsonObject inviteJson() const;

    ServerClient* server_;
    MatchController* controller_;
    QString gameId_;
    QTimer askTimer_, writeTimer_, dirtyTimer_, listTimer_;
    QString lastDir_;  // the session folder ui.json went to last (another one: the game started again)
    QString lastState_;  // the player's game's last status word, for its `ready` to `away`

    QJsonObject online_;     // the server's last online counts
    QString notice_;         // the server's last notice or message of the day, for a while
    QElapsedTimer noticeClock_;
    QJsonObject stats_;      // the player's profile stats
    QString accountError_;   // why the connection or the sign-in failed, last
    // the match found: accepted by this player, the other's address come (match_peer), since when
    bool accepted_ = false, peerSeen_ = false;
    QElapsedTimer foundClock_;
    int acceptTimeout_ = 0;
    QJsonObject series_;      // the server's series this player is in ({} none)
    QJsonObject seriesOver_;  // the last series that ended, shown as over for a while
    QElapsedTimer seriesOverClock_, seriesClock_;
    QJsonArray lobbies_;
    qint64 lobbiesAt_ = 0;
    QElapsedTimer listWanted_;  // the game asked for the list lately: it is kept current meanwhile
    QJsonObject joinToPlay_;    // the game's lobby_join to play on its way (askLobbyJoin), and when it went
    qint64 joinToPlayAt_ = 0;
    QJsonObject lobby_;
    QStringList chat_;          // the lobby's last lines, "name: text"
    qint64 startsAtMs_ = 0, rateEndsMs_ = 0, readyByMs_ = 0;  // the lobby's countdowns, as LobbyPage keeps them
    qint64 waitEndsMs_ = 0;     // King of the Hill: when the rating's window opens at the latest (rating_wait.seconds)
    QString ratedMatch_;        // the match this player rated last
    QString backSent_;          // the match this launcher said its game is back in the lobby for (lobby_back)
    QString lobbyPassword_;     // a private lobby this launcher created: its password
    QString pendingPassword_;   // the one the lobby_create on its way asked for
    QJsonObject tour_;          // the server's tournament this player is in ({} none), and when it came
    qint64 tourAtMs_ = 0;
    QStringList tourChat_;
    QJsonArray tours_;          // the open tournaments, as last listed
    qint64 toursAt_ = 0;
    QElapsedTimer tourListWanted_;
    QTimer tourListTimer_;
    QString tourPassword_, tourPendingPassword_;  // a private tournament this launcher created: its password
    QString tourWatching_;      // the bracket match being watched ("" none)
    QTimer inviteListTimer_;        // the host's INVITE list kept current while the game's screen wants it
    QElapsedTimer inviteListWanted_;
    QJsonArray invitable_;          // who the host can invite, as the server last said, and when (0: not yet)
    qint64 invitableAt_ = 0;
    QJsonObject invited_;           // the invite this player has open ({} none), and when it runs out
    qint64 invitedUntilMs_ = 0;
    qint64 removedAt_ = 0;      // when the host removed this player (1.10.6): their match's end does not talk over it
    QTimer rejoinGrace_;        // a spectator's dropped connection: back in the lobby within this, or watching stops
    bool watchingHere_ = false;
    QJsonObject message_{{QStringLiteral("id"), 0}, {QStringLiteral("kind"), QStringLiteral("info")},
                         {QStringLiteral("text"), QString()}};
    QJsonObject update_{{QStringLiteral("version"), QString()}, {QStringLiteral("text"), QString()}};
};
