#pragma once
// PLAYERS ONLINE, one for each game (docs/PROTOCOL.md 1.14): the game's signed-in players on the left, each with what
// they are doing ("MKTomBrady - searching ranked"), and the game's chat room on the right, to set up matches or just
// talk. Open, it is the server's room for the game: the list comes again whenever it changes, every line as it is said.

#include <QJsonObject>

#include "Widgets.h"

class QLabel;
class QLineEdit;
class QTableWidget;
class ServerClient;

class PlayersPage : public Page {
    Q_OBJECT
public:
    explicit PlayersPage(ServerClient* server, QWidget* parent = nullptr);
    void setGame(const QString& gameId) override;
    void focusFirst() override;
    // what a status code reads as ("searching ranked"); exposed for the tests' pictures
    static QString statusText(const QString& status);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void open();   // the server's room for this game: its list and its chat's last lines
    void close();
    void sendChat();
    void onMessage(const QJsonObject& msg);
    void showList(const QJsonObject& msg);
    void appendChat(const QString& from, const QString& text, double ts);
    void showState(const QString& text);  // offline, signed out, an old server: said where the list would be

    ServerClient* server_;
    QTableWidget* table_;
    QLabel* info_;
    QLabel* chatNote_;
    LogView* chat_;
    QLineEdit* input_;
    QString openFor_;  // the game whose room the server has this launcher in ("" none)
};
