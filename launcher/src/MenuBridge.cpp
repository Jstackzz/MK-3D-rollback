#include "MenuBridge.h"

#include <QApplication>
#include <QDateTime>
#include <QWidget>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>

#include <windows.h>

#include "AppPaths.h"
#include "GameData.h"
#include "GameProcess.h"
#include "MatchController.h"
#include "ServerClient.h"
#include "Style.h"
#include "Updater.h"
#include "WinUtil.h"

namespace {
QString s(const QJsonObject& o, const char* k) { return o.value(QLatin1String(k)).toString(); }

qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }

const QString kOn = QStringLiteral("On"), kOff = QStringLiteral("Off");
// the game's word for Online Practice in its menu and in lobby_create (the server's mode is the game's lobby-only one)
const QString kPractice = QStringLiteral("practice");

// The game draws ui.json's words in its menu font: printable ASCII only (anything else shows as '?')
QString plain(const QString& text) {
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) out += (c.unicode() >= 0x20 && c.unicode() < 0x7F) ? c : QLatin1Char('?');
    return out;
}

// "ask n=3 lobby_create mode=kombat koth=On": the verb and its keys, values percent-decoded (3.6)
QString parseAsk(const QString& line, QHash<QString, QString>* keys) {
    QStringList tokens = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (!tokens.isEmpty() && tokens.first() == QLatin1String("ask")) tokens.removeFirst();
    if (!tokens.isEmpty() && tokens.first().startsWith(QLatin1String("n="))) tokens.removeFirst();
    if (tokens.isEmpty()) return {};
    const QString verb = tokens.takeFirst();
    for (const QString& t : std::as_const(tokens)) {
        const qsizetype eq = t.indexOf(QLatin1Char('='));
        if (eq <= 0) continue;
        keys->insert(t.left(eq), QString::fromUtf8(QByteArray::fromPercentEncoding(t.mid(eq + 1).toLatin1())));
    }
    return verb;
}

bool on(const QString& v) {
    return v.compare(kOn, Qt::CaseInsensitive) == 0 || v == QLatin1String("1") || v == QLatin1String("true");
}

QJsonObject row(const QString& key, const QString& name, const QString& value, const QStringList& values) {
    return {{QStringLiteral("key"), key}, {QStringLiteral("name"), name}, {QStringLiteral("value"), value},
            {QStringLiteral("values"), QJsonArray::fromStringList(values)}};
}

QJsonObject action(const QString& key, const QString& name, bool enabled = true) {
    QJsonObject a{{QStringLiteral("key"), key}, {QStringLiteral("name"), name}};
    if (!enabled) a.insert(QStringLiteral("enabled"), false);
    return a;
}

// the title a rating holds on the server's ladder (welcome's ranks, lowest first), "" without one
QString ladderTitle(const QJsonArray& ranks, int elo) {
    QString title;
    for (const QJsonValue& v : ranks) {
        const QJsonValue from = v.toObject().value(QStringLiteral("from"));
        if (!from.isDouble() || from.toInt() <= elo) title = v.toObject().value(QStringLiteral("title")).toString();
    }
    return title;
}

const QList<int> kMaxPings = {60, 100, 150, 200, 0};  // as ui::fillMaxPing: 0 is Any
QString pingName(int ms) { return ms > 0 ? QStringLiteral("%1 ms").arg(ms) : QStringLiteral("Any"); }
QString delayName(int frames) { return frames == 1 ? QStringLiteral("1 frame") : QStringLiteral("%1 frames").arg(frames); }

// "Best of 5" as the rounds it is, 0: none of a lobby's
int roundsOf(QString text) {
    const int n = text.remove(QRegularExpression(QStringLiteral("\\D"))).toInt();
    return n == 1 || n == 3 || n == 5 ? n : 0;
}

int secondsLeft(qint64 atMs) { return atMs > 0 ? int(std::max<qint64>(0, (atMs - now() + 999) / 1000)) : 0; }
}  // namespace

MenuBridge::MenuBridge(ServerClient* server, MatchController* controller, QObject* parent)
    : QObject(parent), server_(server), controller_(controller) {
    // what the game writes is taken within a tenth of a second; ui.json goes out once a second at least, and at once
    // (within 50 ms, several changes together) whenever anything in it changes
    askTimer_.setInterval(100);
    connect(&askTimer_, &QTimer::timeout, this, &MenuBridge::pollAsk);
    askTimer_.start();
    writeTimer_.setInterval(1000);
    connect(&writeTimer_, &QTimer::timeout, this, &MenuBridge::writeUi);
    writeTimer_.start();
    dirtyTimer_.setSingleShot(true);
    dirtyTimer_.setInterval(50);
    connect(&dirtyTimer_, &QTimer::timeout, this, &MenuBridge::writeUi);
    // the open lobbies, kept current while the game's lobby menu wants them (a minute after its last `lobbies`)
    listTimer_.setInterval(4000);
    connect(&listTimer_, &QTimer::timeout, this, [this] {
        if (!listWanted_.isValid() || listWanted_.elapsed() > 60000) {
            listTimer_.stop();
            return;
        }
        if (server_->isLoggedIn() && !controller_->inMatch())
            server_->send({{QStringLiteral("type"), QStringLiteral("lobby_list")}, {QStringLiteral("game"), gameId()}});
    });
    // a spectator's dropped connection: the server keeps the place for 60 s, and the game watches on meanwhile
    rejoinGrace_.setSingleShot(true);
    rejoinGrace_.setInterval(70000);
    connect(&rejoinGrace_, &QTimer::timeout, this, [this] {
        if (lobby_.isEmpty()) controller_->stopWatching();
    });

    setupTournaments();
    setupInvites();
    connect(server_, &ServerClient::message, this, &MenuBridge::onServerMessage);
    connect(server_, &ServerClient::stateChanged, this, [this](ServerClient::State st) {
        if (st == ServerClient::State::LoggedIn) {
            accountError_.clear();
        } else if (!lobby_.isEmpty()) {
            // signed out or offline: the server took this player out of the lobby (a dropped connection gets the place
            // back at the next login within its 60 s; a spectator's game keeps watching meanwhile)
            const bool dropped = st == ServerClient::State::Offline && watchingHere_;
            leftLobby();
            if (dropped) rejoinGrace_.start();
            else controller_->stopWatching();
        }
        if (st != ServerClient::State::LoggedIn) series_ = {};
        markDirty();
    });
    connect(server_, &ServerClient::loggedIn, this, [this](const QJsonObject& account) {
        stats_ = account.value(QStringLiteral("profile")).toObject().value(QStringLiteral("stats")).toObject();
        markDirty();
    });
    connect(server_, &ServerClient::connectionError, this, [this](const QString& text) {
        accountError_ = text;
        markDirty();
    });
    connect(server_, &ServerClient::kicked, this, [this](const QString& text) {
        accountError_ = text;
        markDirty();
    });

    connect(controller_, &MatchController::phaseChanged, this, &MenuBridge::markDirty);
    connect(controller_, &MatchController::phaseChanged, this, &MenuBridge::reportBack);  // the game is back
    connect(controller_, &MatchController::gameStatusChanged, this, &MenuBridge::onGameStatus);
    connect(controller_, &MatchController::matchFound, this, [this](const QJsonObject& found) {
        // a series' next match or a lobby's needs no accept: it is connecting from the start
        accepted_ = !found.value(QStringLiteral("accept_required")).toBool();
        peerSeen_ = accepted_;
        acceptTimeout_ = found.value(QStringLiteral("accept_timeout")).toInt(15);
        foundClock_.start();
        // the launcher's MATCH FOUND window stays away from the player's own game (its menu asks), and so does its
        // chime since 2026-12-04: the game plays Scorpion's GET OVER HERE! from its own sounds instead, when the
        // match_sound row (Match found sound) is on (mk3d/online.cpp)
        markDirty();
    });
    connect(controller_, &MatchController::matchCancelled, this, [this](const QString& reason, bool requeued) {
        if (reason == QLatin1String("declined") && !accepted_) return;  // this player's own decline
        static const QHash<QString, QString> why = {
            {QStringLiteral("declined"), QStringLiteral("the other player declined")},
            {QStringLiteral("accept_timeout"), QStringLiteral("not accepted in time")},
            {QStringLiteral("punch_failed"), QStringLiteral("no connection")},
            {QStringLiteral("ping_too_high"), QStringLiteral("ping too high")},
            {QStringLiteral("ping_timeout"), QStringLiteral("ping test too slow")},
            {QStringLiteral("no_udp"), QStringLiteral("no UDP from your game port")},
            {QStringLiteral("peer_left"), QStringLiteral("the other player left")},
        };
        const QString w = why.value(reason, QString(reason).replace(QLatin1Char('_'), QLatin1Char(' ')));
        showMessage(requeued ? tr("Match called off (%1): searching again.").arg(w) : tr("Match called off (%1).").arg(w),
                    !requeued);
    });
    connect(controller_, &MatchController::matchFinished, this, [this](const QJsonObject& r) {
        const QString opp = s(r, "opponent"), status = s(r, "status");
        QString text;
        if (status == QLatin1String("agreed") && r.contains(QStringLiteral("you_won")))
            text = r.value(QStringLiteral("you_won")).toBool() ? tr("You beat %1, %2.").arg(opp, s(r, "score"))
                                                                : tr("You lost to %1, %2.").arg(opp, s(r, "score"));
        else if (status == QLatin1String("draw"))  // its deciding round drawn: nobody won (PROTOCOL.md 1.9)
            text = tr("Draw with %1, %2: nobody won.").arg(opp, s(r, "score"));
        else if (status == QLatin1String("abandoned"))
            text = r.value(QStringLiteral("left_side")).toInt() == r.value(QStringLiteral("side")).toInt()
                       ? tr("You left the match against %1.").arg(opp)
                       : tr("%1 left the match.").arg(opp);
        else if (status == QLatin1String("disputed"))
            text = tr("The two games disagreed: the match does not count.");
        else if (!status.isEmpty() && status != QLatin1String("agreed"))
            text = tr("The match against %1 does not count (%2).").arg(opp, QString(status).replace(QLatin1Char('_'), QLatin1Char(' ')));
        // removed by the host in the middle of it: those words stay, not "You left the match"
        if (!removedAt_ || now() - removedAt_ > 10000) showMessage(text);
        server_->send({{QStringLiteral("type"), QStringLiteral("profile")}});  // the record, a set's Elo
    });
    connect(controller_, &MatchController::seriesChanged, this, [this](const QJsonObject& series) {
        if (s(series, "state") == QLatin1String("over")) {
            series_ = {};
            seriesOver_ = series;
            seriesOverClock_.start();
            showMessage(seriesOverText(series));
            server_->send({{QStringLiteral("type"), QStringLiteral("profile")}});
        } else {
            series_ = series;
            seriesClock_.start();
            seriesOver_ = {};
        }
        markDirty();
    });
    // what the launcher had to do by itself (a match that could not be played, the menu left during a search)
    connect(controller_, &MatchController::notice, this, [this](const QString& text) { showMessage(text, true); });
    connect(controller_, &MatchController::playerGameChanged, this, [this](bool running) {
        if (running && controller_->game()) gameId_ = controller_->game()->gameId();
        if (!running) onGameEnded();
        markDirty();
    });
}

