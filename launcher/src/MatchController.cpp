#include "MatchController.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QMetaEnum>
#include <QMutex>
#include <QPointer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSet>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <cmath>
#include <memory>

#include "AppPaths.h"
#include "FeedLink.h"
#include "GameData.h"
#include "GameProcess.h"
#include "MenuBridge.h"
#include "ServerClient.h"
#include "Style.h"
#include "TunnelBridge.h"
#include "UdpRendezvous.h"
#include "WinUtil.h"

namespace {
QString str(const QJsonObject& o, const char* key) { return o.value(QLatin1String(key)).toString(); }

// a side's rank for the game's start line (its badge beside the timer): the title as the badges' files
// name it ("chosen-one"), "-" for none (a server without titles)
QString rankToken(const QString& title) {
    const QString key = style::rankKey(title);
    return key.isEmpty() ? QStringLiteral("-") : key;
}

// The input delay a match's ping wants (cfg::autoDelay): the frames of its one-way trip but one, which rollback covers,
// 6 at most: 0 under 50 ms, 1 under 84, 2 under 117, 3 under 150, 4 under 184, 5 under 217, then 6
int autoDelayFor(int rttMs) {
    if (rttMs < 0) return 0;
    return qBound(0, int(std::lround(rttMs / (2000.0 / 60))) - 1, 6);
}

// the match's input delay: the server's (the larger of both players' settings), raised for the ping both games were
// measured at (match_go's rtt_ms, the same for both); the games play the larger of their two (netplay AgreeDelay)
int matchDelay(const QJsonObject& go) {
    const int delay = go.value(QStringLiteral("delay")).toInt();
    return cfg::autoDelay() ? qMax(delay, autoDelayFor(go.value(QStringLiteral("rtt_ms")).toInt(-1))) : delay;
}

// Whether a series that is over is followed by the same search (cfg::searchAgain): however it ended (the owner, 2026-12-01:
// "when leaving make sure it goes into another search until you tell it to stop searching"): MAIN MENU in the game, the
// other player leaving, a rematch offer run out, a set won or lost. Only a cancel stops the search; a search or lobby
// the player went to on their own (the series ended because of it) is not followed by another.
bool searchesAgain(const QJsonObject& over, const QString& me) {
    Q_UNUSED(over);
    Q_UNUSED(me);
    return true;
}

QString reasonText(const QString& reason) {
    static const QHash<QString, QString> texts = {
        {QStringLiteral("declined"), QStringLiteral("a player declined")},
        {QStringLiteral("accept_timeout"), QStringLiteral("not accepted in time")},
        {QStringLiteral("no_udp"), QStringLiteral("no UDP contact with the server, check the game port")},
        {QStringLiteral("punch_failed"), QStringLiteral("could not connect to the opponent")},
        {QStringLiteral("ping_too_high"), QStringLiteral("ping above the limit")},
        {QStringLiteral("ping_timeout"), QStringLiteral("connection test timed out")},
        {QStringLiteral("peer_left"), QStringLiteral("the opponent left")},
        {QStringLiteral("series_over"), QStringLiteral("the series is over")},
    };
    return texts.value(reason, reason);
}

void startHashingGameFiles(const QString& gameId);
void stopHashingGameFiles();
}  // namespace

MatchController::MatchController(ServerClient* server, QObject* parent)
    : QObject(parent), server_(server), udp_(new UdpRendezvous(this)) {
    // what a desync report says of the game's files (gameFiles): their contents hashed in the background meanwhile
    for (const QString& g : {QStringLiteral("mkd"), QStringLiteral("mka"), QStringLiteral("mkda")}) startHashingGameFiles(g);
    connect(server_, &ServerClient::message, this, &MatchController::onServerMessage);
    connect(server_, &ServerClient::loggedIn, this, [this](const QJsonObject& account) {
        ownStats_ = account.value(QStringLiteral("profile")).toObject().value(QStringLiteral("stats")).toObject();
        if (!pendingResult_.isEmpty()) {
            server_->send(pendingResult_);
            log(tr("Sent the stored result of match %1").arg(str(pendingResult_, "match")));
            pendingResult_ = {};
        }
    });
    connect(server_, &ServerClient::stateChanged, this, [this](ServerClient::State s) {
        if (s != ServerClient::State::Offline) return;
        if (phase_ == Phase::Searching || phase_ == Phase::Found || phase_ == Phase::Connecting) {
            releaseUdp();
            found_ = {};
            setPhase(Phase::Idle, tr("Lost the server connection"));
        }
    });
    connect(udp_, &UdpRendezvous::punchDone, this, &MatchController::onPunchDone);
    // UDP from here that never reaches the server (a firewall, a VPN, a network that blocks it): the match goes
    // through the server's connection instead, and so do the next ones until a hello gets its answer again
    connect(udp_, &UdpRendezvous::helloAcked, this, [this] {
        if (!udpBlocked_) return;
        udpBlocked_ = false;
        log(tr("The server answers on UDP again: matches go the usual way"));
    });
    connect(udp_, &UdpRendezvous::helloTimedOut, this, [this] {
        if (!udpBlocked_)
            log(tr("The server did not answer on UDP (is UDP port %1 blocked by a firewall or a VPN?): matches go "
                   "through the server's connection instead").arg(cfg::gamePort()));
        udpBlocked_ = true;
        if (phase_ == Phase::Found || phase_ == Phase::Connecting) requestTunnel(str(found_, "match"));
    });

    parkTimer_.setSingleShot(true);
    connect(&parkTimer_, &QTimer::timeout, this, [this] {
        if (phase_ == Phase::Reporting) finishMatch();
    });
    keepaliveTimer_.setInterval(15000);
    connect(&keepaliveTimer_, &QTimer::timeout, this, &MatchController::sendKeepaliveHello);
    // a search held for practice goes out after this long anyway (a game that never gets its practice fight up)
    holdTimer_.setSingleShot(true);
    holdTimer_.setInterval(qEnvironmentVariableIntValue("MK3D_TEST_HOLD_SECS") > 0
                               ? qEnvironmentVariableIntValue("MK3D_TEST_HOLD_SECS") * 1000
                               : 60000);
    connect(&holdTimer_, &QTimer::timeout, this,
            [this] { releaseHeldJoin(tr("no practice fight after %1 s").arg(holdTimer_.interval() / 1000)); });
    finishTimeout_.setSingleShot(true);
    connect(&finishTimeout_, &QTimer::timeout, this, [this] {
        if (phase_ != Phase::Finishing) return;
        closeFeed();
        closeWatchFeed();
        setPhase(Phase::Idle, finishText_.isEmpty() ? tr("Match over") : finishText_);
    });
    // a watched match whose game never got into it (the players' feed never came): parked after this
    watchTimeout_.setSingleShot(true);
    connect(&watchTimeout_, &QTimer::timeout, this, [this] {
        if (phase_ == Phase::Watching) endWatch(tr("The watched match never came through"));
    });
    // the players' match ended early, maybe before both their games met: the watching game would wait for that
    // meeting at its select screen (two minutes, its picture still), so it parks
    watchEndTimeout_.setSingleShot(true);
    connect(&watchEndTimeout_, &QTimer::timeout, this, [this] {
        if (phase_ == Phase::Watching && !watchInMatch_) endWatch(tr("The watched match ended before it got going"));
    });
    startTimeout_.setSingleShot(true);
    connect(&startTimeout_, &QTimer::timeout, this, [this] {
        if (phase_ == Phase::Starting) {
            log(tr("The game did not start the match within %1 s.").arg(startTimeout_.interval() / 1000));
            reportResult({{QStringLiteral("outcome"), QStringLiteral("error")}});
        }
    });
    // a game that takes its start leaves its hold point at once (status "starting"): one still there a few seconds after
    // never got it (its command file held by another program, a start refused while it was getting there and its
    // "ready" read again over it). Its players saw its menu, or a black screen, and closed it: a lost set (2026-11-23).
    // The start goes out again, a few times; the game ignores a start for the match it already took.
    startCheck_.setInterval(4000);
    connect(&startCheck_, &QTimer::timeout, this, [this] {
        if (phase_ != Phase::Starting || sentStart_.isEmpty() || !game_ || !game_->isRunning()) {
            startCheck_.stop();
            return;
        }
        if (!game_->isReady() || game_->commandWaiting()) return;  // taken, or still on its way to the game
        if (startResends_ >= 5) {
            startCheck_.stop();
            return;
        }
        ++startResends_;
        log(tr("The game is still at its hold point: its match's start goes out again (%1)").arg(startResends_));
        game_->command(sentStart_);
    });
    // the game's own online menu (docs/PROTOCOL.md 3.6): ui.json and ask.txt in the player's own game's session folder,
    // owned here, beside the matches it drives, so no page needs to know of it
    bridge_ = new MenuBridge(server_, this, this);
}

MatchController::~MatchController() = default;

