#include "LobbyPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

#include "AppPaths.h"
#include "Dialogs.h"
#include "GameData.h"
#include "Rows.h"
#include "MatchController.h"
#include "ServerClient.h"
#include "Style.h"

namespace {
QString s(const QJsonObject& o, const char* k) { return o.value(QLatin1String(k)).toString(); }

constexpr int kBadgeHeight = 24;  // a member's rank badge by their name
enum MemberColumn { kPlayer, kFighter, kStatus, kConnection, kRespect };

QTableWidget* makeTable(const QStringList& headers) {
    auto* t = new QTableWidget(0, static_cast<int>(headers.size()));
    t->setHorizontalHeaderLabels(headers);
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    t->verticalHeader()->hide();
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setAlternatingRowColors(true);
    return t;
}

constexpr int kSettleMs = 400;  // from the host's last press on an option to the message: Best of 1 to 5 is one change

qint64 secondsLeft(qint64 endsMs, qint64 now) { return std::max<qint64>(0, (endsMs - now + 999) / 1000); }
}  // namespace

LobbyPage::LobbyPage(ServerClient* server, MatchController* controller, QWidget* parent)
    : Page(parent), server_(server), controller_(controller) {
    // The page's own controls, none of them shown but the two tables and the chat: the rows and pills stand for the
    // rest (Rows.h). Two screens, one showing: the lobbies to join, and the lobby this player is in.
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    right_ = new QStackedWidget;
    root->addWidget(right_);

    // --- the lobbies
    auto* browse = new QWidget;
    auto* bh = new QHBoxLayout(browse);
    bh->setContentsMargins(60, 0, 60, 6);
    bh->setSpacing(24);
    listRows_ = new RowPanel(nullptr, 720);
    auto* bl = new QVBoxLayout;
    bl->addStretch(1);
    bl->addWidget(listRows_);
    bl->addStretch(1);
    bh->addLayout(bl, 5);
    auto* create = new QPushButton(tr("Create a lobby"));
    auto* joinSel = new QPushButton(tr("Join the chosen lobby"));
    joinSel->setToolTip(tr("Join to play. In a King of the Hill lobby whose two places are taken you wait in line, "
                           "watching, for your turn to play the king."));
    auto* watchSel = new QPushButton(tr("Watch the chosen lobby"));
    watchSel->setToolTip(tr("Join as a spectator: each of the lobby's matches plays in your game, as its players play "
                            "it. A match under way is caught up from its start."));
    code_ = new QLineEdit;
    code_->setPlaceholderText(tr("5 letters"));
    code_->setMaxLength(5);
    auto* joinCode = new QPushButton(tr("Join by that code"));
    auto* refreshBtn = new QPushButton(tr("Refresh the list"));
    listRows_->button(create, tr("A room of your own: Kombat and the other modes, or King of the Hill. With a "
                                 "password if you like. Online Practice has its own button on the Online page."))->primary = true;
    listRows_->button(joinSel);
    listRows_->button(watchSel);
    listRows_->text(tr("Lobby code"), code_, tr("A friend's lobby by its 5-letter code: Online Practice and lobbies you "
                                                "do not see on the list."));
    listRows_->button(joinCode, tr("Joins the lobby whose code is typed above."));
    listRows_->button(refreshBtn);
    listInfo_ = ui::label(QString());
    listRows_->note(listInfo_);
    listRows_->setHelp(tr("Rooms for two players and their spectators: pick fighters, chat, ready up, and the match "
                          "starts. Lobby matches count as Kasual."));
    auto* listFrame = new PanelFrame;
    auto* lf = new QVBoxLayout(listFrame);
    lf->setContentsMargins(16, 14, 16, 14);
    lf->addWidget(ui::label(tr("OPEN LOBBIES"), "PanelTitle"));
    list_ = makeTable({tr("Code"), tr("Name"), tr("Host"), tr("Mode"), tr("Region"), tr("Players"), tr("Lock")});
    list_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    list_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    lf->addWidget(list_, 1);
    bh->addWidget(listFrame, 7);
    right_->addWidget(browse);

    // --- the lobby
    auto* room = new QWidget;
    auto* rh = new QHBoxLayout(room);
    rh->setContentsMargins(60, 0, 60, 6);
    rh->setSpacing(24);
    roomRows_ = new RowPanel(nullptr, 760);
    auto* rl = new QVBoxLayout;
    rl->addStretch(1);
    rl->addWidget(roomRows_);
    rl->addStretch(1);
    rh->addLayout(rl, 5);
    lobbyTitle_ = ui::label(QString());
    lobbyTitle_->setTextFormat(Qt::PlainText);  // the lobby's name is whatever its host typed: never markup
    lobbyTitle_->setParent(roomRows_->attic());
    lobbyInfo_ = ui::label(QString());
    roomRows_->note(lobbyInfo_);
    // no START: both players ready starts the match after a 3-2-1 countdown (the server's), shown here
    countdown_ = ui::label(QString());
    roomRows_->note(countdown_)->primary = true;
    nextInfo_ = ui::label(QString());
    roomRows_->note(nextInfo_);
    gameKeys_ = ui::label(QString());
    roomRows_->note(gameKeys_);
    character_ = new QComboBox;
    roomRows_->choice(tr("Fighter"), character_, tr("Your fighter in this lobby's matches."));
    ready_ = new QPushButton(tr("Ready"));
    ready_->setCheckable(true);
    readyRow_ = roomRows_->button(ready_, tr("Both players ready starts the match after a 3-2-1 countdown."));
    readyRow_->primary = true;
    role_ = new QPushButton(tr("Watch"));
    roomRows_->button(role_, tr("Play or watch: a spectator takes a free place, a player steps aside. King of the "
                                "Hill: get in line, or leave it."));
    // the lobby's options, in LOBBY OPTIONS' order in the game
    mode_ = new QComboBox;
    roomRows_->choice(tr("Mode"), mode_);
    koth_ = new QCheckBox(tr("King of the Hill"));
    roomRows_->toggle(koth_);
    deathTraps_ = new QCheckBox(tr("Death traps"));
    roomRows_->toggle(deathTraps_);
    rounds_ = new QComboBox;
    for (int r : {1, 3, 5}) rounds_->addItem(tr("Best of %1").arg(r), r);
    roomRows_->choice(tr("Rounds"), rounds_);
    settle_ = new QTimer(this);
    settle_->setSingleShot(true);
    settle_->setInterval(kSettleMs);
    remove_ = new QPushButton(tr("Remove a player"));
    roomRows_->button(remove_, tr("Take someone out of this lobby. They cannot join it again unless you invite them."));
    leave_ = new QPushButton(tr("Leave the lobby"));
    roomRows_->button(leave_);
    tick_ = new QTimer(this);
    tick_->setInterval(100);

    // the right column: who is in (and the rating), and the chat, the same box as PLAYERS ONLINE's
    auto* rcol = new QVBoxLayout;
    rcol->setSpacing(14);
    auto* side = new PanelFrame;
    auto* sv = new QVBoxLayout(side);
    sv->setContentsMargins(16, 14, 16, 14);
    sv->setSpacing(10);
    members_ = makeTable({tr("Player"), tr("Fighter"), tr("Status"), tr("Connection"), tr("Respect")});
    members_->verticalHeader()->setDefaultSectionSize(kBadgeHeight + 10);  // room for the rank badges
    // the player's badge and name take what the other columns leave
    for (int c = 1; c < members_->columnCount(); ++c)
        members_->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    if (QTableWidgetItem* head = members_->horizontalHeaderItem(kRespect))
        head->setToolTip(tr("Respect Points in this game and mode: what spectators gave each King of the Hill win, "
                            "0 to 10 each"));
    members_->setMaximumHeight(210);
    sv->addWidget(members_);
    // King of the Hill: a spectator of the last match rates its winner, a whole number from 0 to 10 (their Respect
    // Points); on a controller, left and right pick, A gives it
    ratePanel_ = new QWidget;
    auto* rv = new QVBoxLayout(ratePanel_);
    rv->setContentsMargins(0, 2, 0, 2);
    rateLabel_ = ui::label(QString(), "Rank");
    rateLabel_->setTextFormat(Qt::PlainText);
    rateLabel_->setWordWrap(true);
    rv->addWidget(rateLabel_);
    auto* ratePills = new PillRow;
    ratePills->setSpacing(6);
    rv->addWidget(ratePills);
    for (int i = 0; i <= 10; ++i) {
        auto* b = new QPushButton(QString::number(i), roomRows_->attic());
        b->setToolTip(i == 1 ? tr("Give the winner 1 Respect Point") : tr("Give the winner %1 Respect Points").arg(i));
        connect(b, &QPushButton::clicked, this, [this, i] { rate(i); });
        rateButtons_ << b;
        auto* pill = new Pill(b);
        pill->setMinWidth(48);
        pill->setPadding(22);
        ratePills->add(pill);
        ratePills_ << pill;
    }
    ratePanel_->hide();
    sv->addWidget(ratePanel_);
    rcol->addWidget(side);
    auto* chatBox = new ChatPanel(tr("Say something to everyone here..."));
    chat_ = chatBox->log();
    chatInput_ = chatBox->input();
    chatBox->note()->hide();  // what the server refuses is said in the log, as before
    rcol->addWidget(chatBox, 1);
    rh->addLayout(rcol, 6);
    right_->addWidget(room);

    connect(refreshBtn, &QPushButton::clicked, this, &LobbyPage::refresh);
    connect(create, &QPushButton::clicked, this, &LobbyPage::createLobby);
    connect(joinCode, &QPushButton::clicked, this, [this] { join(code_->text().trimmed().toUpper(), false); });
    connect(joinSel, &QPushButton::clicked, this, [this] {
        const int row = list_->currentRow();
        if (row < 0) return;
        join(list_->item(row, 0)->text(), !list_->item(row, 6)->text().isEmpty());
    });
    connect(watchSel, &QPushButton::clicked, this, [this] {
        const int row = list_->currentRow();
        if (row < 0) return;
        join(list_->item(row, 0)->text(), !list_->item(row, 6)->text().isEmpty(), true);
    });
    connect(list_, &QTableWidget::cellActivated, this, [this](int row, int) {  // a double click, Enter, A
        // a lobby whose two places are taken: watch it (King of the Hill: wait in line to play)
        const bool full = list_->item(row, 5)->data(Qt::UserRole).toBool();
        join(list_->item(row, 0)->text(), !list_->item(row, 6)->text().isEmpty(), full);
    });
    connect(leave_, &QPushButton::clicked, this, [this] {
        controller_->stopWatching();
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_leave")}});
    });
    connect(role_, &QPushButton::clicked, this, [this] {
        // to play in a plain lobby the game is needed for it; King of the Hill's line keeps watching until its turn
        if (!koth() && roleAction_ == QLatin1String("player")) controller_->stopWatching();
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_role")}, {QStringLiteral("role"), roleAction_}});
    });
    connect(tick_, &QTimer::timeout, this, &LobbyPage::updateStatus);
    // the player's own presses only: neither signal comes from showOptions
    for (QComboBox* c : {mode_, rounds_}) connect(c, &QComboBox::activated, settle_, qOverload<>(&QTimer::start));
    for (QCheckBox* c : {koth_, deathTraps_}) connect(c, &QCheckBox::clicked, settle_, qOverload<>(&QTimer::start));
    connect(settle_, &QTimer::timeout, this, &LobbyPage::sendOptions);
    connect(remove_, &QPushButton::clicked, this, &LobbyPage::askRemove);
    connect(ready_, &QPushButton::clicked, this, [this](bool on) {
        if (settle_->isActive()) sendOptions();  // first, or the change would clear this Ready
        if (on) {
            QString err;
            if (!controller_->prepareGame(s(lobby_, "game"), &err)) {
                ready_->setChecked(false);
                QMessageBox::warning(this, tr("Ready"), err);
                return;
            }
        }
        QJsonObject ready{{QStringLiteral("type"), QStringLiteral("lobby_ready")}, {QStringLiteral("ready"), on},
                          {QStringLiteral("delay"), cfg::inputDelay()}, {QStringLiteral("relay"), cfg::hideIp()},
                          {QStringLiteral("hide_always"), cfg::hideIpAlways()},
                          {QStringLiteral("link"), server_->linkType()}};
        if (controller_->serverRttMs() >= 0) ready.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
        server_->send(ready);
    });
    connect(character_, &QComboBox::activated, this, [this] {
        const QString id = character_->currentData().toString();  // empty: picked on the game's select screen
        if (id.isEmpty()) cfg::set(QStringLiteral("online/pick_in_game"), true);
        else {
            cfg::set(QStringLiteral("online/pick_in_game"), false);
            cfg::set(QStringLiteral("ui/%1/%2/character").arg(s(lobby_, "game"), s(lobby_, "mode")), id);
        }
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_character")}, {QStringLiteral("character"), id}});
    });
    connect(chatBox, &ChatPanel::submitted, this, &LobbyPage::sendChat);  // Enter in the line, SEND
    connect(server_, &ServerClient::message, this, &LobbyPage::onMessage);
    // what this launcher's game is doing decides whether Ready can be pressed: a game still playing (or showing) the
    // last match's end cannot take the next one yet (King of the Hill: a spectator called up to play)
    connect(controller_, &MatchController::phaseChanged, this, [this] {
        if (!inLobby()) return;
        updateControls();
        updateStatus();
    });
    // signed out or offline: the server took this player out of the lobby (a lobby is the session's), so the page
    // goes back to the list rather than showing a room it is no longer in. A dropped connection gets the place back
    // at the next login within the server's 60 s, so a spectator's game keeps watching meanwhile: from what it has,
    // then from the feed sent again
    rejoinGrace_ = new QTimer(this);
    rejoinGrace_->setSingleShot(true);
    rejoinGrace_->setInterval(70000);
    connect(rejoinGrace_, &QTimer::timeout, this, [this] {
        if (!inLobby()) controller_->stopWatching();
    });
    connect(server_, &ServerClient::stateChanged, this, [this](ServerClient::State st) {
        if (st == ServerClient::State::LoggedIn) {
            refresh();
        } else if (inLobby()) {
            const bool dropped = st == ServerClient::State::Offline && watchingHere_;
            leftLobby(dropped);
            if (dropped) rejoinGrace_->start();
        }
    });
}