// --- ui.json ---------------------------------------------------------------------------------------

void MenuBridge::markDirty() {
    if (!dirtyTimer_.isActive()) dirtyTimer_.start();
    emit changed();
}

QString MenuBridge::gameId() const {
    return controller_->playerGameRunning() ? controller_->game()->gameId() : gameId_;
}

QString MenuBridge::sessionDir() const {
    return controller_->playerGameRunning() ? controller_->game()->sessionDir() : QString();
}

QString MenuBridge::mode() const {
    const Game* g = GameData::instance().game(gameId());
    const QString saved = cfg::get(QStringLiteral("ui/%1/online_mode").arg(gameId()), QStringLiteral("kombat")).toString();
    const GameMode* m = g ? g->mode(saved) : nullptr;
    return m && m->online && !m->lobbyOnly ? saved : QStringLiteral("kombat");
}

// what this game can search: its online modes but Online Practice (a lobby's), Ranked where the mode is ranked
QJsonArray MenuBridge::modesJson() const {
    QJsonArray out;
    if (const Game* g = GameData::instance().game(gameId()))
        for (const GameMode& m : g->onlineModes())
            if (!m.lobbyOnly)
                out.append(QJsonObject{{QStringLiteral("id"), m.id}, {QStringLiteral("name"), plain(m.name)},
                                       {QStringLiteral("ranked"), m.ranked}});
    return out;
}

// ONLINE SETTINGS: the queue pages' and Settings' online choices, saved under their own keys. Practice while searching
// is the game's own here (it goes to its practice mode itself during a search, `ready at=practice`): the row only
// tells it whether to
QJsonArray MenuBridge::settingsJson() const {
    QJsonArray out;
    out.append(row(QStringLiteral("practice_wait"), QStringLiteral("Practice while searching"),
                   cfg::practiceWhileWaiting() ? kOn : kOff, {kOn, kOff}));
    const Game* g = GameData::instance().game(gameId());
    bool traps = false;
    if (g)
        for (const GameMode& m : g->onlineModes()) traps = traps || m.deathTraps;
    if (traps) out.append(row(QStringLiteral("death_traps"), QStringLiteral("Death traps (Kasual)"),
                              cfg::deathTraps() ? kOn : kOff, {kOn, kOff}));
    QStringList regions;
    QString region;
    for (const auto& [id, name] : GameData::regions()) {
        regions << name;
        if (id == cfg::region()) region = name;
    }
    out.append(row(QStringLiteral("region"), QStringLiteral("Region"), region, regions));
    QStringList pings;
    for (const int ms : kMaxPings) pings << pingName(ms);
    out.append(row(QStringLiteral("max_ping"), QStringLiteral("Max ping"), pingName(cfg::maxPing()), pings));
    // STRICT RANKED QUEUE (2026-12-04): only opponents at most 600 Elo above or below (server/matchmaking.py)
    out.append(row(QStringLiteral("strict"), QStringLiteral("Strict ranked queue"), cfg::strict() ? kOn : kOff, {kOn, kOff}));
    out.append(row(QStringLiteral("search_again"), QStringLiteral("Search again"), cfg::searchAgain() ? kOn : kOff,
                   {kOn, kOff}));
    QStringList delays;
    for (int f = 0; f <= 4; f++) delays << delayName(f);
    out.append(row(QStringLiteral("delay"), QStringLiteral("Input delay"), delayName(cfg::inputDelay()), delays));
    out.append(row(QStringLiteral("auto_delay"), QStringLiteral("Auto delay for ping"), cfg::autoDelay() ? kOn : kOff,
                   {kOn, kOff}));
    out.append(row(QStringLiteral("match_sound"), QStringLiteral("Match found sound"), cfg::matchSound() ? kOn : kOff,
                   {kOn, kOff}));
    return out;
}

// CREATE LOBBY: what the launcher's Create lobby window offers (its name is the player's: the game has no keyboard).
// Online Practice is not among its modes (2.0.9): the game's ONLINE PRACTICE makes that room (lobby_create mode=practice)
// (or, with the lobby this player hosts, LOBBY OPTIONS: the same rows with its values, PRIVATE aside: its password stays)
QJsonArray MenuBridge::lobbyOptionsJson(const QJsonObject& lobby) const {
    QJsonArray out;
    const Game* g = GameData::instance().game(gameId());
    if (!g) return out;
    const bool live = !lobby.isEmpty();
    const QJsonObject rounds = row(QStringLiteral("rounds"), QStringLiteral("Rounds"),
                                   QStringLiteral("Best of %1").arg(live ? lobby.value(QStringLiteral("rounds")).toInt(3) : 3),
                                   {QStringLiteral("Best of 1"), QStringLiteral("Best of 3"), QStringLiteral("Best of 5")});
    if (live && lobby.value(QStringLiteral("duel")).toBool()) return {rounds};  // a private match: Kombat, one on one
    QStringList modes;
    bool traps = false;
    for (const GameMode& m : g->onlineModes()) {
        if (m.lobbyOnly) continue;
        modes << m.id;
        traps = traps || m.deathTraps;
    }
    // a game with one mode to play in a lobby (Deadly Alliance's Kombat) has none to choose (2.0.23, the owner: "for
    // lobbies in da only make it so that the mode option is gone since you could only do one mode")
    const QString chosen = live ? s(lobby, "mode") : mode();
    if (modes.size() > 1)
        out.append(row(QStringLiteral("mode"), QStringLiteral("Mode"), modes.contains(chosen) ? chosen : modes.value(0), modes));
    if (server_->serverHas(QStringLiteral("koth")))
        out.append(row(QStringLiteral("koth"), QStringLiteral("King of the Hill"),
                       (live ? lobby.value(QStringLiteral("koth")).toBool()
                            : cfg::get(QStringLiteral("online/koth"), false).toBool()) ? kOn : kOff, {kOff, kOn}));
    if (traps)
        out.append(row(QStringLiteral("death_traps"), QStringLiteral("Death traps"),
                       (live ? lobby.value(QStringLiteral("death_traps")).toBool(true) : cfg::deathTraps()) ? kOn : kOff,
                       {kOn, kOff}));
    out.append(rounds);
    if (!live) out.append(row(QStringLiteral("private"), QStringLiteral("Private"), kOff, {kOff, kOn}));
    return out;
}

// PRIVATE MATCH's CREATE (2.0.23, the owner: "the only options for that are rounds, private ... and create"): one on
// one, Kombat. Private: not on the list, its players come by an invite or the code
QJsonArray MenuBridge::duelOptionsJson() const {
    return {row(QStringLiteral("rounds"), QStringLiteral("Rounds"), QStringLiteral("Best of 3"),
                {QStringLiteral("Best of 1"), QStringLiteral("Best of 3"), QStringLiteral("Best of 5")}),
            row(QStringLiteral("private"), QStringLiteral("Private"), kOn, {kOn, kOff})};
}

// the player's records in this game's chosen mode, each apart: Ranked's in a ranked mode (its title, from the ladder
// when never played, its Elo, its sets won and lost) and Kasual's wins and losses
QJsonObject MenuBridge::accountJson() const {
    QString state;
    switch (server_->state()) {
    case ServerClient::State::Offline: state = QStringLiteral("offline"); break;
    case ServerClient::State::Connecting: state = QStringLiteral("connecting"); break;
    case ServerClient::State::Online: state = QStringLiteral("signed_out"); break;
    case ServerClient::State::LoggedIn: state = QStringLiteral("signed_in"); break;
    }
    const bool in = server_->isLoggedIn();
    const Game* g = GameData::instance().game(gameId());
    const GameMode* m = g ? g->mode(mode()) : nullptr;
    const bool ranked = m && m->ranked;
    const QJsonObject records = stats_.value(gameId()).toObject().value(mode()).toObject();
    const QJsonObject entry = ranked ? records.value(QStringLiteral("ranked")).toObject() : QJsonObject();
    const QJsonObject casual = records.value(QStringLiteral("casual")).toObject();
    QString title;
    int elo = 0;
    if (in && ranked) {
        elo = entry.value(QStringLiteral("elo")).toInt(1500);
        title = entry.contains(QStringLiteral("title")) ? s(entry, "title")
                                                         : ladderTitle(server_->welcome().value(QStringLiteral("ranks")).toArray(), elo);
    }
    return {{QStringLiteral("state"), state},
            {QStringLiteral("name"), in ? plain(server_->accountName()) : QString()},
            {QStringLiteral("rank"), plain(title)},
            {QStringLiteral("badge"), style::rankKey(title)},
            {QStringLiteral("elo"), elo},
            {QStringLiteral("ranked"), ranked},
            {QStringLiteral("ranked_wins"), in ? entry.value(QStringLiteral("wins")).toInt() : 0},
            {QStringLiteral("ranked_losses"), in ? entry.value(QStringLiteral("losses")).toInt() : 0},
            {QStringLiteral("casual_wins"), in ? casual.value(QStringLiteral("wins")).toInt() : 0},
            {QStringLiteral("casual_losses"), in ? casual.value(QStringLiteral("losses")).toInt() : 0},
            {QStringLiteral("error"), in ? QString() : plain(accountError_)}};
}

QJsonObject MenuBridge::serverJson() const {
    const bool online = server_->isOnline();
    const QJsonObject game = online_.value(QStringLiteral("games")).toObject().value(gameId()).toObject();
    return {{QStringLiteral("online"), online ? online_.value(QStringLiteral("count")).toInt() : 0},
            {QStringLiteral("in_matches"),
             online ? game.value(QStringLiteral("matches")).toInt(online_.value(QStringLiteral("playing")).toInt()) : 0},
            {QStringLiteral("notice"),
             noticeClock_.isValid() && noticeClock_.elapsed() < 120000 ? plain(notice_) : QString()}};
}

