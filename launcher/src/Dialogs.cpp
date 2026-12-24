#include "Dialogs.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>

#include "AppPaths.h"
#include "MatchController.h"
#include "Rows.h"
#include "ServerClient.h"
#include "Style.h"
#include "Theme.h"
#include "Widgets.h"
#include "WinUtil.h"

// Each window keeps the controls and the logic it always had; none of the controls is shown. The rows, pills and
// status panels of the new layout stand for them (Rows.h), and the window itself is dressed as a gold-edged panel
// over the dimmed launcher (Scene.h).

namespace {
// a window whose only content is a panel of rows, or a status panel
QVBoxLayout* bare(QDialog* dialog) {
    dialog->setProperty("ownHeading", true);  // Scene.h: no title drawn above its contents
    auto* v = new QVBoxLayout(dialog);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(theme::px(10));
    return v;
}
}  // namespace

// --- LoginDialog ----------------------------------------------------------------------------------

LoginDialog::LoginDialog(ServerClient* server, const QString& lastName, QWidget* parent)
    : QDialog(parent), server_(server) {
    setWindowTitle(tr("Project 3DO account"));
    setModal(true);
    setMinimumWidth(theme::px(1100));
    auto* v = bare(this);
    title_ = ui::label(QString());
    title_->setParent(this);
    title_->hide();
    v->addWidget(new GoldTitle([this] { return title_->text(); }, 60));
    auto* rows = new RowPanel(nullptr, 1100);
    rows->setFramed(false);
    v->addWidget(rows);
    intro_ = new QLabel;
    intro_->hide();
    rows->note(intro_);
    name_ = new QLineEdit(lastName);
    name_->setMaxLength(16);
    password_ = new QLineEdit;
    password_->setEchoMode(QLineEdit::Password);
    password_->setMaxLength(128);
    confirm_ = new QLineEdit;
    confirm_->setEchoMode(QLineEdit::Password);
    confirm_->setMaxLength(128);
    confirmLabel_ = new QLabel(tr("Repeat password"), rows->attic());
    Row* nameRow = rows->text(tr("Name"), name_, tr("3 to 16 letters, digits, '_' or '-'."));
    Row* passwordRow = rows->text(tr("Password"), password_, tr("At least 6 characters."));
    rows->text(tr("Repeat password"), confirm_, tr("The same password once more."));
    remember_ = new QCheckBox(tr("Remember me on this PC"));
    remember_->setChecked(true);
    rows->toggle(remember_, QString(), tr("On: the launcher signs you in by itself when it opens."));
    error_ = ui::label(QString(), "Warning");
    rows->note(error_);
    submit_ = new QPushButton;
    rows->button(submit_)->primary = true;
    switch_ = new QPushButton;
    rows->button(switch_);
    auto* cancel = new QPushButton(tr("Not now"));
    rows->button(cancel);
    rows->setHelp(tr("Names are 3-16 letters, digits, '_' or '-'. Passwords have at least 6 characters."));

    connect(switch_, &QPushButton::clicked, this, [this] { setRegistering(!registering_); });
    connect(submit_, &QPushButton::clicked, this, &LoginDialog::submit);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(server_, &ServerClient::message, this, &LoginDialog::onMessage);
    setRegistering(false);
    (lastName.isEmpty() ? nameRow : passwordRow)->setFocus();
    firstRow_ = nameRow;
}

bool LoginDialog::remember() const { return remember_->isChecked(); }
QString LoginDialog::name() const { return name_->text().trimmed(); }

void LoginDialog::askForNewAccount() {
    setRegistering(true);
    intro_->setText(tr("Welcome! To play online you need an account on this server: choose a name and a password. "
                       "Have one already? Choose \"I already have an account\". You can also do this later, from "
                       "OPTIONS, ACCOUNT."));
    intro_->show();
    if (firstRow_) firstRow_->setFocus();
}

void LoginDialog::setRegistering(bool on) {
    registering_ = on;
    title_->setText(on ? tr("CREATE ACCOUNT") : tr("SIGN IN"));
    submit_->setText(on ? tr("Create account") : tr("Sign in"));
    switch_->setText(on ? tr("I already have an account") : tr("Create a new account"));
    confirm_->setVisible(on);
    confirmLabel_->setVisible(on);
    if (!on) intro_->hide();  // the welcome is about making one
    error_->clear();
}

