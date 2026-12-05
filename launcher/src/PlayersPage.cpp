#include "PlayersPage.h"

#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include "GameData.h"
#include "Rows.h"
#include "ServerClient.h"
#include "Style.h"

namespace {
QString s(const QJsonObject& o, const char* k) { return o.value(QLatin1String(k)).toString(); }

constexpr int kBadgeHeight = 24;  // a player's rank badge by their name
enum Column { kName, kStatus };

// how a status stands out: searching (someone to play) in gold, matches in red, the rest quieter
QColor statusColor(const QString& status) {
    if (status.startsWith(QLatin1String("searching"))) return QColor(0xee, 0xbd, 0x55);
    if (status.endsWith(QLatin1String("_match"))) return QColor(0xe0, 0x5a, 0x4c);
    if (status == QLatin1String("lobby")) return QColor(0xc9, 0xa8, 0x7a);
    return QColor(0xa5, 0x9a, 0x8b);
}
}  // namespace

PlayersPage::PlayersPage(ServerClient* server, QWidget* parent) : Page(parent), server_(server) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(60, 0, 60, 6);
    root->setSpacing(24);

    // --- left: who is on
    auto* left = new PanelFrame;
    auto* lv = new QVBoxLayout(left);
    lv->setContentsMargins(16, 14, 16, 12);
    lv->setSpacing(8);
    lv->addWidget(ui::label(tr("PLAYERS"), "PanelTitle"));
    table_ = new QTableWidget(0, 2);
    table_->setHorizontalHeaderLabels({tr("Player"), tr("Status")});
    table_->horizontalHeader()->setSectionResizeMode(kName, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(kStatus, QHeaderView::ResizeToContents);
    table_->verticalHeader()->hide();
    table_->verticalHeader()->setDefaultSectionSize(kBadgeHeight + 10);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    lv->addWidget(table_, 1);
    info_ = ui::label(QString(), "Muted");
    info_->setWordWrap(true);
    lv->addWidget(info_);
    root->addWidget(left, 5);

    // --- right: the game's chat room
    auto* right = new PanelFrame;
    auto* rv = new QVBoxLayout(right);
    rv->setContentsMargins(16, 14, 16, 12);
    rv->setSpacing(8);
    rv->addWidget(ui::label(tr("CHAT"), "PanelTitle"));
    chat_ = new LogView;  // plain text: whatever a player types shows as typed, never as markup
    rv->addWidget(chat_, 1);
    auto* say = new QHBoxLayout;
    say->setSpacing(10);
    input_ = new QLineEdit;
    input_->setMaxLength(200);
    input_->setPlaceholderText(tr("Say something to everyone here..."));
    input_->setAccessibleName(tr("Chat"));
    say->addWidget(input_, 1);
    auto* send = new QPushButton(tr("SEND"));
    send->setFocusPolicy(Qt::NoFocus);  // Enter in the line sends
    say->addWidget(send);
    rv->addLayout(say);
    chatNote_ = ui::label(QString(), "Muted");
    chatNote_->setWordWrap(true);
    rv->addWidget(chatNote_);
    root->addWidget(right, 6);

    connect(send, &QPushButton::clicked, this, &PlayersPage::sendChat);
    connect(input_, &QLineEdit::returnPressed, this, &PlayersPage::sendChat);
    connect(server_, &ServerClient::message, this, &PlayersPage::onMessage);
    connect(server_, &ServerClient::stateChanged, this, [this](ServerClient::State st) {
        if (st != ServerClient::State::LoggedIn) openFor_.clear();  // the server let go of the room
        if (isVisible()) open();
    });
    showState(tr("Connecting..."));
}

QString PlayersPage::statusText(const QString& status) {
    if (status == QLatin1String("searching_ranked")) return tr("searching ranked");
    if (status == QLatin1String("searching_kasual")) return tr("searching kasual");
    if (status == QLatin1String("ranked_match")) return tr("in ranked match");
    if (status == QLatin1String("kasual_match")) return tr("in kasual match");
    if (status == QLatin1String("lobby")) return tr("in lobby");
    if (status == QLatin1String("game")) return tr("in game");
    if (status == QLatin1String("launcher")) return tr("in launcher");
    return status;  // one a newer server has: as it is named
}

void PlayersPage::setGame(const QString& gameId) {
    const bool changed = gameId != gameId_;
    Page::setGame(gameId);
    if (changed && isVisible()) {  // LB / RB here: the other game's players and chat
        chat_->clear();
        table_->setRowCount(0);
        open();
    }
}

void PlayersPage::focusFirst() { input_->setFocus(Qt::OtherFocusReason); }

void PlayersPage::showEvent(QShowEvent* event) {
    Page::showEvent(event);
    open();
}

void PlayersPage::hideEvent(QHideEvent* event) {
    Page::hideEvent(event);
    close();
}

void PlayersPage::showState(const QString& text) {
    table_->setRowCount(0);
    info_->setText(text);
}

void PlayersPage::open() {
    if (!server_->isOnline()) {
        showState(tr("Offline. The launcher connects to the server by itself."));
        return;
    }
    if (!server_->serverHas(QStringLiteral("players"))) {
        showState(tr("This server has no PLAYERS ONLINE yet."));
        return;
    }
    if (!server_->isLoggedIn()) {
        showState(tr("Sign in to see who is online and to chat."));
        return;
    }
    if (openFor_ == gameId_) return;
    openFor_ = gameId_;
    chatNote_->clear();
    server_->send({{QStringLiteral("type"), QStringLiteral("players_open")}, {QStringLiteral("game"), gameId_}});
}

