// MenuBridge's tournaments (docs/PROTOCOL.md 1.15 and 3.6): the server's tournament messages kept for the game's
// TOURNAMENT screens, and what the player chose there. The game draws what ui.json says and nothing more: the room's
// pages (the players, each round of the bracket, the results), its note and what the player may do are made here.
#include "MenuBridge.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>

#include "AppPaths.h"
#include "GameData.h"
#include "MatchController.h"
#include "ServerClient.h"

namespace {
QString s(const QJsonObject& o, const char* k) { return o.value(QLatin1String(k)).toString(); }
qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }
const QString kOn = QStringLiteral("On"), kOff = QStringLiteral("Off");
const QString kSingle = QStringLiteral("Single elimination"), kDouble = QStringLiteral("Double elimination");
constexpr int kPageRows = 7;  // what a page of the room's grid holds (online.cpp kMemberRows)

QString plain(const QString& text) {
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) out += (c.unicode() >= 0x20 && c.unicode() < 0x7F) ? c : QLatin1Char('?');
    return out;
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

QString place(int n) {
    const int ten = n % 100;
    const char* end = (ten >= 11 && ten <= 13) ? "th" : n % 10 == 1 ? "st" : n % 10 == 2 ? "nd" : n % 10 == 3 ? "rd" : "th";
    return QString::number(n) + QLatin1String(end);
}

// a page of the room's grid: its title, its columns' heads and alignments (0 left, 1 centred, 2 right), its rows
struct Page {
    QString title;
    QJsonArray cols, rows;
    QJsonObject json(int of, int n) const {
        Q_UNUSED(of);
        Q_UNUSED(n);
        return {{QStringLiteral("title"), title},
                {QStringLiteral("cols"), cols},
                {QStringLiteral("rows"), rows}};
    }
};

QJsonObject col(const QString& head, int align = 0) {
    return {{QStringLiteral("head"), head}, {QStringLiteral("align"), align}};
}

// a row: its cells and each one's colour (gold, lit, soft, plain, dim, red), `lit` for the player's own
QJsonObject line(const QStringList& cells, const QStringList& colours, bool lit = false) {
    QStringList shown;
    for (const QString& c : cells) shown << plain(c);
    return {{QStringLiteral("cells"), QJsonArray::fromStringList(shown)},
            {QStringLiteral("colors"), QJsonArray::fromStringList(colours)},
            {QStringLiteral("lit"), lit}};
}

// pages of at most kPageRows rows each from one long list
void addPages(QList<Page>* out, const QString& title, const QJsonArray& cols, const QJsonArray& rows) {
    const int n = int((rows.size() + kPageRows - 1) / kPageRows);
    for (int i = 0; i < n; i++) {
        Page p{i > 0 ? QStringLiteral("%1 (%2)").arg(title).arg(i + 1) : title, cols, {}};
        for (qsizetype r = qsizetype(i) * kPageRows; r < rows.size() && r < qsizetype(i + 1) * kPageRows; r++)
            p.rows.append(rows.at(r));
        out->append(p);
    }
}
}  // namespace

void MenuBridge::setupTournaments() {
    // the open tournaments, kept current while the game's TOURNAMENT screen wants them
    tourListTimer_.setInterval(4000);
    connect(&tourListTimer_, &QTimer::timeout, this, [this] {
        if (!tourListWanted_.isValid() || tourListWanted_.elapsed() > 60000 || !tour_.isEmpty()) {
            tourListTimer_.stop();
            return;
        }
        if (server_->isLoggedIn() && !controller_->inMatch())
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_list")}, {QStringLiteral("game"), gameId()}});
    });
    connect(server_, &ServerClient::stateChanged, this, [this](ServerClient::State st) {
        // signed out or offline: the server keeps the place for a minute and sends the tournament again at the next
        // login; until then the game shows none
        if (st != ServerClient::State::LoggedIn && !tour_.isEmpty()) {
            leftTournament();
            markDirty();
        }
    });
}

void MenuBridge::leftTournament() {
    tour_ = {};
    tourChat_.clear();
    tourPassword_.clear();
    tourWatching_.clear();
    tourAtMs_ = 0;
}