void LoginDialog::submit() {
    static const QRegularExpression nameRe(QStringLiteral("^[A-Za-z0-9_-]{3,16}$"));
    const QString n = name(), p = password_->text();
    if (!nameRe.match(n).hasMatch()) {
        error_->setText(tr("Names are 3-16 letters, digits, '_' or '-'."));
        return;
    }
    if (p.size() < 6 || p.size() > 128) {
        error_->setText(tr("Passwords are 6-128 characters."));
        return;
    }
    if (registering_ && p != confirm_->text()) {
        error_->setText(tr("The two passwords differ."));
        return;
    }
    if (!server_->isOnline()) {
        error_->setText(tr("Not connected to the server. Check the address in Settings."));
        return;
    }
    if (server_->isLoggedIn()) server_->logout();
    pendingId_ = registering_ ? server_->registerAccount(n, p) : server_->login(n, p);
    submit_->setEnabled(false);
    error_->setText(tr("Contacting the server..."));
}

void LoginDialog::onMessage(const QJsonObject& msg) {
    if (pendingId_ < 0 || msg.value(QStringLiteral("id")).toInt(-2) != pendingId_) return;
    pendingId_ = -1;
    submit_->setEnabled(true);
    if (msg.value(QStringLiteral("type")).toString() == QLatin1String("account")) {
        password_->clear();
        confirm_->clear();
        accept();
    } else {
        error_->setText(msg.value(QStringLiteral("message")).toString());
    }
}

// --- MatchFoundDialog ------------------------------------------------------------------------------

MatchFoundDialog::MatchFoundDialog(const QJsonObject& found, const QString& gameTitle, const QString& modeName,
                                   const QString& characterName, const QString& rankText, QWidget* parent)
    : QDialog(parent) {
    matchId_ = found.value(QStringLiteral("match")).toString();
    setWindowTitle(tr("Match found"));
    setModal(false);
    setMinimumWidth(theme::px(900));
    auto* v = bare(this);
    const bool ranked = found.value(QStringLiteral("ranked")).toBool();
    const QString what = QStringLiteral("%1  ·  %2  ·  %3").arg(ranked ? tr("RANKED") : tr("KASUAL"), gameTitle.toUpper(), modeName.toUpper());
    const QJsonObject opp = found.value(QStringLiteral("opponent")).toObject();
    const QString vs = opp.isEmpty() ? tr("YOUR OPPONENT IS REVEALED WHEN BOTH ACCEPT")
                                     : tr("VS  %1").arg(opp.value(QStringLiteral("name")).toString().toUpper());
    // the opponent's connection, your fighter, your rank
    QStringList facts;
    if (found.contains(QStringLiteral("connection"))) {
        const QString link = found.value(QStringLiteral("connection")).toObject().value(QStringLiteral("link")).toString();
        const QString ping = MatchController::pingText(found);
        const QString name = style::linkName(link);
        if (!name.isEmpty() && !ping.isEmpty()) facts << name + QStringLiteral(": ") + ping;
        else if (!name.isEmpty() || !ping.isEmpty()) facts << name + ping;
    }
    if (!characterName.isEmpty()) facts << tr("You play %1").arg(characterName);
    if (!rankText.isEmpty()) facts << rankText;
    bar_ = new QProgressBar(this);
    bar_->setRange(0, 1000);
    bar_->hide();
    countdown_ = ui::label(QString());
    countdown_->setParent(this);
    countdown_->hide();
    auto* panel = new StatusPanel;
    panel->setFramed(false);
    panel->over = [what] { return what; };
    panel->headline = [] { return MatchFoundDialog::tr("MATCH FOUND"); };
    panel->line = [vs] { return vs; };
    const QString factLine = facts.join(QStringLiteral("   ·   "));
    panel->sub = [this, factLine] {
        return factLine.isEmpty() ? countdown_->text().toUpper() : factLine + QLatin1Char('\n') + countdown_->text().toUpper();
    };
    panel->progress = [this] { return bar_->value(); };
    v->addWidget(panel);
    auto* acceptPill = panel->add(new Pill(tr("ACCEPT")));
    auto* declinePill = panel->add(new Pill(tr("DECLINE")));
    connect(acceptPill, &QAbstractButton::clicked, this, &QDialog::accept);
    connect(declinePill, &QAbstractButton::clicked, this, &QDialog::reject);
    acceptPill->setFocus();  // A on a controller, as Enter on the keyboard, accepts

    const int timeout = qMax(1, found.value(QStringLiteral("accept_timeout")).toInt(15));
    deadlineMs_ = QDateTime::currentMSecsSinceEpoch() + timeout * 1000;
    tick_.setInterval(100);
    connect(&tick_, &QTimer::timeout, this, [this, timeout] {
        const qint64 left = deadlineMs_ - QDateTime::currentMSecsSinceEpoch();
        bar_->setValue(static_cast<int>(std::clamp<qint64>(left * 1000 / (qint64(timeout) * 1000), 0, 1000)));
        countdown_->setText(tr("%1 s to accept").arg(qMax<qint64>(0, (left + 999) / 1000)));
        if (left <= 0) {
            tick_.stop();
            done(2);  // neither accept nor decline: the server cancels the match
        }
    });
    tick_.start();
}

