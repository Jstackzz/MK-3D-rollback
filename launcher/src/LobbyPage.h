#pragma once
// Lobby browser and the current lobby: members, character, ready (both players ready starts the match after a 3-2-1
// countdown), chat, and spectators: members who watch the lobby's matches in their own game instead of playing them
// (docs/PROTOCOL.md 1.10.1). King of the Hill lobbies (1.10.2): the winner stays on as the king, the loser goes to the
// back of the line and the next in line plays the king; everyone else watches and rates each win from 0 to 10, the
// winner's Respect Points.

#include <QJsonObject>
#include <QList>

#include "Widgets.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QStackedWidget;
class QTimer;
class MatchController;
class Pill;
class Row;
class RowPanel;
class ServerClient;

class LobbyPage : public Page {
    Q_OBJECT
public:
    LobbyPage(ServerClient* server, MatchController* controller, QWidget* parent = nullptr);
    void setGame(const QString& gameId) override;
    void refresh();
    bool inLobby() const { return !lobby_.isEmpty(); }
    // a controller's START on this page presses Ready (a player's, not a spectator's); after a lobby match the focus
    // goes back to it, so A readies up for the next one (King of the Hill: to the rating first, while it is open)
    void pressReady();
    // the Create lobby window, opened for one kind (the home's tiles): "koth" or "practice" (Dialogs.h preset)
    void openCreate(const QString& kind);
    void focusReady();
    // the lobby's mode is lobby-only (Online Practice): its next match comes by itself, nothing to ready up for
    bool lobbyOnly() const;
    // the line under how the next match starts while the player's game is open (MainWindow): the keys back to the game
    // and F1's after-every-match switch; empty hides it
    void setGameKeys(const QString& text);
    QString screenTitle() const override;  // in a lobby: its name
    void focusFirst() override;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void onMessage(const QJsonObject& msg);
    void showLobby(const QJsonObject& lobby);
    void updateControls();  // what this member may do now: the lobby's state and this launcher's game
    void updateStatus();  // the countdown, MATCH IN PROGRESS, or how the next match starts
    QString kothText(qint64 now) const;  // King of the Hill: where this member stands
    void updateRating(qint64 now);  // the rating row, while this spectator may rate the last match's winner
    void rate(int score);
    void leftLobby(bool keepWatching = false);
    void join(const QString& code, bool locked, bool spectate = false, const QString& password = {});
    void showView(int index);
    bool spectating() const;  // this player watches in the lobby they are in
    QJsonObject me() const;   // this player's entry in the lobby's members
    bool koth() const;
    bool duel() const;  // a private match's room (2.0.23)
    void createLobby();
    // the lobby's options, rows of the page (docs/PROTOCOL.md 1.10.5): its host changes them between matches, the rest
    // see them. What the host turns goes out once they stop turning (settle_), as one lobby_settings message
    void showOptions();
    void sendOptions();
    // the host's Remove a player (1.10.6): the other members to choose from, then once more to be sure
    void showRemove();
    void askRemove();
    void confirmRemove(const QString& name);
    QStringList others() const;  // the members but this player
    void sendChat();
    void appendChat(const QString& from, const QString& text, double ts);
    QString savedCharacter(const QString& game, const QString& mode) const;

    ServerClient* server_;
    MatchController* controller_;
    QTableWidget* list_;
    QLineEdit* code_;
    QLabel* listInfo_;
    QStackedWidget* right_;
    QLabel* lobbyTitle_;
    QLabel* lobbyInfo_;
    QComboBox* mode_;        // the lobby's options (showOptions)
    QComboBox* rounds_;
    QCheckBox* koth_;
    QCheckBox* deathTraps_;
    QTimer* settle_;         // runs while the host is still turning them
    QPushButton* remove_;    // the host's, with a server that has it (feature lobby_kick)
    QTableWidget* members_;
    QComboBox* character_;
    QPushButton* ready_;
    QLabel* countdown_;  // STARTING IN 3, 2, 1 / MATCH IN PROGRESS
    QLabel* nextInfo_;   // how the next match starts, when nothing counts down
    QLabel* gameKeys_;   // the player's game open: B, Esc or L back to it, F1 on or off (setGameKeys)
    QWidget* ratePanel_;  // King of the Hill: rate the last match's winner, 0 to 10
    QLabel* rateLabel_;
    QList<QPushButton*> rateButtons_;
    QString ratedMatch_;  // the match this player sent a rating for
    qint64 rateEndsMs_ = 0;  // when the rating closes (the lobby state's rating.seconds), 0: none
    qint64 waitEndsMs_ = 0;  // when the rating's window opens at the latest (rating_wait.seconds): it waits for everyone's
                             // game to be back in the lobby (MenuBridge::reportBack tells the server), 0: none
    qint64 readyByMs_ = 0;   // King of the Hill: when the two players must have readied, 0: no such time
    QTimer* tick_;
    qint64 startsAtMs_ = 0;  // when the match starts by itself (the lobby state's starts_in), 0: no countdown
    QPushButton* leave_;
    QPushButton* role_;  // PLAY (a spectator takes a free place) / WATCH (a player steps aside); King of the Hill:
    QString roleAction_;  // GET IN LINE / LEAVE LINE too: the role it asks for
    LogView* chat_;
    QLineEdit* chatInput_;
    QJsonObject lobby_;
    QTimer* rejoinGrace_;  // a spectator's dropped connection: back in the lobby within this, or the watching stops
    QString createKind_;  // openCreate's, for the window createLobby opens next
    RowPanel* listRows_ = nullptr;  // the new layout (Rows.h): the lobbies' rows, the lobby's rows
    RowPanel* roomRows_ = nullptr;
    Row* readyRow_ = nullptr;
    QList<Pill*> ratePills_;
    bool watchingHere_ = false;  // a spectator in the lobby shown (kept: the account's name is gone with the connection)
};
