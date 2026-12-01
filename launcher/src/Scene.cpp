#include "Scene.h"

#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QFileDialog>
#include <QLabel>
#include <QPainter>
#include <QPointer>
#include <QRandomGenerator>

#include <cmath>

#include "Style.h"

std::function<bool()> EmberLayer::quiet;

namespace {
bool g_active = false;
QPointer<QWidget> g_main;
QPointer<QWidget> g_veil;  // the launcher dimmed under an overlay
int g_overlays = 0;

float rnd(float from, float to) { return from + float(QRandomGenerator::global()->generateDouble()) * (to - from); }

// the launcher dimmed while an overlay is up
class Veil : public QWidget {
public:
    explicit Veil(QWidget* parent) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        parent->installEventFilter(this);
        setGeometry(parent->rect());
        hide();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == parentWidget() && event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
        return false;
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), QColor(0, 0, 0, 165));
    }
};

void showVeil(bool on) {
    if (!g_main) return;
    if (!g_veil) g_veil = new Veil(g_main);
    if (on) g_veil->raise();
    g_veil->setVisible(on && g_active);
}

// every dialog opened while the scene is on: no frame, the scene behind it, room around its contents
class Dresser : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        const QEvent::Type t = event->type();
        if (t != QEvent::Polish && t != QEvent::Show && t != QEvent::Hide) return false;
        auto* dialog = qobject_cast<QDialog*>(watched);
        if (!dialog || !dialog->isWindow()) return false;
        if (t == QEvent::Polish) {
            if (g_active && !dialog->property("sceneDressed").toBool() && !qobject_cast<QFileDialog*>(dialog)) dress(dialog);
        } else if (dialog->property("sceneDressed").toBool()) {
            g_overlays = qMax(0, g_overlays + (t == QEvent::Show ? 1 : -1));
            showVeil(g_overlays > 0);
        }
        return false;
    }

private:
    static void dress(QDialog* dialog) {
        dialog->setProperty("sceneDressed", true);
        dialog->setWindowFlags(dialog->windowFlags() | Qt::FramelessWindowHint);
        // its own heading (MATCH FOUND, NEW LOBBY, the account window's), else its title drawn above its contents
        bool own = false;
        for (QLabel* l : dialog->findChildren<QLabel*>())
            if (l->objectName() == QLatin1String("PageTitle") || l->objectName() == QLatin1String("MatchFound")) own = true;
        dialog->setContentsMargins(40, own ? 26 : 78, 40, 26);
        if (dialog->inherits("QMessageBox")) {  // a message: room around its words, and no Windows sign beside them
            dialog->setContentsMargins(90, 84, 90, 30);
            if (auto* icon = dialog->findChild<QLabel*>(QStringLiteral("qt_msgboxex_icon_label"))) icon->hide();
        }
        new EmberLayer(dialog, !own, true);
    }
};
}  // namespace

EmberLayer::EmberLayer(QWidget* parent, bool heading, bool panel) : QWidget(parent), heading_(heading), panel_(panel) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setObjectName(QStringLiteral("SceneBackdrop"));
    parent->installEventFilter(this);
    setGeometry(parent->rect());
    lower();
    timer_.setInterval(40);
    connect(&timer_, &QTimer::timeout, this, &EmberLayer::tick);
    timer_.start();
    clock_.start();
}

bool EmberLayer::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget()) {
        if (event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
        else if (event->type() == QEvent::WindowTitleChange) update();
    }
    return false;
}

void EmberLayer::spawn(Ember& e, bool anywhere) {
    const float w = float(width()), h = float(height());
    // most rise from the fire's side, low on the right; a few from anywhere along the ground
    e.x = rnd(0, 1) < 0.7f ? rnd(w * 0.45f, w * 1.02f) : rnd(0, w);
    e.y = anywhere ? rnd(0, h) : h + rnd(2, 30);
    e.vx = rnd(-16, -3);
    e.vy = rnd(-34, -10);
    e.size = rnd(0.9f, 2.6f);
    e.life = rnd(7, 16);
    e.age = anywhere ? rnd(0, e.life) : 0;
    e.phase = rnd(0, 6.28f);
}

void EmberLayer::tick() {
    const qint64 now = clock_.elapsed();
    const float dt = qMin(0.1f, float(now - last_) / 1000.0f);
    last_ = now;
    // only where it is looked at: a hidden or minimized window, one behind a game, or a game running costs nothing
    QWidget* win = window();
    if (!isVisible() || win->isMinimized() || !win->isActiveWindow() || (quiet && quiet())) return;
    const int want = qBound(12, width() * height() / 24000, 70);
    while (embers_.size() < want) {
        Ember e;
        spawn(e, true);
        embers_ << e;
    }
    while (embers_.size() > want) embers_.removeLast();
    for (Ember& e : embers_) {
        e.age += dt;
        e.x += (e.vx + 9.0f * std::sin(e.phase + e.age * 0.9f)) * dt;
        e.y += e.vy * dt;
        if (e.age > e.life || e.y < -10 || e.x < -10) spawn(e, false);
    }
    update();
}