QJsonObject MenuBridge::tourMe() const {
    for (const auto& v : tour_.value(QStringLiteral("members")).toArray())
        if (s(v.toObject(), "name") == server_->accountName()) return v.toObject();
    return {};
}

// the bracket match this player is to play or is playing ({} none)
QJsonObject MenuBridge::tourMatch() const {
    const QString id = s(tourMe(), "match");
    if (id.isEmpty()) return {};
    for (const auto& v : tour_.value(QStringLiteral("matches")).toArray())
        if (s(v.toObject(), "id") == id) return v.toObject();
    return {};
}

// seconds left of a count the tournament's state carried when it came
int MenuBridge::tourLeft(const QJsonValue& seconds) const {
    if (!seconds.isDouble()) return -1;
    return int(std::max<qint64>(0, (tourAtMs_ + qint64(seconds.toDouble() * 1000.0) - now() + 999) / 1000));
}

QJsonArray MenuBridge::tournamentOptionsJson() const {
    // no size to choose since 2.0.46: a tournament holds up to sixteen and its creator starts it with two or more
    return {row(QStringLiteral("format"), QStringLiteral("Format"), kSingle, {kSingle, kDouble}),
            row(QStringLiteral("rounds"), QStringLiteral("Rounds"), QStringLiteral("Best of 3"),
                {QStringLiteral("Best of 1"), QStringLiteral("Best of 3"), QStringLiteral("Best of 5")}),
            row(QStringLiteral("private"), QStringLiteral("Private"), kOff, {kOff, kOn})};
}

QJsonObject MenuBridge::tournamentsJson() const {
    QJsonArray list;
    for (const auto& v : tours_) {
        const QJsonObject t = v.toObject();
        const int players = t.value(QStringLiteral("players")).toInt(), size = t.value(QStringLiteral("size")).toInt();
        const bool open = s(t, "state") == QLatin1String("open");
        list.append(QJsonObject{{QStringLiteral("code"), s(t, "id")},
                                {QStringLiteral("name"), plain(s(t, "name"))},
                                {QStringLiteral("host"), plain(s(t, "host"))},
                                {QStringLiteral("players"), players},
                                {QStringLiteral("size"), size},
                                {QStringLiteral("format"), t.value(QStringLiteral("double")).toBool() ? tr("Double") : tr("Single")},
                                {QStringLiteral("locked"), t.value(QStringLiteral("locked")).toBool()},
                                {QStringLiteral("open"), open && players < size},
                                {QStringLiteral("status"), !open ? tr("Started")
                                                           : t.value(QStringLiteral("locked")).toBool() ? tr("Locked")
                                                           : players >= size ? tr("Full") : tr("Open")}});
    }
    return {{QStringLiteral("at"), toursAt_}, {QStringLiteral("list"), list}};
}

QString MenuBridge::tournamentText() const {
    const QString state = s(tour_, "state"), mine = server_->accountName();
    const QJsonObject self = tourMe();
    const int players = int(tour_.value(QStringLiteral("members")).toArray().size());
    const int size = tour_.value(QStringLiteral("size")).toInt();
    if (state == QLatin1String("open")) {
        const int need = tour_.value(QStringLiteral("min_players")).toInt(4);
        if (s(tour_, "host") != mine) return tr("%1 of %2 players. The host starts it.").arg(players).arg(size);
        if (players >= need) return tr("%1 of %2 players. Start it when you like.").arg(players).arg(size);
        return tr("%1 of %2 players. You can start it with %3.").arg(players).arg(size).arg(need);
    }
    const int placed = self.value(QStringLiteral("place")).toInt();
    if (state == QLatin1String("done")) {
        QString winner;
        for (const auto& v : tour_.value(QStringLiteral("results")).toArray())
            if (v.toObject().value(QStringLiteral("place")).toInt() == 1) winner = s(v.toObject(), "name");
        if (winner == mine) return tr("You won the tournament!");
        const QString first = winner.isEmpty() ? tr("The tournament is over.") : tr("%1 won.").arg(winner);
        return placed > 0 ? tr("%1 You placed %2.").arg(first, place(placed)) : first;
    }
    const QJsonObject m = tourMatch();
    if (m.isEmpty()) {
        if (!tourWatching_.isEmpty()) return tr("Watching: the match plays in your game.");
        if (self.value(QStringLiteral("eliminated")).toBool() || self.value(QStringLiteral("out")).toBool())
            return tr("You are out. Watch or leave.");
        return tr("Waiting for your next opponent.");
    }
    const QString opp = s(m, "a") == mine ? s(m, "b") : s(m, "a");
    if (s(m, "state") == QLatin1String("playing")) return tr("Your match against %1 is on.").arg(opp);
    const int starts = tourLeft(m.value(QStringLiteral("starts_in")));
    if (starts >= 0) return tr("Both ready: starting in %1 s.").arg(starts);
    if (controller_->inMatch()) return tr("Your game still shows the last match.");
    const int left = tourLeft(m.value(QStringLiteral("ready_in")));
    if (self.value(QStringLiteral("ready")).toBool()) return tr("Ready. Waiting for %1 (%2 s).").arg(opp).arg(std::max(0, left));
    return tr("You play %1: ready within %2 s.").arg(opp).arg(std::max(0, left));
}