namespace {
QString gameName(const QString& gameId) {
    const Game* g = GameData::instance().game(gameId);
    return !g ? gameId : g->shortName.isEmpty() ? g->title : g->shortName;
}

// How a game ended by itself, from the last lines of its log (runtime patches 0027 and 0029): "crash", "asked to leave
// N" (it wanted its console's dashboard, as after a disc error), "shut down", "relaunched", "window closed" (a clean end
// the game said nothing about), "ended from outside" (no last line at all: killed, or its PC's doing)
QString exitReason(const QString& sessionDir) {
    QFile file(QDir(sessionDir).filePath(QStringLiteral("game.log")));
    QList<QByteArray> lines;
    if (file.open(QIODevice::ReadOnly)) {
        if (file.size() > 65536) file.seek(file.size() - 65536);
        lines = file.readAll().split('\n');
    }
    qsizetype end = lines.size();  // its last "Exit (" line: what the game wrote just before it says why
    for (qsizetype i = lines.size() - 1; i >= 0; --i) {
        if (lines[i].contains("Exit (")) {
            end = i;
            break;
        }
    }
    static const QRegularExpression leave(QStringLiteral("asked to leave \\(HalReturnToFirmware (\\d+)\\)"));
    for (qsizetype i = end - 1; i >= 0 && i >= end - 80; --i) {
        const QString l = QString::fromLatin1(lines[i]);
        if (l.contains(QLatin1String("crash: "))) return QStringLiteral("crash");
        if (const QRegularExpressionMatch m = leave.match(l); m.hasMatch())
            return QStringLiteral("asked to leave %1").arg(m.captured(1));
        if (l.contains(QLatin1String("asked to shut down"))) return QStringLiteral("shut down");
        if (l.contains(QLatin1String("relaunching into"))) return QStringLiteral("relaunched");
    }
    return end < lines.size() ? QStringLiteral("window closed") : QStringLiteral("ended from outside");
}

// A log line as a desync report carries it: printable, no IP address, no user folder, 200 characters at most
QString reportLine(const QByteArray& raw) {
    static const QRegularExpression ip(QStringLiteral("\\b\\d{1,3}(\\.\\d{1,3}){3}\\b"));
    static const QRegularExpression home(QStringLiteral("([A-Za-z]:\\\\Users\\\\)[^\\\\]+"));
    QString l = QString::fromLatin1(raw).trimmed();
    l.replace(QRegularExpression(QStringLiteral("[^\\x20-\\x7E]")), QStringLiteral("?"));
    l.replace(ip, QStringLiteral("x.x.x.x"));
    l.replace(home, QStringLiteral("\\1*"));
    return l.left(200);
}

// What a desync report says of a game's log (PROTOCOL.md 1.13.1): the PC (Windows, processor, the game's executable)
// from the log's start, then the last match's lines from its start (the link's "start" line): the picks, the setup
// both games agreed on (or did not), the check that failed and its detail (where the two games parted, the words that
// differ); the per-second stats left out, 36 lines at most: every line from the failed check's on (28 at most), then
// as many of the match's first lines as fit
QStringList desyncLines(const QString& sessionDir) {
    QFile file(QDir(sessionDir).filePath(QStringLiteral("game.log")));
    if (!file.open(QIODevice::ReadOnly)) return {};
    QStringList out;
    for (const QByteArray& raw : file.read(16384).split('\n')) {
        if (raw.contains("] OS: ") || raw.contains("] CPU: ") || raw.contains("] Game: default.xbe"))
            out << reportLine(raw);
    }
    file.seek(std::max<qint64>(0, file.size() - 262144));
    const QList<QByteArray> tail = file.readAll().split('\n');
    qsizetype start = tail.size();
    for (qsizetype i = tail.size() - 1; i >= 0; --i) {
        if (tail[i].contains("link: start ")) {
            start = i;
            break;
        }
    }
    static const QRegularExpression stats(QStringLiteral("netplay: frame \\d+: "));
    QStringList match;
    for (qsizetype i = start; i < tail.size(); ++i) {
        const QByteArray& raw = tail[i];
        const bool wanted = raw.contains("netplay:") || raw.contains("link:") || raw.contains("autopilot: this player") ||
                            raw.contains("picked character") || raw.contains("error:") || raw.contains("warning:");
        if (wanted && !stats.match(QString::fromLatin1(raw)).hasMatch()) match << reportLine(raw);
    }
    constexpr qsizetype kLines = 36, kFromCheck = 28;
    qsizetype check = -1;
    for (qsizetype i = 0; i < match.size(); ++i) {
        if (match[i].contains(QLatin1String("DESYNC at frame"))) {
            check = i;
            break;
        }
    }
    if (check >= 0 && match.size() > kLines) {
        const QStringList from = match.mid(check, kFromCheck);
        match = match.mid(0, std::min(check, kLines - from.size())) + from;
    } else if (match.size() > kLines) {
        match = match.mid(0, 22) + match.mid(match.size() - 14);
    }
    return out + match;
}

// A game log's last lines as a report carries them: what a game that ended before its match started said last
QStringList lastLines(const QString& sessionDir, int n) {
    QFile file(QDir(sessionDir).filePath(QStringLiteral("game.log")));
    if (!file.open(QIODevice::ReadOnly)) return {};
    file.seek(std::max<qint64>(0, file.size() - 16384));
    QStringList out;
    for (const QByteArray& raw : file.readAll().split('\n'))
        if (!raw.trimmed().isEmpty()) out << reportLine(raw);
    return out.mid(std::max<qsizetype>(0, out.size() - n));
}

// A game that never got to its hold point says where it stood (link.cpp WatchBoot: the frames it ran, then every
// thread's stack, the main thread's first): that line and up to n after it, none when it never said
QStringList bootLines(const QString& sessionDir, int n) {
    QFile file(QDir(sessionDir).filePath(QStringLiteral("game.log")));
    if (!file.open(QIODevice::ReadOnly)) return {};
    const QByteArray text = file.read(4 << 20);
    const qsizetype at = text.indexOf("link: not at the hold point");
    if (at < 0) return {};
    QStringList out;
    for (const QByteArray& raw : text.mid(text.lastIndexOf('\n', at) + 1).split('\n')) {
        if (raw.trimmed().isEmpty()) continue;
        out << reportLine(raw);
        if (out.size() >= n) break;
    }
    return out;
}

// The game files' contents: every file's bytes hashed once in the background (Windows' background mode, behind any
// game's loading) and kept in the data folder with each file's size and time (game-files-<game>.txt), so a later run
// hashes only what changed. Copies whose names and sizes match can still differ inside (a modded or badly dumped
// fighter file), and two such copies play two different games: their matches part.
struct Contents {
    QMutex lock;
    QHash<QString, QString> hash;  // by game: the hash of every file's name and contents
    QSet<QString> started;
    // the hashing threads, stopped and waited for as the launcher closes (shutdown): one still reading when the
    // program's statics go away would use them after
    QList<QPointer<QThread>> workers;
    std::atomic<bool> stop{false};
};
Contents& contents() {
    static Contents c;
    return c;
}

void hashGameFiles(const QString& gameId, const QString& assets) {
    winutil::backgroundMode(true);
    const QString cacheFile = QDir(paths::dataDir()).filePath(QStringLiteral("game-files-%1.txt").arg(gameId));
    QHash<QString, QStringList> cache;  // name -> name, size, time, sha1
    {
        QFile f(cacheFile);
        if (f.open(QIODevice::ReadOnly)) {
            for (const QByteArray& raw : f.readAll().split('\n')) {
                const QStringList parts = QString::fromUtf8(raw.trimmed()).split(QLatin1Char('|'));
                if (parts.size() == 4) cache.insert(parts[0], parts);
            }
        }
    }
    QStringList named, lines;
    QDirIterator it(assets, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        if (contents().stop.load(std::memory_order_relaxed)) break;
        it.next();
        const QFileInfo fi = it.fileInfo();
        const QString name = QDir(assets).relativeFilePath(it.filePath()).toLower();
        const QString size = QString::number(fi.size()), time = QString::number(fi.lastModified().toMSecsSinceEpoch());
        QString sha;
        if (const auto c = cache.constFind(name); c != cache.constEnd() && (*c)[1] == size && (*c)[2] == time) {
            sha = (*c)[3];
        } else {
            QFile f(it.filePath());
            if (!f.open(QIODevice::ReadOnly)) continue;
            QCryptographicHash h(QCryptographicHash::Sha1);
            bool read = true;
            while (read && !f.atEnd()) {  // a megabyte at a time, so a close never waits on a whole large file
                if (contents().stop.load(std::memory_order_relaxed)) break;
                const QByteArray chunk = f.read(1 << 20);
                read = !chunk.isEmpty();
                h.addData(chunk);
            }
            if (!read || !f.atEnd()) continue;
            sha = QString::fromLatin1(h.result().toHex());
        }
        named << name + QLatin1Char('|') + sha;
        lines << QStringList{name, size, time, sha}.join(QLatin1Char('|'));
    }
    if (contents().stop.load(std::memory_order_relaxed)) return;  // the launcher is closing: the next run goes on
    named.sort();
    lines.sort();
    winutil::writeFileAtomic(cacheFile, lines.join(QLatin1Char('\n')).toUtf8() + '\n');
    const QByteArray all = QCryptographicHash::hash(named.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha1);
    winutil::backgroundMode(false);
    QMutexLocker locker(&contents().lock);
    contents().hash.insert(gameId, QString::fromLatin1(all.toHex().left(16)));
}

// once a run per game whose files are there: the launcher's start, so a match's report has them
void startHashingGameFiles(const QString& gameId) {
    const QString assets = QDir(cfg::gameFolder(gameId)).filePath(QStringLiteral("assets"));
    {
        QMutexLocker locker(&contents().lock);
        if (contents().started.contains(gameId) || !QFileInfo(assets).isDir()) return;
        contents().started.insert(gameId);
    }
    QThread* worker = QThread::create([gameId, assets] { hashGameFiles(gameId, assets); });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    {
        QMutexLocker locker(&contents().lock);
        contents().workers.append(QPointer<QThread>(worker));
    }
    worker->start(QThread::LowestPriority);
}

// the launcher is closing: the hashing threads stop at their next megabyte, and are waited for
void stopHashingGameFiles() {
    contents().stop = true;
    QList<QPointer<QThread>> workers;
    {
        QMutexLocker locker(&contents().lock);
        workers = contents().workers;
    }
    for (const QPointer<QThread>& w : workers)
        if (w) w->wait(3000);
}

// The game's files as extracted from the player's disc (its assets folder): how many, how large, a hash of their
// names and sizes, and one of their contents once the background hash is done; two copies that differ there (a modded
// disc, files left out of a smaller copy, a bad dump) play two different games. The names once a run per game.
QString gameFiles(const QString& gameId) {
    static QHash<QString, QString> known;
    QString contentsText = QStringLiteral("contents not hashed yet");
    {
        QMutexLocker locker(&contents().lock);
        if (const auto c = contents().hash.constFind(gameId); c != contents().hash.constEnd())
            contentsText = QStringLiteral("contents %1").arg(*c);
    }
    if (const auto it = known.constFind(gameId); it != known.constEnd()) return *it + QStringLiteral(", ") + contentsText;
    const QString assets = QDir(cfg::gameFolder(gameId)).filePath(QStringLiteral("assets"));
    QStringList entries;
    qint64 bytes = 0;
    QDirIterator it(assets, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        const qint64 size = it.fileInfo().size();
        bytes += size;
        entries << QStringLiteral("%1|%2").arg(QDir(assets).relativeFilePath(it.filePath()).toLower()).arg(size);
    }
    entries.sort();
    const QByteArray list = QCryptographicHash::hash(entries.join(QLatin1Char('\n')).toUtf8(), QCryptographicHash::Sha1);
    known[gameId] = QStringLiteral("Game files: %1 files, %2 bytes, names and sizes %3")
                        .arg(entries.size())
                        .arg(bytes)
                        .arg(QString::fromLatin1(list.toHex().left(16)));
    return known[gameId] + QStringLiteral(", ") + contentsText;
}
}  // namespace

// A game that crashed: an exception's exit code (0x8... or 0xC...; never the launcher's own kill, 0xF291, nor a
// process ended from outside, 0xFFFFFFFF), or any other failure whose log ends with the crash line the game writes
// (runtime app/main.cpp LogCrashLine: the exception, where as a module and offset, the thread). The server logs it
// with the player, so a crash many players have shows up as one.
void MatchController::watchForCrash(GameProcess* g, const QString& during) {
    // the phase as the game went: its "exited" status comes before the exit, and onGameStatus moves the match on
    auto phaseAtExit = std::make_shared<Phase>(phase_);
    connect(g, &GameProcess::statusChanged, this, [this, phaseAtExit](const QString& line) {
        if (line.endsWith(QLatin1String("exited"))) *phaseAtExit = phase_;
    });
    connect(g, &GameProcess::exited, this, [this, g, during, phaseAtExit](int exitCode, bool) {
        const quint32 code = quint32(exitCode);
        QString line;
        bool hang = false;
        if (code != 0 && code != 0xFFFFFFFFu) {
            QFile file(QDir(g->sessionDir()).filePath(QStringLiteral("game.log")));
            if (file.open(QIODevice::ReadOnly)) {
                if (file.size() > 65536) file.seek(file.size() - 65536);
                const QList<QByteArray> lines = file.readAll().split('\n');
                for (auto it = lines.crbegin(); it != lines.crend() && line.isEmpty(); ++it) {
                    const qsizetype at = it->indexOf("crash: ");
                    if (at >= 0) line = QString::fromLatin1(it->mid(at + 7)).trimmed();
                }
                // a game whose window stopped answering (runtime main.cpp WatchWindow), ended from outside or by
                // this launcher (0xF291): a hang, which the player saw as a crash
                for (auto it = lines.crbegin(); it != lines.crend() && line.isEmpty() && !hang; ++it)
                    hang = it->contains("hang: ");
            }
            if (code == 0xF291u && !hang) line.clear();
        }
        const bool exception = code >= 0x80000000u && code != 0xFFFFFFFFu;
        if (!exception && line.isEmpty() && !hang) return;
        // "C0000005 at MKA.exe+1A2B3C on a game thread": where it happened, after its code
        QString where = hang && line.isEmpty() ? QStringLiteral("hang: the game window stopped answering")
                                               : line.section(QStringLiteral(" at "), 1);
        if (where.isEmpty()) where = line;
        where.replace(QRegularExpression(QStringLiteral("[^\\x20-\\x7E]")), QStringLiteral("?"));
        const QString hex = QString::number(code, 16).toUpper();
        const QString what = during.isEmpty()
                                 ? QString::fromLatin1(QMetaEnum::fromType<Phase>().valueToKey(int(*phaseAtExit)))
                                 : during;
        log(tr("The game crashed (%1%2)").arg(hex, where.isEmpty() ? QString() : QStringLiteral(" at ") + where));
        if (!server_->isLoggedIn()) return;
        server_->send({{QStringLiteral("type"), QStringLiteral("crash_report")},
                       {QStringLiteral("game"), g->gameId()},
                       {QStringLiteral("code"), hex},
                       {QStringLiteral("where"), where.left(150)},
                       {QStringLiteral("during"), what.left(40)}});
    });
}

bool MatchController::prepareStaleCode() {
    if (!prepQueue_.isEmpty()) return true;
    // not a game running already (a search started first): it builds its own code, behind its own window
    const auto running = [this](const QString& id) {
        return (game_ && game_->isRunning() && game_->gameId() == id) || (solo_ && solo_->gameId() == id);
    };
    for (const Game& g : GameData::instance().games())
        if (!running(g.id) && GameProcess::codeStale(cfg::gameExe(g.id))) prepQueue_ << g.id;
    if (prepQueue_.isEmpty()) return false;
    prepTotal_ = int(prepQueue_.size());
    prepFailed_.clear();
    log(tr("New executables: building the code again for %1").arg(prepQueue_.join(QStringLiteral(", "))));
    prepareNext();
    return true;
}

void MatchController::prepareNext() {
    while (!prepQueue_.isEmpty()) {
        const QString id = prepQueue_.first();
        auto* g = new GameProcess(id, 1, this);
        g->setArgs({QStringLiteral("--prepare")});
        watchForCrash(g, QStringLiteral("preparing"));
        QString err;
        if (!g->start(cfg::gameExe(id), &err, false)) {
            log(tr("Preparing %1: %2").arg(gameName(id), err));
            delete g;
            prepFailed_ << gameName(id);
            prepQueue_.removeFirst();
            continue;
        }
        connect(g, &GameProcess::exited, this, [this, g, id](int code, bool crashed) {
            g->deleteLater();
            if (prepQueue_.isEmpty() || prepQueue_.first() != id) return;  // shut down meanwhile
            prepQueue_.removeFirst();
            if (code == 0 && !crashed) {
                log(tr("%1 is ready for this version").arg(gameName(id)));
            } else {
                log(tr("Preparing %1 did not finish (exit code %2): its next start does it").arg(gameName(id)).arg(code));
                prepFailed_ << gameName(id);
            }
            prepareNext();
        });
        const int n = prepTotal_ - int(prepQueue_.size()) + 1;
        emit codePrepChanged(tr("Preparing %1 for this version (%2 of %3), its window shows how far it is: it can be "
                                "played once that is done.")
                                 .arg(gameName(id)).arg(n).arg(prepTotal_),
                             false);
        return;
    }
    emit codePrepChanged(prepFailed_.isEmpty()
                             ? tr("The games are ready for this version.")
                             : tr("Preparing %1 did not finish: it is done on its next start.")
                                   .arg(prepFailed_.join(QStringLiteral(", "))),
                         true);
    emit gameStatusChanged(gameStatus());  // an update offer or install waiting for this goes on
}

bool MatchController::codeReady(const QString& gameId, QString* error) const {
    if (!prepQueue_.contains(gameId)) return true;
    if (error)
        *error = prepQueue_.first() == gameId
                     ? tr("%1 is being prepared for this version (its window shows how far it is): it can be played "
                          "once that is done.").arg(gameName(gameId))
                     : tr("%1 is prepared for this version next, after %2: it can be played once that is done.")
                           .arg(gameName(gameId), gameName(prepQueue_.first()));
    return false;
}

void MatchController::log(const QString& text) {
    applog::write(QStringLiteral("match: ") + text);
    emit logLine(text);
}

void MatchController::setPhase(Phase p, const QString& text) {
    if (p == Phase::Idle && solo_ && !soloFrozen_) p = Phase::Solo;  // nothing online: the single-player game's
    phase_ = p;
    phaseText_ = text;
    if (p != Phase::Searching) {
        keepaliveTimer_.stop();
        heldJoin_ = {};  // no search any more: nothing held for it
        holdTimer_.stop();
    }
    if (tunnel_ && p != Phase::Found && p != Phase::Connecting && p != Phase::Starting && p != Phase::Playing &&
        p != Phase::Reporting && p != Phase::Finishing)
        closeTunnel();  // no match of this player's any more
    log(text);
    emit phaseChanged(p, text);
    if (p == Phase::Idle) sendSeriesReady();
    maybeBackToSolo();
    if (p == Phase::Searching) {
        practiceAfterSeries_.clear();  // the search brings its own practice
        searchAfterSeries_ = false;
        maybeStartPractice();
    }
    if (p == Phase::Idle) startWatch();  // a lobby match waiting to be watched
    maybeCloseIdleGame();
    maybeSearchAfterSeries();
    maybePracticeAfterSeries();
}