void EmberLayer::paintEvent(QPaintEvent*) {
    const qreal dpr = devicePixelRatioF();
    if (still_.size() != size() * dpr) {
        still_ = QPixmap(size() * dpr);
        still_.setDevicePixelRatio(dpr);
        QPainter s(&still_);
        s.setRenderHint(QPainter::Antialiasing);
        const qreal w = width(), h = height();
        s.fillRect(rect(), QColor(0x07, 0x07, 0x09));
        // a greyed place: a haze of light in the middle of it, dark at its edges
        QRadialGradient haze(QPointF(w * 0.5, h * 0.42), qMax(w, h) * 0.62);
        haze.setColorAt(0, QColor(0x2E, 0x2F, 0x33));
        haze.setColorAt(0.55, QColor(0x17, 0x17, 0x1A));
        haze.setColorAt(1, QColor(0x07, 0x07, 0x09));
        s.fillRect(rect(), haze);
        if (!panel_) {
            // far shapes in the haze: broken pillars, darker the nearer
            s.setPen(Qt::NoPen);
            const struct { qreal x, top, wide; int alpha; } pillars[] = {
                {0.07, 0.30, 0.050, 46}, {0.165, 0.46, 0.034, 30}, {0.80, 0.22, 0.062, 58}, {0.905, 0.40, 0.040, 36}, {0.60, 0.52, 0.026, 22}};
            for (const auto& c : pillars) {
                const QRectF shaft(w * c.x, h * c.top, w * c.wide, h * (1.0 - c.top));
                s.setBrush(QColor(0, 0, 0, c.alpha));
                s.drawRect(shaft);
                s.drawRect(QRectF(shaft.left() - shaft.width() * 0.18, shaft.top() - h * 0.022, shaft.width() * 1.36, h * 0.022));
            }
        }
        // a fire's light low on the right
        QRadialGradient fire(QPointF(w * 0.74, h * 1.08), qMax(w, h) * 0.55);
        fire.setColorAt(0, QColor(255, 118, 36, panel_ ? 38 : 64));
        fire.setColorAt(0.5, QColor(170, 40, 16, panel_ ? 12 : 22));
        fire.setColorAt(1, QColor(0, 0, 0, 0));
        s.fillRect(rect(), fire);
        // the ground, and the dark the words stand on
        QLinearGradient ground(0, h * 0.55, 0, h);
        ground.setColorAt(0, QColor(0, 0, 0, 0));
        ground.setColorAt(1, QColor(0, 0, 0, 150));
        s.fillRect(rect(), ground);
        if (panel_) {  // an overlay's edge: a thin gold line above and below it
            scene::glowLine(s, w * 0.08, 0, w * 0.84, 0.8);
            scene::glowLine(s, w * 0.08, h - 2, w * 0.84, 0.5);
        }
    }
    static const QPixmap spark = [] {
        QPixmap pm(48, 48);
        pm.fill(Qt::transparent);
        QPainter s(&pm);
        QRadialGradient g(QPointF(24, 24), 24);
        g.setColorAt(0, QColor(255, 236, 190, 255));
        g.setColorAt(0.16, QColor(255, 176, 84, 235));
        g.setColorAt(0.4, QColor(255, 120, 40, 70));
        g.setColorAt(1, QColor(255, 90, 20, 0));
        s.fillRect(pm.rect(), g);
        return pm;
    }();
    QPainter p(this);
    p.drawPixmap(0, 0, still_);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    for (const Ember& e : embers_) {
        const float t = e.age / e.life;
        const float fade = t < 0.12f ? t / 0.12f : t > 0.7f ? (1.0f - t) / 0.3f : 1.0f;
        const float flicker = 0.75f + 0.25f * std::sin(e.phase * 3 + e.age * 5.0f);
        // a soft spark: a bright point in its own glow
        const qreal r = e.size * 4.0;
        p.setOpacity(qBound(0.0f, fade * flicker, 1.0f));
        p.drawPixmap(QRectF(e.x - r, e.y - r, 2 * r, 2 * r), spark, QRectF(spark.rect()));
    }
    p.setOpacity(1.0);
    if (heading_) {
        const QString title = parentWidget()->windowTitle().toUpper();
        QFont f = style::headingFont(15);
        f.setLetterSpacing(QFont::AbsoluteSpacing, 3);
        p.setFont(f);
        p.setPen(QColor(0xF4, 0xEE, 0xE6));
        const QRectF r(24, 22, width() - 48, 34);
        p.drawText(r, Qt::AlignHCenter | Qt::AlignVCenter, QFontMetricsF(f).elidedText(title, Qt::ElideRight, r.width()));
        const qreal tw = qMin(r.width(), QFontMetricsF(f).horizontalAdvance(title) + 60);
        scene::glowLine(p, (width() - tw) / 2, 60, tw);
    }
}

namespace scene {

void install(QWidget* mainWindow) {
    if (g_main) return;
    g_main = mainWindow;
    qApp->installEventFilter(new Dresser(qApp));
}

void setActive(bool on) {
    g_active = on;
    if (!on) showVeil(false);
}

bool active() { return g_active; }

void glowLine(QPainter& p, qreal x, qreal y, qreal w, qreal strength) {
    if (w <= 0) return;
    const auto band = [&](const QColor& mid) {
        QLinearGradient g(x, 0, x + w, 0);
        QColor end = mid;
        end.setAlpha(0);
        g.setColorAt(0, end);
        g.setColorAt(0.22, mid);
        g.setColorAt(0.78, mid);
        g.setColorAt(1, end);
        return g;
    };
    p.save();
    p.setPen(Qt::NoPen);
    p.fillRect(QRectF(x, y - 4, w, 10), band(QColor(255, 140, 40, int(34 * strength))));  // its glow
    p.fillRect(QRectF(x, y - 1.5, w, 5), band(QColor(255, 178, 70, int(70 * strength))));
    p.fillRect(QRectF(x, y, w, 2), band(QColor(255, 222, 140, int(255 * qMin(1.0, strength)))));
    p.restore();
}

}  // namespace scene