// what the player may do in the tournament now, in order
QJsonArray MenuBridge::tournamentActions() const {
    QJsonArray out;
    const QString state = s(tour_, "state"), mine = server_->accountName();
    const QJsonObject self = tourMe();
    if (state == QLatin1String("open") && s(tour_, "host") == mine) {
        const int players = int(tour_.value(QStringLiteral("members")).toArray().size());
        out.append(action(QStringLiteral("start"), tr("Start tournament"),
                          players >= tour_.value(QStringLiteral("min_players")).toInt(4)));
        out.append(action(QStringLiteral("shuffle"), tr("Shuffle draw"), players > 1));
    }
    if (state == QLatin1String("running")) {
        const QJsonObject m = tourMatch();
        if (s(m, "state") == QLatin1String("ready")) {
            if (self.value(QStringLiteral("ready")).toBool()) out.append(action(QStringLiteral("unready"), tr("Not ready")));
            else out.append(action(QStringLiteral("ready"), tr("Ready"), !controller_->inMatch() || !tourWatching_.isEmpty()));
        } else if (m.isEmpty()) {
            // the matches being played, to watch one: "A vs B", ten letters of each name (a row's value has 24)
            QStringList playing;
            for (const auto& v : tour_.value(QStringLiteral("matches")).toArray()) {
                const QJsonObject n = v.toObject();
                if (s(n, "state") == QLatin1String("playing") && !s(n, "match").isEmpty())
                    playing << plain(QStringLiteral("%1 vs %2").arg(s(n, "a").left(10), s(n, "b").left(10)));
            }
            if (!tourWatching_.isEmpty()) {
                out.append(action(QStringLiteral("stop_watch"), tr("Stop watching")));
            } else if (!playing.isEmpty()) {
                QJsonObject watch = action(QStringLiteral("watch"), tr("Watch"));
                watch.insert(QStringLiteral("value"), playing.first());
                watch.insert(QStringLiteral("values"), QJsonArray::fromStringList(playing));
                out.append(watch);
            }
        }
    }
    out.append(action(QStringLiteral("leave"), tr("Leave tournament")));
    return out;
}

