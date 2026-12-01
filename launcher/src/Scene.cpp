#include "Scene.h"

#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QFileDialog>
#include <QLabel>
#include <QPainter>
#include <QPointer>

#include "Theme.h"

namespace {
bool g_active = false;
QPointer<QWidget> g_main;
QPointer<QWidget> g_veil;  // the launcher dimmed under an overlay
int g_overlays = 0;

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
        p.fillRect(rect(), QColor(0, 0, 0, 0xd0));
    }
};

void showVeil(bool on) {
    if (!g_main) return;
    if (!g_veil) g_veil = new Veil(g_main);
    if (on) g_veil->raise();
    g_veil->setVisible(on && g_active);
}

// behind a dialog's contents: the panel, its gold edge, and its title when it has no heading of its own
class Chrome : public QWidget {
public:
    Chrome(QWidget* dialog, bool heading) : QWidget(dialog), heading_(heading) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        dialog->installEventFilter(this);
        setGeometry(dialog->rect());
        lower();
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == parentWidget()) {
            if (event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
            else if (event->type() == QEvent::WindowTitleChange) update();
        }
        return false;
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.fillRect(rect(), theme::panel);
        const qreal bw = theme::pxf(3);
        p.setPen(QPen(theme::gold, bw));
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(rect()).adjusted(bw / 2, bw / 2, -bw / 2, -bw / 2));
        if (heading_)
            theme::goldText(p, QRectF(theme::pxf(40), theme::pxf(30), width() - theme::pxf(80), theme::pxf(64)), Qt::AlignHCenter,
                            parentWidget()->windowTitle().toUpper(), theme::font(44, QFont::Black, 4));
    }

private:
    bool heading_;
};

// every dialog opened while the scene is on: no frame, the panel behind it, room around its contents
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
        const bool own = dialog->property("ownHeading").toBool();
        const int side = theme::px(own ? 34 : 60);
        dialog->setContentsMargins(side, theme::px(own ? 30 : 116), side, theme::px(own ? 26 : 40));
        if (dialog->inherits("QMessageBox"))  // a message: no Windows sign beside its words
            if (auto* icon = dialog->findChild<QLabel*>(QStringLiteral("qt_msgboxex_icon_label"))) icon->hide();
        new Chrome(dialog, !own);
    }
};
}  // namespace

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

}  // namespace scene