// --- RematchDialog ---------------------------------------------------------------------------------

RematchDialog::RematchDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("Rematch?"));
    setModal(false);
    setMinimumWidth(theme::px(900));
    auto* v = bare(this);
    title_ = ui::label(QString());
    score_ = ui::label(QString());
    info_ = ui::label(QString());
    for (QLabel* l : {title_, score_, info_}) {
        l->setParent(this);
        l->hide();
    }
    auto* panel = new StatusPanel;
    panel->setFramed(false);
    panel->over = [this] { return title_->text(); };
    panel->headline = [this] { return score_->text(); };
    panel->line = [this] { return info_->text(); };
    v->addWidget(panel);
    rematch_ = new QPushButton(tr("REMATCH"), this);
    rematch_->hide();
    auto* rematchPill = panel->add(new Pill(tr("REMATCH")));
    rematchPill->setToolTip(tr("Fight again: you both go back to character select and pick (when you both choose it)"));
    auto* leave = panel->add(new Pill(tr("LEAVE")));
    connect(rematchPill, &QAbstractButton::clicked, this, [this] {
        if (rematch_->isEnabled()) emit chose(QStringLiteral("rematch"));
    });
    connect(leave, &QAbstractButton::clicked, this, [this] { emit chose(QStringLiteral("leave")); });
    connect(SyncTick::get(), &SyncTick::tick, rematchPill, [this, rematchPill] {
        if (rematchPill->isEnabled() != rematch_->isEnabled()) rematchPill->setEnabled(rematch_->isEnabled());
    });
    rematchPill->setFocus();  // A on a controller, as Enter on the keyboard, chooses the rematch
}

void RematchDialog::update(const QString& title, const QString& score, const QString& info, bool canChoose) {
    title_->setText(title);
    score_->setText(score);
    info_->setText(info);
    rematch_->setEnabled(canChoose);
}

// --- UpdateDialog ----------------------------------------------------------------------------------

UpdateDialog::UpdateDialog(const QJsonObject& release, bool required, const QString& blocker, QWidget* parent)
    : QDialog(parent) {
    const QString version = release.value(QStringLiteral("version")).toString();
    const QString page = release.value(QStringLiteral("page")).toString();
    setWindowTitle(tr("Project 3DO %1").arg(version));
    setModal(false);
    setMinimumWidth(theme::px(1000));
    auto* v = bare(this);
    QString info = required ? tr("You have %1. The server needs this version to play online.").arg(QStringLiteral(MK3D_LAUNCHER_VERSION))
                            : tr("You have %1.").arg(QStringLiteral(MK3D_LAUNCHER_VERSION));
    const QString notes = release.value(QStringLiteral("notes")).toString().trimmed();
    if (!notes.isEmpty()) info += QLatin1Char('\n') + notes.left(420);
    status_ = ui::label(blocker.isEmpty() ? tr("The launcher downloads it, checks it, puts it in place and starts "
                                               "again. Your settings, saves and built games stay.")
                                          : blocker);
    status_->setParent(this);
    status_->hide();
    bar_ = new QProgressBar(this);
    bar_->hide();
    barShown_ = false;
    auto* panel = new StatusPanel;
    panel->setFramed(false);
    panel->over = [required] { return required ? UpdateDialog::tr("UPDATE NEEDED") : UpdateDialog::tr("UPDATE AVAILABLE"); };
    panel->headline = [version] { return UpdateDialog::tr("Project 3DO %1").arg(version); };
    panel->line = [info] { return info; };
    panel->sub = [this] { return status_->text(); };
    panel->progress = [this] { return !barShown_ || bar_->maximum() <= 0 ? -1 : bar_->value() * 1000 / bar_->maximum(); };
    panel->pulse = [this] { return barShown_ && bar_->maximum() <= 0; };
    v->addWidget(panel);
    now_ = new QPushButton(blocker.isEmpty() ? tr("UPDATE NOW") : tr("OPEN THE DOWNLOAD PAGE"), this);
    later_ = new QPushButton(tr("LATER"), this);
    // hidden buttons the pills stand for (their texts and enabled change as the update runs)
    auto* holder = new QWidget(this);
    holder->hide();
    now_->setParent(holder);
    later_->setParent(holder);
    Pill* nowPill = panel->add(new Pill(now_));
    panel->add(new Pill(later_));
    if (page.startsWith(QLatin1String("https://"))) {
        Pill* news = panel->add(new Pill(tr("WHAT'S NEW")));
        connect(news, &QAbstractButton::clicked, this, [page] { QDesktopServices::openUrl(QUrl(page)); });
    }
    connect(now_, &QPushButton::clicked, this, [this, blocker, page] {
        if (!blocker.isEmpty()) {
            if (!page.isEmpty()) QDesktopServices::openUrl(QUrl(page));
            return;
        }
        running_ = true;
        now_->setEnabled(false);
        later_->setText(tr("CANCEL"));
        barShown_ = true;
        emit updateNow();
    });
    connect(later_, &QPushButton::clicked, this, [this] {
        if (running_) {
            emit cancelRequested();
            running_ = false;
            now_->setEnabled(true);
            now_->setText(tr("UPDATE NOW"));
            later_->setText(tr("LATER"));
            barShown_ = false;
            status_->setText(tr("Cancelled: nothing was changed."));
            return;
        }
        reject();
    });
    nowPill->setFocus();  // A on a controller, as Enter on the keyboard, updates
}