QJsonValue MenuBridge::tournamentJson() const {
    if (tour_.isEmpty()) return QJsonValue(QJsonValue::Null);
    const QString state = s(tour_, "state"), mine = server_->accountName();
    const bool isDouble = tour_.value(QStringLiteral("double")).toBool();
    const QJsonArray members = tour_.value(QStringLiteral("members")).toArray();
    const QJsonArray matches = tour_.value(QStringLiteral("matches")).toArray();
    const QString myMatch = s(tourMe(), "match");
    QList<Page> pages;
    int wanted = -1;  // the page shown unless the player turned to another

    // the results, once it is over
    if (state == QLatin1String("done")) {
        QJsonArray rows;
        for (const auto& v : tour_.value(QStringLiteral("results")).toArray()) {
            const QJsonObject r = v.toObject();
            const int n = r.value(QStringLiteral("place")).toInt();
            const bool me = s(r, "name") == mine;
            const QString colour = n == 1 ? QStringLiteral("gold") : me ? QStringLiteral("lit") : QStringLiteral("soft");
            rows.append(line({s(r, "name"), place(n)}, {colour, colour}, me));  // the name first: it gets the room
        }
        addPages(&pages, tr("RESULTS"), {col(tr("PLAYER")), col(tr("PLACE"), 1)}, rows);
        wanted = 0;
    }
    // the bracket: a page a round (two for a round of sixteen), the walkovers past a bye left out, and so is a round
    // that is nothing but walkovers (two players are drawn into a bracket of four: its first round is two byes)
    QString round;
    QJsonArray rows;
    bool mineHere = false, liveHere = false, playedHere = false;
    int minePage = -1, livePage = -1, donePage = -1;
    const QJsonArray cols{col(tr("PLAYER 1")), col(tr("PLAYER 2")), col(tr("RESULT"), 1)};
    const auto flush = [&] {
        if (!rows.isEmpty() && playedHere) {
            const int at = int(pages.size());
            addPages(&pages, round.toUpper(), cols, rows);
            if (mineHere && minePage < 0) minePage = at;
            if (liveHere && livePage < 0) livePage = at;
            if (!liveHere) donePage = at;
        }
        rows = {};
        mineHere = liveHere = playedHere = false;
    };
    for (const auto& v : matches) {
        const QJsonObject m = v.toObject();
        if (s(m, "round_name") != round) {
            flush();
            round = s(m, "round_name");
        }
        const QJsonValue a = m.value(QStringLiteral("a")), b = m.value(QStringLiteral("b"));
        const QString st = s(m, "state"), how = s(m, "how");
        if (st == QLatin1String("skipped")) continue;
        const bool byeA = a.isString() && a.toString().isEmpty(), byeB = b.isString() && b.toString().isEmpty();
        if (byeA && byeB) continue;
        if (!byeA && !byeB) playedHere = true;
        const auto name = [&](const QJsonValue& who) {
            return who.isNull() || who.isUndefined() ? QStringLiteral("...") : who.toString().isEmpty() ? QStringLiteral("(bye)") : who.toString();
        };
        const QString winner = s(m, "winner");
        QString result;
        QStringList colours{QStringLiteral("soft"), QStringLiteral("soft"), QStringLiteral("soft")};
        if (st == QLatin1String("done")) {
            const QJsonArray score = m.value(QStringLiteral("score")).toArray();
            result = how == QLatin1String("played") && score.size() == 2
                         ? QStringLiteral("%1-%2").arg(score.at(0).toInt()).arg(score.at(1).toInt())
                         : how == QLatin1String("bye") ? tr("Bye") : tr("Forfeit");
            colours = {a.toString() == winner && !winner.isEmpty() ? QStringLiteral("gold") : QStringLiteral("dim"),
                       b.toString() == winner && !winner.isEmpty() ? QStringLiteral("gold") : QStringLiteral("dim"),
                       QStringLiteral("soft")};
        } else if (st == QLatin1String("playing")) {
            result = tr("Playing");
            colours = {QStringLiteral("lit"), QStringLiteral("lit"), QStringLiteral("gold")};
            liveHere = true;
        } else if (st == QLatin1String("ready")) {
            const int starts = tourLeft(m.value(QStringLiteral("starts_in"))), left = tourLeft(m.value(QStringLiteral("ready_in")));
            result = starts >= 0 ? tr("Starting") : left >= 0 ? tr("Ready %1").arg(left) : tr("Ready");
            const QJsonArray ready = m.value(QStringLiteral("ready")).toArray();
            colours = {ready.at(0).toBool() ? QStringLiteral("gold") : QStringLiteral("plain"),
                       ready.at(1).toBool() ? QStringLiteral("gold") : QStringLiteral("plain"), QStringLiteral("soft")};
            liveHere = true;
        }
        const bool me = s(m, "id") == myMatch && !myMatch.isEmpty();
        mineHere = mineHere || me;
        rows.append(line({name(a), name(b), result}, colours, me));
    }
    flush();
    if (wanted < 0) wanted = minePage >= 0 ? minePage : livePage >= 0 ? livePage : donePage;
    // the players: who is here, and how each stands
    QJsonArray people;
    for (const auto& v : members) {
        const QJsonObject m = v.toObject();
        const int n = m.value(QStringLiteral("place")).toInt();
        const bool me = s(m, "name") == mine, here = m.value(QStringLiteral("here")).toBool();
        QString status;
        if (n > 0) status = tr("%1 place").arg(place(n));
        else if (m.value(QStringLiteral("out")).toBool()) status = tr("Left");
        else if (m.value(QStringLiteral("eliminated")).toBool()) status = tr("Out");
        else if (!here) status = tr("Away");
        else if (state == QLatin1String("open")) status = m.value(QStringLiteral("host")).toBool() ? tr("Creator") : tr("Joined");
        else if (!s(m, "match").isEmpty()) {
            bool playing = false;
            for (const auto& mv : matches)
                if (s(mv.toObject(), "id") == s(m, "match")) playing = s(mv.toObject(), "state") == QLatin1String("playing");
            status = playing ? tr("Playing") : m.value(QStringLiteral("ready")).toBool() ? tr("Ready") : tr("Not ready");
        } else status = tr("Waiting");
        const int ping = m.value(QStringLiteral("ping")).toInt(-1);
        people.append(line({s(m, "name"), status, ping >= 0 ? QString::number(ping) : QString()},
                           {me ? QStringLiteral("lit") : QStringLiteral("plain"),
                            status == tr("Ready") ? QStringLiteral("gold") : QStringLiteral("soft"),
                            ping > 150 ? QStringLiteral("red") : QStringLiteral("soft")},
                           me));
    }
    const int peopleAt = int(pages.size());
    addPages(&pages, tr("PLAYERS"), {col(tr("PLAYER")), col(tr("STATUS")), col(tr("PING"), 2)}, people);
    if (wanted < 0) wanted = peopleAt;

    QJsonArray pageList;
    for (int i = 0; i < pages.size(); i++) pageList.append(pages.at(i).json(i + 1, int(pages.size())));
    // (within the left panel in Deadly Alliance's wide letters: 30)
    const QString kind = tr("%1  BEST OF %2")
                             .arg(isDouble ? tr("DOUBLE ELIMINATION") : tr("SINGLE ELIMINATION"))
                             .arg(tour_.value(QStringLiteral("rounds")).toInt(3));
    return QJsonObject{{QStringLiteral("code"), s(tour_, "id")},
                       {QStringLiteral("name"), plain(s(tour_, "name"))},
                       {QStringLiteral("kind"), kind},
                       {QStringLiteral("state"), state},
                       {QStringLiteral("text"), plain(tournamentText())},
                       {QStringLiteral("password"), s(tour_, "host") == mine ? plain(tourPassword_) : QString()},
                       {QStringLiteral("pages"), pageList},
                       {QStringLiteral("page"), std::clamp(wanted, 0, std::max(0, int(pages.size()) - 1))},
                       {QStringLiteral("chat"), QJsonArray::fromStringList(tourChat_)},
                       {QStringLiteral("actions"), tournamentActions()}};
}