void MatchController::freezeSolo() {
    if (!solo_ || soloFrozen_) return;
    soloHidden_.clear();
    soloFrozen_ = true;
    const QString what = soloPractice_ ? tr("practice") : soloVersus_ ? tr("versus") : tr("single player");
    if (!winutil::freezeProcess(solo_->pid(), &soloHidden_)) log(tr("Standby: %1 could not be frozen").arg(what));
    log(tr("Standby: %1 set aside for the match").arg(what));
}

void MatchController::thawSolo() {
    if (!solo_ || !soloFrozen_) return;
    soloFrozen_ = false;
    winutil::thawProcess(solo_->pid(), soloHidden_);
    soloHidden_.clear();
}

void MatchController::freezeGame() {
    if (!game_ || gameFrozen_ || !game_->isRunning()) return;
    gameHidden_.clear();
    gameFrozen_ = true;
    winutil::freezeProcess(game_->pid(), &gameHidden_);
}

void MatchController::thawGame() {
    if (!game_ || !gameFrozen_) return;
    gameFrozen_ = false;
    winutil::thawProcess(game_->pid(), gameHidden_);
    gameHidden_.clear();
}

// Standby: once nothing more is to be played online (the match is over and no rematch or set's next match follows,
// or it was cancelled before it started), the match's game is frozen at its hold point for the next one and single
// player runs on where it stood.
void MatchController::maybeBackToSolo() {
    if (!soloFrozen_ || !solo_) return;
    if (phase_ != Phase::Idle && phase_ != Phase::Searching) return;
    const QString state = str(series_, "state");
    if (state == QLatin1String("between") || state == QLatin1String("playing")) return;
    thawSolo();
    log(soloPractice_ ? tr("Standby: back to practice") : tr("Standby: back to single player"));
    if (phase_ == Phase::Idle) setPhase(Phase::Solo, soloPractice_ ? tr("Practicing") : soloVersus_ ? tr("Playing versus") : tr("Playing single player"));
    // in front while the match's game still runs: taking the foreground from a frozen window would wait on it for ever
    emit soloResumed();
    freezeGame();
}

void MatchController::seriesReady(bool ready, const QString& choice) {
    if (series_.isEmpty()) return;
    wantNext_ = ready;
    nextChoice_ = choice;
    if (!ready) {
        server_->send({{QStringLiteral("type"), QStringLiteral("series_ready")},
                       {QStringLiteral("series"), str(series_, "series")},
                       {QStringLiteral("ready"), false}});
        return;
    }
    sendSeriesReady();
}

// the next match of the series is asked for once this launcher is idle: the game is back at its hold point and has
// let go of the game port
void MatchController::sendSeriesReady() {
    if (!wantNext_ || phase_ != Phase::Idle || series_.isEmpty() || str(series_, "state") != QLatin1String("between") ||
        !server_->isLoggedIn())
        return;
    // a player's game away from its online menu is never started into a match: ready once it is back there
    if (gameAway()) return;
    wantNext_ = false;
    server_->send({{QStringLiteral("type"), QStringLiteral("series_ready")},
                   {QStringLiteral("series"), str(series_, "series")},
                   {QStringLiteral("ready"), true},
                   {QStringLiteral("choice"), nextChoice_}});
}

bool MatchController::gameAtSelect() const {
    return game_ && game_->isRunning() && game_->isReady() &&
           GameProcess::parseKeys(game_->status()).value(QStringLiteral("at")) == QLatin1String("select");
}

bool MatchController::choiceInGame() const {
    return !askedKey_.isEmpty() && str(series_, "state") == QLatin1String("between") && game_ && game_->isRunning();
}

// A ranked set's next match is already agreed: its players get this long on the game's after-match menu, then it is
// a rematch (the server's own time for the next match is the backstop). In Kasual the menu counts the server's time
// for the rematch down, and the series ends when it runs out.
static constexpr int kRankedChoiceSeconds = 15;

// The after-match menu in the game (REMATCH, CHARACTER SELECT, MAIN MENU: the game's `ask`), once for each match of
// the series, and again with what the other player took. CHARACTER SELECT is this player's to take when the server
// says so (`can_select`: its rule, the last match's loser).
void MatchController::askInGame() {
    if (str(series_, "state") != QLatin1String("between") || !game_ || !game_->isRunning()) return;
    const QString key = str(series_, "series") + QLatin1Char('/') +
                        QString::number(series_.value(QStringLiteral("played")).toInt());
    const bool ranked = series_.value(QStringLiteral("ranked")).toBool();
    if (askedKey_ != key) {
        askedKey_ = key;
        askedSecs_ = ranked ? kRankedChoiceSeconds : qMax(5, series_.value(QStringLiteral("seconds_left")).toInt() - 2);
        // tests: MK3D_TEST_GAME_CHOICE=rematch,select,leave,none: what the game's menu takes by itself, match after
        // match (the last one repeats; none: nothing, as a player who does not answer)
        const QStringList test = qEnvironmentVariable("MK3D_TEST_GAME_CHOICE").split(QLatin1Char(','), Qt::SkipEmptyParts);
        askedTest_ = test.isEmpty() ? QString() : test.value(qMin(asks_, int(test.size()) - 1));
        asks_++;
        log(tr("The after-match menu is up in the game"));
    }
    const QString them = series_.value(QStringLiteral("them_ready")).toBool() ? str(series_, "them_choice") : QString();
    QString line = QStringLiteral("ask id=%1 select=%2 secs=%3 opponent=%4 ranked=%5")
                       .arg(key)
                       .arg(series_.value(QStringLiteral("can_select")).toBool() ? 1 : 0)
                       .arg(askedSecs_)
                       .arg(str(series_, "opponent"))
                       .arg(ranked ? 1 : 0);
    // the other has no say (a ranked winner): their ready is only "there", the menu says they wait for this choice
    if (!series_.value(QStringLiteral("them_can_choose")).toBool(true)) line += QStringLiteral(" waits=1");
    else if (!them.isEmpty()) line += QStringLiteral(" them=") + them;
    // the scoreboard over the menu: both names, the series' wins so far (a ranked set: and what wins it)
    line += QStringLiteral(" me=%1 wins=%2-%3 need=%4")
                .arg(server_->accountName())
                .arg(series_.value(QStringLiteral("you")).toInt())
                .arg(series_.value(QStringLiteral("them")).toInt())
                .arg(series_.value(QStringLiteral("need")).toInt());
    // no say (a ranked set's winner, App._may_choose): REMATCH and CHARACTER SELECT greyed while the other chooses
    const bool choose = !series_.contains(QStringLiteral("can_choose")) || series_.value(QStringLiteral("can_choose")).toBool();
    if (!str(series_, "lobby").isEmpty()) line += QStringLiteral(" private=1");  // a private match's: named so over it
    if (!choose) line += QStringLiteral(" choose=0");
    else if (ranked) line += QStringLiteral(" default=rematch");
    if (!askedTest_.isEmpty()) line += QStringLiteral(" test=") + askedTest_;
    if (line == askedLine_) return;
    askedLine_ = line;
    game_->command(line);
}

void MatchController::onGameChoice(const QString& choice) {
    if (askedKey_.isEmpty() || choiceSentKey_ == askedKey_ || str(series_, "state") != QLatin1String("between")) return;
    if (choice == QLatin1String("leave")) {
        choiceSentKey_ = askedKey_;
        log(tr("Leaving the series (MAIN MENU, in the game)"));
        seriesReady(false);
    } else if (choice == QLatin1String("rematch") || choice == QLatin1String("select")) {
        if (!series_.value(QStringLiteral("can_choose")).toBool(true)) return;  // no say: already there (see series)
        choiceSentKey_ = askedKey_;
        log(choice == QLatin1String("rematch") ? tr("Chosen in the game: REMATCH") : tr("Chosen in the game: CHARACTER SELECT"));
        seriesReady(true, choice);
    }
}

int MatchController::searchSeconds() const {
    return searchClock_.isValid() ? static_cast<int>(searchClock_.elapsed() / 1000) : 0;
}

// as the server computes it (server/matchmaking.py max_ping_now)
int MatchController::raisedMaxPing() const {
    const int set = request_.maxPing;
    if (phase_ != Phase::Searching || pingWiden_.isEmpty() || set <= 0 || !searchClock_.isValid()) return 0;
    const double over = searchClock_.elapsed() / 1000.0 - pingWiden_.value(QStringLiteral("after")).toDouble(30);
    if (over < 0) return 0;
    const double every = qMax(1.0, pingWiden_.value(QStringLiteral("every")).toDouble(15));
    const int raised = qMin(pingWiden_.value(QStringLiteral("cap")).toInt(250),
                            set + pingWiden_.value(QStringLiteral("step")).toInt(25) * (1 + int(over / every)));
    return raised > set ? raised : 0;
}

int MatchController::serverRttMs() const { return udp_->serverRttMs() >= 0 ? udp_->serverRttMs() : server_->rttMs(); }

QString MatchController::gameStatus() const {
    if (localA_ || localB_)
        return tr("local test: 1 %1 / 2 %2").arg(localA_ ? localA_->status() : QStringLiteral("-"),
                                                 localB_ ? localB_->status() : QStringLiteral("-"));
    if (solo_) return tr("single player");
    return game_ ? game_->status() : tr("not running");
}

bool MatchController::openUdp(QString* error) {
    // every interface, so a player across the internet reaches this one, even when the server runs on this PC
    const QHostAddress bind = cfg::udpLoopback() ? QHostAddress(QHostAddress::LocalHost)
                                                 : QHostAddress(QHostAddress::AnyIPv4);
    return udp_->open(static_cast<quint16>(cfg::gamePort()), bind, error);
}

void MatchController::openUdpThen(std::function<void()> next, int tries) {
    QString err;
    if (openUdp(&err)) {
        next();
        return;
    }
    if (tries <= 0) {
        log(err);
        phase_ = Phase::Found;
        decline();
        return;
    }
    const QString match = str(found_, "match");
    QTimer::singleShot(100, this, [this, next, tries, match] {
        if (str(found_, "match") != match) return;  // that match is gone meanwhile
        openUdpThen(next, tries - 1);
    });
}

QString MatchController::lanEndpoint() const {
    return QStringLiteral("%1:%2").arg(server_->localAddress().toString()).arg(cfg::gamePort());
}

// A player on the server's own network shows up with an address of that network (127.0.0.1 when it plays on the
// server's PC); from anywhere else it is reached at the server's address, on its own port.
QString MatchController::reachableFromHere(const QString& endpoint) const {
    const int colon = endpoint.lastIndexOf(QLatin1Char(':'));
    const QHostAddress addr(endpoint.left(colon));
    const QHostAddress server = server_->serverAddress();
    if (colon <= 0 || addr.isNull() || server.isLoopback()) return endpoint;  // on the server's PC: as the server sees it
    const auto local = [](const QHostAddress& a) { return a.isPrivateUse() || a.isLinkLocal(); };
    if (!addr.isLoopback() && !(local(addr) && !local(server))) return endpoint;
    return server.toString() + endpoint.mid(colon);
}

QString MatchController::opponentName() const {
    const QJsonObject opp = found_.value(QStringLiteral("opponent")).toObject();
    return opp.isEmpty() ? tr("opponent") : str(opp, "name");
}

GameProcess* MatchController::ensureGame(const QString& gameId, QString* error) {
    closeWhenIdle_ = false;  // wanted again before a lobby left could close it
    leaveQuit_ = false;
    // one game runs at a time: while single player runs, only an accepted match (which freezes it) brings this one
    if (solo_ && !soloFrozen_) {
        if (error) *error = tr("Close your single-player game first.");
        return nullptr;
    }
    if (phase_ == Phase::Finishing) {
        if (error) *error = tr("Your game is still playing the last match's ending: a moment.");
        return nullptr;
    }
    if (playerSession() && !playerGameRunning()) {
        if (error) *error = tr("Your game is closed: start it with PLAY ONLINE.");
        return nullptr;
    }
    if (playerGameRunning()) {  // the player's own game is the only one: never another beside it, never closed for one
        if (game_->gameId() == gameId) return game_;
        if (error) *error = tr("Your game is %1: this is a %2 match.").arg(game_->gameId(), gameId);
        return nullptr;
    }
    if (game_ && game_->isRunning() && game_->gameId() == gameId) {  // it built its own code, if it had to
        if (gameFrozen_) {
            thawGame();
            showWhenReady_ = soloFrozen_;
            if (game_->isReady()) emit gameShown();  // at its hold point: up at once
        }
        return game_;
    }
    if (!codeReady(gameId, error)) return nullptr;
    if (game_) {
        thawGame();  // a frozen game would not see its quit command
        game_->quit();
        game_->deleteLater();
        game_ = nullptr;
    }
    showWhenReady_ = soloFrozen_;
    auto* g = new GameProcess(gameId, 1, this);
    watchForCrash(g);  // first: it says what was going on before onGameExited moves the match on
    connect(g, &GameProcess::statusChanged, this, &MatchController::onGameStatus);
    connect(g, &GameProcess::exited, this, &MatchController::onGameExited);
    if (!g->start(cfg::gameExe(gameId), error)) {
        delete g;
        return nullptr;
    }
    game_ = g;
    gamePlayed_ = false;
    gamePlayedKey_.clear();
    log(tr("Game %1 starting (session %2)").arg(gameId, g->sessionDir()));
    return game_;
}

