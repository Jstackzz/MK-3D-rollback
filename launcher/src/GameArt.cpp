#include "GameArt.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QPainter>

#include <cmath>

#include "AppPaths.h"
#include "GameProcess.h"
#include "TitleImage.h"
#include "WinUtil.h"

namespace gameart {
namespace {
int g_revision = 1;
}

QString folder(const QString& gameId) {
    const QString dev = qEnvironmentVariable("MK3D_ART_DIR");
    return QDir(dev.isEmpty() ? QDir(paths::dataDir()).filePath(QStringLiteral("art")) : dev).filePath(gameId);
}

QStringList stills(const QString& gameId) {
    QStringList out;
    const QDir dir(folder(gameId));
    for (const QFileInfo& fi : dir.entryInfoList({QStringLiteral("*.jpg"), QStringLiteral("*.png")}, QDir::Files, QDir::Time))
        if (out.size() < kStills) out << fi.absoluteFilePath();
    return out;
}

QImage logo(const QString& gameId) {
    static QHash<QString, QImage> cache;
    static int cachedAt = 0;
    if (cachedAt != g_revision) {
        cache.clear();
        cachedAt = g_revision;
    }
    const auto it = cache.constFind(gameId);
    if (it != cache.constEnd()) return *it;
    const QImage img = titleimage::forGame(gameId);
    cache.insert(gameId, img);
    return img;
}

int revision() { return g_revision; }
void bump() { ++g_revision; }

bool looksLikeGame(const QImage& picture) {
    if (picture.width() < 320 || picture.height() < 200) return false;
    // a grid of points: dark all over or all one colour is a window with nothing drawn in it
    double sum = 0, sq = 0;
    int n = 0;
    for (int y = 1; y < 18; ++y)
        for (int x = 1; x < 32; ++x) {
            const int g = qGray(picture.pixel(picture.width() * x / 32, picture.height() * y / 18));
            sum += g;
            sq += double(g) * g;
            ++n;
        }
    const double mean = sum / n, dev = std::sqrt(qMax(0.0, sq / n - mean * mean));
    return mean > 14 && dev > 12;
}

void keep(const QString& gameId, const QImage& picture) {
    const QString dirPath = folder(gameId);
    QDir().mkpath(dirPath);
    const QDir dir(dirPath);
    // the oldest makes room
    const QFileInfoList have = dir.entryInfoList({QStringLiteral("still-*.jpg")}, QDir::Files, QDir::Time);
    for (qsizetype i = kStills - 1; i < have.size(); ++i) QFile::remove(have[i].absoluteFilePath());
    const QImage small = picture.width() > 1280 ? picture.scaledToWidth(1280, Qt::SmoothTransformation) : picture;
    const QString name = QStringLiteral("still-%1.jpg").arg(QDateTime::currentMSecsSinceEpoch());
    if (small.convertToFormat(QImage::Format_RGB32).save(dir.filePath(name), "JPG", 88)) {
        applog::write(QStringLiteral("art: kept a picture of %1 (%2)").arg(gameId, name));
        bump();
    }
}

QImage soft(const QImage& source, const QSize& size) {
    if (source.isNull() || size.isEmpty()) return {};
    // filling the size's shape, then small, blurred there, and large again
    const QSize tiny(96, qMax(8, 96 * size.height() / qMax(1, size.width())));
    QImage cover(tiny, QImage::Format_RGB32);
    cover.fill(QColor(0x07, 0x06, 0x05));
    {
        QPainter p(&cover);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const QSize s = source.size().scaled(tiny, Qt::KeepAspectRatioByExpanding);
        p.drawImage(QRect((tiny.width() - s.width()) / 2, (tiny.height() - s.height()) / 2, s.width(), s.height()),
                    source.scaled(s.width() * 2, s.height() * 2, Qt::IgnoreAspectRatio, Qt::SmoothTransformation));
    }
    const int w = cover.width(), h = cover.height();
    for (int pass = 0; pass < 3; ++pass)
        for (int dir = 0; dir < 2; ++dir) {
            QImage out = cover;
            for (int y = 0; y < h; ++y)
                for (int x = 0; x < w; ++x) {
                    int r = 0, g = 0, b = 0, n = 0;
                    for (int k = -2; k <= 2; ++k) {
                        const int xx = dir ? x : x + k, yy = dir ? y + k : y;
                        if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                        const QRgb c = cover.pixel(xx, yy);
                        r += qRed(c);
                        g += qGreen(c);
                        b += qBlue(c);
                        ++n;
                    }
                    out.setPixel(x, y, qRgb(r / n, g / n, b / n));
                }
            cover = out;
        }
    return cover.scaled(size, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

}  // namespace gameart

GameArtGrabber::GameArtGrabber(std::function<QList<GameProcess*>()> running, QObject* parent)
    : QObject(parent), running_(std::move(running)) {
    timer_.setInterval(5000);
    connect(&timer_, &QTimer::timeout, this, &GameArtGrabber::tick);
    if (!qEnvironmentVariableIsSet("MK3D_NO_ART_GRAB")) timer_.start();
}

void GameArtGrabber::tick() {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QList<qint64> alive;
    for (GameProcess* g : running_()) {
        if (!g || !g->isRunning() || !g->pid()) continue;
        const qint64 pid = g->pid();
        alive << pid;
        if (!seenSince_.contains(pid)) seenSince_.insert(pid, now);
        // not its first half minute (logos, loading); a game without its stills yet: one every 20 s, else every 5 min
        const bool full = gameart::stills(g->gameId()).size() >= gameart::kStills;
        if (now - seenSince_.value(pid) < 30000 || now - lastKept_.value(g->gameId()) < (full ? 300000 : 20000)) continue;
        const QImage shot = winutil::grabProcessWindow(pid);
        if (!gameart::looksLikeGame(shot)) continue;
        lastKept_.insert(g->gameId(), now);
        gameart::keep(g->gameId(), shot);
    }
    for (auto it = seenSince_.begin(); it != seenSince_.end();) it = alive.contains(it.key()) ? std::next(it) : seenSince_.erase(it);
}
