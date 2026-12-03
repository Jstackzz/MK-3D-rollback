#include "Theme.h"

#include <QApplication>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>
#include <QWidget>

namespace theme {
namespace {
qreal g_scale = 0.76;
int g_pads = 0;

struct GlyphSpec {
    QString text;
    QColor color;
};

GlyphSpec spec(Glyph g) {
    const QColor grey(0x8d, 0x83, 0x78);
    if (g_pads > 0) {
        switch (g) {
            case Glyph::Accept: return {QStringLiteral("A"), QColor(0x6a, 0xbf, 0x3c)};
            case Glyph::Back: return {QStringLiteral("B"), QColor(0xd8, 0x43, 0x3a)};
            case Glyph::Option: return {QStringLiteral("Y"), QColor(0xe0, 0xb6, 0x2e)};
            case Glyph::TabLeft: return {QStringLiteral("LB"), grey};
            case Glyph::TabRight: return {QStringLiteral("RB"), grey};
            case Glyph::Start: return {QStringLiteral("START"), grey};
            case Glyph::Dpad: return {QStringLiteral("✚"), grey};
            case Glyph::LeftRight: return {QStringLiteral("◀ ▶"), grey};
        }
    }
    switch (g) {
        case Glyph::Accept: return {QStringLiteral("ENTER"), grey};
        case Glyph::Back: return {QStringLiteral("ESC"), grey};
        case Glyph::Option: return {QStringLiteral("F2"), grey};
        case Glyph::TabLeft: return {QStringLiteral("PG UP"), grey};
        case Glyph::TabRight: return {QStringLiteral("PG DN"), grey};
        case Glyph::Start: return {QStringLiteral("F5"), grey};
        case Glyph::Dpad: return {QStringLiteral("ARROWS"), grey};
        case Glyph::LeftRight: return {QStringLiteral("◀ ▶"), grey};
    }
    return {QStringLiteral("?"), grey};
}

QFont glyphFont(const GlyphSpec& s, qreal size) {
    QFont f(family());
    f.setWeight(QFont::Bold);
    f.setPixelSize(qMax(8, qRound(s.text.size() <= 1 ? size * 0.56 : size * 0.42)));
    return f;
}
}  // namespace

bool chosen(const QWidget* w) { return w->hasFocus() || (w->window() && w->window()->focusWidget() == w); }

qreal scale() { return g_scale; }

bool setScaleFor(int width, int height) {
    // by the height first (the home is a 1080-high page), by the width when the window is narrow for it
    const qreal s = qBound(0.6, qMin(height / 1080.0, width / 1680.0), 2.0);
    if (qAbs(s - g_scale) < 0.004) return false;
    g_scale = s;
    return true;
}

void retheme() {
    const QWidgetList all = QApplication::allWidgets();
    for (QWidget* w : all) {
        if (w->metaObject()->indexOfMethod("rescale()") >= 0) QMetaObject::invokeMethod(w, "rescale");
        w->updateGeometry();
        w->update();
    }
}

int px(qreal v) { return v == 0 ? 0 : qMax(1, qRound(v * g_scale)); }
qreal pxf(qreal v) { return v * g_scale; }

QString family() {
    static const QString name = [] {
        const QStringList have = QFontDatabase::families();
        for (const char* want : {"Bahnschrift", "Segoe UI Semibold", "Segoe UI", "Arial"})
            if (have.contains(QLatin1String(want))) return QString::fromLatin1(want);
        return QApplication::font().family();
    }();
    return name;
}

QFont font(qreal pixels, QFont::Weight weight, qreal spacing) {
    QFont f(family());
    f.setStyleStrategy(QFont::PreferAntialias);
    f.setPixelSize(qMax(10, qRound(pixels * g_scale)));
    f.setWeight(weight);
    if (spacing != 0) f.setLetterSpacing(QFont::AbsoluteSpacing, spacing * g_scale);
    return f;
}

qreal textWidth(const QFont& f, const QString& s) { return QFontMetricsF(f).horizontalAdvance(s); }

void goldText(QPainter& p, const QRectF& r, int flags, const QString& words, const QFont& font, bool glow) {
    if (words.isEmpty()) return;
    // too wide for its room: smaller letters, never cut ones
    QFont f = font;
    qreal w = QFontMetricsF(f).horizontalAdvance(words);
    while (w > r.width() && f.pixelSize() > 12) {
        f.setPixelSize(f.pixelSize() - 2);
        w = QFontMetricsF(f).horizontalAdvance(words);
    }
    const QFontMetricsF fm(f);
    const qreal x = (flags & Qt::AlignHCenter) ? r.center().x() - w / 2 : (flags & Qt::AlignRight) ? r.right() - w : r.left();
    const qreal y = (flags & Qt::AlignTop) ? r.top() + fm.ascent() : r.top() + (r.height() - fm.height()) / 2 + fm.ascent();
    QPainterPath path;
    path.setFillRule(Qt::WindingFill);  // a letter's strokes overlap: all of them filled
    path.addText(QPointF(x, y), f, words);
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setBrush(Qt::NoBrush);
    if (glow) {
        p.setPen(QPen(QColor(208, 102, 28, 22), f.pixelSize() * 0.34, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
        p.setPen(QPen(QColor(208, 102, 28, 38), f.pixelSize() * 0.16, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawPath(path);
    }
    p.setPen(QPen(QColor(0x12, 0x0a, 0x04), qMax(2.0, f.pixelSize() * 0.07), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawPath(path);
    const QRectF b = path.boundingRect();
    QLinearGradient g(0, b.top(), 0, b.bottom());
    g.setColorAt(0.0, goldLight);
    g.setColorAt(0.48, goldDeep.lighter(160));
    g.setColorAt(0.52, goldDeep);
    g.setColorAt(1.0, goldDeep.lighter(130));
    p.setPen(Qt::NoPen);
    p.setBrush(g);
    p.drawPath(path);
    p.restore();
}

void panelFrame(QPainter& p, const QRectF& r, bool strong) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const qreal bw = pxf(strong ? 3 : 2);
    p.setPen(QPen(strong ? gold : line, bw));
    p.setBrush(strong ? panel : QColor(0x11, 0x0d, 0x0c, 0xe0));
    p.drawRoundedRect(r.adjusted(bw / 2, bw / 2, -bw / 2, -bw / 2), pxf(14), pxf(14));
    p.restore();
}

void pill(QPainter& p, const QRectF& r, const QString& label, bool current, bool enabled, const QString& tag) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const qreal bw = pxf(current ? 2 : 1);
    QLinearGradient g(0, r.top(), 0, r.bottom());
    g.setColorAt(0, current ? QColor(0xb3, 0x16, 0x1c) : QColor(0x1a, 0x14, 0x12));
    g.setColorAt(1, current ? QColor(0x5a, 0x09, 0x0c) : QColor(0x10, 0x0c, 0x0b));
    if (!enabled && !current) p.setOpacity(0.6);
    p.setPen(QPen(current ? gold : line, bw));
    p.setBrush(g);
    p.drawRoundedRect(r.adjusted(bw / 2, bw / 2, -bw / 2, -bw / 2), pxf(6), pxf(6));
    p.setOpacity(1);
    if (current) {  // a bright edge along the top of the chosen one
        QColor edge = goldLight;
        edge.setAlphaF(0.6f);
        p.fillRect(QRectF(r.left() + pxf(4), r.top() + pxf(3), r.width() - pxf(8), pxf(2)), edge);
    }
    // a label of two lines ("OFFLINE\nVERSUS"): the font shrinks until both fit its height, the widest its width
    QFont f = font(24, QFont::Bold, 2.5);
    const QStringList lines = label.split(QLatin1Char('\n'));
    auto widest = [&lines](const QFont& font) {
        qreal w = 0;
        for (const QString& l : lines) w = qMax(w, QFontMetricsF(font).horizontalAdvance(l));
        return w;
    };
    while ((widest(f) > r.width() - pxf(16) || QFontMetricsF(f).height() * lines.size() > r.height() - pxf(4)) &&
           f.pixelSize() > 10)
        f.setPixelSize(f.pixelSize() - 1);
    p.setFont(f);
    p.setPen(current ? QColor(Qt::white) : enabled ? text : faint);
    p.drawText(r, Qt::AlignCenter, label);
    if (!tag.isEmpty()) {
        const QFont tf = font(13, QFont::Bold, 1);
        const qreal tw = QFontMetricsF(tf).horizontalAdvance(tag) + pxf(12);
        const QRectF tr(r.right() - tw + pxf(4), r.top() - pxf(8), tw, pxf(22));
        p.setPen(Qt::NoPen);
        p.setBrush(enabled ? gold : QColor(0x4a, 0x3f, 0x36));
        p.drawRoundedRect(tr, pxf(3), pxf(3));
        p.setFont(tf);
        p.setPen(enabled ? QColor(0x1a, 0x0f, 0x05) : dim);
        p.drawText(tr, Qt::AlignCenter, tag);
    }
    p.restore();
}

void setPads(int count) { g_pads = count; }
int pads() { return g_pads; }

qreal glyphWidth(Glyph g, qreal size) {
    const GlyphSpec s = spec(g);
    if (g_pads > 0 && s.text.size() <= 1) return size;
    return qMax(size, QFontMetricsF(glyphFont(s, size)).horizontalAdvance(s.text) + size * 0.55);
}

void drawGlyph(QPainter& p, const QPointF& topLeft, Glyph g, qreal size) {
    const GlyphSpec s = spec(g);
    const qreal w = glyphWidth(g, size);
    const QRectF r(topLeft.x(), topLeft.y(), w, size);
    const bool round = g_pads > 0 && s.text.size() <= 1;
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(s.color, qMax(1.5, size * 0.06)));
    p.setBrush(QColor(0x0c, 0x0a, 0x09));
    const qreal radius = round ? size / 2 : size * 0.22;
    p.drawRoundedRect(r.adjusted(1, 1, -1, -1), radius, radius);
    p.setFont(glyphFont(s, size));
    p.setPen(s.color);
    p.drawText(r, Qt::AlignCenter, s.text);
    p.restore();
}
}  // namespace theme