// one of the page's two screens: the lobbies (0), the lobby this player is in (1)
void LobbyPage::showView(int index) {
    if (right_->currentIndex() == index) return;
    right_->setCurrentIndex(index);
    emit screenChanged();
    if (isVisible()) QTimer::singleShot(0, this, [this] {
            if (isVisible()) focusFirst();
        });
}

void LobbyPage::setGameKeys(const QString& text) {
    if (gameKeys_->text() == text) return;
    gameKeys_->setText(text);
    roomRows_->sync();
}

QString LobbyPage::screenTitle() const { return inLobby() ? lobbyTitle_->text() : QString(); }

void LobbyPage::focusFirst() {
    if (right_->currentIndex() == 0) {
        listRows_->focusFirst();
        return;
    }
    roomRows_->sync();
    if (!ratePanel_->isHidden()) ratePills_[4]->setFocus(Qt::OtherFocusReason);
    else if (readyRow_->isEnabled() && !readyRow_->isHidden()) readyRow_->setFocus(Qt::OtherFocusReason);
    else roomRows_->focusFirst();
}

void LobbyPage::pressReady() {
    if (inLobby() && !ready_->isHidden() && ready_->isEnabled()) ready_->click();
}

void LobbyPage::focusReady() {
    if (!inLobby()) return;
    if (!ratePanel_->isHidden()) {  // the rating has a time; Ready waits
        ratePills_[4]->setFocus(Qt::OtherFocusReason);
        return;
    }
    if (readyRow_->isVisible() && readyRow_->isEnabled()) readyRow_->setFocus(Qt::OtherFocusReason);
}