bool MatchController::needsFreshGame(const QJsonObject& found) const {
    // the player's own game has played whatever the player played in it (single player, its side modes): only one
    // started again for this match, or the same mode's last match against the same opponent, is fresh enough
    const bool player = playerGameRunning();
    if (!game_ || !game_->isRunning() || (!gamePlayed_ && !player) || game_->gameId() != str(found, "game")) return false;
    const QString mode = str(found, "mode");
    if (mode != QLatin1String("puzzle") && mode != QLatin1String("chess") && mode != QLatin1String("motor"))
        return false;
    if (player && playerFresh_) return false;
    const QString opponent = str(found.value(QStringLiteral("opponent")).toObject(), "name");
    return opponent.isEmpty() || gamePlayedKey_ != mode + QLatin1Char('|') + opponent;
}

GameProcess* MatchController::matchGame(const QJsonObject& found, QString* error) {
    const QString gameId = str(found, "game");
    if (playerGameRunning()) {
        // a queue match is answered in the game's menu first: it starts again once accepted (accept()), not before
        const bool beforeAccept = found.value(QStringLiteral("accept_required")).toBool() && !accepting_;
        if (beforeAccept || !needsFreshGame(found) || !codeReady(gameId, nullptr)) return ensureGame(gameId, error);
        // the player's game quits and starts again, straight to its online menu (MK3D_ONLINE_OPEN), where it says
        // `ready` and takes the start; the player stays in the search, set or lobby meanwhile
        log(tr("Your game starts again for this %1 match: it has played other things since it started").arg(str(found, "mode")));
        GameProcess* old = game_;
        game_ = nullptr;
        disconnect(old, nullptr, this, nullptr);  // its going is not this match's end
        connect(old, &GameProcess::exited, old, &QObject::deleteLater);
        old->quit();
        GameProcess* g = launchPlayerGame(gameId, true, error);
        if (g) {
            playerFresh_ = true;
            if (lobbyGame_ == old) lobbyGame_ = g;
        } else {
            emit playerGameChanged(false);
        }
        return g;
    }
    if (needsFreshGame(found) && codeReady(gameId, nullptr)) {
        GameProcess* old = game_;
        const bool lobby = lobbyGame_ == old;
        log(tr("A fresh game for this %1 match: the open one has played another match").arg(str(found, "mode")));
        thawGame();  // a frozen game would not see its quit
        game_ = nullptr;
        disconnect(old, nullptr, this, nullptr);  // its going is not this match's end
        connect(old, &GameProcess::exited, old, &QObject::deleteLater);
        old->quit();
        GameProcess* g = ensureGame(gameId, error);
        if (g && lobby) lobbyGame_ = g;
        return g;
    }
    return ensureGame(gameId, error);
}

bool MatchController::prepareGame(const QString& gameId, QString* error) {
    GameProcess* g = ensureGame(gameId, error);
    if (g) lobbyGame_ = g;
    return g != nullptr;
}

bool MatchController::playerGameRunning() const { return game_ && game_->menus() && game_->isRunning(); }

bool MatchController::gameOpen() const {
    if (playerGameRunning()) return true;
    for (const GameProcess* g : {solo_, localA_, localB_})
        if (g && g->isRunning()) return true;
    return false;
}

bool MatchController::playerSession() const { return playerSession_ && !cfg::devOnlinePages(); }

bool MatchController::gameAway() const { return playerGameRunning() && game_->isAway(); }

GameProcess* MatchController::launchPlayerGame(const QString& gameId, bool openOnline, QString* error) {
    auto* g = new GameProcess(gameId, 1, this);
    g->setMenus(true);
    if (openOnline) g->setEnv(QStringLiteral("MK3D_ONLINE_OPEN"), QStringLiteral("1"));
    // practice in it shows the player's own rank badge, as practice started from the launcher does (mk3d/ranks.h)
    if (const QString rank = ownRankKey(gameId); !rank.isEmpty()) g->setEnv(QStringLiteral("MK3D_PLAYER_RANK"), rank);
    watchForCrash(g);  // first: it says what was going on before onGameExited moves the match on
    connect(g, &GameProcess::statusChanged, this, &MatchController::onGameStatus);
    connect(g, &GameProcess::exited, this, &MatchController::onGameExited);
    connect(g, &GameProcess::exited, this, [this, g] {
        if (game_ == g) emit playerGameChanged(false);
    });
    if (!g->start(cfg::gameExe(gameId), error)) {
        delete g;
        return nullptr;
    }
    game_ = g;
    gamePlayed_ = false;
    gamePlayedKey_.clear();
    playerFresh_ = false;
    playerState_ = g->state();
    log(tr("Your game %1 is starting (session %2)").arg(gameId, QDir::toNativeSeparators(g->sessionDir())));
    emit gameStatusChanged(gameStatus());
    return g;
}

bool MatchController::startPlayerGame(const QString& gameId, QString* error) {
    playerSession_ = true;
    if (playerGameRunning()) {
        if (game_->gameId() == gameId) return true;
        if (error) *error = tr("Your game is already open: close it first.");
        return false;
    }
    if (solo_ || localA_ || localB_) {
        if (error) *error = tr("Close the game that is open first.");
        return false;
    }
    if (phase_ != Phase::Idle) {
        if (error) *error = tr("Busy: %1").arg(phaseText_);
        return false;
    }
    if (!codeReady(gameId, error)) return false;
    if (game_) {  // the old pages' match game, or one that ended: the player's game takes its place
        disconnect(game_, nullptr, this, nullptr);
        if (game_->isRunning()) {
            connect(game_, &GameProcess::exited, game_, &QObject::deleteLater);
            game_->quit();
        } else {
            game_->deleteLater();
        }
        game_ = nullptr;
    }
    lobbyGame_ = nullptr;
    closeWhenIdle_ = false;
    if (!launchPlayerGame(gameId, false, error)) return false;
    emit playerGameChanged(true);
    return true;
}

// The player closed the game's online menu (status `ready` to `away`): nothing starts in the game from where they
// went. A search stops, a match found or on its way is called off (a queue match: the search with it), a match whose
// start the game never took is reported as left. A lobby's Ready is taken back by MenuBridge.
void MatchController::onGameAway() {
    switch (phase_) {
    case Phase::Searching:
        log(tr("The game left its online menu: the search stops"));
        cancelSearch();
        emit notice(tr("You left the online menu, so the search stopped."));
        break;
    case Phase::Found:
    case Phase::Connecting:
        log(tr("The game left its online menu: the match found is called off"));
        if (found_.value(QStringLiteral("accept_required")).toBool()) cancelSearch();
        else decline();
        emit notice(tr("You left the online menu, so the match was called off."));
        break;
    case Phase::Starting:
        log(tr("The game left its online menu before it took the match's start: the match is left"));
        startCheck_.stop();
        sentStart_.clear();
        pendingStart_.clear();
        reportResult({{QStringLiteral("outcome"), QStringLiteral("left")},
                      {QStringLiteral("exit"), QStringLiteral("left the online menu")}});
        parkTimer_.stop();  // nothing to park: the game never took the start
        go_ = {};
        found_ = {};
        closeFeed();
        setPhase(Phase::Idle, tr("Match left: the game was away from its online menu"));
        emit notice(tr("You left the online menu before the match started, so it was called off."));
        break;
    default:
        break;
    }
}

bool MatchController::findMatch(const QueueRequest& req, QString* error, bool holdForPractice) {
    if (playerSession() && !playerGameRunning()) {  // no search without the player's game
        if (error) *error = tr("Your game is closed: start it with PLAY ONLINE.");
        return false;
    }
    if (!server_->isLoggedIn()) {
        if (error) *error = tr("Sign in first.");
        return false;
    }
    if (phase_ != Phase::Idle && phase_ != Phase::Searching && phase_ != Phase::Solo) {
        if (error) *error = tr("Busy: %1").arg(phaseText_);
        return false;
    }
    // standby: single player runs on while this searches; the match's game starts once a match is accepted. Practice
    // while you wait the same way: practice alone, started with the search (maybeStartPractice), the match's game not
    // before a match is accepted
    // (the player's own game has no practice while waiting: it is the game they wait in)
    const bool practiceFirst = !solo_ && !playerSession() && !playerGameRunning() && cfg::practiceWhileWaiting();
    if (practiceFirst ? !codeReady(req.game, error) : !solo_ && !ensureGame(req.game, error)) return false;
    QString uerr;
    if (!openUdp(&uerr)) {
        if (error) *error = uerr;
        return false;
    }
    udp_->startHello(server_->serverAddress(), server_->serverUdpPort(), server_->udpToken(), QString(),
                     lanEndpoint(), 3000);
    request_ = req;
    QJsonObject msg{{QStringLiteral("type"), QStringLiteral("queue_join")},
                    {QStringLiteral("game"), req.game},
                    {QStringLiteral("mode"), req.mode},
                    {QStringLiteral("ranked"), req.ranked},
                    {QStringLiteral("region"), req.region},
                    {QStringLiteral("max_ping"), req.maxPing},
                    {QStringLiteral("strict"), req.strict},
                    {QStringLiteral("character"), req.character},
                    {QStringLiteral("delay"), req.delay},
                    {QStringLiteral("death_traps"), req.deathTraps},
                    {QStringLiteral("relay"), cfg::hideIp()},
                    {QStringLiteral("hide_always"), cfg::hideIpAlways()},
                    {QStringLiteral("link"), server_->linkType()}};
    if (serverRttMs() >= 0) msg.insert(QStringLiteral("server_rtt"), serverRttMs());
    pingWiden_ = {};
    if (holdForPractice) {
        heldJoin_ = msg;
        holdTimer_.start();
    } else {
        heldJoin_ = {};
        holdTimer_.stop();
        server_->send(msg);
    }
    searchClock_.start();
    setPhase(Phase::Searching, tr("Searching for a %1 %2 opponent...")
                                   .arg(req.ranked ? tr("ranked") : tr("Kasual"), req.mode));
    setSearchState(QStringLiteral("searching"), req.mode);
    keepaliveTimer_.start();
    if (holdForPractice) {
        log(tr("Not in the queue until your practice fight is up"));
        if (game_) checkHeldJoin(game_->status());
    }
    return true;
}

void MatchController::checkHeldJoin(const QString& status) {
    if (heldJoin_.isEmpty() || status.section(QLatin1Char(' '), 0, 0) != QLatin1String("ready")) return;
    const QHash<QString, QString> keys = GameProcess::parseKeys(status);
    if (keys.value(QStringLiteral("at")) == QLatin1String("practice") &&
        keys.value(QStringLiteral("fight")) == QLatin1String("1"))
        releaseHeldJoin(tr("the practice fight is up"));
    else if (keys.value(QStringLiteral("panel")) == QLatin1String("1"))
        releaseHeldJoin(tr("the player stays on the searching panel"));
}

void MatchController::releaseHeldJoin(const QString& why) {
    if (heldJoin_.isEmpty()) return;
    const QJsonObject msg = heldJoin_;
    heldJoin_ = {};
    holdTimer_.stop();
    if (phase_ != Phase::Searching || !server_->isLoggedIn()) return;
    server_->send(msg);
    searchClock_.start();  // the server's own clock (its ping widening) starts now
    log(tr("In the queue: %1").arg(why));
}

void MatchController::sendKeepaliveHello() {
    if (phase_ != Phase::Searching || !server_->isLoggedIn()) return;
    QString err;
    if (!udp_->isOpen() && !openUdp(&err)) return;
    udp_->startHello(server_->serverAddress(), server_->serverUdpPort(), server_->udpToken(), QString(),
                     lanEndpoint(), 2000);
}

void MatchController::cancelSearch() {
    const bool found = phase_ == Phase::Found || phase_ == Phase::Connecting;
    if (!found && phase_ != Phase::Searching) return;
    if (found) decline();  // a queue match puts this player back in the queue (decline): left just below
    const bool searching = phase_ == Phase::Searching;
    if (searching) {
        server_->send({{QStringLiteral("type"), QStringLiteral("queue_leave")}});
        releaseUdp();
    }
    // no game is left running for it: practice it opened while it waited, the match's game (unless a lobby's Ready
    // wants it); single player, or practice the player opened before, stays
    if (practiceForSearch_ && solo_ && soloPractice_) closeSolo(tr("Search cancelled: practice closed"));
    if (game_ && game_ != lobbyGame_ && game_->isRunning()) closeGame(tr("Search cancelled: the match's game closed"));
    practiceForSearch_ = false;
    if (searching) {
        setPhase(Phase::Idle, tr("Search cancelled"));
        setSearchState(QStringLiteral("cancelled"));
    }
}

void MatchController::setSearchState(const QString& state, const QString& detail) {
    searchState_ = state;
    emit searchStateChanged(state, detail);
}

void MatchController::accept() {
    if (phase_ != Phase::Found) return;
    if (solo_ && !soloFrozen_) {
        // standby: the match's game comes up. Practice while you wait is done with, closed; single player steps aside,
        // frozen, to go on where it stood after the match
        const bool practice = soloPractice_;
        if (practice) closeSolo(tr("Practice closed: the match's game starts"));
        else freezeSolo();
        QString err;
        if (!matchGame(found_, &err)) {
            log(err);
            thawSolo();
            decline();
            return;
        }
        if (practice) showWhenReady_ = true;  // in front once it is up, as practice was
    } else if (playerGameRunning() && needsFreshGame(found_)) {
        // the player's own game starts again for this side mode's match, now that it is accepted
        accepting_ = true;
        QString err;
        const bool ok = matchGame(found_, &err) != nullptr;
        accepting_ = false;
        if (!ok) {
            log(err);
            decline();
            return;
        }
    }
    server_->send({{QStringLiteral("type"), QStringLiteral("match_accept")}, {QStringLiteral("match"), str(found_, "match")}});
    setPhase(Phase::Connecting, tr("Accepted; waiting for the opponent..."));
}

