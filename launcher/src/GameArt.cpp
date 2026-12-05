#include "GameArt.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPainter>

#include "AppPaths.h"
#include "TitleImage.h"

namespace gameart {
namespace {
int g_revision = 1;

// a picture kept per game until the revision changes
QImage cached(QHash<QString, QImage>& cache, int& cachedAt, const QString& gameId, QImage (*make)(const QString&)) {
    if (cachedAt != g_revision) {
        cache.clear();
        cachedAt = g_revision;
    }
    const auto it = cache.constFind(gameId);
    if (it != cache.constEnd()) return *it;
    const QImage img = make(gameId);
    cache.insert(gameId, img);
    return img;
}

QImage makePicture(const QString& gameId) {
    if (gameId == QLatin1String("mkda")) return QImage(QStringLiteral(":/art/mkda.jpg")).convertToFormat(QImage::Format_RGB32);
    return titleimage::cardPicture(gameId).convertToFormat(QImage::Format_RGB32);
}
}  // namespace

QImage picture(const QString& gameId) {
    static QHash<QString, QImage> cache;
    static int cachedAt = 0;
    return cached(cache, cachedAt, gameId, makePicture);
}

QImage logo(const QString& gameId) {
    static QHash<QString, QImage> cache;
    static int cachedAt = 0;
    return cached(cache, cachedAt, gameId, titleimage::forGame);
}

int revision() { return g_revision; }
void bump() { ++g_revision; }

void dropStills() {
    const QDir art(QDir(paths::dataDir()).filePath(QStringLiteral("art")));
    if (!art.exists()) return;
    int n = 0;
    for (const QString& game : art.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        QDir dir(art.filePath(game));
        for (const QString& file : dir.entryList({QStringLiteral("still-*.jpg")}, QDir::Files))
            if (QFile::remove(dir.filePath(file))) ++n;
        art.rmdir(game);  // only when nothing else is in it
    }
    QDir(paths::dataDir()).rmdir(QStringLiteral("art"));
    if (n) applog::write(QStringLiteral("art: deleted %1 old pictures of the games").arg(n));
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
