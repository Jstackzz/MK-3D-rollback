#include "TitleImage.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QPainter>
#include <QVector>

#include <algorithm>
#include <cstring>

#include "AppPaths.h"
#include "GameProcess.h"

namespace titleimage {

namespace {

quint32 u32(const QByteArray& d, qsizetype at) {
    quint32 v = 0;
    if (at >= 0 && at + 4 <= d.size()) std::memcpy(&v, d.constData() + at, 4);
    return v;
}

// the named section's bytes, by the xbe's section headers (header addresses are file offsets from the base)
QByteArray section(const QByteArray& xbe, const char* want) {
    if (xbe.size() < 0x124 || !xbe.startsWith("XBEH")) return {};
    const quint32 base = u32(xbe, 0x104), count = u32(xbe, 0x11C), headers = u32(xbe, 0x120) - base;
    for (quint32 i = 0; i < count && i < 256; ++i) {
        const qsizetype h = qsizetype(headers) + i * 0x38;
        const quint32 raw = u32(xbe, h + 12), rawSize = u32(xbe, h + 16), name = u32(xbe, h + 20) - base;
        if (name >= quint32(xbe.size()) || std::strncmp(xbe.constData() + name, want,
                                                        size_t(std::min<qsizetype>(16, xbe.size() - name))) != 0)
            continue;
        return qsizetype(raw) + rawSize <= xbe.size() ? xbe.mid(raw, rawSize) : QByteArray();
    }
    return {};
}

QRgb rgb565(quint16 c) {
    return qRgb(((c >> 11) & 31) * 255 / 31, ((c >> 5) & 63) * 255 / 63, (c & 31) * 255 / 31);
}

QRgb mix(QRgb a, QRgb b, int wa, int wb) {
    const auto m = [&](int x, int y) { return (x * wa + y * wb) / (wa + wb); };
    return qRgba(m(qRed(a), qRed(b)), m(qGreen(a), qGreen(b)), m(qBlue(a), qBlue(b)), m(qAlpha(a), qAlpha(b)));
}

}  // namespace

QImage fromXbe(const QByteArray& xbe) {
    const QByteArray x = section(xbe, "$$XTIMAGE");
    if (x.size() < 32 || !x.startsWith("XPR0")) return {};
    // XPR0: total size, header size; then the texture's header (common, data offset, lock, format, size)
    const quint32 header = u32(x, 8), data = u32(x, 16), format = u32(x, 24);
    const int fmt = int((format >> 8) & 0xFF), w = 1 << ((format >> 20) & 15), h = 1 << ((format >> 24) & 15);
    if ((fmt != 0x0C && fmt != 0x0E && fmt != 0x0F) || w < 4 || h < 4 || w > 1024 || h > 1024) return {};
    const int block = fmt == 0x0C ? 8 : 16;  // DXT1, else DXT3 / DXT5; Xbox compressed textures are not swizzled
    const qsizetype start = qsizetype(header) + data;
    if (start + qsizetype(w / 4) * (h / 4) * block > x.size()) return {};
    QImage img(w, h, QImage::Format_ARGB32);
    const auto* src = reinterpret_cast<const uchar*>(x.constData() + start);
    for (int by = 0; by < h / 4; ++by)
        for (int bx = 0; bx < w / 4; ++bx, src += block) {
            const uchar* c = fmt == 0x0C ? src : src + 8;
            quint16 c0, c1;
            quint32 bits;
            std::memcpy(&c0, c, 2);
            std::memcpy(&c1, c + 2, 2);
            std::memcpy(&bits, c + 4, 4);
            QRgb col[4] = {rgb565(c0), rgb565(c1), 0, 0};
            if (c0 > c1 || fmt != 0x0C) {
                col[2] = mix(col[0], col[1], 2, 1);
                col[3] = mix(col[0], col[1], 1, 2);
            } else {
                col[2] = mix(col[0], col[1], 1, 1);
                col[3] = qRgba(0, 0, 0, 0);  // DXT1's punch-through transparent
            }
            int alpha[16];
            std::fill(alpha, alpha + 16, -1);
            if (fmt == 0x0E) {  // DXT3: 4-bit alpha
                for (int i = 0; i < 16; ++i) alpha[i] = ((src[i / 2] >> ((i & 1) * 4)) & 15) * 17;
            } else if (fmt == 0x0F) {  // DXT5: interpolated alpha
                const int a0 = src[0], a1 = src[1];
                quint64 ab = 0;
                for (int i = 0; i < 6; ++i) ab |= quint64(src[2 + i]) << (8 * i);
                for (int i = 0; i < 16; ++i) {
                    const int k = int((ab >> (3 * i)) & 7);
                    if (k == 0) alpha[i] = a0;
                    else if (k == 1) alpha[i] = a1;
                    else if (a0 > a1) alpha[i] = ((8 - k) * a0 + (k - 1) * a1) / 7;
                    else if (k < 6) alpha[i] = ((6 - k) * a0 + (k - 1) * a1) / 5;
                    else alpha[i] = k == 6 ? 0 : 255;
                }
            }
            for (int i = 0; i < 16; ++i) {
                QRgb p = col[(bits >> (2 * i)) & 3];
                if (alpha[i] >= 0) p = qRgba(qRed(p), qGreen(p), qBlue(p), alpha[i]);
                img.setPixel(bx * 4 + i % 4, by * 4 + i / 4, p);
            }
        }
    return img;
}

QImage forGame(const QString& gameId) {
    QFile f(GameProcess::xbeFile(cfg::gameExe(gameId)));
    if (f.fileName().isEmpty() || !f.open(QIODevice::ReadOnly)) return {};
    return fromXbe(f.readAll());
}

namespace {

quint16 u16(const QByteArray& d, qsizetype at) {
    quint16 v = 0;
    if (at >= 0 && at + 2 <= d.size()) std::memcpy(&v, d.constData() + at, 2);
    return v;
}

// A texture of the games' art archives: a 256-colour palette (B, G, R, A) at 0x80, one byte a pixel from 0x500 in the
// Xbox's swizzled order (the bits of x and y interleaved, x first; the larger side's other bits above them), 0x80
// bytes after them. Its width and height (16 bits) are at 0x65 and 0x67 in Deception's, 4 bytes later in
// Armageddon's: the place where the entry's size matches them is the one (Storm.cpp reads Deception's the same way).
QImage texture(const QByteArray& e) {
    for (const int at : {0x65, 0x69}) {
        const int w = u16(e, at), h = u16(e, at + 2);
        if (w < 4 || h < 4 || w > 2048 || h > 2048 || (w & (w - 1)) || (h & (h - 1)) ||
            e.size() != 0x580 + qsizetype(w) * h)
            continue;
        QRgb pal[256];
        const auto* p = reinterpret_cast<const uchar*>(e.constData()) + 0x80;
        for (int i = 0; i < 256; ++i) pal[i] = qRgba(p[4 * i + 2], p[4 * i + 1], p[4 * i], p[4 * i + 3]);
        QVector<quint32> xoff(w), yoff(h), xmask, ymask;
        int xbits = 0, ybits = 0;
        while ((1 << xbits) < w) ++xbits;
        while ((1 << ybits) < h) ++ybits;
        for (int bit = 0, xi = 0, yi = 0; xi < xbits || yi < ybits;) {
            if (xi < xbits) xmask << (1u << bit++), ++xi;
            if (yi < ybits) ymask << (1u << bit++), ++yi;
        }
        for (int x = 0; x < w; ++x)
            for (int k = 0; k < xmask.size(); ++k)
                if (x >> k & 1) xoff[x] |= xmask[k];
        for (int y = 0; y < h; ++y)
            for (int k = 0; k < ymask.size(); ++k)
                if (y >> k & 1) yoff[y] |= ymask[k];
        const auto* px = reinterpret_cast<const uchar*>(e.constData()) + 0x500;
        QImage img(w, h, QImage::Format_ARGB32);
        for (int y = 0; y < h; ++y) {
            auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < w; ++x) row[x] = pal[px[yoff[y] | xoff[x]]];
        }
        return img;
    }
    return {};
}

// the textures named `name` in part `part` of an art archive, in their order there. The archive: " CES", [16] the
// number of its parts, a table of (offset, size, -, type) from 0x20; a part is " CES" again: [16] its number of
// entries, a table of (type, offset, size, name) from 0x1C, the names after it (type 2 is a texture)
QList<QImage> textures(const QString& path, quint32 part, const char* name) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QByteArray top = f.read(0x20);
    const quint32 parts = u32(top, 16);
    if (!top.startsWith(" CES") || part >= parts || parts > 4096 || !f.seek(0x20 + 16 * qint64(part))) return {};
    const qint64 base = u32(f.read(4), 0);
    if (!f.seek(base)) return {};
    const QByteArray head = f.read(0x1C);
    const quint32 n = u32(head, 16);
    if (!head.startsWith(" CES") || n == 0 || n > 4096) return {};
    const QByteArray ents = f.read(16 * qint64(n) + 0x4000);
    QList<QImage> out;
    for (quint32 k = 0; k < n; ++k) {
        const qsizetype at = 16 * qsizetype(n) + u32(ents, 16 * k + 12);
        if (u32(ents, 16 * k) != 2 || at >= ents.size() || std::strncmp(ents.constData() + at, name, size_t(ents.size() - at)) != 0)
            continue;
        const quint32 off = u32(ents, 16 * k + 4), size = u32(ents, 16 * k + 8);
        if (size > (16u << 20) || !f.seek(base + off)) continue;
        const QImage img = texture(f.read(size));
        if (!img.isNull()) out << img;
    }
    return out;
}