QJsonObject MenuBridge::queueJson() const {
    using P = MatchController::Phase;
    const P p = controller_->phase();
    const QJsonObject found = controller_->currentFound();
    const bool queueMatch = found.isEmpty() || s(found, "lobby").isEmpty();
    QString state = QStringLiteral("idle");
    if (p == P::Searching) state = QStringLiteral("searching");
    else if (queueMatch && p == P::Found) state = QStringLiteral("found");
    else if (queueMatch && p == P::Connecting) state = peerSeen_ ? QStringLiteral("connecting") : QStringLiteral("accepted");
    else if (queueMatch && p == P::Starting) state = QStringLiteral("starting");
    const bool active = state != QLatin1String("idle");
    const QueueRequest req = controller_->lastRequest();
    const bool ranked = !found.isEmpty() ? found.value(QStringLiteral("ranked")).toBool() : req.ranked;
    const QString mode = !found.isEmpty() ? s(found, "mode") : req.mode;
    const QJsonObject opp = found.value(QStringLiteral("opponent")).toObject();
    const QJsonObject conn = found.value(QStringLiteral("connection")).toObject();
    const int ping = conn.value(QStringLiteral("estimate")).toInt(-1) >= 0 ? conn.value(QStringLiteral("estimate")).toInt()
                                                                          : conn.value(QStringLiteral("ping")).toInt(0);
    const int left = state == QLatin1String("found") && foundClock_.isValid()
                         ? std::max(0, acceptTimeout_ - int(foundClock_.elapsed() / 1000))
                         : 0;
    const QString name = s(opp, "name").isEmpty() ? tr("your opponent") : s(opp, "name");
    // their rank at once, ranked too (match_found's opponent_title, 2026-12-04): the game's popup shows its badge; a
    // ranked name comes with match_peer, once both accepted
    const QString rank = !s(opp, "title").isEmpty() ? s(opp, "title") : s(found, "opponent_title");
    QString text;
    if (state == QLatin1String("searching")) {
        text = ranked ? tr("Searching for a ranked match.") : tr("Searching for a Kasual match.");
        if (const int raised = controller_->raisedMaxPing()) text += tr(" Ping limit now %1 ms.").arg(raised);
    } else if (state == QLatin1String("found")) {
        text = tr("Opponent found: accept within %1 s.").arg(left);
    } else if (state == QLatin1String("accepted")) {
        text = tr("Accepted. Waiting for %1.").arg(name);
    } else if (state == QLatin1String("connecting")) {
        text = tr("Connecting to %1.").arg(name);
    } else if (state == QLatin1String("starting")) {
        text = tr("Starting the match against %1.").arg(name);
    }
    return {{QStringLiteral("state"), state},
            {QStringLiteral("kind"), active ? (ranked ? QStringLiteral("ranked") : QStringLiteral("casual")) : QString()},
            {QStringLiteral("mode"), active ? mode : QString()},
            {QStringLiteral("secs"), state == QLatin1String("searching") ? controller_->searchSeconds() : 0},
            {QStringLiteral("accept_left"), left},
            {QStringLiteral("opponent"), active ? plain(s(opp, "name")) : QString()},
            {QStringLiteral("opponent_rank"), active ? plain(rank) : QString()},
            {QStringLiteral("opponent_badge"), active ? style::rankKey(rank) : QString()},
            {QStringLiteral("ping"), active && state != QLatin1String("searching") ? ping : 0},
            {QStringLiteral("text"), plain(text)}};
}

QString MenuBridge::seriesOverText(const QJsonObject& series) const {
    const QString me = server_->accountName();
    const QString opp = s(series, "opponent"), outcome = s(series, "outcome");
    const QString score = QStringLiteral("%1-%2").arg(series.value(QStringLiteral("you")).toInt())
                              .arg(series.value(QStringLiteral("them")).toInt());
    const bool iLeft = s(series, "left") == me;
    QString text;
    if (!series.value(QStringLiteral("ranked")).toBool()) {
        if (outcome == QLatin1String("left") && !s(series, "lobby").isEmpty())  // a private match's
            text = iLeft ? tr("You left the match with %1, %2.").arg(opp, score) : tr("%1 left the match, %2.").arg(opp, score);
        else if (outcome == QLatin1String("left"))
            text = iLeft ? tr("You left the series with %1, %2.").arg(opp, score) : tr("%1 left the series, %2.").arg(opp, score);
        else if (outcome == QLatin1String("disconnected"))
            text = tr("Lost the connection to %1: series over, %2.").arg(opp, score);
        else
            text = tr("No rematch with %1, %2.").arg(opp, score);
    } else if (outcome == QLatin1String("won")) {
        text = s(series, "winner") == me ? tr("You won the set against %1, %2!").arg(opp, score)
                                         : tr("%1 won the set, %2.").arg(opp, score);
    } else if (outcome == QLatin1String("forfeit")) {
        text = iLeft ? tr("You left the set at %1: a loss.").arg(score) : tr("%1 left the set at %2: you win.").arg(opp, score);
    } else {
        text = tr("The set with %1 ended without a result.").arg(opp);
    }
    const QJsonObject e = series.value(QStringLiteral("elo")).toObject().value(me).toObject();
    if (!e.isEmpty()) {
        const int delta = e.value(QStringLiteral("delta")).toInt();
        text += tr(" Elo %1 (%2%3).").arg(e.value(QStringLiteral("after")).toInt())
                    .arg(delta >= 0 ? QStringLiteral("+") : QString()).arg(delta);
        const QString was = s(e, "title_before"), rank = s(e, "title_after");
        if (!rank.isEmpty() && was != rank) text += (delta > 0 ? tr(" Up to %1!") : tr(" Down to %1.")).arg(rank);
    }
    return text;
}

QString MenuBridge::seriesText() const {
    const QString opp = s(series_, "opponent");
    const bool ranked = series_.value(QStringLiteral("ranked")).toBool();
    const int you = series_.value(QStringLiteral("you")).toInt(), them = series_.value(QStringLiteral("them")).toInt();
    const QString score = tr("You %1, %2 %3.").arg(you).arg(opp).arg(them);
    if (s(series_, "state") != QLatin1String("between"))
        return ranked ? tr("Set against %1, first to %2. %3").arg(opp).arg(series_.value(QStringLiteral("need")).toInt()).arg(score)
                      : s(series_, "lobby").isEmpty() ? tr("Kasual against %1. %2").arg(opp, score)
                                                      : tr("Private match against %1. %2").arg(opp, score);
    const int left = std::max(0, series_.value(QStringLiteral("seconds_left")).toInt() -
                                     int(seriesClock_.isValid() ? seriesClock_.elapsed() / 1000 : 0));
    if (ranked) return tr("%1 Next match once both games are ready.").arg(score);
    if (series_.value(QStringLiteral("you_ready")).toBool()) return tr("%1 Waiting for %2 (%3 s).").arg(score, opp).arg(left);
    if (series_.value(QStringLiteral("them_ready")).toBool()) return tr("%1 %2 wants a rematch (%3 s).").arg(score, opp).arg(left);
    return tr("%1 Rematch? (%2 s)").arg(score).arg(left);
}

QJsonObject MenuBridge::seriesJson() const {
    QJsonObject out{{QStringLiteral("kind"), QString()}, {QStringLiteral("opponent"), QString()},
                    {QStringLiteral("mine"), 0}, {QStringLiteral("theirs"), 0}, {QStringLiteral("to"), 0},
                    {QStringLiteral("state"), QString()}, {QStringLiteral("text"), QString()}};
    const QJsonObject& sr = !series_.isEmpty() ? series_ : seriesOver_;
    if (sr.isEmpty() || (series_.isEmpty() && !(seriesOverClock_.isValid() && seriesOverClock_.elapsed() < 30000)))
        return out;
    const bool ranked = sr.value(QStringLiteral("ranked")).toBool();
    const QString st = s(sr, "state");
    return {{QStringLiteral("kind"), ranked ? QStringLiteral("ranked") : QStringLiteral("casual")},
            {QStringLiteral("opponent"), plain(s(sr, "opponent"))},
            {QStringLiteral("mine"), sr.value(QStringLiteral("you")).toInt()},
            {QStringLiteral("theirs"), sr.value(QStringLiteral("them")).toInt()},
            {QStringLiteral("to"), ranked ? sr.value(QStringLiteral("need")).toInt() : 0},
            {QStringLiteral("state"), st == QLatin1String("over") ? QStringLiteral("over")
                                      : st == QLatin1String("between")
                                          ? (sr.value(QStringLiteral("you_ready")).toBool() ? QStringLiteral("waiting")
                                                                                            : QStringLiteral("choosing"))
                                          : QStringLiteral("playing")},
            {QStringLiteral("text"), plain(st == QLatin1String("over") ? seriesOverText(sr) : seriesText())}};
}

QJsonObject MenuBridge::me() const {
    for (const auto& v : lobby_.value(QStringLiteral("members")).toArray())
        if (s(v.toObject(), "name") == server_->accountName()) return v.toObject();
    return {};
}

QString MenuBridge::lobbyOpponent() const {
    const QString mine = server_->accountName();
    for (const auto& v : lobby_.value(QStringLiteral("members")).toArray()) {
        const QJsonObject m = v.toObject();
        if (!m.value(QStringLiteral("spectator")).toBool() && s(m, "name") != mine) return s(m, "name");
    }
    return {};
}

// a private match's room (2.0.23): two players, the matches after its first a Kasual series'
bool MenuBridge::duel() const { return lobby_.value(QStringLiteral("duel")).toBool(); }

bool MenuBridge::lobbyOnly() const {
    const Game* g = GameData::instance().game(s(lobby_, "game"));
    const GameMode* m = g ? g->mode(s(lobby_, "mode")) : nullptr;
    return m && m->lobbyOnly;
}

// the last match's spectators rate its winner, once each, while the rating is open (LobbyPage::updateRating)
bool MenuBridge::mayRate() const {
    const QJsonObject r = lobby_.value(QStringLiteral("rating")).toObject();
    const QString mine = server_->accountName();
    return !r.isEmpty() && rateEndsMs_ > now() && s(r, "match") != ratedMatch_ &&
           r.value(QStringLiteral("raters")).toArray().contains(mine) &&
           !r.value(QStringLiteral("rated")).toArray().contains(mine);
}