// Declining a found match is not leaving the search: the server puts this player back in the queue (App._requeues,
// kept apart from that opponent a while), and the search goes on until it is cancelled (cancelSearch). A match found
// from a lobby or a series is not a search: idle.
void MatchController::decline() {
    if (phase_ != Phase::Found && phase_ != Phase::Connecting) return;
    server_->send({{QStringLiteral("type"), QStringLiteral("match_decline")}, {QStringLiteral("match"), str(found_, "match")}});
    const bool fromQueue = found_.value(QStringLiteral("accept_required")).toBool();
    found_ = {};
    if (fromQueue) {
        setPhase(Phase::Searching, tr("Match declined: searching on"));
        setSearchState(QStringLiteral("declined"));
        keepaliveTimer_.start();
        sendKeepaliveHello();
        return;
    }
    releaseUdp();
    setPhase(Phase::Idle, tr("Match declined"));
}

void MatchController::releaseUdp() { udp_->close(); }

QString MatchController::ownRankKey(const QString& gameId) const {
    if (!server_->isLoggedIn()) return {};
    // the server's title for the player's ranked Kombat rating in that game (_title_of), whatever they play; someone
    // new to it holds the ladder's first, the starting rating's
    const QJsonObject ranked = ownStats_.value(gameId).toObject().value(QStringLiteral("kombat")).toObject()
                                   .value(QStringLiteral("ranked")).toObject();
    QString title = ranked.value(QStringLiteral("title")).toString();
    if (title.isEmpty()) {
        const QJsonArray ladder = server_->welcome().value(QStringLiteral("ranks")).toArray();
        if (!ladder.isEmpty()) title = ladder.first().toObject().value(QStringLiteral("title")).toString();
    }
    return style::rankKey(title);
}

void MatchController::onServerMessage(const QJsonObject& msg) {
    const QString type = str(msg, "type");
    const QString match = str(msg, "match");
    if (type == QLatin1String("profile") && str(msg, "name") == server_->accountName())
        ownStats_ = msg.value(QStringLiteral("stats")).toObject();
    if (type == QLatin1String("queued")) {
        queued_ = msg;
        pingWiden_ = msg.value(QStringLiteral("ping_widen")).toObject();
        if (phase_ == Phase::Idle) {
            searchClock_.start();
            setPhase(Phase::Searching, tr("Searching..."));
        }
        if (phase_ == Phase::Searching) keepaliveTimer_.start();
    } else if (type == QLatin1String("queue_left")) {
        if (phase_ == Phase::Searching) {
            releaseUdp();
            setPhase(Phase::Idle, str(msg, "reason") == QLatin1String("removed") ? tr("Removed from the queue")
                                                                                 : tr("Search stopped"));
            setSearchState(QStringLiteral("stopped"), str(msg, "reason"));
        }
    } else if (type == QLatin1String("match_found")) {
        if (gameAway()) {
            // the player's game is away from its online menu: no match is started into it from there
            log(tr("A match came while the game is away from its online menu: called off"));
            found_ = msg;
            phase_ = Phase::Found;
            if (msg.value(QStringLiteral("accept_required")).toBool()) cancelSearch();
            else decline();
            emit notice(tr("A match came while you were away from the online menu, so it was called off."));
            return;
        }
        found_ = msg;
        go_ = {};
        closeTunnel();
        if (msg.contains(QStringLiteral("connection"))) log(tr("Opponent's connection: %1").arg(connectionText(msg)));
        resultSent_ = false;
        leaveQuit_ = false;
        closeFeed();
        QString err;
        // standby: the match's game waits for the accept, which sets single player aside
        const bool standby = solo_ && !soloFrozen_ && msg.value(QStringLiteral("accept_required")).toBool();
        if (!standby && !matchGame(msg, &err)) {
            log(err);
            phase_ = Phase::Found;
            cancelSearch();  // the game would not start: declined, and no search goes on to fail again
            return;
        }
        openUdpThen([this, msg, match] {
            // UDP that got nowhere lately: through the server's connection at once; else a few seconds' hellos (well
            // within the server's 10 s), then that way
            if (udpBlocked_)
                requestTunnel(match);
            else
                udp_->startHello(server_->serverAddress(), server_->serverUdpPort(), server_->udpToken(), match,
                                 lanEndpoint(), 4000);
            if (msg.value(QStringLiteral("accept_required")).toBool()) {
                setPhase(Phase::Found, tr("Match found"));
                setSearchState(QStringLiteral("found"), opponentName());
                emit matchFound(msg);
                // tests: MK3D_TEST_FOUND=decline,cancel,...: what this player does 2 s after each queue match is found
                // (decline: no; cancel: CANCEL SEARCH; anything else: as usual), the last one repeating
                const QStringList test = qEnvironmentVariable("MK3D_TEST_FOUND").split(QLatin1Char(','), Qt::SkipEmptyParts);
                static int founds = 0;
                if (!test.isEmpty()) {
                    const QString act = test.value(qMin(founds++, int(test.size()) - 1));
                    QTimer::singleShot(2000, this, [this, act, match] {
                        if (phase_ != Phase::Found || str(found_, "match") != match) return;
                        log(QStringLiteral("test: %1 the match found").arg(act));
                        if (act == QLatin1String("decline")) decline();
                        else if (act == QLatin1String("cancel")) cancelSearch();
                    });
                }
            } else {
                setPhase(Phase::Connecting, msg.contains(QStringLiteral("series"))
                                                ? tr("Next match: connecting to %1...").arg(opponentName())
                                                : tr("Lobby match: connecting to %1...").arg(opponentName()));
                emit matchFound(msg);
            }
        }, 30);
    } else if (type == QLatin1String("match_peer")) {
        if (match != str(found_, "match")) return;
        const QJsonObject opp = msg.value(QStringLiteral("opponent")).toObject();
        // ranked: who it is, their rating and its rank, once both accepted
        if (found_.value(QStringLiteral("opponent")).toObject().isEmpty() && !str(opp, "title").isEmpty())
            log(tr("Your opponent: %1, %2 (%3 Elo)").arg(str(opp, "name"), str(opp, "title"))
                    .arg(opp.value(QStringLiteral("elo")).toInt()));
        found_.insert(QStringLiteral("opponent"), msg.value(QStringLiteral("opponent")));
        const int punchMs = msg.value(QStringLiteral("punch_timeout")).toInt(10) * 1000;
        if (msg.value(QStringLiteral("tunnel")).toBool()) {
            // through the server's connection: the punch, then the game, send to a local port that passes everything
            // on to it, and the game's remote is that port (what the ping report says comes back with match_go)
            closeTunnel();
            tunnel_ = new TunnelBridge(server_, static_cast<quint16>(cfg::gamePort()), this);
            QString err;
            if (!tunnel_->open(&err)) {
                log(err);
                closeTunnel();
                decline();
                return;
            }
            setPhase(Phase::Connecting, tr("Connecting to %1 through the server's connection...").arg(opponentName()));
            udp_->startTunnelPunch(match, str(msg, "key"), msg.value(QStringLiteral("side")).toInt(), punchMs,
                                   tunnel_->address(), tunnel_->port());
            return;
        }
        if (msg.value(QStringLiteral("relay")).toBool()) {
            // no direct route between the two: the server passes the packets on, its UDP port is the opponent now.
            // A hidden address costs ping (both far from the server meet through it): the players are told so
            const QString why = str(msg, "relay_why");
            if (msg.value(QStringLiteral("back")).toBool())  // after a direct try (below)
                log(tr("Directly was no faster than through the server, or did not get through: back through the "
                       "server."));
            else if (why == QLatin1String("hidden"))
                log(msg.value(QStringLiteral("relay_mine")).toBool()
                        ? tr("Through the server in Virginia, USA: you hide your IP address (Settings, Online). Two "
                             "players far from it get much more ping this way than directly.")
                        : tr("Through the server in Virginia, USA: %1 hides their IP address. Two players far from "
                             "it get much more ping this way than directly.").arg(opponentName()));
            setPhase(Phase::Connecting, tr("Connecting to %1 through the server...").arg(opponentName()));
            udp_->startRelayPunch(match, str(msg, "key"), msg.value(QStringLiteral("side")).toInt(), punchMs);
            return;
        }
        // a match through the server because a player hides their IP address, whose ping that way is too high:
        // the two try each other directly, and play that way if it is faster (each one's address shows then)
        if (str(msg, "direct_why") == QLatin1String("relay_ping")) {
            const int relayMs = msg.value(QStringLiteral("relay_rtt")).toInt();
            log(msg.value(QStringLiteral("relay_mine")).toBool()
                    ? tr("%1 ms through the server, too much to play well: trying %2 directly, which shows them your "
                         "IP address. To keep it hidden however high the ping, tick \"Even when the ping through the "
                         "server is high\" in Settings, Online.").arg(relayMs).arg(opponentName())
                    : tr("%1 ms through the server, too much to play well: trying %2 directly.")
                          .arg(relayMs).arg(opponentName()));
        }
        setPhase(Phase::Connecting, tr("Connecting to %1...").arg(opponentName()));
        const QJsonObject peer = msg.value(QStringLiteral("peer")).toObject();
        const QString pub = reachableFromHere(str(peer, "public"));
        if (pub != str(peer, "public")) log(tr("%1 plays beside the server: reaching them on its network").arg(opponentName()));
        udp_->startPunch(match, str(msg, "key"), msg.value(QStringLiteral("side")).toInt(), str(peer, "lan"), pub,
                         punchMs);
    } else if (type == QLatin1String("match_go")) {
        if (match != str(found_, "match")) return;
        go_ = msg;
        releaseUdp();  // the game binds the same port right away
        openFeed(msg);
        pendingStart_ = startLine(go_);
        const int delay = matchDelay(msg);
        setPhase(Phase::Starting,
                 delay > msg.value(QStringLiteral("delay")).toInt()
                     ? tr("Starting the match against %1 (%2 ms: %3 frames of input delay for that ping)...")
                           .arg(opponentName()).arg(msg.value(QStringLiteral("rtt_ms")).toInt()).arg(delay)
                     : tr("Starting the match against %1 (%2 ms)...")
                           .arg(opponentName()).arg(msg.value(QStringLiteral("rtt_ms")).toInt()));
        emit matchStarted(msg);
        // a player who picks on the game's select screen takes their time there (0.1.18: no timer picks for them,
        // and the screen never times out online): the start waits 5 minutes for it
        const bool picksInGame = str(msg, "p1").isEmpty() || str(msg, "p1") == QLatin1String("-") ||
                                 str(msg, "p2").isEmpty() || str(msg, "p2") == QLatin1String("-");
        startTimeout_.start(picksInGame ? 300000 : 60000);
        tryStart();
    } else if (type == QLatin1String("match_cancelled")) {
        if (match != str(found_, "match")) return;
        const bool requeued = msg.value(QStringLiteral("requeued")).toBool();
        const QString reason = str(msg, "reason");
        found_ = {};
        releaseUdp();
        emit matchCancelled(reason, requeued);
        if (requeued) {
            setPhase(Phase::Searching, tr("Back in the queue: %1").arg(reasonText(reason)));
            setSearchState(QStringLiteral("requeued"), reason);
            keepaliveTimer_.start();
            sendKeepaliveHello();
        } else {
            setPhase(Phase::Idle, tr("Match cancelled: %1").arg(reasonText(reason)));
            if (searchState_ == QLatin1String("found")) setSearchState(QStringLiteral("stopped"), reason);
        }
    } else if (type == QLatin1String("match_result")) {
        if (match != str(go_, "match")) return;
        QJsonObject result = msg;
        const int side = go_.value(QStringLiteral("side")).toInt();
        const int winner = msg.value(QStringLiteral("winner")).toInt();
        result.insert(QStringLiteral("side"), side);
        result.insert(QStringLiteral("opponent"), side == 1 ? str(go_, "p2_name") : str(go_, "p1_name"));
        const bool draw = str(msg, "status") == QLatin1String("draw");  // nobody won it (PROTOCOL.md 1.9)
        if (winner == 1 || winner == 2 || draw) {
            const int mine = msg.value(side == 1 ? QStringLiteral("p1_rounds") : QStringLiteral("p2_rounds")).toInt();
            const int theirs = msg.value(side == 1 ? QStringLiteral("p2_rounds") : QStringLiteral("p1_rounds")).toInt();
            if (!draw) result.insert(QStringLiteral("you_won"), winner == side);
            result.insert(QStringLiteral("score"), QStringLiteral("%1-%2").arg(mine).arg(theirs));
        }
        emit matchFinished(result);
        holdNext_ = msg.value(QStringLiteral("hold")).toBool();
        finishMatch();
    } else if (type == QLatin1String("series")) {
        const QString state = str(msg, "state");
        series_ = msg;
        if (state == QLatin1String("between") && !msg.value(QStringLiteral("you_ready")).toBool()) {
            if (msg.contains(QStringLiteral("can_choose")) && !msg.value(QStringLiteral("can_choose")).toBool()) {
                // a ranked set's winner has no say (the server's rule, App._may_choose): this game says it is there
                // for the next match once it is back at its hold point, and the loser chooses how it goes; the menu
                // shows REMATCH and CHARACTER SELECT greyed, MAIN MENU still leaves (and loses the set)
                wantNext_ = true;
                nextChoice_ = QStringLiteral("rematch");
            } else if (game_ && game_->isRunning()) {
                // the player chooses on the game's after-match menu (askInGame), which brings the next match
                wantNext_ = false;
            } else if (msg.value(QStringLiteral("ranked")).toBool()) {
                // no game to choose in: a ranked set goes on by itself, a rematch once a game is at its hold point
                wantNext_ = true;
                nextChoice_ = QStringLiteral("rematch");
            }
        }
        askInGame();
        if (state == QLatin1String("over")) {
            // no next match: a game waiting on its select screen (or still on its way there) goes to its main menu,
            // and the choice over it goes away
            if (game_ && game_->isRunning() && (phase_ == Phase::Finishing || gameAtSelect() || !askedKey_.isEmpty()))
                game_->command(QStringLiteral("park"));
            askedKey_.clear();
            wantNext_ = false;
            // a private match's (its room's, `lobby`) came from no search: whoever stays is in the room again
            const bool room = !str(msg, "lobby").isEmpty();
            searchAfterSeries_ = !room && cfg::searchAgain() && searchesAgain(msg, server_->accountName());
            setSearchState(QStringLiteral("series_over"), str(msg, "outcome"));
            if (!room && !searchAfterSeries_ && cfg::practiceWhileWaiting()) practiceAfterSeries_ = str(msg, "game");
        }
        emit seriesChanged(msg);
        if (state == QLatin1String("between") && playerSession() && !playerGameRunning()) {
            log(tr("Your game is closed: leaving the series"));
            seriesReady(false);
        }
        if (state == QLatin1String("over")) series_ = {};
        sendSeriesReady();
        maybeBackToSolo();
        maybeSearchAfterSeries();
        maybePracticeAfterSeries();
    } else if (type == QLatin1String("result_ack")) {
        log(tr("Result of %1 acknowledged by the server").arg(match));
    } else if (type == QLatin1String("spectate")) {
        // a lobby match this player watches: its game plays it from both players' feeds, once it is free
        if (match == str(watch_, "match")) return;
        for (const QJsonObject& q : std::as_const(watchQueue_))
            if (str(q, "match") == match) return;
        while (watchQueue_.size() >= 2) watchData_.remove(str(watchQueue_.takeFirst(), "match"));  // long missed
        watchQueue_.append(msg);
        watchData_.insert(match, QByteArray());
        log(tr("Lobby match %1 vs %2 to watch").arg(str(msg, "p1_name"), str(msg, "p2_name")));
        startWatch();
    } else if (type == QLatin1String("spectate_feed")) {
        const QByteArray data = QByteArray::fromBase64(str(msg, "data").toLatin1());
        if (watchFeed_ && match == watchFeedMatch_) watchFeed_->deliver(data);
        else if (watchData_.contains(match)) watchData_[match] += data;
    } else if (type == QLatin1String("spectate_end")) {
        // the players are done; this game, behind them, plays on to the same end with what it has. A match that ended
        // early (a player left, a desync: not "agreed", nor a "draw" played to its end) may have ended before both
        // games even met.
        const bool whole = str(msg, "status") == QLatin1String("agreed") || str(msg, "status") == QLatin1String("draw");
        if (match == str(watch_, "match")) {
            log(tr("The players finished the match being watched (%1)").arg(str(msg, "status")));
            if (!whole && !watchInMatch_) {
                if (!pendingStart_.isEmpty()) endWatch(tr("The watched match ended before it got going"));  // not sent
                else watchEndTimeout_.start(15000);
            }
        } else if (!whole) {
            for (qsizetype i = 0; i < watchQueue_.size(); ++i) {
                if (str(watchQueue_[i], "match") != match) continue;
                log(tr("Lobby match %1 vs %2 ended early: not watching it")
                        .arg(str(watchQueue_[i], "p1_name"), str(watchQueue_[i], "p2_name")));
                watchQueue_.removeAt(i);
                watchData_.remove(match);
                break;
            }
        }
    }
}