bool LobbyPage::lobbyOnly() const {
    if (!inLobby()) return false;
    const Game* g = GameData::instance().game(s(lobby_, "game"));
    const GameMode* m = g ? g->mode(s(lobby_, "mode")) : nullptr;
    return m && m->lobbyOnly;
}

void LobbyPage::setGame(const QString& gameId) {
    Page::setGame(gameId);
    refresh();
}

void LobbyPage::showEvent(QShowEvent* event) {
    Page::showEvent(event);
    refresh();
}

void LobbyPage::refresh() {
    if (!server_->isLoggedIn()) {
        listInfo_->setText(tr("Sign in to see lobbies."));
        list_->setRowCount(0);
        return;
    }
    server_->send({{QStringLiteral("type"), QStringLiteral("lobby_list")}, {QStringLiteral("game"), gameId_}});
}

QString LobbyPage::savedCharacter(const QString& game, const QString& mode) const {
    const Game* g = GameData::instance().game(game);
    const GameMode* m = g ? g->mode(mode) : nullptr;
    // the game's own select screen; Chess Kombat always: each player builds their own team there (the game built both
    // teams around the leader the lobby sent until 1.0.8, the queue's players their own)
    if ((m && m->picksInGame()) || cfg::pickInGame()) return QString();
    QString id = cfg::get(QStringLiteral("ui/%1/%2/character").arg(game, mode)).toString();
    if (id.isEmpty() && g) {
        const auto roster = g->roster(mode);
        if (!roster.isEmpty()) id = roster.first().id;
    }
    return id;
}

void LobbyPage::createLobby() {
    const Game* g = GameData::instance().game(gameId_);
    if (!g || !server_->isLoggedIn()) {
        QMessageBox::information(this, tr("Lobby"), tr("Sign in first."));
        return;
    }
    CreateLobbyDialog dlg(*g, tr("%1's lobby").arg(server_->accountName()), server_->serverHas(QStringLiteral("koth")),
                          this);
    if (!createKind_.isEmpty()) dlg.preset(*g, createKind_);
    createKind_.clear();
    if (dlg.exec() != QDialog::Accepted) return;
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_create")},
                    {QStringLiteral("name"), dlg.name()},
                    {QStringLiteral("game"), gameId_},
                    {QStringLiteral("mode"), dlg.mode()},
                    {QStringLiteral("password"), dlg.password()},
                    {QStringLiteral("rounds"), dlg.rounds()},
                    {QStringLiteral("region"), cfg::region()},
                    {QStringLiteral("character"), savedCharacter(gameId_, dlg.mode())},
                    {QStringLiteral("death_traps"), dlg.deathTraps()},  // the window's box (0.1.7 never sent it)
                    {QStringLiteral("link"), server_->linkType()}};
    if (dlg.kingOfTheHill()) msg.insert(QStringLiteral("koth"), true);
    if (controller_->serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
    server_->send(msg);
}