// who the rating's window waits for, in words ("A", "A and B", "A, B and 2 more")
static QString waitingNames(const QJsonArray& names) {
    QStringList l;
    for (const auto& v : names) l << v.toString();
    if (l.size() > 3) l = QStringList{l.at(0), l.at(1), QObject::tr("%1 more").arg(l.size() - 2)};
    return l.size() < 2 ? l.value(0) : l.mid(0, l.size() - 1).join(QStringLiteral(", ")) + QObject::tr(" and ") + l.last();
}

void MenuBridge::reportBack() {
    const QJsonObject w = lobby_.value(QStringLiteral("rating_wait")).toObject();
    const QString match = s(w, "match");
    if (match.isEmpty() || match == backSent_ || controller_->inMatch()) return;  // not asked, said already, or not yet
    if (!w.value(QStringLiteral("waiting")).toArray().contains(server_->accountName())) return;
    if (server_->send({{QStringLiteral("type"), QStringLiteral("lobby_back")}, {QStringLiteral("match"), match}}) >= 0)
        backSent_ = match;
}

QString MenuBridge::lobbyText() const {
    const QJsonObject self = me();
    const bool watching = self.value(QStringLiteral("spectator")).toBool();
    const bool hill = lobby_.value(QStringLiteral("koth")).toBool();
    const bool inMatch = s(lobby_, "state") == QLatin1String("in_match");
    const int line = self.value(QStringLiteral("line")).toInt();
    const QString mine = server_->accountName(), king = s(lobby_, "king"), opp = lobbyOpponent();
    const QJsonObject r = lobby_.value(QStringLiteral("rating")).toObject();
    if (mayRate()) return tr("Rate %1's win, 0 to 10 (%2 s).").arg(s(r, "winner")).arg(secondsLeft(rateEndsMs_));
    if (inMatch) {
        if (hill && line == 1) return tr("You are next: you play the winner.");
        if (duel() && s(series_, "state") == QLatin1String("between")) return seriesText();
        return watching ? tr("A match is on: it plays in your game.") : tr("Match in progress.");
    }
    if (startsAtMs_) return tr("Both ready: starting in %1 s.").arg(secondsLeft(startsAtMs_));
    if (!r.isEmpty() && rateEndsMs_ > now()) return tr("Spectators rate %1's win (%2 s).").arg(s(r, "winner")).arg(secondsLeft(rateEndsMs_));
    const QJsonObject w = lobby_.value(QStringLiteral("rating_wait")).toObject();
    if (!w.isEmpty() && waitEndsMs_ > now())  // the rating's window opens once everyone is back in the lobby
        return tr("Waiting for %1 to be back in the lobby, then %2's win is rated (%3 s at most).")
            .arg(waitingNames(w.value(QStringLiteral("waiting")).toArray()), s(w, "winner")).arg(secondsLeft(waitEndsMs_));
    if (watching) {
        if (line == 1) return tr("You are next in line.");
        if (line > 1) return tr("You are number %1 in line.").arg(line);
        return hill ? tr("Watching. Get in line to play the king.") : tr("Watching: matches play in your game.");
    }
    if (opp.isEmpty() && duel())
        return s(lobby_, "host") == mine && server_->serverHas(QStringLiteral("invite"))
                   ? tr("Invite a player, or give them the code %1.").arg(s(lobby_, "id"))
                   : tr("Waiting for an opponent: code %1.").arg(s(lobby_, "id"));
    if (opp.isEmpty())
        return lobbyOnly() ? tr("Your friend joins with the code %1.").arg(s(lobby_, "id"))
                           : tr("Waiting for an opponent: code %1.").arg(s(lobby_, "id"));
    if (controller_->inMatch()) return tr("Your game still shows the last match.");
    const bool ready = self.value(QStringLiteral("ready")).toBool();
    if (hill) {
        QString t = mine == king ? tr("You are the king: Ready to face %1.").arg(opp)
                    : !king.isEmpty() ? tr("Ready to face the king, %1.").arg(king)
                                      : tr("Ready to play %1: the winner is king.").arg(opp);
        if (ready) t = tr("You are ready. Waiting for %1.").arg(opp);
        else if (readyByMs_ > now()) t += tr(" %1 s left.").arg(secondsLeft(readyByMs_));
        return t;
    }
    if (ready) return tr("You are ready. Waiting for %1.").arg(opp);
    return lobbyOnly() ? tr("%1 is here: Ready, and practice starts.").arg(opp)
                       : tr("%1 is here: Ready, and the match starts.").arg(opp);
}

bool MenuBridge::mayChange() const {
    return !lobby_.isEmpty() && !lobbyOnly() && s(lobby_, "host") == server_->accountName() &&
           server_->serverHas(QStringLiteral("lobby_options"));
}

bool MenuBridge::mayKick() const {
    return !lobby_.isEmpty() && s(lobby_, "host") == server_->accountName() && server_->serverHas(QStringLiteral("lobby_kick"));
}

QString MenuBridge::lobbySettingsText() const {
    if (lobby_.isEmpty() || lobbyOnly()) return {};  // Online Practice has nothing to set
    const Game* g = GameData::instance().game(s(lobby_, "game"));
    const GameMode* m = g ? g->mode(s(lobby_, "mode")) : nullptr;
    QStringList words;
    if (lobby_.value(QStringLiteral("koth")).toBool()) words << tr("King of the Hill");
    if (g && g->onlineModes().size() > 2) words << (m ? m->name : s(lobby_, "mode"));  // (Online Practice is one)
    words << tr("Best of %1").arg(lobby_.value(QStringLiteral("rounds")).toInt(3));
    if (m && m->deathTraps)
        words << (lobby_.value(QStringLiteral("death_traps")).toBool(true) ? tr("Death traps on") : tr("Death traps off"));
    return words.join(QStringLiteral("   "));
}

// what the player may do in the lobby now, in order (LobbyPage::updateControls' buttons, and its rating row)
QJsonArray MenuBridge::lobbyActions() const {
    QJsonArray out;
    const QJsonObject self = me();
    const bool watching = self.value(QStringLiteral("spectator")).toBool();
    const bool hill = lobby_.value(QStringLiteral("koth")).toBool();
    const bool inMatch = s(lobby_, "state") == QLatin1String("in_match");
    const int line = self.value(QStringLiteral("line")).toInt();
    const QJsonArray members = lobby_.value(QStringLiteral("members")).toArray();
    int players = 0;
    for (const auto& v : members)
        if (!v.toObject().value(QStringLiteral("spectator")).toBool()) players++;
    if (mayRate()) {
        QJsonObject rate = action(QStringLiteral("respect"), tr("Give respect"));
        QStringList values;
        for (int i = 0; i <= 10; i++) values << QString::number(i);  // 0 too (2.0.10)
        rate.insert(QStringLiteral("value"), QStringLiteral("5"));
        rate.insert(QStringLiteral("values"), QJsonArray::fromStringList(values));
        out.append(rate);
    }
    if (!watching) {
        // the game still plays (or shows) the last match: Ready once it is back. Not ready stays open
        if (self.value(QStringLiteral("ready")).toBool()) out.append(action(QStringLiteral("unready"), tr("Not ready"), !inMatch));
        else out.append(action(QStringLiteral("ready"), tr("Ready"), !inMatch && !controller_->inMatch()));
    }
    if (!lobbyOnly() && !duel()) {  // Online Practice, a private match: their two players alone, nobody watches
        if (hill) {
            if (!watching) out.append(action(QStringLiteral("watch"), tr("Watch"), !inMatch));
            else if (line > 0) out.append(action(QStringLiteral("leave_line"), tr("Leave line")));
            else out.append(action(QStringLiteral("line"), tr("Get in line")));
        } else if (watching) {
            out.append(action(QStringLiteral("play"), tr("Play"), players < 2 && !inMatch));
        } else {
            out.append(action(QStringLiteral("watch"), tr("Watch"), !inMatch));
        }
    }
    // the host's INVITE (2.0.18): players in this game who are free (askInvite); a private match with its two is full
    if (s(lobby_, "host") == server_->accountName() && server_->serverHas(QStringLiteral("invite")) &&
        !(duel() && players >= 2))
        out.append(action(QStringLiteral("invite"), tr("Invite")));
    // the host's LOBBY OPTIONS (1.10.5): the game's page of CREATE LOBBY's rows (`options`); between matches only
    if (mayChange()) out.append(action(QStringLiteral("options"), tr("Lobby options"), !inMatch));
    // the host's REMOVE PLAYER (1.10.6): the game's page of the other members, at any time, with someone to remove
    if (mayKick()) out.append(action(QStringLiteral("kick"), tr("Remove player"), members.size() > 1));
    if (duel()) {  // (its death traps are the host's setting for Kasual, as it was made)
        out.append(action(QStringLiteral("leave"), tr("Leave match")));
        return out;
    }
    // a server from before LOBBY OPTIONS: the host changes death traps alone, in a mode whose arenas have them
    const Game* g = GameData::instance().game(s(lobby_, "game"));
    const GameMode* m = g ? g->mode(s(lobby_, "mode")) : nullptr;
    if (m && m->deathTraps && s(lobby_, "host") == server_->accountName() && !mayChange()) {
        QJsonObject traps = action(QStringLiteral("death_traps"), tr("Death traps"), !inMatch);
        traps.insert(QStringLiteral("value"), lobby_.value(QStringLiteral("death_traps")).toBool(true) ? kOn : kOff);
        traps.insert(QStringLiteral("values"), QJsonArray{kOn, kOff});
        out.append(traps);
    }
    out.append(action(QStringLiteral("leave"), tr("Leave lobby")));
    return out;
}