// --- spectators (docs/PROTOCOL.md 1.10.1)

void MatchController::openFeed(const QJsonObject& go) {
    closeFeed();
    if (!go.value(QStringLiteral("feed")).toBool()) return;
    auto* feed = new FeedLink(FeedLink::Role::Player, this);
    QString err;
    if (!feed->open(&err)) {
        log(err);
        delete feed;
        return;
    }
    const QString match = str(go, "match");
    connect(feed, &FeedLink::outgoing, this, [this, match](const QByteArray& packets) {
        if (server_->isLoggedIn())
            server_->send({{QStringLiteral("type"), QStringLiteral("feed")},
                           {QStringLiteral("match"), match},
                           {QStringLiteral("data"), QString::fromLatin1(packets.toBase64())}});
    });
    feed_ = feed;
}

void MatchController::requestTunnel(const QString& match) {
    if (match.isEmpty() || match == tunnelAsked_) return;
    tunnelAsked_ = match;
    server_->send({{QStringLiteral("type"), QStringLiteral("udp_tunnel")}, {QStringLiteral("match"), match}});
}

void MatchController::closeTunnel() {
    if (!tunnel_) return;
    log(tr("Through the server's connection: %1 packets out, %2 in").arg(tunnel_->packetsOut()).arg(tunnel_->packetsIn()));
    tunnel_->deleteLater();
    tunnel_ = nullptr;
}

// once the game is back at its hold point: what it wrote last (the match's end) goes out first
void MatchController::closeFeed() {
    if (!feed_) return;
    QPointer<FeedLink> feed = feed_;
    feed_ = nullptr;
    QTimer::singleShot(1500, this, [this, feed] {
        if (!feed) return;
        feed->flush();
        log(tr("Spectator feed: %1 KB passed on").arg(feed->bytes() / 1024));
        feed->deleteLater();
    });
}

QString MatchController::watchStartLine(const QJsonObject& info) const {
    const QStringList tokens = {
        QStringLiteral("start"),
        QStringLiteral("game=") + str(info, "game"),
        QStringLiteral("mode=") + str(info, "mode"),
        QStringLiteral("watch=1"),
        QStringLiteral("feed=") + (watchFeed_ ? watchFeed_->endpoint() : QString()),
        QStringLiteral("seed=%1").arg(info.value(QStringLiteral("seed")).toInteger()),
        QStringLiteral("p1=") + (str(info, "p1").isEmpty() ? QStringLiteral("-") : str(info, "p1")),
        QStringLiteral("p2=") + (str(info, "p2").isEmpty() ? QStringLiteral("-") : str(info, "p2")),
        QStringLiteral("rounds=%1").arg(info.value(QStringLiteral("rounds")).toInt(3)),
        QStringLiteral("traps=%1").arg(info.value(QStringLiteral("death_traps")).toBool(true) ? 1 : 0),
        QStringLiteral("ranked=0"),
        QStringLiteral("match=") + str(info, "match"),
        QStringLiteral("p1_name=") + str(info, "p1_name"),
        QStringLiteral("p2_name=") + str(info, "p2_name"),
        QStringLiteral("p1_rank=") + rankToken(str(info, "p1_title")),
        QStringLiteral("p2_rank=") + rankToken(str(info, "p2_title")),
    };
    return tokens.join(QLatin1Char(' '));
}

// the next lobby match to watch, once nothing else runs here (a search, a match, single player, the last match's end)
void MatchController::startWatch() {
    if (!watch_.isEmpty() || watchQueue_.isEmpty() || phase_ != Phase::Idle) return;
    const QJsonObject info = watchQueue_.takeFirst();
    const QString match = str(info, "match");
    const QByteArray data = watchData_.take(match);
    QString err;
    if (!ensureGame(str(info, "game"), &err)) {
        log(tr("Cannot watch the lobby's match: %1").arg(err));
        return;
    }
    auto* feed = new FeedLink(FeedLink::Role::Watcher, this);
    if (!feed->open(&err)) {
        log(err);
        delete feed;
        return;
    }
    feed->deliver(data);
    closeWatchFeed();
    watchFeed_ = feed;
    watchFeedMatch_ = match;
    watch_ = info;
    watchInMatch_ = false;
    watchEndTimeout_.stop();
    finishText_ = tr("Done watching");
    pendingStart_ = watchStartLine(info);
    setPhase(Phase::Watching, tr("Watching %1 vs %2: the match is being set up...")
                                  .arg(str(info, "p1_name"), str(info, "p2_name")));
    // the players pick on the select screen (up to 75 s), and the game may start behind them
    watchTimeout_.start(6 * 60 * 1000);
    tryStart();
    emit gameShown();  // the watched match comes to the game
}

void MatchController::onWatchStatus(const QString& state) {
    if (state == QLatin1String("ready")) {
        tryStart();
    } else if (state == QLatin1String("in_match")) {
        gamePlayed_ = true;
        playerFresh_ = false;
        gamePlayedKey_.clear();
        watchTimeout_.stop();
        watchEndTimeout_.stop();
        watchInMatch_ = true;
        setPhase(Phase::Watching, tr("Watching %1 vs %2").arg(str(watch_, "p1_name"), str(watch_, "p2_name")));
        emit gameShown();
    } else if (state == QLatin1String("result") || state == QLatin1String("sparring_over")) {
        endWatch(tr("Done watching %1 vs %2").arg(str(watch_, "p1_name"), str(watch_, "p2_name")));
    } else if (state == QLatin1String("desync")) {
        endWatch(tr("The watched match went out of step with the players' games; stopped watching"));
    } else if (state == QLatin1String("disconnected") || state == QLatin1String("error")) {
        endWatch(tr("The watched match ended before its end (a player left)"));
    }
}

// the game parks once the watched match's end has played (link RequestPark), from the rest of the feed, which goes on
// to it until then; then the next one may come
void MatchController::endWatch(const QString& text) {
    watchTimeout_.stop();
    watchEndTimeout_.stop();
    watchInMatch_ = false;
    const bool started = pendingStart_.isEmpty();  // the game took the watched match's start: it parks from it
    watch_ = {};
    pendingStart_.clear();
    finishText_ = text;
    if (started && game_ && game_->isRunning() && !game_->isReady() && !gameAway()) {
        game_->command(QStringLiteral("park"));
        finishTimeout_.start(45000);
        setPhase(Phase::Finishing, text);
        return;
    }
    closeWatchFeed();
    setPhase(Phase::Idle, text);
}

void MatchController::closeWatchFeed() {
    if (!watchFeed_) return;
    watchFeed_->deleteLater();
    watchFeed_ = nullptr;
    watchFeedMatch_.clear();
}

void MatchController::stopWatching() {
    watchQueue_.clear();
    watchData_.clear();
    if (phase_ == Phase::Watching) endWatch(tr("Stopped watching"));
}

void MatchController::onPunchDone(bool ok, int rtt, const QString& remote, const QString& via) {
    if (found_.isEmpty()) return;
    QJsonObject report{{QStringLiteral("type"), QStringLiteral("ping_report")},
                       {QStringLiteral("match"), str(found_, "match")},
                       {QStringLiteral("ok"), ok},
                       {QStringLiteral("rtt_ms"), rtt}};
    if (ok) {
        report.insert(QStringLiteral("remote"), remote);
        report.insert(QStringLiteral("via"), via);
    }
    server_->send(report);
    // never the address: it is the opponent's (or the server's), and players show these pages on stream
    log(ok ? tr("Connected to %1 %2, %3 ms")
                 .arg(opponentName(), via == QLatin1String("tunnel")  ? tr("through the server's connection")
                                      : via == QLatin1String("relay") ? tr("through the server")
                                                                      : tr("directly"))
                 .arg(rtt)
           : tr("Could not reach %1 this way").arg(opponentName()));
}

// match_found's `connection`: the opponent's link and ping, and the expected ping between the two when known
QString MatchController::connectionText(const QJsonObject& found) {
    const QJsonObject c = found.value(QStringLiteral("connection")).toObject();
    const QString link = c.value(QStringLiteral("link")).toString();
    QStringList parts{link == QLatin1String("ethernet") ? tr("Ethernet (wired)")
                      : link == QLatin1String("wifi")   ? tr("Wi-Fi")
                      : link == QLatin1String("other")  ? tr("other connection")
                                                        : tr("connection type unknown")};
    if (const QString ping = pingText(found); !ping.isEmpty()) parts << ping;
    return parts.join(QStringLiteral("  ·  "));
}

QString MatchController::pingText(const QJsonObject& found) {
    const QJsonObject c = found.value(QStringLiteral("connection")).toObject();
    const int estimate = c.value(QStringLiteral("estimate")).toInt(-1);
    const int theirs = c.value(QStringLiteral("ping")).toInt(-1);
    if (estimate >= 0)
        return (c.value(QStringLiteral("measured")).toBool() ? tr("ping %1 ms between you (measured last time)")
                                                             : tr("ping about %1 ms between you")).arg(estimate);
    if (theirs >= 0) return tr("their ping to the server %1 ms").arg(theirs);
    return {};
}

QString MatchController::startLine(const QJsonObject& go) const {
    const QStringList tokens = {
        QStringLiteral("start"),
        QStringLiteral("game=") + str(go, "game"),
        QStringLiteral("mode=") + str(go, "mode"),
        QStringLiteral("side=%1").arg(go.value(QStringLiteral("side")).toInt()),
        QStringLiteral("local_port=%1").arg(cfg::gamePort()),
        QStringLiteral("remote=") + str(go, "remote"),
        QStringLiteral("delay=%1").arg(matchDelay(go)),
        QStringLiteral("seed=%1").arg(go.value(QStringLiteral("seed")).toInteger()),
        QStringLiteral("p1=") + (str(go, "p1").isEmpty() ? QStringLiteral("-") : str(go, "p1")),
        QStringLiteral("p2=") + (str(go, "p2").isEmpty() ? QStringLiteral("-") : str(go, "p2")),
        QStringLiteral("rounds=%1").arg(go.value(QStringLiteral("rounds")).toInt(3)),
        QStringLiteral("ranked=%1").arg(go.value(QStringLiteral("ranked")).toBool() ? 1 : 0),
        QStringLiteral("traps=%1").arg(go.value(QStringLiteral("death_traps")).toBool(true) ? 1 : 0),
        QStringLiteral("match=") + str(go, "match"),
        QStringLiteral("p1_name=") + str(go, "p1_name"),
        QStringLiteral("p2_name=") + str(go, "p2_name"),
        QStringLiteral("p1_rank=") + rankToken(str(go, "p1_title")),
        QStringLiteral("p2_rank=") + rankToken(str(go, "p2_title")),
    };
    QString line = tokens.join(QLatin1Char(' '));
    if (feed_) line += QStringLiteral(" feed=") + feed_->endpoint();
    return line;
}