void LobbyPage::showOptions() {
    const Game* g = GameData::instance().game(s(lobby_, "game"));
    const GameMode* m = g ? g->mode(s(lobby_, "mode")) : nullptr;
    const bool practice = m && m->lobbyOnly;  // Online Practice: nothing to set
    const bool host = s(lobby_, "host") == server_->accountName();
    const bool may = host && s(lobby_, "state") != QLatin1String("in_match");
    const bool all = may && server_->serverHas(QStringLiteral("lobby_options"));  // an older server: death traps alone
    if (!may) settle_->stop();  // a match began, or another host: what was being turned is dropped
    if (!settle_->isActive()) {  // else the host is still turning them
        mode_->clear();
        if (g)
            for (const auto& gm : g->onlineModes())
                if (!gm.lobbyOnly) mode_->addItem(gm.name, gm.id);
        mode_->setCurrentIndex(mode_->findData(s(lobby_, "mode")));
        rounds_->setCurrentIndex(rounds_->findData(lobby_.value(QStringLiteral("rounds")).toInt(3)));
        koth_->setChecked(koth());
        deathTraps_->setChecked(lobby_.value(QStringLiteral("death_traps")).toBool(true));
    }
    mode_->setVisible(!practice && !duel() && mode_->count() > 1);  // Deadly Alliance has Kombat alone
    koth_->setVisible(!practice && !duel());
    rounds_->setVisible(!practice);
    deathTraps_->setVisible(m && m->deathTraps);
    mode_->setEnabled(all);
    rounds_->setEnabled(all);
    koth_->setEnabled(all && server_->serverHas(QStringLiteral("koth")));
    deathTraps_->setEnabled(may);
    const QString tip = host ? tr("For this lobby's next matches. Everyone presses Ready again after a change.")
                             : tr("The host chooses this for the lobby's matches.");
    for (QWidget* w : QList<QWidget*>{mode_, rounds_, koth_, deathTraps_}) w->setToolTip(tip);
}

QStringList LobbyPage::others() const {
    QStringList names;
    for (const auto& mv : lobby_.value(QStringLiteral("members")).toArray())
        if (const QString name = s(mv.toObject(), "name"); name != server_->accountName()) names << name;
    return names;
}

void LobbyPage::showRemove() {
    remove_->setVisible(s(lobby_, "host") == server_->accountName() && server_->serverHas(QStringLiteral("lobby_kick")));
    remove_->setEnabled(!others().isEmpty());
}

void LobbyPage::askRemove() {
    const QStringList names = others();
    if (names.isEmpty()) return;
    const QString lobby = s(lobby_, "id");
    overlay::askChoice(window(), tr("Remove which player?"), names, 0, [this, names, lobby](int i) {
        if (s(lobby_, "id") == lobby) confirmRemove(names.value(i));
    });
}

void LobbyPage::confirmRemove(const QString& name) {
    const QString lobby = s(lobby_, "id");
    // on No first: a press too many removes nobody
    overlay::askChoice(window(), tr("Remove %1?").arg(name), {tr("No"), tr("Yes")}, 0, [this, name, lobby](int i) {
        // the lobby went on meanwhile: another one, another host, or they left by themselves
        if (i != 1 || s(lobby_, "id") != lobby || remove_->isHidden() || !others().contains(name)) return;
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_kick")}, {QStringLiteral("name"), name}});
    });
}

void LobbyPage::sendOptions() {
    settle_->stop();
    if (!inLobby()) return;
    // what differs from the lobby as it is now, in one message: the server does all of it or none
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_settings")}};
    if (const int rounds = rounds_->currentData().toInt(); rounds_->isEnabled() && !rounds_->isHidden() && rounds != lobby_.value(QStringLiteral("rounds")).toInt())
        msg.insert(QStringLiteral("rounds"), rounds);
    if (const QString mode = mode_->currentData().toString(); mode_->isEnabled() && !mode_->isHidden() && mode != s(lobby_, "mode"))
        msg.insert(QStringLiteral("mode"), mode);
    if (koth_->isEnabled() && !koth_->isHidden() && koth_->isChecked() != koth())
        msg.insert(QStringLiteral("koth"), koth_->isChecked());
    if (deathTraps_->isEnabled() && !deathTraps_->isHidden() &&
        deathTraps_->isChecked() != lobby_.value(QStringLiteral("death_traps")).toBool(true))
        msg.insert(QStringLiteral("death_traps"), deathTraps_->isChecked());
    if (msg.size() > 1) server_->send(msg);
}

void LobbyPage::openCreate(const QString& kind) {
    if (inLobby()) return;  // already in one: its page says so
    createKind_ = kind;
    applog::write(QStringLiteral("lobby: the Create lobby window for %1").arg(kind));
    createLobby();
    createKind_.clear();
}

QJsonObject LobbyPage::me() const {
    for (const auto& mv : lobby_.value(QStringLiteral("members")).toArray()) {
        const QJsonObject mem = mv.toObject();
        if (s(mem, "name") == server_->accountName()) return mem;
    }
    return {};
}

bool LobbyPage::spectating() const { return me().value(QStringLiteral("spectator")).toBool(); }

bool LobbyPage::duel() const { return lobby_.value(QStringLiteral("duel")).toBool(); }

bool LobbyPage::koth() const { return lobby_.value(QStringLiteral("koth")).toBool(); }