void UpdateDialog::setProgress(const QString& text, int percent) {
    status_->setText(text);
    barShown_ = true;
    bar_->setRange(0, percent < 0 ? 0 : 100);  // 0..0: busy without a measure
    if (percent >= 0) bar_->setValue(percent);
}

void UpdateDialog::setWaiting(const QString& text) {
    status_->setText(text);
    bar_->setRange(0, 100);
    bar_->setValue(100);
}

void UpdateDialog::setFailed(const QString& text) {
    running_ = false;
    status_->setText(text);
    barShown_ = false;
    now_->setEnabled(true);
    now_->setText(tr("TRY AGAIN"));
    later_->setText(tr("LATER"));
}

// --- CreateLobbyDialog -----------------------------------------------------------------------------

CreateLobbyDialog::CreateLobbyDialog(const Game& game, const QString& defaultName, bool kingOfTheHill, QWidget* parent)
    : QDialog(parent) {
    setWindowTitle(tr("Create lobby"));
    setMinimumWidth(theme::px(1100));
    auto* v = bare(this);
    v->addWidget(new GoldTitle([this] {
        return windowTitle() == tr("Create lobby") ? tr("NEW LOBBY") : windowTitle().toUpper();
    }, 52));
    auto* rows = new RowPanel(nullptr, 1100);
    rows->setFramed(false);
    v->addWidget(rows);
    name_ = new QLineEdit(defaultName);
    name_->setMaxLength(32);
    mode_ = new QComboBox;
    // Online Practice is not a lobby's mode to pick (2.0.9): its own window (preset "practice") makes it
    for (const auto& m : game.onlineModes())
        if (!m.lobbyOnly) mode_->addItem(m.name, m.id);
    password_ = new QLineEdit;
    password_->setPlaceholderText(tr("none"));
    password_->setMaxLength(64);
    rounds_ = new QComboBox;
    for (int r : {1, 3, 5}) rounds_->addItem(tr("Best of %1").arg(r), r);
    rounds_->setCurrentIndex(1);
    deathTraps_ = new QCheckBox(tr("Death traps"));
    deathTraps_->setChecked(cfg::deathTraps());
    deathTraps_->setToolTip(tr("Arenas whose death traps kill on the spot, in this lobby's matches."));
    koth_ = new QCheckBox(tr("King of the Hill"));
    koth_->setChecked(kingOfTheHill && cfg::get(QStringLiteral("online/koth"), false).toBool());
    // always in the window (Online Practice aside), on with a server that has it
    koth_->setEnabled(kingOfTheHill);
    koth_->setToolTip(tr("The winner stays on as the king, player 1 in the next match; the loser goes to the back of "
                         "the line and the next in line plays the king. Everyone else watches, and after each match "
                         "they rate the winner from 0 to 10: Respect Points, shown on the leaderboard.") +
                      (kingOfTheHill ? QString() : tr(" This server has no King of the Hill lobbies yet.")));
    rows->text(tr("Name"), name_, tr("What the lobby is called on the list."));
    rows->choice(tr("Mode"), mode_, game.title);
    rows->text(tr("Password"), password_, tr("Leave it empty for a lobby anyone may join."));
    rows->choice(tr("Rounds"), rounds_);
    rows->toggle(deathTraps_);
    rows->toggle(koth_);
    // Online Practice: two players by the code, no rounds to count (rounds and death traps stay out of it)
    auto* practiceNote = new QLabel(tr("Online Practice: share the lobby's code with one friend. No timer, health "
                                       "refills, nobody is knocked out; START pauses both games (moves list, player "
                                       "select), BACK in the game goes back to character select."));
    rows->note(practiceNote);
    // only for a mode whose fights have them
    const auto showTraps = [this, practiceNote, modes = game.modes] {
        const QString id = mode_->currentData().toString();
        bool traps = false, practice = false;
        for (const auto& m : modes)
            if (m.id == id) {
                traps = m.deathTraps;
                practice = m.lobbyOnly;
            }
        deathTraps_->setVisible(traps && !practice);
        rounds_->setVisible(!practice);
        practiceNote->setVisible(practice);
        koth_->setVisible(!practice);  // Online Practice: two players, nobody watching, no line
    };
    showTraps();
    if (mode_->count() < 2) mode_->hide();  // one mode to play in a lobby (Deadly Alliance's Kombat): none to choose
    connect(mode_, &QComboBox::currentIndexChanged, this, showTraps);
    auto* ok = ok_ = new QPushButton(tr("Create"));
    auto* cancel = new QPushButton(tr("Cancel"));
    Row* okRow = rows->button(ok);
    okRow->primary = true;
    rows->button(cancel);
    rows->setHelp(game.title);
    connect(ok, &QPushButton::clicked, this, [this] {
        if (!property("preset").toBool() && !koth_->isHidden() && koth_->isEnabled()) cfg::set(QStringLiteral("online/koth"), koth_->isChecked());  // the next one's default
        accept();
    });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    okRow->setFocus();
}