QJsonObject MenuBridge::lobbyJson() const {
    if (lobby_.isEmpty()) return {};
    const bool hill = lobby_.value(QStringLiteral("koth")).toBool();
    const QString king = s(lobby_, "king");
    // King of the Hill: the two players (the king first), then the line in its order, then who watches only
    QList<QJsonObject> members;
    for (const auto& v : lobby_.value(QStringLiteral("members")).toArray()) members << v.toObject();
    const auto order = [&king](const QJsonObject& m) {
        if (!m.value(QStringLiteral("spectator")).toBool()) return s(m, "name") == king ? 0 : 1;
        const int line = m.value(QStringLiteral("line")).toInt();
        return line > 0 ? 1 + line : 100;
    };
    if (hill)
        std::stable_sort(members.begin(), members.end(),
                         [&order](const QJsonObject& a, const QJsonObject& b) { return order(a) < order(b); });
    QJsonArray list;
    for (const QJsonObject& m : members) {
        const bool spectator = m.value(QStringLiteral("spectator")).toBool();
        const bool ready = m.value(QStringLiteral("ready")).toBool();
        const int line = m.value(QStringLiteral("line")).toInt();
        const bool host = m.value(QStringLiteral("host")).toBool() || s(m, "name") == s(lobby_, "host");
        // the game's grid (online.cpp Members): what they are doing in its STATUS column, beside their ping and, in
        // King of the Hill, their Respect Points; `text` all of it in one line (a game from before the grids)
        QString status;
        if (hill && !spectator && s(m, "name") == king) {
            const int streak = lobby_.value(QStringLiteral("streak")).toInt();
            status = ready ? tr("King, ready")
                     : streak > 0 ? (streak == 1 ? tr("King, 1 win") : tr("King, %1 wins").arg(streak))
                                  : tr("King");
        } else if (spectator) {
            status = line == 1 ? tr("Next") : line > 1 ? tr("In line %1").arg(line) : tr("Watching");
        } else {
            status = ready ? tr("Ready") : tr("Not ready");
        }
        QStringList words;
        if (host) words << tr("Host");
        if (hill && !spectator && s(m, "name") == king) {
            const int streak = lobby_.value(QStringLiteral("streak")).toInt();
            words << (streak == 1 ? tr("King, 1 win") : tr("King, %1 wins").arg(streak));
            if (ready) words << tr("ready");
        } else {
            words << status;
        }
        const int respect = m.value(QStringLiteral("respect")).toInt();
        if (hill && respect > 0) words << tr("%1 RP").arg(respect);
        QJsonObject member{{QStringLiteral("name"), plain(s(m, "name"))},
                           {QStringLiteral("me"), s(m, "name") == server_->accountName()},
                           {QStringLiteral("ready"), ready},
                           {QStringLiteral("host"), host},
                           {QStringLiteral("status"), plain(status)},
                           {QStringLiteral("ping"), m.value(QStringLiteral("ping")).toInt(-1)},
                           {QStringLiteral("text"), plain(words.join(QStringLiteral(", ")))}};
        if (hill) member.insert(QStringLiteral("rp"), respect);
        list.append(member);
    }
    const bool inMatch = s(lobby_, "state") == QLatin1String("in_match");
    const QString mode = lobbyOnly() ? kPractice : s(lobby_, "mode");
    QJsonObject out{{QStringLiteral("code"), s(lobby_, "id")},
            {QStringLiteral("name"), plain(s(lobby_, "name"))},
            {QStringLiteral("host"), plain(s(lobby_, "host"))},
            {QStringLiteral("mode"), mode},
            {QStringLiteral("koth"), hill},
            {QStringLiteral("duel"), duel()},
            {QStringLiteral("state"), inMatch ? QStringLiteral("match") : startsAtMs_ ? QStringLiteral("starting")
                                                                                     : QStringLiteral("waiting")},
            {QStringLiteral("text"), plain(lobbyText())},
            {QStringLiteral("locked"), lobby_.value(QStringLiteral("locked")).toBool()},
            {QStringLiteral("password"), s(lobby_, "host") == server_->accountName() ? plain(lobbyPassword_) : QString()},
            {QStringLiteral("members"), list},
            {QStringLiteral("chat"), QJsonArray::fromStringList(chat_)},
            {QStringLiteral("settings"), plain(lobbySettingsText())},
            {QStringLiteral("actions"), lobbyActions()}};
    if (mayChange()) out.insert(QStringLiteral("options"), lobbyOptionsJson(lobby_));
    return out;
}

QJsonObject MenuBridge::state() const {
    const Game* g = GameData::instance().game(gameId());
    QJsonArray list;
    for (const auto& v : lobbies_) {
        const QJsonObject lb = v.toObject();
        const GameMode* m = g ? g->mode(s(lb, "mode")) : nullptr;
        const int players = lb.value(QStringLiteral("players")).toInt();
        const int inLine = lb.value(QStringLiteral("in_line")).toInt();
        QString text = QStringLiteral("%1 %2/2").arg(m ? m->name : s(lb, "mode")).arg(players);
        if (lb.value(QStringLiteral("koth")).toBool()) text += tr(" KING");
        if (inLine > 0) text += tr(" %1 IN LINE").arg(inLine);
        if (s(lb, "state") == QLatin1String("in_match")) text += tr(" PLAYING");
        if (lb.value(QStringLiteral("locked")).toBool()) text += tr(" LOCKED");
        list.append(QJsonObject{{QStringLiteral("code"), s(lb, "id")},
                                {QStringLiteral("name"), plain(s(lb, "name"))},
                                {QStringLiteral("host"), plain(s(lb, "host"))},
                                {QStringLiteral("players"), players},
                                {QStringLiteral("max"), 2},
                                {QStringLiteral("mode"), m && m->lobbyOnly ? kPractice : s(lb, "mode")},
                                {QStringLiteral("koth"), lb.value(QStringLiteral("koth")).toBool()},
                                {QStringLiteral("locked"), lb.value(QStringLiteral("locked")).toBool()},
                                {QStringLiteral("region"), s(lb, "region")},
                                {QStringLiteral("text"), plain(text)},
                                // the game's grid (online.cpp Lobbies): the mode's name there (a practice lobby's
                                // "Practice"), the line, a match on
                                {QStringLiteral("mode_name"), m && m->lobbyOnly ? tr("Practice")
                                                                                : plain(m ? m->name : s(lb, "mode"))},
                                {QStringLiteral("in_line"), inLine},
                                // a private match (a public one: the others are never listed), for its own screen
                                {QStringLiteral("duel"), lb.value(QStringLiteral("duel")).toBool()},
                                {QStringLiteral("rounds"), lb.value(QStringLiteral("rounds")).toInt(3)},
                                {QStringLiteral("playing"), s(lb, "state") == QLatin1String("in_match")}});
    }
    const QJsonObject lobby = lobbyJson();
    QJsonObject out{{QStringLiteral("v"), 1},
            {QStringLiteral("t"), now()},
            {QStringLiteral("game"), gameId()},
            {QStringLiteral("account"), accountJson()},
            {QStringLiteral("server"), serverJson()},
            {QStringLiteral("modes"), modesJson()},
            {QStringLiteral("mode"), mode()},
            {QStringLiteral("settings"), settingsJson()},
            {QStringLiteral("lobby_options"), lobbyOptionsJson()},
            {QStringLiteral("queue"), queueJson()},
            {QStringLiteral("series"), seriesJson()},
            {QStringLiteral("lobbies"), QJsonObject{{QStringLiteral("at"), lobbiesAt_}, {QStringLiteral("list"), list}}},
            {QStringLiteral("lobby"), lobby.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(lobby)},
            {QStringLiteral("message"), message_},
            {QStringLiteral("update"), update_},
            {QStringLiteral("launcher_pad"), launcherPad && launcherPad()},
            {QStringLiteral("lobby_popups"), lobbyPopUps && lobbyPopUps()},
            {QStringLiteral("invite"), inviteJson()}};
    // private matches, with a server that has them: the game's PRIVATE MATCH entry shows only then
    if (server_->serverHas(QStringLiteral("duel"))) out.insert(QStringLiteral("duel_options"), duelOptionsJson());
    // tournaments, with a server that has them: the game's TOURNAMENT entry shows only then
    if (server_->serverHas(QStringLiteral("tournament"))) {
        out.insert(QStringLiteral("tournaments"), tournamentsJson());
        out.insert(QStringLiteral("tournament_options"), tournamentOptionsJson());
        out.insert(QStringLiteral("tournament"), tournamentJson());
    }
    return out;
}

void MenuBridge::writeUi() {
    const QString dir = sessionDir();
    if (dir.isEmpty()) {
        lastDir_.clear();
        return;
    }
    if (dir != lastDir_) {
        lastDir_ = dir;
        // the online counts once the game is there to show them, and every half minute after
        if (server_->isOnline()) server_->send({{QStringLiteral("type"), QStringLiteral("online")}});
    }
    static int ticks = 0;
    if (!dirtyTimer_.isActive() && ++ticks % 30 == 0 && server_->isOnline())
        server_->send({{QStringLiteral("type"), QStringLiteral("online")}});
    QString err;
    if (!winutil::writeFileAtomic(QDir(dir).filePath(QStringLiteral("ui.json")),
                                  QJsonDocument(state()).toJson(QJsonDocument::Compact) + '\n', &err))
        applog::write(QStringLiteral("bridge: %1").arg(err));
}

void MenuBridge::setUpdate(const QString& version, const QString& text) {
    update_ = {{QStringLiteral("version"), plain(version)}, {QStringLiteral("text"), plain(text)}};
    markDirty();
}

void MenuBridge::showMessage(const QString& text, bool error) {
    if (text.isEmpty()) return;
    message_ = {{QStringLiteral("id"), message_.value(QStringLiteral("id")).toInt() + 1},
                {QStringLiteral("kind"), error ? QStringLiteral("error") : QStringLiteral("info")},
                {QStringLiteral("text"), plain(text)}};
    applog::write(QStringLiteral("bridge: message %1").arg(text));
    markDirty();
}

// The player's game went from its online menu (`ready`) to somewhere else in itself (`away`): the controller stops a
// search and calls off a match; a lobby's Ready is taken back here (the player readies again once back)
void MenuBridge::onGameStatus() {
    GameProcess* g = controller_->game();
    const QString st = g && g->menus() && g->isRunning() ? g->state() : QString();
    const QString was = lastState_;
    lastState_ = st;
    if (st == QLatin1String("away") && was == QLatin1String("ready") && !lobby_.isEmpty() &&
        me().value(QStringLiteral("ready")).toBool() && !me().value(QStringLiteral("spectator")).toBool() &&
        s(lobby_, "state") != QLatin1String("in_match") && server_->isLoggedIn()) {
        applog::write(QStringLiteral("bridge: the game left its online menu: no longer ready in the lobby"));
        sendReady(false);
        showMessage(tr("You left the online menu: no longer ready."));
    }
    markDirty();
}

// --- ask.txt ---------------------------------------------------------------------------------------