void LobbyPage::join(const QString& code, bool locked, bool spectate, const QString& password) {
    if (code.size() != 5) {
        listInfo_->setText(tr("Lobby codes have 5 characters."));
        return;
    }
    if (locked) {  // its password first, on the on-screen keyboard; then this again with it
        overlay::TextOptions secret;
        secret.secret = true;
        overlay::askText(window(), tr("Password of lobby %1").arg(code), QString(), secret,
                         [this, code, spectate](const QString& typed) { join(code, false, spectate, typed); });
        return;
    }
    QString game = gameId_, mode = QStringLiteral("kombat");
    for (int r = 0; r < list_->rowCount(); ++r)
        if (list_->item(r, 0)->text() == code) mode = list_->item(r, 3)->data(Qt::UserRole).toString();
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_join")}, {QStringLiteral("lobby"), code},
                    {QStringLiteral("password"), password}, {QStringLiteral("character"), savedCharacter(game, mode)},
                    {QStringLiteral("spectate"), spectate}, {QStringLiteral("link"), server_->linkType()}};
    if (controller_->serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
    server_->send(msg);
}

void LobbyPage::sendChat() {
    const QString text = chatInput_->text().trimmed();
    if (text.isEmpty() || lobby_.isEmpty()) return;
    server_->send({{QStringLiteral("type"), QStringLiteral("lobby_chat")}, {QStringLiteral("text"), text}});
    chatInput_->clear();
}

void LobbyPage::appendChat(const QString& from, const QString& text, double ts) {
    const QString when = QDateTime::fromMSecsSinceEpoch(static_cast<qint64>(ts * 1000)).toString(QStringLiteral("hh:mm"));
    // a line from the lobby itself (King of the Hill: who is king, who is next) has no name. Respect Points stay out of
    // the chat (2.0.12): the rating row and the Respect column show them
    chat_->appendPlainText(from.isEmpty() ? QStringLiteral("%1  -- %2").arg(when, text)
                                          : QStringLiteral("%1  %2: %3").arg(when, from, text));
}

void LobbyPage::rate(int score) {
    const QJsonObject r = lobby_.value(QStringLiteral("rating")).toObject();
    if (r.isEmpty() || !server_->isLoggedIn()) return;
    ratedMatch_ = s(r, "match");
    server_->send({{QStringLiteral("type"), QStringLiteral("lobby_rate")}, {QStringLiteral("match"), ratedMatch_},
                   {QStringLiteral("score"), score}});
    ratePanel_->hide();
    if (readyRow_->isVisible() && readyRow_->isEnabled()) readyRow_->setFocus(Qt::OtherFocusReason);  // a controller goes on
}

void LobbyPage::onMessage(const QJsonObject& msg) {
    const QString type = s(msg, "type");
    if (type == QLatin1String("lobbies")) {
        const QJsonArray items = msg.value(QStringLiteral("lobbies")).toArray();
        list_->setRowCount(static_cast<int>(items.size()));
        const Game* g = GameData::instance().game(gameId_);
        for (int i = 0; i < items.size(); ++i) {
            const QJsonObject lb = items.at(i).toObject();
            const GameMode* m = g ? g->mode(s(lb, "mode")) : nullptr;
            const bool hill = lb.value(QStringLiteral("koth")).toBool();
            const int players = lb.value(QStringLiteral("players")).toInt();
            const int inLine = lb.value(QStringLiteral("in_line")).toInt();
            const int watching = lb.value(QStringLiteral("spectators")).toInt() - inLine;  // the rest watch only
            QString who = QStringLiteral("%1/2").arg(players);
            if (inLine > 0) who += tr(", %1 in line").arg(inLine);
            if (watching > 0) who += tr(", %1 watching").arg(watching);
            const QString modeName = m ? m->name : s(lb, "mode");
            const QStringList cells = {s(lb, "id"), s(lb, "name"), s(lb, "host"),
                                       hill ? tr("%1, King of the Hill").arg(modeName) : modeName,
                                       GameData::regionName(s(lb, "region")), who,
                                       lb.value(QStringLiteral("locked")).toBool() ? tr("locked") : QString()};
            for (int c = 0; c < cells.size(); ++c) {
                auto* item = new QTableWidgetItem(cells[c]);
                if (c == 3) item->setData(Qt::UserRole, s(lb, "mode"));
                // full: a double click watches it, but King of the Hill has a line to wait in
                if (c == 5)
                    item->setData(Qt::UserRole,
                                  !hill && (players >= 2 || s(lb, "state") == QLatin1String("in_match")));
                list_->setItem(i, c, item);
            }
        }
        listInfo_->setText(items.isEmpty() ? tr("No open lobbies for this game.") : tr("%1 lobbies").arg(items.size()));
    } else if (type == QLatin1String("lobby")) {
        showLobby(msg.value(QStringLiteral("lobby")).toObject());
    } else if (type == QLatin1String("lobby_left")) {
        // the player left, or the host removed them (its words: MainWindow, MenuBridge); a dropped connection keeps
        // the place, and the game: the lobby's game is not needed any more
        leftLobby();
        controller_->closeGameWhenIdle();
        refresh();
    } else if (type == QLatin1String("lobby_chat")) {
        if (s(msg, "lobby") == s(lobby_, "id"))
            appendChat(s(msg, "from"), s(msg, "text"), msg.value(QStringLiteral("ts")).toDouble());
    } else if (type == QLatin1String("error") && s(msg, "re").startsWith(QLatin1String("lobby_"))) {
        // a rating's reply (lobby_rated) and its refusals put nothing in the chat: Respect Points stay out of it
        const QString text = s(msg, "message");
        if (lobby_.isEmpty())
            listInfo_->setText(text);
        else if (s(msg, "re") != QLatin1String("lobby_rate"))
            chat_->appendPlainText(tr("-- %1").arg(text));
        if (s(msg, "re") == QLatin1String("lobby_ready")) ready_->setChecked(false);
        if (s(msg, "re") == QLatin1String("lobby_settings") && inLobby()) showOptions();  // refused: as the lobby is
    }
}