void MatchController::tryStart() {
    if (pendingStart_.isEmpty() || !game_) return;
    if (!game_->isReady()) {
        log(tr("Waiting for the game to reach its hold point (status: %1)").arg(game_->status()));
        return;
    }
    // a game waiting on its character select screen takes an online Kombat fight there; a match to watch or another
    // mode starts from its main menu, so it goes there first ("ready" from there brings this start)
    if (gameAtSelect() && (!pendingStart_.contains(QLatin1String(" mode=kombat ")) ||
                           pendingStart_.contains(QLatin1String(" watch=1")))) {
        if (!parkingForStart_) {
            parkingForStart_ = true;
            log(tr("The game waits on its select screen: to its main menu first"));
            game_->command(QStringLiteral("park"));
        }
        return;
    }
    game_->command(pendingStart_);
    // an online match's start is checked on (startCheck_); a watched match's is not (its game waits for the feed)
    sentStart_ = phase_ == Phase::Starting ? pendingStart_ : QString();
    startResends_ = 0;
    if (!sentStart_.isEmpty()) startCheck_.start();
    pendingStart_.clear();
}

void MatchController::onGameStatus(const QString& line) {
    emit gameStatusChanged(line);
    const QString st = line.section(QLatin1Char(' '), 0, 0);
    if (game_ && game_->menus()) {
        const QString was = playerState_;
        playerState_ = st;
        if (st == QLatin1String("away")) {
            // the player's game is somewhere else in itself: not stuck, done with the last match's end, never started
            // into anything from there
            if (phase_ == Phase::Finishing) {
                finishTimeout_.stop();
                closeFeed();
                closeWatchFeed();
                setPhase(Phase::Idle, finishText_.isEmpty() ? tr("Match over") : finishText_);
            }
            if (was == QLatin1String("ready") && phase_ != Phase::Watching) onGameAway();
            return;
        }
        if (st == QLatin1String("ready")) sendSeriesReady();  // a series' next match waited for the menu
        checkHeldJoin(line);
    }
    if (phase_ == Phase::Watching) {
        onWatchStatus(st);
        return;
    }
    const QHash<QString, QString> keys = GameProcess::parseKeys(line);
    const QString goMatch = str(go_, "match");
    const bool forThisMatch = !keys.contains(QStringLiteral("match")) || keys.value(QStringLiteral("match")) == goMatch;
    const bool inOnline = (phase_ == Phase::Starting || phase_ == Phase::Playing) && !go_.isEmpty();
    if (st == QLatin1String("ready")) {
        if (showWhenReady_) {  // standby: started for an accepted match, its window is up now
            showWhenReady_ = false;
            emit gameShown();
        }
        if (keys.value(QStringLiteral("at")) != QLatin1String("select")) parkingForStart_ = false;
        if (phase_ == Phase::Finishing) {
            finishTimeout_.stop();
            closeFeed();
            closeWatchFeed();
            setPhase(Phase::Idle, finishText_.isEmpty() ? tr("Match over") : finishText_);
        }
        tryStart();
        // the player's choice on the game's after-match menu
        if (keys.contains(QStringLiteral("choice"))) onGameChoice(keys.value(QStringLiteral("choice")));
    } else if (st == QLatin1String("in_match")) {
        if (phase_ == Phase::Starting && forThisMatch) {
            startTimeout_.stop();
            gamePlayed_ = true;
            playerFresh_ = false;
            gamePlayedKey_ = str(found_, "mode") + QLatin1Char('|') +
                             str(found_.value(QStringLiteral("opponent")).toObject(), "name");            setPhase(Phase::Playing, tr("In match against %1").arg(opponentName()));
            server_->send({{QStringLiteral("type"), QStringLiteral("match_state")},
                           {QStringLiteral("match"), goMatch},
                           {QStringLiteral("state"), QStringLiteral("in_match")}});
        }
    } else if (st == QLatin1String("result") && inOnline && forThisMatch) {
        // draw=1 (winner 0): nobody won the match, its deciding round drawn (PROTOCOL.md 1.9: the outcome "draw")
        const bool draw = keys.value(QStringLiteral("draw")) == QLatin1String("1");
        QJsonObject result{{QStringLiteral("p1_rounds"), keys.value(QStringLiteral("p1_rounds")).toInt()},
                           {QStringLiteral("p2_rounds"), keys.value(QStringLiteral("p2_rounds")).toInt()}};
        if (draw)
            result.insert(QStringLiteral("outcome"), QStringLiteral("draw"));
        else
            result.insert(QStringLiteral("winner"), keys.value(QStringLiteral("winner")).toInt());
        // the fighters the game saw, what a rematch with the same fighters starts with
        for (const QString k : {QStringLiteral("p1_char"), QStringLiteral("p2_char")})
            if (keys.contains(k)) result.insert(k, keys.value(k));
        reportResult(result);
    } else if (st == QLatin1String("sparring_over") && inOnline && forThisMatch) {
        // Online Practice: a player went back to the select screen (BACK); the lobby's next match brings both there
        reportResult({{QStringLiteral("outcome"), QStringLiteral("sparring")}});
    } else if (st == QLatin1String("desync") && inOnline && forThisMatch) {
        reportResult({{QStringLiteral("outcome"), QStringLiteral("desync")},
                      {QStringLiteral("frame"), keys.value(QStringLiteral("frame")).toInt()}});
        reportDesync(keys.value(QStringLiteral("frame")).toInt());
    } else if (st == QLatin1String("disconnected") && inOnline && forThisMatch) {
        reportResult({{QStringLiteral("outcome"), QStringLiteral("disconnected")}});
    } else if (st == QLatin1String("error") && inOnline) {
        // "error exited": GameProcess's word for a game that ended by itself (closed, crashed, asked to leave), which
        // ends the match for both: the player left it (onGameExited)
        if (line.startsWith(QLatin1String("error exited"))) {
            reportLeft();
        } else if (line.contains(QLatin1String("not at the hold point")) && phase_ == Phase::Starting &&
                   !sentStart_.isEmpty()) {
            // its start came while it was still getting back to its hold point: again once it is there ("ready")
            log(tr("The game was not at its hold point yet: its match's start goes out again once it is"));
            pendingStart_ = sentStart_;
            sentStart_.clear();
        } else {
            reportResult({{QStringLiteral("outcome"), QStringLiteral("error")}});
        }
    }
}

void MatchController::onGameExited() {
    switch (phase_) {
    case Phase::Searching:
        log(tr("The game closed; leaving the queue."));
        cancelSearch();
        break;
    case Phase::Found:
    case Phase::Connecting:
        log(tr("The game closed; declining the match and leaving the queue."));
        cancelSearch();
        break;
    case Phase::Starting:
    case Phase::Playing:
        // the player's game ended during the match (closed, crashed, asked to leave): they left it, which loses a
        // ranked set; Kasual offers the rematch again
        reportLeft();
        break;
    case Phase::Finishing:
        finishTimeout_.stop();
        closeFeed();
        setPhase(Phase::Idle, tr("Match over"));
        break;
    case Phase::Watching:
        endWatch(tr("The game closed while watching"));
        break;
    default:
        break;
    }
    // the game showed the after-match menu: closing it is leaving in Kasual; a ranked set goes on (leaving would
    // lose it) with a rematch
    if (!askedKey_.isEmpty() && str(series_, "state") == QLatin1String("between") && choiceSentKey_ != askedKey_) {
        choiceSentKey_ = askedKey_;
        if (!series_.value(QStringLiteral("ranked")).toBool()) {
            log(tr("The game closed between two matches: leaving the series"));
            seriesReady(false);
        } else {
            seriesReady(true, QStringLiteral("rematch"));
        }
    }
}

// The match went out of step: what the game logged of it goes to the server (PROTOCOL.md 1.13.1), whose log then has
// both players' side by side. A moment later: the game's log has the failed check's own line by then.
void MatchController::reportDesync(int frame) {
    if (!game_) return;
    const QString match = str(go_, "match"), gameId = game_->gameId(), dir = game_->sessionDir();
    QTimer::singleShot(1500, this, [this, match, gameId, dir, frame] {
        if (!server_->isLoggedIn()) return;
        QStringList said = desyncLines(dir);
        said << gameFiles(gameId);
        QJsonArray lines;
        for (const QString& l : said) lines.append(l);
        server_->send({{QStringLiteral("type"), QStringLiteral("desync_report")},
                       {QStringLiteral("game"), gameId},
                       {QStringLiteral("match"), match.left(16)},
                       {QStringLiteral("frame"), frame},
                       {QStringLiteral("lines"), lines}});
        log(tr("The match went out of step at frame %1: what the game logged of it went to the server").arg(frame));
    });
}

// this player's game ended during the match: the report says so, with how it ended (the server logs it with the match)
void MatchController::reportLeft() {
    if (resultSent_ || go_.isEmpty()) return;
    QJsonObject fields{{QStringLiteral("outcome"), QStringLiteral("left")}};
    if (game_ && !game_->isRunning()) {
        const QString why = leaveQuit_ ? QStringLiteral("left the lobby") : exitReason(game_->sessionDir());
        fields.insert(QStringLiteral("exit"), why);
        fields.insert(QStringLiteral("exit_code"), game_->exitCode());
        log(tr("Your game ended during the match (%1, exit code %2)").arg(why).arg(game_->exitCode()));
        // before the match started (no in_match from the game yet): what its log said last goes to the server's log,
        // which then says why (a game that came up and closed, or never got to its hold point)
        if (phase_ == Phase::Starting) {
            // and where a game that stood black while it booted stood (WatchBoot), before them
            QJsonArray lines;
            for (const QString& l : bootLines(game_->sessionDir(), 40) + lastLines(game_->sessionDir(), 20))
                lines.append(l);
            if (!lines.isEmpty()) fields.insert(QStringLiteral("lines"), lines);
        }
    }
    reportResult(fields);
}

void MatchController::reportResult(QJsonObject fields) {
    if (resultSent_ || go_.isEmpty()) return;
    resultSent_ = true;
    startTimeout_.stop();
    fields.insert(QStringLiteral("type"), QStringLiteral("result"));
    fields.insert(QStringLiteral("match"), str(go_, "match"));
    if (server_->isLoggedIn())
        server_->send(fields);
    else
        pendingResult_ = fields;
    const QString what = fields.contains(QStringLiteral("winner"))
                             ? tr("player %1 won %2-%3").arg(fields.value(QStringLiteral("winner")).toInt())
                                   .arg(fields.value(QStringLiteral("p1_rounds")).toInt())
                                   .arg(fields.value(QStringLiteral("p2_rounds")).toInt())
                         : str(fields, "outcome") == QLatin1String("draw")
                             ? tr("a draw, %1-%2, nobody won").arg(fields.value(QStringLiteral("p1_rounds")).toInt())
                                   .arg(fields.value(QStringLiteral("p2_rounds")).toInt())
                             : fields.value(QStringLiteral("outcome")).toString();
    setPhase(Phase::Reporting, tr("Reporting the result (%1)...").arg(what));
    parkTimer_.start(10000);
}

void MatchController::finishMatch() {
    parkTimer_.stop();
    startTimeout_.stop();
    go_ = {};
    found_ = {};
    pendingStart_.clear();
    finishText_.clear();
    const bool hold = holdNext_;
    holdNext_ = false;
    // (a game away from its online menu is in no match: a park would take the player out of what they went to)
    if (game_ && game_->isRunning() && !game_->isReady() && !gameAway()) {
        // the game parks once its ending has played (it holds the game port until then): ready again, then idle.
        // `hold` (the server's word, with the result): it waits on its character select screen instead, where the
        // next match against the same player starts without the walk through the menus
        game_->command(hold ? QStringLiteral("hold") : QStringLiteral("park"));
        finishTimeout_.start(45000);
        setPhase(Phase::Finishing, tr("Match over: the game plays its ending"));
        return;
    }
    closeFeed();
    setPhase(Phase::Idle, tr("Match over"));
}