void MenuBridge::pollAsk() {
    const QString dir = sessionDir();
    if (dir.isEmpty()) return;
    const QString path = QDir(dir).filePath(QStringLiteral("ask.txt"));
    if (!QFileInfo::exists(path)) return;
    // claimed by renaming it, as the game claims cmd.txt (3.3): a line written while this reads is never lost
    const QString taken = path + QStringLiteral(".taken");
    const std::wstring from = QDir::toNativeSeparators(path).toStdWString(), to = QDir::toNativeSeparators(taken).toStdWString();
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return;  // the game is writing it: next time
    const QString line = QString::fromLatin1(winutil::readShared(taken)).section(QLatin1Char('\n'), 0, 0).trimmed();
    if (line.isEmpty()) return;
    // what the game said before it asked goes first (a result written just before leaving the lobby is reported as
    // the result, not as leaving the match)
    if (GameProcess* g = controller_->game()) g->readStatusNow();
    ask(line);
}

void MenuBridge::refuse(const QString& verb, const QString& why) {
    applog::write(QStringLiteral("bridge: %1 not done: %2").arg(verb, why));
    showMessage(why, true);
}

void MenuBridge::ask(const QString& line) {
    QHash<QString, QString> keys;
    const QString verb = parseAsk(line, &keys);
    // a chat line is the player's own words: not in the log
    const bool chat = verb == QLatin1String("lobby_chat") || verb == QLatin1String("tour_chat");
    applog::write(QStringLiteral("bridge: %1").arg(chat ? verb : line.left(200)));
    if (askTournament(verb, keys)) {}
    else if (askInvite(verb, keys)) {}
    else if (verb == QLatin1String("queue")) askQueue(keys);
    else if (verb == QLatin1String("cancel")) askCancel();
    else if (verb == QLatin1String("accept")) askAccept(true);
    else if (verb == QLatin1String("decline")) askAccept(false);
    else if (verb == QLatin1String("leave")) askLeave();
    else if (verb == QLatin1String("mode")) askMode(keys.value(QStringLiteral("value")));
    else if (verb == QLatin1String("set")) askSet(keys.value(QStringLiteral("key")), keys.value(QStringLiteral("value")));
    else if (verb == QLatin1String("lobbies")) askLobbies();
    else if (verb == QLatin1String("lobby_create")) askLobbyCreate(keys);
    else if (verb == QLatin1String("lobby_join")) askLobbyJoin(keys);
    else if (verb == QLatin1String("lobby_act")) askLobbyAct(keys.value(QStringLiteral("what")), keys.value(QStringLiteral("value")));
    else if (verb == QLatin1String("lobby_set")) askLobbySet(keys);
    else if (verb == QLatin1String("lobby_kick")) askLobbyKick(keys.value(QStringLiteral("name")));
    else if (verb == QLatin1String("lobby_chat")) askLobbyChat(keys.value(QStringLiteral("text")));
    // F1 in the game's lobby (2.0.12): the launcher's lobby in front of it, and after every match from then on; again
    // (2.0.15) turns that off, and so on (ui.json lobby_popups)
    else if (verb == QLatin1String("lobby_front")) {
        if (lobby_.isEmpty()) refuse(verb, tr("You are not in a lobby."));
        else emit lobbyFrontAsked();
    }
    else if (verb == QLatin1String("quit")) {
        // the game's LAUNCHER OPTIONS: CHANGE GAME (then=picker) or CLOSE GAME; the game closes itself once this is
        // taken, and its end leaves the search, the series and the lobby as any closing does (onGameEnded).
        // CHANGE GAME: the game picker in front
        if (keys.value(QStringLiteral("then")) == QLatin1String("picker"))
            for (QWidget* w : QApplication::topLevelWidgets())
                if (w->isWindow() && w->isVisible() && !w->parentWidget()) {
                    if (w->isMinimized()) w->showNormal();
                    winutil::bringToFront(w);
                    break;
                }
    }
    else refuse(verb, tr("The launcher does not know \"%1\": update Project 3DO.").arg(verb.left(20)));
    markDirty();
}

void MenuBridge::askQueue(const QHash<QString, QString>& keys) {
    const QString kind = keys.value(QStringLiteral("kind"));
    if (kind != QLatin1String("ranked") && kind != QLatin1String("casual"))
        return refuse(QStringLiteral("queue"), tr("A search is Ranked or Kasual."));
    if (!server_->isLoggedIn()) return refuse(QStringLiteral("queue"), tr("Sign in first, in the launcher."));
    using P = MatchController::Phase;
    const P p = controller_->phase();
    if (p == P::Searching || p == P::Found) return refuse(QStringLiteral("queue"), tr("You are searching already."));
    if (!lobby_.isEmpty()) return refuse(QStringLiteral("queue"), tr("You are in a lobby: leave it first."));
    const Game* g = GameData::instance().game(gameId());
    const QString modeId = keys.value(QStringLiteral("mode"), mode());
    const GameMode* m = g ? g->mode(modeId) : nullptr;
    if (!m || !m->online || m->lobbyOnly) return refuse(QStringLiteral("queue"), tr("That mode cannot be searched for."));
    const bool ranked = kind == QLatin1String("ranked");
    if (ranked && !m->ranked) return refuse(QStringLiteral("queue"), tr("Ranked is Kombat only."));
    QueueRequest req;  // as the queue pages build it, the fighter always picked on the game's select screen
    req.game = gameId();
    req.mode = m->id;
    req.ranked = ranked;
    req.region = cfg::region();
    req.maxPing = cfg::maxPing();
    req.strict = ranked && cfg::strict();
    req.character = QString();
    req.delay = std::max(ranked ? 1 : 0, cfg::inputDelay());
    req.deathTraps = !ranked && (!m->deathTraps || cfg::deathTraps());
    QString error;
    if (!controller_->findMatch(req, &error)) return refuse(QStringLiteral("queue"), error);
    seriesOver_ = {};
}

void MenuBridge::askCancel() {
    using P = MatchController::Phase;
    const P p = controller_->phase();
    const bool queueMatch = s(controller_->currentFound(), "lobby").isEmpty();
    if (p == P::Searching || p == P::Found || (p == P::Connecting && queueMatch))
        controller_->cancelSearch();
    else
        refuse(QStringLiteral("cancel"), p == P::Starting ? tr("The match is already starting.") : tr("You are not searching."));
}

void MenuBridge::askAccept(bool accept) {
    using P = MatchController::Phase;
    const P p = controller_->phase();
    // an accepted match can still be called off (the menu's CANCEL) until it starts
    const bool queueMatch = s(controller_->currentFound(), "lobby").isEmpty();
    if (p != P::Found && !(!accept && p == P::Connecting && queueMatch))
        return refuse(accept ? QStringLiteral("accept") : QStringLiteral("decline"), tr("No match waits for an answer."));
    if (accept) {
        accepted_ = true;
        controller_->accept();
    } else {
        controller_->decline();  // the search goes on (cancel ends it)
    }
}

void MenuBridge::askLeave() {
    if (controller_->series().isEmpty()) return refuse(QStringLiteral("leave"), tr("You are not in a set or series."));
    controller_->seriesReady(false);  // the server tells the other player; a ranked set counted already is lost
}

void MenuBridge::askMode(const QString& value) {
    const Game* g = GameData::instance().game(gameId());
    const GameMode* m = g ? g->mode(value) : nullptr;
    if (!m || !m->online || m->lobbyOnly) return refuse(QStringLiteral("mode"), tr("No such mode in this game."));
    cfg::set(QStringLiteral("ui/%1/online_mode").arg(gameId()), value);
}

void MenuBridge::askSet(const QString& key, const QString& value) {
    const auto bad = [&] { refuse(QStringLiteral("set"), tr("That setting cannot be changed here.")); };
    if (key == QLatin1String("practice_wait")) {
        cfg::set(QStringLiteral("online/practice_while_waiting"), on(value));
    } else if (key == QLatin1String("death_traps")) {
        cfg::set(QStringLiteral("online/death_traps"), on(value));
    } else if (key == QLatin1String("region")) {
        for (const auto& [id, name] : GameData::regions())
            if (name == value || id == value) return cfg::set(QStringLiteral("online/region"), id);
        bad();
    } else if (key == QLatin1String("max_ping")) {
        for (const int ms : kMaxPings)
            if (pingName(ms) == value) return cfg::set(QStringLiteral("online/max_ping"), ms);
        bad();
    } else if (key == QLatin1String("strict")) {
        cfg::set(QStringLiteral("online/strict"), on(value));
    } else if (key == QLatin1String("search_again")) {
        cfg::set(QStringLiteral("online/search_again"), on(value));
    } else if (key == QLatin1String("delay")) {
        bool ok = false;
        const int frames = value.section(QLatin1Char(' '), 0, 0).toInt(&ok);
        if (!ok || frames < 0 || frames > 4) return bad();
        cfg::set(QStringLiteral("online/delay"), frames);
    } else if (key == QLatin1String("auto_delay")) {
        cfg::set(QStringLiteral("online/auto_delay"), on(value));
    } else if (key == QLatin1String("match_sound")) {
        cfg::set(QStringLiteral("online/match_sound"), on(value));
    } else {
        bad();
    }
}

void MenuBridge::askLobbies() {
    if (!server_->isLoggedIn()) return refuse(QStringLiteral("lobbies"), tr("Sign in first, in the launcher."));
    server_->send({{QStringLiteral("type"), QStringLiteral("lobby_list")}, {QStringLiteral("game"), gameId()}});
    listWanted_.start();
    if (!listTimer_.isActive()) listTimer_.start();
}

void MenuBridge::sendJoin(const QJsonObject& msg) {
    using P = MatchController::Phase;
    if (controller_->phase() == P::Searching || controller_->phase() == P::Found)
        controller_->cancelSearch();  // queue_leave goes first, on the same connection
    // The game's lobby_join to play (askLobbyJoin: its list says a place is free there). That list can be old: kept
    // current every 4 s, and only for a minute after the game asked for it (LOBBIES left open, JOIN BY CODE typed
    // slowly). A plain lobby whose places were taken since is watched all the same once the server says so
    // (watchInstead), as the list's pick watches a full one: the game has no other way to watch it (2.0.12). King of
    // the Hill's join waits in line instead.
    joinToPlay_ = {};
    if (s(msg, "type") == QLatin1String("lobby_join") && !msg.value(QStringLiteral("spectate")).toBool()) {
        bool hill = false;
        for (const auto& v : lobbies_)
            if (s(v.toObject(), "id") == s(msg, "lobby"))  // (nobody watches a private match)
                hill = v.toObject().value(QStringLiteral("koth")).toBool() || v.toObject().value(QStringLiteral("duel")).toBool();
        if (!hill) {
            joinToPlay_ = msg;
            joinToPlayAt_ = now();
        }
    }
    server_->send(msg);
}