void LobbyPage::showLobby(const QJsonObject& lobby) {
    const bool newLobby = s(lobby, "id") != s(lobby_, "id");
    const bool newMode = s(lobby, "mode") != s(lobby_, "mode");  // the host changed it (1.10.5): another roster
    if (newLobby) settle_->stop();
    lobby_ = lobby;
    showView(1);
    const Game* g = GameData::instance().game(s(lobby, "game"));
    const GameMode* m = g ? g->mode(s(lobby, "mode")) : nullptr;
    const bool hill = koth();
    lobbyTitle_->setText(QStringLiteral("%1   [%2]").arg(s(lobby, "name"), s(lobby, "id")));
    QJsonArray members = lobby.value(QStringLiteral("members")).toArray();
    int playersIn = 0, watching = 0, inLine = 0;
    for (const auto& mv : members) {
        const QJsonObject mem = mv.toObject();
        if (!mem.value(QStringLiteral("spectator")).toBool()) playersIn++;
        else if (mem.value(QStringLiteral("line")).toInt() > 0) inLine++;
        else watching++;
    }
    QString extras;
    if (hill) extras += tr("  |  King of the Hill");
    if (duel()) extras += lobby.value(QStringLiteral("private")).toBool() ? tr("  |  one on one, private") : tr("  |  one on one");
    if (m && m->deathTraps && !lobby.value(QStringLiteral("death_traps")).toBool(true)) extras += tr("  |  no death traps");
    if (inLine) extras += tr("  |  %1 in line").arg(inLine);
    if (watching) extras += tr("  |  %1 watching").arg(watching);
    lobbyInfo_->setText(tr("%1  |  %2  |  best of %3  |  %4%5  |  %6%7")
                            .arg(g ? g->shortName : s(lobby, "game"), m ? m->name : s(lobby, "mode"))
                            .arg(lobby.value(QStringLiteral("rounds")).toInt())
                            .arg(GameData::regionName(s(lobby, "region")),
                                 lobby.value(QStringLiteral("locked")).toBool() ? tr(", password") : QString(),
                                 s(lobby, "state").replace(QLatin1Char('_'), QLatin1Char(' ')), extras));
    // King of the Hill: the two players (the king first), then the line in its order, then who watches only
    const QString king = s(lobby, "king");
    if (hill) {
        QList<QJsonObject> sorted;
        for (const auto& mv : members) sorted << mv.toObject();
        const auto rank = [&king](const QJsonObject& mem) {
            if (!mem.value(QStringLiteral("spectator")).toBool()) return s(mem, "name") == king ? 0 : 1;
            const int line = mem.value(QStringLiteral("line")).toInt();
            return line > 0 ? 1 + line : 100;
        };
        std::stable_sort(sorted.begin(), sorted.end(),
                         [&rank](const QJsonObject& a, const QJsonObject& b) { return rank(a) < rank(b); });
        members = {};
        for (const QJsonObject& mem : sorted) members.append(mem);
    }
    members_->setRowCount(static_cast<int>(members.size()));
    members_->setColumnHidden(kRespect, !hill);
    members_->setMaximumHeight(hill ? 260 : 170);
    for (int i = 0; i < members.size(); ++i) {
        const QJsonObject mem = members.at(i).toObject();
        const bool ready = mem.value(QStringLiteral("ready")).toBool();
        const bool spectator = mem.value(QStringLiteral("spectator")).toBool();
        const int line = mem.value(QStringLiteral("line")).toInt();
        // the member's connection (its own column): the link's icon, and their ping to the server
        const QString link = s(mem, "link");
        const int ping = mem.value(QStringLiteral("ping")).toInt(-1);
        const QString name = s(mem, "name") + (mem.value(QStringLiteral("host")).toBool() ? tr("  (host)") : QString());
        const QString fighter = s(mem, "character");
        QString status = spectator ? tr("WATCHING") : ready ? tr("READY") : tr("-");
        if (hill && !spectator && s(mem, "name") == king) status = ready ? tr("KING, READY") : tr("KING");
        else if (hill && line == 1) status = tr("NEXT");
        else if (hill && line > 1) status = tr("IN LINE, %1").arg(line);
        const bool showFighter = !spectator || line > 0;  // King of the Hill's line picks for its turn
        const QStringList cells = {name,
                                   !showFighter ? QString()
                                   : fighter.isEmpty() || fighter == QLatin1String("-")
                                       ? tr("picks in the game")
                                       : (g ? g->characterName(fighter) : fighter),
                                   status,
                                   ping >= 0 ? tr("%1 ms").arg(ping) : QString(),
                                   QString::number(mem.value(QStringLiteral("respect")).toInt())};
        for (int c = 0; c < cells.size(); ++c) members_->setItem(i, c, new QTableWidgetItem(cells[c]));
        members_->item(i, kRespect)->setTextAlignment(Qt::AlignCenter);
        // their rank in the lobby's game and mode (the server's title; someone new to ranked holds the starting one):
        // its badge before the name
        const QString title = s(mem, "title");
        const qreal scale = style::rankScale(title, s(lobby, "game"));
        const int badgeHeight = qRound(kBadgeHeight * scale);
        if (const QPixmap badge = style::rankBadge(title, badgeHeight, scale > 1, style::rankLonger(title, s(lobby, "game"))); !badge.isNull()) {
            members_->item(i, kPlayer)->setData(Qt::DecorationRole, badge);
            members_->item(i, kPlayer)->setToolTip(tr("Rank: %1").arg(title));
        }
        // a larger badge (Eldest God's, the MK ranks') gets a row as tall as it needs
        members_->setRowHeight(i, badgeHeight + 8);
        if (const QPixmap icon = style::linkIcon(link, 16); !icon.isNull()) {
            members_->item(i, kConnection)->setIcon(QIcon(icon));
            members_->item(i, kConnection)->setToolTip(style::linkName(link));
        }
    }
    if (g && (newLobby || newMode || character_->count() == 0)) {
        const QSignalBlocker block(character_);
        character_->clear();
        // the game's own select screen, with the player's own controller (cfg::pickInGame); Online Practice, Chess
        // Kombat's teams and Puzzle Kombat's fighters always
        if (m && m->picksInGame()) {
            character_->addItem(m->inGameTeam ? tr("Your team: built in the game") : tr("Pick in the game"), QString());
        } else {
            character_->addItem(tr("Pick in the game"), QString());
            if (!(m && m->lobbyOnly))
                for (const auto& c : g->roster(s(lobby, "mode"))) character_->addItem(c.name, c.id);
        }
    }
    QString myChar = s(me(), "character");
    if (myChar == QLatin1String("-")) myChar.clear();
    const int ci = character_->findData(myChar);
    if (ci >= 0) {
        const QSignalBlocker block(character_);
        character_->setCurrentIndex(ci);
    }
    const bool meWatching = spectating();
    watchingHere_ = meWatching;
    // a player now: nothing more to watch. King of the Hill calls a spectator up while their game may still show the
    // match just played: it plays its end, and Ready waits for it (updateControls)
    if (!meWatching && !hill) controller_->stopWatching();
    else if (meWatching) rejoinGrace_->stop();  // back in after a dropped connection
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool inMatch = s(lobby, "state") == QLatin1String("in_match");
    const double startsIn = lobby.value(QStringLiteral("starts_in")).toDouble(-1);
    startsAtMs_ = !inMatch && startsIn >= 0 ? now + qint64(startsIn * 1000.0) : 0;
    const QJsonObject r = lobby.value(QStringLiteral("rating")).toObject();
    rateEndsMs_ = r.isEmpty() ? 0 : now + qint64(r.value(QStringLiteral("seconds")).toDouble() * 1000.0);
    const QJsonObject wait = lobby.value(QStringLiteral("rating_wait")).toObject();
    waitEndsMs_ = wait.isEmpty() ? 0 : now + qint64(wait.value(QStringLiteral("seconds")).toDouble() * 1000.0);
    const double readyBy = lobby.value(QStringLiteral("ready_by")).toDouble(-1);
    readyByMs_ = hill && readyBy >= 0 ? now + qint64(readyBy * 1000.0) : 0;
    updateControls();
    updateStatus();
    showOptions();
    showRemove();
    if (newLobby) {
        chat_->clear();
        ratedMatch_.clear();
        for (const auto& cv : lobby.value(QStringLiteral("chat")).toArray()) {
            const QJsonObject c = cv.toObject();
            appendChat(s(c, "from"), s(c, "text"), c.value(QStringLiteral("ts")).toDouble());
        }
        const int myLine = me().value(QStringLiteral("line")).toInt();
        chat_->appendPlainText(
            hill && myLine > 0
                ? tr("-- Joined King of the Hill lobby %1: you are number %2 in line, and watch until your turn.")
                      .arg(s(lobby, "id")).arg(myLine)
            : meWatching ? tr("-- Watching lobby %1: each of its matches plays in your game.").arg(s(lobby, "id"))
            : m && m->lobbyOnly
                ? tr("-- Online Practice, lobby %1: share the code with one friend (two players, nobody watching). No "
                     "timer, health refills, nobody is knocked out. START pauses both games: its menu has your moves "
                     "list and player select. Press BACK in the game (Backspace on a keyboard) to go back to "
                     "character select.").arg(s(lobby, "id"))
            : hill ? tr("-- Joined King of the Hill lobby %1: the winner stays on, the loser goes to the back of the "
                        "line. Share the code.").arg(s(lobby, "id"))
            : duel() ? tr("-- Private match %1: one on one, and the score goes on from match to match. Invite a player "
                          "in the game, or share the code.").arg(s(lobby, "id"))
                   : tr("-- Joined lobby %1. Share the code with your opponent.").arg(s(lobby, "id")));
    }
}