// The whole game started plainly, its menus as on the console (arcade, its practice mode, the side modes): no hold
// point and no match. One game runs at a time: the game waiting in the background for a match closes first, or,
// while a search runs (standby) with single player, is frozen until a match is accepted.
bool MatchController::startSolo(const QString& gameId, QString* error, bool practice, bool versus) {
    if (!codeReady(gameId, error)) return false;
    if (solo_) {
        if (error) *error = tr("Your single-player game is already open.");
        return false;
    }
    if (phase_ != Phase::Idle && phase_ != Phase::Searching) {
        if (error) *error = tr("Busy: %1").arg(phaseText_);
        return false;
    }
    if (playerGameRunning()) {  // single player is played in the player's own game
        if (error) *error = tr("Your game is open: play there.");
        return false;
    }
    if (game_ && phase_ == Phase::Searching && !practice) {
        freezeGame();
    } else if (game_) {  // practice never waits beside a match's game: it starts again once a match is accepted
        thawGame();  // a frozen game would not see its quit
        GameProcess* waiting = game_;
        game_ = nullptr;
        disconnect(waiting, nullptr, this, nullptr);
        waiting->quit();
        QElapsedTimer t;
        t.start();
        while (waiting->isRunning() && t.elapsed() < 3000) QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        waiting->deleteLater();
        // a match found during that wait (a search after a set finds the opponent waiting at once) has its game
        // starting now: practice would come up beside it, two games of this launcher at once
        if (game_ || (phase_ != Phase::Idle && phase_ != Phase::Searching)) {
            if (error) *error = tr("a match was found meanwhile");
            return false;
        }
    }
    auto* g = new GameProcess(gameId, 1, this);
    // practice shows the player's own rank badge beside the timer, on their fighter's side (mk3d/ranks.h)
    const QString rank = practice ? ownRankKey(gameId) : QString();
    if (practice) g->setEnv(QStringLiteral("MK3D_TRAINING"), QStringLiteral("1"));
    if (!rank.isEmpty()) g->setEnv(QStringLiteral("MK3D_PLAYER_RANK"), rank);
    if (versus) g->setEnv(QStringLiteral("MK3D_VERSUS"), QStringLiteral("1"));
    watchForCrash(g, practice ? QStringLiteral("practice") : versus ? QStringLiteral("versus") : QStringLiteral("single player"));
    if (!g->start(cfg::gameExe(gameId), error, false)) {
        delete g;
        thawGame();
        return false;
    }
    solo_ = g;
    soloPractice_ = practice;
    soloVersus_ = versus;
    soloFrozen_ = false;
    practiceForSearch_ = false;  // maybeStartPractice says so when the search opened it
    connect(g, &GameProcess::exited, this, [this, g] {
        if (solo_ != g) return;
        const QString closed = soloPractice_ ? tr("Practice closed") : soloVersus_ ? tr("Versus closed") : tr("Single player closed");
        solo_ = nullptr;
        soloPractice_ = false;
        soloVersus_ = false;
        soloFrozen_ = false;
        soloHidden_.clear();
        g->deleteLater();
        if (phase_ == Phase::Solo) {
            setPhase(Phase::Idle, closed);
        } else {
            log(closed);
            // still searching: the match's game waits for it in the open again
            QString err;
            if (phase_ == Phase::Searching && !ensureGame(request_.game, &err)) log(err);
        }
        emit gameStatusChanged(gameStatus());
    });
    log(tr("Game %1 started for %2 (session %3)")
            .arg(gameId, practice ? tr("practice") : versus ? tr("versus") : tr("single player"), g->sessionDir()));
    if (phase_ == Phase::Idle) setPhase(Phase::Solo, practice ? tr("Practicing") : versus ? tr("Playing versus") : tr("Playing single player"));
    else if (practice) log(tr("Practice while you wait: pick your fighter, then the dummy; a match found comes up over it"));
    else log(tr("Playing single player while the search runs: a match found comes up over it"));
    emit gameStatusChanged(gameStatus());
    emit soloStarted();
    return true;
}

// Practice while a Ranked or Kasual search waits: the game alone, for practice, from the search's start (a match's game
// still up from before closes: one game at a time); accepting a match closes it and starts the match's game, and a
// match that falls through brings the search, and so practice, back
void MatchController::maybeStartPractice() {
    if (phase_ != Phase::Searching || solo_ || playerSession() || playerGameRunning() || !cfg::practiceWhileWaiting())
        return;
    QString err;
    if (!startSolo(request_.game, &err, true)) log(tr("Practice while you wait: %1").arg(err));
    else practiceForSearch_ = true;
}

// Practice while you wait, after the match too: once a Kasual series or a ranked set is over (a player left it, the
// rematch timed out, the set was won) and the match's game is back at its hold point (its ending played), that game
// closes and practice starts again, as before the search. Single player set aside for the match comes back instead
// (maybeBackToSolo); a new series, a lobby's game or a match to watch keep the match's game.
void MatchController::maybePracticeAfterSeries() {
    if (practiceAfterSeries_.isEmpty() || phase_ != Phase::Idle) return;
    const QString gameId = practiceAfterSeries_;
    practiceAfterSeries_.clear();
    if (solo_ || playerSession() || playerGameRunning() || !series_.isEmpty() || (game_ && game_ == lobbyGame_) ||
        !watch_.isEmpty() ||
        !watchQueue_.isEmpty() || !cfg::practiceWhileWaiting())
        return;
    QString err;
    if (startSolo(gameId, &err, true)) log(tr("The series is over: back to practice"));
    else log(tr("Back to practice: %1").arg(err));
}

// Keep matchmaking: once a series is over and this launcher is idle again (the match's game back at its hold point, its
// ending played) or back in single player, the search it came from starts again, practice while you wait with it
// (cfg::searchAgain, searchesAgain); not for a lobby's game, a match to watch or a new series.
void MatchController::maybeSearchAfterSeries() {
    if (!searchAfterSeries_ || (phase_ != Phase::Idle && phase_ != Phase::Solo)) return;
    searchAfterSeries_ = false;
    if (playerSession() && !playerGameRunning()) return;  // the player's game closed: no search without it
    if (!series_.isEmpty() || (game_ && game_ == lobbyGame_) || !watch_.isEmpty() || !watchQueue_.isEmpty()) return;
    // with practice while searching, the player's game goes back to its practice first: nobody finds them before its
    // fight is up (heldJoin_)
    const bool hold = playerSession() && game_ && game_->menus() && cfg::practiceWhileWaiting();
    QString err;
    if (findMatch(request_, &err, hold)) {
        log(tr("The series is over: searching again"));
        setSearchState(QStringLiteral("searching_again"), request_.mode);
    }
    else log(tr("Searching again: %1").arg(err));
}

void MatchController::stopSolo() {
    if (solo_) solo_->quit();  // its window closes; the exit makes the controller idle
}

// single player closed at once by the launcher, without waiting for its exit, which is nobody's business any more
void MatchController::closeSolo(const QString& why) {
    GameProcess* g = solo_;
    if (!g) return;
    thawSolo();  // a frozen game would not see its quit
    solo_ = nullptr;
    soloPractice_ = false;
    soloVersus_ = false;
    soloFrozen_ = false;
    practiceForSearch_ = false;
    soloHidden_.clear();
    disconnect(g, nullptr, this, nullptr);
    g->quit();
    QTimer::singleShot(6000, g, &QObject::deleteLater);
    log(why);
    emit gameStatusChanged(gameStatus());
}

// the match's game closed at once the same way; frozen behind single player (standby), it goes on to its quit hidden
void MatchController::closeGame(const QString& why) {
    GameProcess* g = game_;
    if (!g) return;
    if (g->menus()) {  // the player's own game holds their single player too: it stays
        log(why.section(QLatin1Char(':'), 0, 0) + tr(" (your game stays open)"));
        return;
    }
    if (gameFrozen_) winutil::thawProcess(g->pid(), {});  // a frozen game would not see its quit
    gameFrozen_ = false;
    gameHidden_.clear();
    game_ = nullptr;
    disconnect(g, nullptr, this, nullptr);  // its exit is no match's business
    g->quit();
    QTimer::singleShot(6000, g, &QObject::deleteLater);
    log(why);
    emit gameStatusChanged(gameStatus());
}

bool MatchController::startLocalTest(const QString& gameId, const QString& mode, const QString& p1,
                                     const QString& p2, QString* error) {
    if (phase_ != Phase::Idle) {
        if (error) *error = tr("Busy: %1").arg(phaseText_);
        return false;
    }
    if (!codeReady(gameId, error)) return false;
    stopLocalTest();
    const QString exe = cfg::gameExe(gameId);
    localA_ = new GameProcess(gameId, 1, this);
    localB_ = new GameProcess(gameId, 2, this);
    watchForCrash(localA_, QStringLiteral("local test"));
    watchForCrash(localB_, QStringLiteral("local test"));
    if (!localA_->start(exe, error) || !localB_->start(exe, error)) {
        delete localA_;
        delete localB_;
        localA_ = localB_ = nullptr;
        return false;
    }
    for (GameProcess* g : {localA_, localB_}) {
        connect(g, &GameProcess::statusChanged, this, &MatchController::onLocalStatus);
        connect(g, &GameProcess::exited, this, &MatchController::onLocalStatus);
    }
    const int portA = cfg::localTestPort(1), portB = cfg::localTestPort(2);
    const quint32 seed = QRandomGenerator::global()->generate();
    const QString match = QStringLiteral("local-") + QDateTime::currentDateTime().toString(QStringLiteral("hhmmss"));
    const auto line = [&](int side, int local, int remote) {
        return QStringLiteral("start game=%1 mode=%2 side=%3 local_port=%4 remote=127.0.0.1:%5 delay=%6 seed=%7 "
                              "p1=%8 p2=%9 rounds=3 ranked=0 match=%10")
            .arg(gameId, mode).arg(side).arg(local).arg(remote).arg(cfg::inputDelay()).arg(seed).arg(p1, p2, match);
    };
    localStartA_ = line(1, portA, portB);
    localStartB_ = line(2, portB, portA);
    localResultA_.clear();
    localResultB_.clear();
    setPhase(Phase::LocalTest, tr("Local test: two instances on ports %1/%2, waiting for both to be ready").arg(portA).arg(portB));
    return true;
}

void MatchController::onLocalStatus() {
    if (!localA_ || !localB_) return;
    emit gameStatusChanged(gameStatus());
    if (!localStartA_.isEmpty() && localA_->isReady() && localB_->isReady()) {
        localA_->command(localStartA_);
        localB_->command(localStartB_);
        setPhase(Phase::LocalTest, tr("Local test: start lines written, both instances starting"));
        localStartA_.clear();
        localStartB_.clear();
    }
    const auto strip = [](const QString& s) { return s.section(QStringLiteral(" match="), 0, 0); };
    if (localA_->state() == QLatin1String("result")) localResultA_ = strip(localA_->status());
    if (localB_->state() == QLatin1String("result")) localResultB_ = strip(localB_->status());
    if (!localResultA_.isEmpty() && !localResultB_.isEmpty()) {
        setPhase(Phase::LocalTest,
                 localResultA_ == localResultB_ ? tr("Local test: both instances agree: %1").arg(localResultA_)
                                                : tr("Local test: results differ: %1 / %2").arg(localResultA_, localResultB_));
        localResultA_.clear();
        localResultB_.clear();
        localA_->command(QStringLiteral("park"));
        localB_->command(QStringLiteral("park"));
    }
    if (!localA_->isRunning() && !localB_->isRunning()) {
        log(tr("Local test: both instances exited"));
        localA_->deleteLater();
        localB_->deleteLater();
        localA_ = localB_ = nullptr;
        if (phase_ == Phase::LocalTest) setPhase(Phase::Idle, tr("Local test finished"));
    }
}

void MatchController::stopLocalTest() {
    if (!localA_ && !localB_) return;
    for (GameProcess* g : {localA_, localB_})
        if (g) {
            disconnect(g, nullptr, this, nullptr);
            g->quit();
            QTimer::singleShot(6000, g, &QObject::deleteLater);
        }
    localA_ = localB_ = nullptr;
    if (phase_ == Phase::LocalTest) setPhase(Phase::Idle, tr("Local test stopped"));
}

void MatchController::stopGame() {
    thawSolo();  // frozen games would not see their quit
    stopSolo();
    thawGame();
    if (game_) game_->quit();
}

void MatchController::closeGameWhenIdle() {
    lobbyGame_ = nullptr;
    if (playerGameRunning()) {
        // the player's own game stays: only the lobby's match, if any, ends for them. Under way, it is reported as
        // left and the game parks (back to its online menu); one whose start the game never took is called off
        const bool lobbyMatch = !str(found_, "lobby").isEmpty();
        if (lobbyMatch && phase_ == Phase::Playing) {
            leaveQuit_ = true;
            reportResult({{QStringLiteral("outcome"), QStringLiteral("left")},
                          {QStringLiteral("exit"), QStringLiteral("left the lobby")}});
        } else if (lobbyMatch && (phase_ == Phase::Starting || phase_ == Phase::Connecting || phase_ == Phase::Found)) {
            if (phase_ == Phase::Starting) {
                startCheck_.stop();
                pendingStart_.clear();
                reportResult({{QStringLiteral("outcome"), QStringLiteral("left")},
                              {QStringLiteral("exit"), QStringLiteral("left the lobby")}});
                // a start the game took goes on to its park with the result; one it never took has nothing to park
                if (sentStart_.isEmpty() || game_->isReady()) {
                    parkTimer_.stop();
                    go_ = {};
                    found_ = {};
                    closeFeed();
                    setPhase(Phase::Idle, tr("Left the lobby before its match started"));
                }
                sentStart_.clear();
            } else {
                decline();
            }
        }
        return;
    }
    closeWhenIdle_ = true;
    maybeCloseIdleGame();
}

void MatchController::maybeCloseIdleGame() {
    if (!closeWhenIdle_) return;
    // the lobby's match under way, or the last one's ending playing: leaving the lobby leaves it now, as closing the
    // game would (reported as left, which a lobby match keeps no record of), not once that match is over: Online
    // Practice never is by itself, and a Chess, Puzzle or Motor Kombat match only after minutes
    const bool lobbyMatch = (phase_ == Phase::Starting || phase_ == Phase::Playing) && !str(found_, "lobby").isEmpty();
    if ((lobbyMatch || phase_ == Phase::Finishing) && game_ && game_->isRunning()) {
        if (!leaveQuit_) log(tr("Left the lobby: its match ends and its game closes"));
        leaveQuit_ = true;
        thawGame();  // a frozen game would not see its quit
        game_->quit();
        return;  // its exit moves the match on (onGameExited), then idle: nothing left to close
    }
    if (phase_ != Phase::Idle || !series_.isEmpty() || !watchQueue_.isEmpty()) return;
    closeWhenIdle_ = false;
    if (game_ && game_->isRunning()) closeGame(tr("Left the lobby: its game closes"));
}

void MatchController::shutdown() {
    stopHashingGameFiles();
    prepQueue_.clear();  // a game being prepared stops with the rest, and the next start carries on
    stopLocalTest();
    if (phase_ == Phase::Searching) cancelSearch();
    thawSolo();  // frozen games would not see their quit
    thawGame();
    // guarded: an exit handler run by the wait below may delete its game (single player's does)
    QList<QPointer<GameProcess>> procs;
    for (GameProcess* g : findChildren<GameProcess*>()) procs.append(g);
    for (const QPointer<GameProcess>& g : procs)
        if (g->isRunning()) g->quit();
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < 2500) {
        bool any = false;
        for (const QPointer<GameProcess>& g : procs) any = any || (g && g->isRunning());
        if (!any) break;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    }
    for (const QPointer<GameProcess>& g : procs)
        if (g) g->kill();
}