// The server's answer to that join to play: both places taken (a late join to a lobby whose match is on, the list
// older than that), it goes again to watch, the refusal not shown. Its lobby state (joined) or another refusal ends
// the wait for it.
bool MenuBridge::watchInstead(const QJsonObject& msg) {
    if (joinToPlay_.isEmpty()) return false;
    const QString type = s(msg, "type");
    const bool refused = type == QLatin1String("error") && s(msg, "re") == QLatin1String("lobby_join");
    if (!refused && type != QLatin1String("lobby")) return false;
    QJsonObject again = joinToPlay_;
    joinToPlay_ = {};
    if (!refused || s(msg, "code") != QLatin1String("lobby_full") || now() - joinToPlayAt_ > 10000) return false;
    again.insert(QStringLiteral("spectate"), true);
    applog::write(QStringLiteral("bridge: lobby %1 has its two players now: joining it to watch").arg(s(again, "lobby")));
    server_->send(again);
    return true;
}

void MenuBridge::askLobbyCreate(const QHash<QString, QString>& keys) {
    if (!server_->isLoggedIn()) return refuse(QStringLiteral("lobby_create"), tr("Sign in first, in the launcher."));
    if (controller_->inMatch()) return refuse(QStringLiteral("lobby_create"), tr("Your match is still on."));
    if (!lobby_.isEmpty()) return refuse(QStringLiteral("lobby_create"), tr("You are in a lobby: leave it first."));
    if (!tour_.isEmpty()) return refuse(QStringLiteral("lobby_create"), tr("You are in a tournament: leave it first."));
    const Game* g = GameData::instance().game(gameId());
    if (!g) return refuse(QStringLiteral("lobby_create"), tr("No game is open."));
    const bool duel = on(keys.value(QStringLiteral("duel")));  // PRIVATE MATCH: Kombat, whatever mode the menu is on
    if (duel && !server_->serverHas(QStringLiteral("duel"))) return refuse(QStringLiteral("lobby_create"), tr("This server has no private matches."));
    QString modeId = duel ? QStringLiteral("kombat") : keys.value(QStringLiteral("mode"), mode());
    GameMode m;  // the lobby's mode; Online Practice is `practice` in the game's menu
    for (const GameMode& gm : g->onlineModes())
        if ((modeId == kPractice && gm.lobbyOnly) || (gm.id == modeId && !gm.lobbyOnly)) m = gm;
    if (m.id.isEmpty()) return refuse(QStringLiteral("lobby_create"), tr("No such mode for a lobby."));
    modeId = m.id;
    const bool practice = m.lobbyOnly;
    // Online Practice: two players by the code, no rounds to count, no line (CreateLobbyDialog)
    const bool koth = !practice && !duel && on(keys.value(QStringLiteral("koth"))) && server_->serverHas(QStringLiteral("koth"));
    int rounds = roundsOf(keys.value(QStringLiteral("rounds")));
    if (!rounds) rounds = 3;
    if (practice) rounds = 1;
    bool traps = true;  // a mode without them sends them on, as the Create lobby window does
    if (m.deathTraps && !practice)
        traps = keys.contains(QStringLiteral("death_traps")) ? on(keys.value(QStringLiteral("death_traps"))) : cfg::deathTraps();
    // a private lobby: a password this launcher makes up (the game's room shows it to its host)
    QString password = keys.value(QStringLiteral("password")).left(64);
    if (duel) password.clear();  // private: not on the list, no password (the code or an invite)
    else if (password.isEmpty() && on(keys.value(QStringLiteral("private"))))
        password = QString::number(1000 + QRandomGenerator::global()->bounded(9000));
    pendingPassword_ = password;
    if (!practice && !duel && server_->serverHas(QStringLiteral("koth"))) cfg::set(QStringLiteral("online/koth"), koth);  // the next one's default
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_create")},
                    {QStringLiteral("name"), (duel ? tr("%1's match") : tr("%1's lobby")).arg(server_->accountName())},
                    {QStringLiteral("game"), gameId()},
                    {QStringLiteral("mode"), modeId},
                    {QStringLiteral("password"), password},
                    {QStringLiteral("rounds"), rounds},
                    {QStringLiteral("region"), cfg::region()},
                    {QStringLiteral("character"), QString()},  // picked on the game's select screen
                    {QStringLiteral("death_traps"), traps},
                    {QStringLiteral("link"), server_->linkType()}};
    if (koth) msg.insert(QStringLiteral("koth"), true);
    if (duel) {
        msg.insert(QStringLiteral("duel"), true);
        msg.insert(QStringLiteral("private"), on(keys.value(QStringLiteral("private"), kOn)));
    }
    if (controller_->serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
    sendJoin(msg);
}

void MenuBridge::askLobbyJoin(const QHash<QString, QString>& keys) {
    if (!server_->isLoggedIn()) return refuse(QStringLiteral("lobby_join"), tr("Sign in first, in the launcher."));
    const QString code = keys.value(QStringLiteral("code")).trimmed().toUpper();
    if (code.size() != 5) return refuse(QStringLiteral("lobby_join"), tr("Lobby codes have 5 characters."));
    if (code == s(lobby_, "id")) return refuse(QStringLiteral("lobby_join"), tr("You are in lobby %1 already.").arg(code));
    if (!lobby_.isEmpty()) return refuse(QStringLiteral("lobby_join"), tr("You are in a lobby: leave it first."));
    if (controller_->inMatch()) return refuse(QStringLiteral("lobby_join"), tr("Your match is still on."));
    // a lobby whose two places are taken is watched (King of the Hill: its line), as the list's double click does
    bool full = false;
    for (const auto& v : lobbies_) {
        const QJsonObject lb = v.toObject();
        if (s(lb, "id") == code)
            full = !lb.value(QStringLiteral("koth")).toBool() &&
                   (lb.value(QStringLiteral("players")).toInt() >= 2 || s(lb, "state") == QLatin1String("in_match"));
    }
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_join")},
                    {QStringLiteral("lobby"), code},
                    {QStringLiteral("password"), keys.value(QStringLiteral("password")).left(64)},
                    {QStringLiteral("character"), QString()},
                    {QStringLiteral("spectate"), full || on(keys.value(QStringLiteral("watch")))},
                    {QStringLiteral("link"), server_->linkType()}};
    if (controller_->serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
    sendJoin(msg);
}

void MenuBridge::sendReady(bool ready) {
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_ready")}, {QStringLiteral("ready"), ready},
                    {QStringLiteral("delay"), cfg::inputDelay()}, {QStringLiteral("relay"), cfg::hideIp()},
                    {QStringLiteral("hide_always"), cfg::hideIpAlways()}, {QStringLiteral("link"), server_->linkType()}};
    if (controller_->serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
    server_->send(msg);
}

void MenuBridge::askLobbyAct(const QString& what, const QString& value) {
    const QString verb = QStringLiteral("lobby_act ") + what;
    if (lobby_.isEmpty()) return refuse(verb, tr("You are not in a lobby."));
    bool known = false;
    for (const auto& v : lobbyActions()) {
        const QJsonObject a = v.toObject();
        if (s(a, "key") != what) continue;
        known = true;
        if (!a.value(QStringLiteral("enabled")).toBool(true))
            return refuse(verb, controller_->inMatch() || s(lobby_, "state") == QLatin1String("in_match")
                                    ? tr("Not while a match is on.")
                                    : tr("Not now."));
    }
    if (!known && what != QLatin1String("leave") && what != QLatin1String("unready"))
        return refuse(verb, tr("That cannot be done in the lobby now."));
    const bool hill = lobby_.value(QStringLiteral("koth")).toBool();
    if (what == QLatin1String("ready")) {
        QString err;
        if (!controller_->prepareGame(s(lobby_, "game"), &err)) return refuse(verb, err);
        sendReady(true);
    } else if (what == QLatin1String("unready")) {
        sendReady(false);
    } else if (what == QLatin1String("watch") || what == QLatin1String("leave_line")) {
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_role")}, {QStringLiteral("role"), QStringLiteral("spectator")}});
    } else if (what == QLatin1String("play") || what == QLatin1String("line")) {
        // to play in a plain lobby the game is needed for it; King of the Hill's line keeps watching until its turn
        if (!hill) controller_->stopWatching();
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_role")}, {QStringLiteral("role"), QStringLiteral("player")}});
    } else if (what == QLatin1String("respect")) {
        bool number = false;
        const int score = value.toInt(&number);
        if (!number || score < 0 || score > 10) return refuse(verb, tr("Respect is 0 to 10."));
        ratedMatch_ = s(lobby_.value(QStringLiteral("rating")).toObject(), "match");
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_rate")}, {QStringLiteral("match"), ratedMatch_},
                       {QStringLiteral("score"), score}});
    } else if (what == QLatin1String("invite")) {
        askInvite(QStringLiteral("invite_list"), {});  // a game that asks for the list itself: the same
    } else if (what == QLatin1String("death_traps")) {
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_settings")}, {QStringLiteral("death_traps"), on(value)}});
    } else if (what == QLatin1String("leave")) {
        controller_->stopWatching();
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_leave")}});
    }
}

// LOBBY OPTIONS saved in the game (docs/PROTOCOL.md 1.10.5): the rows that are not as the lobby is now, in one
// lobby_settings: the server does all of it or none, has everyone ready up again, and tells the whole lobby
void MenuBridge::askLobbySet(const QHash<QString, QString>& keys) {
    const QString verb = QStringLiteral("lobby_set");
    if (lobby_.isEmpty()) return refuse(verb, tr("You are not in a lobby."));
    if (!mayChange()) return refuse(verb, tr("Only the host can change the lobby."));
    if (s(lobby_, "state") == QLatin1String("in_match")) return refuse(verb, tr("Not while a match is on."));
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("lobby_settings")}};
    for (const auto& v : lobbyOptionsJson(lobby_)) {
        const QJsonObject r = v.toObject();
        const QString key = s(r, "key");
        if (!keys.contains(key) || keys.value(key) == s(r, "value")) continue;
        const QString value = keys.value(key);
        if (!r.value(QStringLiteral("values")).toArray().contains(value)) return refuse(verb, tr("That cannot be set here."));
        if (key == QLatin1String("rounds")) msg.insert(key, roundsOf(value));
        else if (key == QLatin1String("mode")) msg.insert(key, value);
        else msg.insert(key, on(value));
    }
    if (msg.size() > 1) server_->send(msg);
}