void LobbyPage::updateControls() {
    const Game* g = GameData::instance().game(s(lobby_, "game"));
    const GameMode* m = g ? g->mode(s(lobby_, "mode")) : nullptr;
    const bool hill = koth();
    const QJsonObject mine = me();
    const bool meWatching = mine.value(QStringLiteral("spectator")).toBool();
    const int myLine = mine.value(QStringLiteral("line")).toInt();
    const bool inMatch = s(lobby_, "state") == QLatin1String("in_match");
    int playersIn = 0;
    for (const auto& mv : lobby_.value(QStringLiteral("members")).toArray())
        if (!mv.toObject().value(QStringLiteral("spectator")).toBool()) playersIn++;
    const bool meReady = mine.value(QStringLiteral("ready")).toBool();
    ready_->setChecked(meReady);
    // the game still plays (or shows) the last match: it takes the next one once back at its hold point. Un-readying
    // stays open (Online Practice's way out between its matches)
    ready_->setEnabled(!inMatch && (meReady || !controller_->inMatch()));
    ready_->setVisible(!meWatching);
    // King of the Hill's line picks a fighter for its turn meanwhile; Online Practice picks in the game
    const bool picks = !meWatching || (hill && myLine > 0);
    character_->setEnabled(!(m && (m->picksInGame() || m->lobbyOnly)) && (meWatching || !inMatch));
    character_->setVisible(picks);
    role_->setVisible(!(m && m->lobbyOnly) && !duel());  // Online Practice, a private match: their two players alone
    if (hill) {
        if (!meWatching) {
            roleAction_ = QStringLiteral("spectator");
            role_->setText(tr("Watch"));
            role_->setToolTip(tr("Step out of the fight and out of the line, and watch this lobby's matches"));
            role_->setEnabled(!inMatch);
        } else if (myLine > 0) {
            roleAction_ = QStringLiteral("spectator");
            role_->setText(tr("Leave line"));
            role_->setToolTip(tr("Watch only: you will not be called up to play"));
            role_->setEnabled(true);
        } else {
            roleAction_ = QStringLiteral("player");
            role_->setText(tr("Get in line"));
            role_->setToolTip(tr("Wait in line for your turn to play the king (at once when a place is free and "
                                 "nobody waits)"));
            role_->setEnabled(true);
        }
    } else {
        // a spectator takes a free place to play between matches; a player steps aside to watch
        roleAction_ = meWatching ? QStringLiteral("player") : QStringLiteral("spectator");
        role_->setText(meWatching ? tr("Play") : tr("Watch"));
        role_->setToolTip(meWatching ? tr("Take a free place to play in this lobby's next match")
                                     : tr("Step aside and watch this lobby's matches in your game"));
        role_->setEnabled(meWatching ? playersIn < 2 && !inMatch : !inMatch);
    }
}