void PlayersPage::close() {
    if (openFor_.isEmpty()) return;
    openFor_.clear();
    if (server_->isLoggedIn()) server_->send({{QStringLiteral("type"), QStringLiteral("players_close")}});
}

void PlayersPage::sendChat() {
    const QString text = input_->text().trimmed();
    if (text.isEmpty()) return;
    if (openFor_.isEmpty() || !server_->isLoggedIn()) {
        chatNote_->setText(tr("Sign in to chat."));
        return;
    }
    server_->send({{QStringLiteral("type"), QStringLiteral("players_chat")}, {QStringLiteral("text"), text}});
    input_->clear();
    chatNote_->clear();
}

void PlayersPage::onMessage(const QJsonObject& msg) {
    const QString type = s(msg, "type");
    if (type == QLatin1String("players")) {
        if (s(msg, "game") != gameId_ || openFor_ != gameId_) return;
        showList(msg);
        if (msg.contains(QStringLiteral("chat"))) {  // the room's last lines, as it opens
            chat_->clear();
            for (const QJsonValue& v : msg.value(QStringLiteral("chat")).toArray()) {
                const QJsonObject c = v.toObject();
                appendChat(s(c, "from"), s(c, "text"), c.value(QStringLiteral("ts")).toDouble());
            }
            if (msg.value(QStringLiteral("chat")).toArray().isEmpty())
                chatNote_->setText(tr("Nobody has said anything here lately. Say hi, or look for a match."));
            // development: MK3D_TEST_CHAT="line|line" says these lines once the room is open, MK3D_TEST_CHAT_GAP ms
            // apart (default 1500), as if typed (the end-to-end test's pictures)
            static bool said = false;
            if (const QString lines = qEnvironmentVariable("MK3D_TEST_CHAT"); !said && !lines.isEmpty()) {
                said = true;
                const int gap = qEnvironmentVariableIsSet("MK3D_TEST_CHAT_GAP")
                                    ? qEnvironmentVariableIntValue("MK3D_TEST_CHAT_GAP") : 1500;
                int at = 800;
                for (const QString& line : lines.split(QLatin1Char('|'))) {
                    QTimer::singleShot(at, this, [this, line] {
                        input_->setText(line);
                        sendChat();
                    });
                    at += gap;
                }
            }
        }
    } else if (type == QLatin1String("players_chat")) {
        if (s(msg, "game") != gameId_ || openFor_ != gameId_) return;
        chatNote_->clear();
        appendChat(s(msg, "from"), s(msg, "text"), msg.value(QStringLiteral("ts")).toDouble());
    } else if (type == QLatin1String("error")) {
        const QString re = s(msg, "re");
        if (re == QLatin1String("players_chat"))
            chatNote_->setText(s(msg, "code") == QLatin1String("slow_down") ? tr("Slow down: wait a moment between lines.")
                                                                             : s(msg, "message"));
        else if (re == QLatin1String("players_open")) {
            openFor_.clear();
            showState(s(msg, "message"));
        }
    }
}

void PlayersPage::showList(const QJsonObject& msg) {
    const QJsonArray players = msg.value(QStringLiteral("players")).toArray();
    const QString me = server_->accountName();
    table_->setRowCount(static_cast<int>(players.size()));
    for (int i = 0; i < players.size(); ++i) {
        const QJsonObject p = players.at(i).toObject();
        const QString name = s(p, "name");
        const QString status = s(p, "status");
        auto* nameItem = new QTableWidgetItem(name == me ? tr("%1 (you)").arg(name) : name);
        auto* statusItem = new QTableWidgetItem(statusText(status));
        statusItem->setForeground(statusColor(status));
        statusItem->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        if (name == me) nameItem->setForeground(QColor(0xff, 0x5a, 0x66));
        const QString title = s(p, "title");
        const qreal scale = style::rankScale(title, gameId_);
        const int badgeHeight = qRound(kBadgeHeight * scale);
        if (const QPixmap badge = style::rankBadge(title, badgeHeight, scale > 1, style::rankLonger(title, gameId_)); !badge.isNull()) {
            nameItem->setData(Qt::DecorationRole, badge);
            nameItem->setToolTip(tr("Rank: %1").arg(title));
        }
        table_->setItem(i, kName, nameItem);
        table_->setItem(i, kStatus, statusItem);
        table_->setRowHeight(i, badgeHeight + 8);
    }
    // how many here, and how many in the other games (their own PLAYERS ONLINE: LB / RB)
    const int count = msg.value(QStringLiteral("count")).toInt(static_cast<int>(players.size()));
    QStringList parts = {count == 1 ? tr("1 player online here") : tr("%1 players online here").arg(count)};
    const QJsonObject elsewhere = msg.value(QStringLiteral("elsewhere")).toObject();
    for (auto it = elsewhere.begin(); it != elsewhere.end(); ++it) {
        const int n = it.value().toInt();
        if (n <= 0) continue;
        const Game* g = GameData::instance().game(it.key());
        parts << tr("%1 in %2").arg(n).arg(g ? g->title : it.key());
    }
    info_->setText(parts.join(QStringLiteral("  ·  ")));
}

void PlayersPage::appendChat(const QString& from, const QString& text, double ts) {
    const QString when = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(ts * 1000)).toString(QStringLiteral("hh:mm"));
    chat_->appendPlainText(QStringLiteral("%1  %2: %3").arg(when, from, text));
}