// REMOVE PLAYER in the game, a member picked and confirmed (docs/PROTOCOL.md 1.10.6): the server takes them out as if
// they had left, and tells them and the lobby
void MenuBridge::askLobbyKick(const QString& name) {
    const QString verb = QStringLiteral("lobby_kick");
    if (lobby_.isEmpty()) return refuse(verb, tr("You are not in a lobby."));
    if (!server_->serverHas(QStringLiteral("lobby_kick"))) return refuse(verb, tr("This server cannot remove a player."));
    if (!mayKick()) return refuse(verb, tr("Only the host can remove a player."));
    if (name.isEmpty() || name == server_->accountName()) return refuse(verb, tr("Choose a player to remove."));
    server_->send({{QStringLiteral("type"), verb}, {QStringLiteral("name"), name}});
}

// A line the player typed in the game's lobby (SQUARE or T, then the PC's keyboard: 2.0.7): to the lobby's chat, which
// the server sends to everyone in it, the player too (then it shows, addChat)
void MenuBridge::askLobbyChat(const QString& text) {
    if (lobby_.isEmpty()) return refuse(QStringLiteral("lobby_chat"), tr("You are not in a lobby."));
    if (!server_->isLoggedIn()) return refuse(QStringLiteral("lobby_chat"), tr("Not connected to the server."));
    const QString line = text.simplified().left(200);  // the server keeps 200 letters of a line
    if (line.isEmpty()) return;
    server_->send({{QStringLiteral("type"), QStringLiteral("lobby_chat")}, {QStringLiteral("text"), line}});
}

void MenuBridge::addChat(const QString& line) {
    // a whole line (a name and the server's 200 letters); the game's chat panel shows as many of the newest as it holds
    chat_ << plain(line).left(240);
    while (chat_.size() > 30) chat_.removeFirst();
}

void MenuBridge::leftLobby() {
    lobby_ = {};
    chat_.clear();
    lobbyPassword_.clear();
    ratedMatch_.clear();
    backSent_.clear();
    startsAtMs_ = rateEndsMs_ = readyByMs_ = waitEndsMs_ = 0;
    watchingHere_ = false;
    invitable_ = {};
    invitableAt_ = 0;
}

// The player's game closed (by the player, a crash): nothing online can go on without it. The controller has taken the
// match itself (a search left, a match reported as left); the set or series and the lobby are left here.
void MenuBridge::onGameEnded() {
    lastState_.clear();
    if (!controller_->series().isEmpty()) {
        applog::write(QStringLiteral("bridge: the game closed: leaving the set or series"));
        controller_->seriesReady(false);
    }
    if (!lobby_.isEmpty()) {
        applog::write(QStringLiteral("bridge: the game closed: leaving the lobby"));
        controller_->stopWatching();
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_leave")}});
    }
    if (!tour_.isEmpty()) {
        applog::write(QStringLiteral("bridge: the game closed: leaving the tournament"));
        controller_->stopWatching();
        server_->send({{QStringLiteral("type"), QStringLiteral("tournament_leave")}});
    }
    using P = MatchController::Phase;
    if (controller_->phase() == P::Searching || controller_->phase() == P::Found || controller_->phase() == P::Connecting)
        controller_->cancelSearch();
    // the launcher's game picker in front: the player chooses what next there
    for (QWidget* w : QApplication::topLevelWidgets())
        if (w->isWindow() && w->isVisible() && !w->parentWidget()) {
            if (w->isMinimized()) w->showNormal();
            winutil::bringToFront(w);
            break;
        }
}

// --- the server ------------------------------------------------------------------------------------

void MenuBridge::onServerMessage(const QJsonObject& msg) {
    const QString type = s(msg, "type");
    if (onTournamentMessage(msg)) return;
    if (onInviteMessage(msg)) return;
    if (watchInstead(msg)) return;
    // a release the server offers (the launcher's own window offers it too): the game's menu says so
    const QJsonValue offered = type == QLatin1String("update") ? QJsonValue(msg)
                               : type == QLatin1String("welcome") || (type == QLatin1String("error") &&
                                                                      s(msg, "code") == QLatin1String("client_outdated"))
                                   ? msg.value(QStringLiteral("update"))
                                   : QJsonValue();
    if (!offered.isUndefined() && !offered.isNull()) {
        const QJsonObject release = Updater::usable(offered);
        if (!release.isEmpty())
            setUpdate(s(release, "version"), tr("Project 3DO %1 is out: close the game to update.").arg(s(release, "version")));
    }
    if (type == QLatin1String("online")) {
        online_ = msg;
    } else if (type == QLatin1String("welcome")) {
        online_ = QJsonObject{{QStringLiteral("count"), msg.value(QStringLiteral("online"))}};
        if (!s(msg, "motd").isEmpty()) {
            notice_ = s(msg, "motd");
            noticeClock_.start();
        }
    } else if (type == QLatin1String("notice")) {
        notice_ = s(msg, "text");
        noticeClock_.start();
        showMessage(notice_, s(msg, "level") == QLatin1String("warn"));
    } else if (type == QLatin1String("profile")) {
        if (s(msg, "name") == server_->accountName()) stats_ = msg.value(QStringLiteral("stats")).toObject();
    } else if (type == QLatin1String("match_peer")) {
        if (s(msg, "match") == s(controller_->currentFound(), "match")) peerSeen_ = true;
    } else if (type == QLatin1String("lobbies")) {
        lobbies_ = msg.value(QStringLiteral("lobbies")).toArray();
        lobbiesAt_ = now();
    } else if (type == QLatin1String("lobby")) {
        const QJsonObject lb = msg.value(QStringLiteral("lobby")).toObject();
        if (controller_->playerGameRunning() && s(lb, "game") != gameId()) {
            // a code of another game's lobby: this game cannot play its matches
            showMessage(tr("That lobby is for another game."), true);
            server_->send({{QStringLiteral("type"), QStringLiteral("lobby_leave")}});
            return;
        }
        const bool fresh = s(lb, "id") != s(lobby_, "id");
        if (fresh) {  // a lobby of its own now (created, joined)
            leftLobby();
            lobbyPassword_ = s(lb, "host") == server_->accountName() ? pendingPassword_ : QString();
            pendingPassword_.clear();
            seriesOver_ = {};
            for (const auto& cv : lb.value(QStringLiteral("chat")).toArray()) {
                const QJsonObject c = cv.toObject();
                addChat(s(c, "from").isEmpty() ? QStringLiteral("-- ") + s(c, "text")
                                               : QStringLiteral("%1: %2").arg(s(c, "from"), s(c, "text")));
            }
        }
        lobby_ = lb;
        const qint64 t = now();
        const double startsIn = lb.value(QStringLiteral("starts_in")).toDouble(-1);
        startsAtMs_ = s(lb, "state") != QLatin1String("in_match") && startsIn >= 0 ? t + qint64(startsIn * 1000.0) : 0;
        const QJsonObject r = lb.value(QStringLiteral("rating")).toObject();
        rateEndsMs_ = r.isEmpty() ? 0 : t + qint64(r.value(QStringLiteral("seconds")).toDouble() * 1000.0);
        const QJsonObject w = lb.value(QStringLiteral("rating_wait")).toObject();
        waitEndsMs_ = w.isEmpty() ? 0 : t + qint64(w.value(QStringLiteral("seconds")).toDouble() * 1000.0);
        const double readyBy = lb.value(QStringLiteral("ready_by")).toDouble(-1);
        readyByMs_ = lb.value(QStringLiteral("koth")).toBool() && readyBy >= 0 ? t + qint64(readyBy * 1000.0) : 0;
        const bool watching = me().value(QStringLiteral("spectator")).toBool();
        watchingHere_ = watching;
        // a player now: nothing more to watch (King of the Hill calls a spectator up while their game may still show
        // the match just played: it plays its end first)
        if (!watching && !lb.value(QStringLiteral("koth")).toBool()) controller_->stopWatching();
        else if (watching) rejoinGrace_.stop();
        reportBack();  // a rating waits for everyone's game to be back in the lobby
    } else if (type == QLatin1String("lobby_left")) {
        if (!lobby_.isEmpty() && msg.contains(QStringLiteral("lobby")) && s(msg, "lobby") != s(lobby_, "id")) return;
        controller_->stopWatching();
        leftLobby();
        controller_->closeGameWhenIdle();  // the player's game stays; a lobby match under way ends for this player
        if (msg.contains(QStringLiteral("message"))) {  // not the player's own leave: the host removed them (1.10.6)
            removedAt_ = now();
            showMessage(s(msg, "message"), true);
        }
    } else if (type == QLatin1String("lobby_chat")) {
        if (s(msg, "lobby") != s(lobby_, "id") && msg.contains(QStringLiteral("lobby"))) return;
        addChat(s(msg, "from").isEmpty() ? QStringLiteral("-- ") + s(msg, "text")
                                         : QStringLiteral("%1: %2").arg(s(msg, "from"), s(msg, "text")));
    } else if (type == QLatin1String("lobby_rated")) {
        // the rating went in: nothing in the chat (2.0.12, Respect Points stay out of it); GIVE RESPECT is gone and the
        // RP column shows the winner's new points
    } else if (type == QLatin1String("error")) {
        const QString re = s(msg, "re"), code = s(msg, "code"), text = s(msg, "message");
        if (code == QLatin1String("no_such_series") && re == QLatin1String("series_ready")) return;  // its end says it
        if (code == QLatin1String("not_in_lobby")) {
            if (!lobby_.isEmpty()) {
                controller_->stopWatching();
                leftLobby();
                controller_->closeGameWhenIdle();
            }
        } else if (re.startsWith(QLatin1String("lobby_")) || re.startsWith(QLatin1String("queue")) ||
                   re.startsWith(QLatin1String("series")) || re.startsWith(QLatin1String("match_"))) {
            if (re == QLatin1String("lobby_create") || re == QLatin1String("lobby_join")) pendingPassword_.clear();
            showMessage(text, true);
        }
    } else {
        return;
    }
    markDirty();
}