void LobbyPage::updateRating(qint64 now) {
    // the last match's spectators rate its winner, once each, while the rating is open
    const QJsonObject r = lobby_.value(QStringLiteral("rating")).toObject();
    const QString mine = server_->accountName();
    const bool may = !r.isEmpty() && rateEndsMs_ > now && s(r, "match") != ratedMatch_ &&
                     r.value(QStringLiteral("raters")).toArray().contains(mine) &&
                     !r.value(QStringLiteral("rated")).toArray().contains(mine);
    if (may)
        rateLabel_->setText(tr("Rate %1's win, 0 to 10 (%2 s)").arg(s(r, "winner")).arg(secondsLeft(rateEndsMs_, now)));
    if (ratePanel_->isHidden() == may) {
        const bool hadFocus = ratePanel_->isAncestorOf(focusWidget());
        ratePanel_->setVisible(may);
        if (!may && hadFocus) focusReady();
    }
}

QString LobbyPage::kothText(qint64 now) const {
    const QString mine = server_->accountName();
    const QString king = s(lobby_, "king");
    const QJsonObject r = lobby_.value(QStringLiteral("rating")).toObject();
    const QJsonObject self = me();
    const bool meWatching = self.value(QStringLiteral("spectator")).toBool();
    const int myLine = self.value(QStringLiteral("line")).toInt();
    const bool inMatch = s(lobby_, "state") == QLatin1String("in_match");
    QString opponent;
    for (const auto& mv : lobby_.value(QStringLiteral("members")).toArray()) {
        const QJsonObject mem = mv.toObject();
        if (!mem.value(QStringLiteral("spectator")).toBool() && s(mem, "name") != mine) opponent = s(mem, "name");
    }
    QStringList parts;
    // the rating row says it to one who rates
    const QJsonObject wait = lobby_.value(QStringLiteral("rating_wait")).toObject();
    if (!r.isEmpty() && !inMatch && ratePanel_->isHidden())
        parts << tr("Spectators are rating %1's win: the next match starts once they have (%2 s at most).")
                     .arg(s(r, "winner")).arg(secondsLeft(rateEndsMs_, now));
    else if (!wait.isEmpty() && !inMatch && waitEndsMs_ > now) {
        // the rating's window opens once everyone's game is back in the lobby: who it waits for, and for how long
        QStringList names;
        for (const auto& v : wait.value(QStringLiteral("waiting")).toArray()) names << v.toString();
        if (names.size() > 3) names = QStringList{names.at(0), names.at(1), tr("%1 more").arg(names.size() - 2)};
        const QString who = names.size() < 2 ? names.value(0)
                                             : names.mid(0, names.size() - 1).join(QStringLiteral(", ")) + tr(" and ") + names.last();
        parts << tr("Waiting for %1 to be back in the lobby, then %2's win is rated (%3 s at most).")
                     .arg(who, s(wait, "winner")).arg(secondsLeft(waitEndsMs_, now));
    }
    if (!meWatching) {
        if (!inMatch) {  // a match under way: its countdown label says so
            const int streak = lobby_.value(QStringLiteral("streak")).toInt();
            const QString wins = streak == 1 ? tr("1 win") : tr("%1 wins in a row").arg(streak);
            if (mine == king)
                parts << (opponent.isEmpty() ? tr("You are the king (%1): waiting for a challenger.").arg(wins)
                                             : tr("You are the king (%1): press Ready to face %2.").arg(wins, opponent));
            else if (!king.isEmpty())
                parts << tr("You are up against the king, %1: press Ready.").arg(king);
            else
                parts << (opponent.isEmpty() ? tr("Waiting for an opponent.")
                                             : tr("Press Ready to play %1: the winner is the king.").arg(opponent));
            if (controller_->inMatch())  // the deadline means little before Ready can be pressed
                parts << tr("Your game is still showing the last match: Ready comes on once it is done.");
            else if (readyByMs_ && !self.value(QStringLiteral("ready")).toBool())
                parts << tr("%1 s left to ready, or the next in line plays instead.")
                             .arg(secondsLeft(readyByMs_, now));
        }
    } else if (myLine == 1) {
        parts << (inMatch ? tr("You are next: you play the winner of this match.") : tr("You are next in line."));
    } else if (myLine > 1) {
        parts << tr("You are number %1 in line.").arg(myLine);
    } else {
        parts << tr("You are watching: Get in line to play the king.");
    }
    return parts.join(QLatin1Char(' '));
}

void LobbyPage::updateStatus() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const bool hill = koth();
    updateRating(now);
    const bool counting = startsAtMs_ || (hill && (rateEndsMs_ > now || waitEndsMs_ > now || readyByMs_ > now));
    if (counting && !tick_->isActive()) tick_->start();
    else if (!counting) tick_->stop();
    if (s(lobby_, "state") == QLatin1String("in_match")) {
        countdown_->setText(tr("MATCH IN PROGRESS"));
        countdown_->show();
        // King of the Hill: where a spectator stands in line meanwhile
        nextInfo_->setText(hill     ? kothText(now)
                           : duel() ? tr("REMATCH, CHARACTER SELECT and MAIN MENU are in the game after each match.")
                                    : QString());
        nextInfo_->setVisible(!nextInfo_->text().isEmpty());
        return;
    }
    if (startsAtMs_) {
        const qint64 left = startsAtMs_ - now;
        countdown_->setText(left > 0 ? tr("STARTING IN %1").arg((left + 999) / 1000) : tr("STARTING..."));
        countdown_->show();
        nextInfo_->hide();
        return;
    }
    countdown_->hide();
    nextInfo_->setText(hill            ? kothText(now)
                       : spectating() ? tr("The next match plays in your game once both players are ready.")
                       : lobbyOnly()  ? tr("Practice starts by itself once both players are ready, and again each "
                                           "time someone presses BACK in the game for character select.")
                                      : tr("The match starts by itself once both players are ready."));
    nextInfo_->show();
}

void LobbyPage::leftLobby(bool keepWatching) {
    if (!keepWatching) controller_->stopWatching();
    watchingHere_ = false;
    tick_->stop();
    settle_->stop();
    startsAtMs_ = rateEndsMs_ = readyByMs_ = waitEndsMs_ = 0;
    ratedMatch_.clear();
    ratePanel_->hide();
    lobby_ = {};
    showView(0);
    character_->clear();
    chat_->clear();
}