// --- the asks -----------------------------------------------------------------------------------------

bool MenuBridge::askTournament(const QString& verb, const QHash<QString, QString>& keys) {
    if (verb != QLatin1String("tournaments") && !verb.startsWith(QLatin1String("tour_"))) return false;
    if (!server_->isLoggedIn()) {
        refuse(verb, tr("Sign in first, in the launcher."));
        return true;
    }
    if (!server_->serverHas(QStringLiteral("tournament"))) {
        refuse(verb, tr("This server has no tournaments."));
        return true;
    }
    const auto connection = [this](QJsonObject msg) {
        msg.insert(QStringLiteral("link"), server_->linkType());
        if (controller_->serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), controller_->serverRttMs());
        return msg;
    };
    const bool joining = verb == QLatin1String("tour_create") || verb == QLatin1String("tour_join") || verb == QLatin1String("tour_quick");
    if (joining) {
        if (controller_->inMatch()) return refuse(verb, tr("Your match is still on.")), true;
        if (!lobby_.isEmpty()) return refuse(verb, tr("You are in a lobby: leave it first.")), true;
        if (!tour_.isEmpty()) return refuse(verb, tr("You are in a tournament: leave it first.")), true;
        if (!controller_->series().isEmpty()) controller_->seriesReady(false);
    }
    if (verb == QLatin1String("tournaments")) {
        server_->send({{QStringLiteral("type"), QStringLiteral("tournament_list")}, {QStringLiteral("game"), gameId()}});
        tourListWanted_.start();
        if (!tourListTimer_.isActive()) tourListTimer_.start();
    } else if (verb == QLatin1String("tour_create")) {
        QString roundsText = keys.value(QStringLiteral("rounds"), QStringLiteral("3"));
        int rounds = roundsText.remove(QRegularExpression(QStringLiteral("\\D"))).toInt();
        if (rounds != 1 && rounds != 3 && rounds != 5) rounds = 3;
        // a private one: a password this launcher makes up (the room shows it to its creator)
        QString password = keys.value(QStringLiteral("password")).left(64);
        if (password.isEmpty() && on(keys.value(QStringLiteral("private"))))
            password = QString::number(1000 + QRandomGenerator::global()->bounded(9000));
        tourPendingPassword_ = password;
        sendJoin(connection({{QStringLiteral("type"), QStringLiteral("tournament_create")},
                             {QStringLiteral("game"), gameId()},
                             {QStringLiteral("name"), tr("%1's tournament").arg(server_->accountName())},
                             {QStringLiteral("size"), 16},
                             {QStringLiteral("double"), keys.value(QStringLiteral("format")).startsWith(QLatin1String("Double"), Qt::CaseInsensitive)},
                             {QStringLiteral("rounds"), rounds},
                             {QStringLiteral("password"), password}}));
    } else if (verb == QLatin1String("tour_join")) {
        const QString code = keys.value(QStringLiteral("code")).trimmed().toUpper();
        if (code.size() != 5) return refuse(verb, tr("Tournament codes have 5 characters.")), true;
        sendJoin(connection({{QStringLiteral("type"), QStringLiteral("tournament_join")},
                             {QStringLiteral("tournament"), code},
                             {QStringLiteral("password"), keys.value(QStringLiteral("password")).left(64)}}));
    } else if (verb == QLatin1String("tour_quick")) {
        sendJoin(connection({{QStringLiteral("type"), QStringLiteral("tournament_quick")}, {QStringLiteral("game"), gameId()}}));
    } else if (verb == QLatin1String("tour_chat")) {
        if (tour_.isEmpty()) return refuse(verb, tr("You are not in a tournament.")), true;
        const QString text = keys.value(QStringLiteral("text")).simplified().left(200);
        if (!text.isEmpty())
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_chat")}, {QStringLiteral("text"), text}});
    } else if (verb == QLatin1String("tour_act")) {
        if (tour_.isEmpty()) return refuse(verb, tr("You are not in a tournament.")), true;
        const QString what = keys.value(QStringLiteral("what")), value = keys.value(QStringLiteral("value"));
        const QString act = QStringLiteral("tour_act ") + what;
        if (what == QLatin1String("ready")) {
            if (!tourWatching_.isEmpty()) {
                controller_->stopWatching();
                tourWatching_.clear();
            }
            if (controller_->inMatch()) return refuse(act, tr("Your game still shows the last match.")), true;
            QString err;
            if (!controller_->prepareGame(s(tour_, "game"), &err)) return refuse(act, err), true;
            server_->send(connection({{QStringLiteral("type"), QStringLiteral("tournament_ready")},
                                      {QStringLiteral("ready"), true},
                                      {QStringLiteral("delay"), cfg::inputDelay()},
                                      {QStringLiteral("relay"), cfg::hideIp()},
                                      {QStringLiteral("hide_always"), cfg::hideIpAlways()}}));
        } else if (what == QLatin1String("unready")) {
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_ready")}, {QStringLiteral("ready"), false}});
        } else if (what == QLatin1String("start")) {
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_start")}});
        } else if (what == QLatin1String("shuffle")) {
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_shuffle")}});
        } else if (what == QLatin1String("watch")) {
            // the match by its two names, as the room's WATCH row lists them
            QString node;
            for (const auto& v : tour_.value(QStringLiteral("matches")).toArray()) {
                const QJsonObject n = v.toObject();
                if (s(n, "state") != QLatin1String("playing")) continue;
                const QString label = plain(QStringLiteral("%1 vs %2").arg(s(n, "a").left(10), s(n, "b").left(10)));
                if (node.isEmpty() || label.compare(value, Qt::CaseInsensitive) == 0) node = s(n, "id");
                if (label.compare(value, Qt::CaseInsensitive) == 0) break;
            }
            if (node.isEmpty()) return refuse(act, tr("No match is being played.")), true;
            QString err;
            if (!controller_->prepareGame(s(tour_, "game"), &err)) return refuse(act, err), true;
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_watch")}, {QStringLiteral("match"), node}});
        } else if (what == QLatin1String("stop_watch")) {
            controller_->stopWatching();
            tourWatching_.clear();
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_watch")}, {QStringLiteral("match"), QString()}});
        } else if (what == QLatin1String("leave")) {
            controller_->stopWatching();
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_leave")}});
        } else {
            refuse(act, tr("That cannot be done in the tournament now."));
        }
    } else {
        return false;
    }
    return true;
}