void CreateLobbyDialog::preset(const Game& game, const QString& kind) {
    const bool practice = kind == QLatin1String("practice");
    if (practice) {
        // Online Practice alone (2.0.9, as the games' ONLINE PRACTICE): nothing to set, a room for two found by its
        // code; its name, mode and password rows are left out
        for (const auto& m : game.onlineModes())
            if (m.lobbyOnly) {
                mode_->clear();
                mode_->addItem(m.name, m.id);
                break;
            }
        name_->hide();
        mode_->hide();
        password_->clear();
        password_->hide();
        if (ok_) ok_->setText(tr("Create Online Practice"));
    }
    setProperty("preset", true);
    if (kind == QLatin1String("koth")) {
        koth_->setChecked(koth_->isEnabled());
        setWindowTitle(tr("King of the Hill lobby"));
    } else if (practice) {
        setWindowTitle(tr("Online Practice"));
    }
}

void CreateLobbyDialog::change(const QJsonObject& lobby) {
    setProperty("preset", true);  // not the next lobby's default
    setWindowTitle(tr("Lobby options"));
    name_->hide();
    password_->hide();
    mode_->setCurrentIndex(std::max(0, mode_->findData(lobby.value(QStringLiteral("mode")).toString())));
    rounds_->setCurrentIndex(std::max(0, rounds_->findData(lobby.value(QStringLiteral("rounds")).toInt(3))));
    deathTraps_->setChecked(lobby.value(QStringLiteral("death_traps")).toBool(true));
    koth_->setChecked(lobby.value(QStringLiteral("koth")).toBool());
    if (lobby.value(QStringLiteral("duel")).toBool()) {
        mode_->hide();
        deathTraps_->hide();
        koth_->hide();
    }
    if (ok_) ok_->setText(tr("Save"));
}

bool CreateLobbyDialog::offersDeathTraps() const { return !deathTraps_->isHidden(); }
bool CreateLobbyDialog::kingOfTheHill() const { return !koth_->isHidden() && koth_->isEnabled() && koth_->isChecked(); }
QString CreateLobbyDialog::name() const { return name_->text().trimmed(); }
QString CreateLobbyDialog::mode() const { return mode_->currentData().toString(); }
QString CreateLobbyDialog::password() const { return password_->text(); }
int CreateLobbyDialog::rounds() const { return rounds_->isHidden() ? 1 : rounds_->currentData().toInt(); }
bool CreateLobbyDialog::deathTraps() const { return deathTraps_->isHidden() || deathTraps_->isChecked(); }