// the games' full-screen pictures: a 512 x 512 texture and a 256 x 512 one beside it, 768 x 512 (3:2)
QImage screen(const QList<QImage>& parts) {
    QList<QImage> tall;
    for (const QImage& t : parts)
        if (t.height() == 512) tall << t;
    if (tall.size() != 2 || tall[0].width() != 512 || tall[1].width() != 256) return {};
    QImage out(768, 512, QImage::Format_RGB32);
    QPainter p(&out);
    p.drawImage(0, 0, tall[0]);
    p.drawImage(512, 0, tall[1]);
    return out;
}

// without the black frame a TV picture leaves round it
QImage trimmed(const QImage& img) {
    const auto lit = [&](int x0, int y0, int dx, int dy, int count) {
        int n = 0;
        for (int i = 0; i < count; ++i)
            if (qGray(img.pixel(x0 + dx * i, y0 + dy * i)) > 24) ++n;
        return n * 20 > count;  // more than one in twenty
    };
    int l = 0, r = img.width() - 1, t = 0, b = img.height() - 1;
    while (l < r && !lit(l, 0, 0, 1, img.height())) ++l;
    while (r > l && !lit(r, 0, 0, 1, img.height())) --r;
    while (t < b && !lit(0, t, 1, 0, img.width())) ++t;
    while (b > t && !lit(0, b, 1, 0, img.width())) --b;
    if (r - l < img.width() / 2 || b - t < img.height() / 2) return img;
    return img.copy(l, t, r - l + 1, b - t + 1);
}

