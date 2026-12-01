#pragma once
// ONLINE for the chosen game: a panel of rows for the ways to play (Ranked, Kasual, Lobbies, King of the Hill, Online
// Practice), the leaderboard and the account, each with what the server says about it right now; beside it the
// player's rank in that game, with its badge. It decides nothing itself: MainWindow opens what a row names (signing in
// first when that is needed).

#include <QJsonObject>

#include "Widgets.h"

class RowPanel;
class ServerClient;

class OnlinePage : public Page {
    Q_OBJECT
public:
    explicit OnlinePage(ServerClient* server, QWidget* parent = nullptr);
    void setGame(const QString& gameId) override;
    void setStats(const QJsonObject& stats);  // the account's records (its profile)

signals:
    // "ranked", "casual", "lobby", "koth", "practice", "leaderboard", "account"
    void open(const QString& what);

private:
    QJsonObject entry() const;  // ranked Kombat's record in the chosen game
    QString title() const;      // the rank it gives
    ServerClient* server_;
    RowPanel* rows_;
    QJsonObject stats_, online_;
};