// --- the server -----------------------------------------------------------------------------------------

void MenuBridge::addTourChat(const QJsonObject& c) {
    const QString text = s(c, "from").isEmpty() ? QStringLiteral("-- ") + s(c, "text")
                                                : QStringLiteral("%1: %2").arg(s(c, "from"), s(c, "text"));
    tourChat_ << plain(text).left(240);
    while (tourChat_.size() > 30) tourChat_.removeFirst();
}

bool MenuBridge::onTournamentMessage(const QJsonObject& msg) {
    const QString type = s(msg, "type");
    if (type == QLatin1String("tournaments")) {
        tours_ = msg.value(QStringLiteral("tournaments")).toArray();
        toursAt_ = now();
    } else if (type == QLatin1String("tournament")) {
        const QJsonObject t = msg.value(QStringLiteral("tournament")).toObject();
        if (controller_->playerGameRunning() && s(t, "game") != gameId()) {
            showMessage(tr("That tournament is for another game."), true);
            server_->send({{QStringLiteral("type"), QStringLiteral("tournament_leave")}});
            return true;
        }
        if (s(t, "id") != s(tour_, "id")) {  // a tournament of its own now (created, joined, back in it)
            leftTournament();
            tourPassword_ = s(t, "host") == server_->accountName() ? tourPendingPassword_ : QString();
            tourPendingPassword_.clear();
            seriesOver_ = {};
            for (const auto& cv : t.value(QStringLiteral("chat")).toArray()) addTourChat(cv.toObject());
        }
        tour_ = t;
        tourAtMs_ = now();
        // a match of this player's own to play: nothing more to watch
        if (!tourWatching_.isEmpty() && !s(tourMe(), "match").isEmpty()) {
            controller_->stopWatching();
            tourWatching_.clear();
        }
        // the match being watched is over: the next WATCH is a new one
        if (!tourWatching_.isEmpty()) {
            bool on = false;
            for (const auto& v : t.value(QStringLiteral("matches")).toArray())
                on = on || (s(v.toObject(), "id") == tourWatching_ && s(v.toObject(), "state") == QLatin1String("playing"));
            if (!on) tourWatching_.clear();
        }
    } else if (type == QLatin1String("tournament_left")) {
        if (!tour_.isEmpty() && msg.contains(QStringLiteral("tournament")) && s(msg, "tournament") != s(tour_, "id")) return true;
        const bool closed = s(msg, "reason") == QLatin1String("closed");
        controller_->stopWatching();
        leftTournament();
        controller_->closeGameWhenIdle();  // the player's game stays; a match under way ends for this player
        if (closed) showMessage(tr("The tournament has closed."));
    } else if (type == QLatin1String("tournament_chat")) {
        if (s(msg, "tournament") == s(tour_, "id")) addTourChat(msg);
    } else if (type == QLatin1String("tournament_watching")) {
        tourWatching_ = s(msg, "match");
    } else if (type == QLatin1String("error") && s(msg, "re").startsWith(QLatin1String("tournament_"))) {
        if (s(msg, "code") == QLatin1String("not_in_tournament")) {
            if (!tour_.isEmpty()) {
                controller_->stopWatching();
                leftTournament();
            }
        } else {
            tourPendingPassword_.clear();
            showMessage(s(msg, "message"), true);
        }
    } else {
        return false;
    }
    markDirty();
    return true;
}