// the middle 4:3 of it
QImage fourByThree(const QImage& img) {
    const int w = qMin(img.width(), img.height() * 4 / 3), h = qMin(img.height(), img.width() * 3 / 4);
    return img.copy((img.width() - w) / 2, (img.height() - h) / 2, w, h);
}

}  // namespace

QImage cardPicture(const QString& gameId) {
    const QString xbe = GameProcess::xbeFile(cfg::gameExe(gameId));
    if (xbe.isEmpty()) return {};
    const QDir art(QFileInfo(xbe).absoluteDir().filePath(QStringLiteral("art")));
    if (gameId == QLatin1String("mkd"))
        return fourByThree(trimmed(screen(textures(art.filePath(QStringLiteral("attract.ssf")), 0, "HUD_IMAGE"))));
    if (gameId == QLatin1String("mka")) {
        QImage pic = fourByThree(trimmed(screen(textures(art.filePath(QStringLiteral("krypt_art.ssf")), 1, "HUD_IMAGE"))));
        const QList<QImage> logo = textures(art.filePath(QStringLiteral("attract.ssf")), 2, "ATTRACT_LOGO");
        if (pic.isNull() || logo.isEmpty()) return pic;
        // the logo in the top left corner, as the box has it, a soft shadow behind it
        QPainter p(&pic);
        p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const qreal side = pic.height() * 0.36, m = pic.height() * 0.03;
        const QRectF at(m, m, side, side);
        QRadialGradient g(at.center(), side * 0.75);
        g.setColorAt(0, QColor(0, 0, 0, 150));
        g.setColorAt(1, QColor(0, 0, 0, 0));
        p.fillRect(at.adjusted(-side * 0.3, -side * 0.3, side * 0.3, side * 0.3), g);
        p.drawImage(at, logo.first());
        return pic;
    }
    return {};
}

}  // namespace titleimage
