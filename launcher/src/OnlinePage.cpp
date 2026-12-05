#include "OnlinePage.h"

#include <QHBoxLayout>
#include <QJsonArray>
#include <QVBoxLayout>

#include "GameData.h"
#include "Rows.h"
#include "ServerClient.h"
#include "Style.h"
#include "Theme.h"

OnlinePage::OnlinePage(ServerClient* server, QWidget* parent) : Page(parent), server_(server) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 0, 40, 0);
    root->addStretch(1);
    auto* across = new QHBoxLayout;
    across->setSpacing(24);
    across->addStretch(1);
    rows_ = new RowPanel(nullptr, 1040);
    across->addWidget(rows_, 0, Qt::AlignTop);
    auto* card = new InfoCard(nullptr, 430);
    across->addWidget(card, 0, Qt::AlignTop);
    across->addStretch(1);
    root->addLayout(across);
    root->addStretch(1);

    const auto counts = [this] { return online_.value(QStringLiteral("games")).toObject().value(gameId_).toObject(); };
    const auto locked = [this](const QString& text) { return server_->isLoggedIn() ? text : tr("SIGN IN TO PLAY"); };
    const auto searching = [this, counts, locked] {
        const QJsonObject c = counts();
        return locked(c.isEmpty() ? QString()
                                  : tr("%1 SEARCHING  ·  %2 IN MATCHES").arg(c.value(QStringLiteral("searching")).toInt())
                                        .arg(c.value(QStringLiteral("matches")).toInt()));
    };
    const auto ask = [this](const char* what) { return [this, what] { emit open(QString::fromLatin1(what)); }; };
    rows_->action(tr("Ranked"), ask("ranked"),
                  tr("Sets against one opponent: the first to win 3 matches takes it. Beginner for your first 3 set "
                     "wins, Fighter up to 10, then your Elo gives your rank."))->value = searching;
    rows_->action(tr("Kasual"), ask("casual"),
                  tr("Quick matches against anyone, with a rematch whenever you both want one. Elo is not touched."))->value = searching;
    rows_->action(tr("Lobbies"), ask("lobby"),
                  tr("Make a room or join one: play friends by code, with chat and spectators."))->value = [counts, locked] {
        const QJsonObject c = counts();
        return locked(c.isEmpty() ? QString() : tr("%1 IN LOBBIES").arg(c.value(QStringLiteral("lobbies")).toInt()));
    };
    rows_->action(tr("King of the Hill"), ask("koth"),
                  tr("A lobby where the winner stays on: everyone else waits in line and rates each win from 1 to "
                     "10, the winner's Respect Points."))->value = [this, locked] {
        return locked(server_->serverHas(QStringLiteral("koth")) ? tr("WINNER STAYS ON") : tr("NOT ON THIS SERVER"));
    };
    rows_->action(tr("Online Practice"), ask("practice"),
                  tr("A private room for two, by its code: no timer, health refills, nobody is knocked out. No "
                     "records kept."))->value = [locked] { return locked(tr("WITH A FRIEND, BY CODE")); };
    rows_->action(tr("Leaderboard"), ask("leaderboard"),
                  tr("The top ranked players of this game, by Elo or by King of the Hill's Respect Points."));
    rows_->action(tr("Account"), ask("account"), tr("Sign in, create an account, or sign out."))->value = [this] {
        return server_->isLoggedIn()                              ? server_->accountName().toUpper()
               : server_->state() == ServerClient::State::Online ? tr("SIGN IN")
               : server_->state() == ServerClient::State::Connecting ? tr("CONNECTING...") : tr("OFFLINE: CONNECT");
    };
    rows_->setHelp(tr("Online play needs an account on the server; matches are played between the two PCs."));

    // the player's rank in this game (ranked Kombat's)
    card->text(InfoCard::Over, [this] {
        const Game* g = GameData::instance().game(gameId_);
        return tr("YOUR RANK  ·  %1").arg(g ? g->shortName.toUpper() : QString());
    });
    card->picture([this, key = QString(), badge = QPixmap()]() mutable {
        if (!server_->isLoggedIn()) return QPixmap();
        const QString t = title();
        const qreal scale = style::rankScale(t, gameId_);
        const int height = qRound(theme::px(150) * scale);
        const QString now = t + QLatin1Char('/') + QString::number(height);
        if (now != key) {  // drawn once a rank and size, not at every look
            key = now;
            badge = style::trimmed(style::rankBadge(t, height, scale > 1, style::rankLonger(t, gameId_)));
        }
        return badge;
    });
    card->text(InfoCard::Gold, [this] { return server_->isLoggedIn() ? title() : QString(); });
    card->text(InfoCard::Big, [this] {
        return server_->isLoggedIn() ? tr("%1 ELO").arg(entry().value(QStringLiteral("elo")).toInt(1500)) : tr("NOT SIGNED IN");
    });
    card->text(InfoCard::Text, [this] {
        if (!server_->isLoggedIn()) return tr("Sign in or create an account to play online: ACCOUNT, in the list.");
        const QJsonObject e = entry();
        return tr("%1 sets won  ·  %2 lost").arg(e.value(QStringLiteral("wins")).toInt()).arg(e.value(QStringLiteral("losses")).toInt());
    });
    card->text(InfoCard::Dim, [this, counts] {
        const QJsonObject c = counts();
        if (!server_->isOnline() || c.isEmpty()) return QString();
        return tr("%1 playing this game right now").arg(c.value(QStringLiteral("playing")).toInt());
    });

    connect(server_, &ServerClient::message, this, [this](const QJsonObject& m) {
        if (m.value(QStringLiteral("type")).toString() == QLatin1String("online") && m.contains(QStringLiteral("games"))) online_ = m;
    });
}

void OnlinePage::setGame(const QString& gameId) { Page::setGame(gameId); }

void OnlinePage::setStats(const QJsonObject& stats) { stats_ = stats; }

QJsonObject OnlinePage::entry() const {
    return stats_.value(gameId_).toObject().value(QStringLiteral("kombat")).toObject().value(QStringLiteral("ranked")).toObject();
}

QString OnlinePage::title() const {
    const QJsonObject e = entry();
    if (e.contains(QStringLiteral("title"))) return e.value(QStringLiteral("title")).toString();
    // a game never played: the title of the Elo everyone starts with, from the server's ladder
    const int elo = e.value(QStringLiteral("elo")).toInt(1500);
    QString title;
    for (const QJsonValue& v : server_->welcome().value(QStringLiteral("ranks")).toArray()) {
        const QJsonValue from = v.toObject().value(QStringLiteral("from"));
        if (!from.isDouble() || from.toInt() <= elo) title = v.toObject().value(QStringLiteral("title")).toString();
    }
    return title;
}
