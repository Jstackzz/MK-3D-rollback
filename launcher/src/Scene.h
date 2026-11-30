#pragma once
// The new launcher's scene, after the games' own menus: a dark, greyed place with embers drifting through it, words
// for menus and a glowing gold line under the one chosen. No window frames, no boxed buttons.
// - EmberLayer paints the scene behind a window's contents (the main window's, and every popup's);
// - scene::install makes every dialog opened while the scene is on (scene::setActive) an overlay in it: no frame, the
//   scene behind its contents, the launcher dimmed under it. Dialogs are dressed from outside (an application event
//   filter), so the pages and the dialogs' own code stay as they are.

#include <QElapsedTimer>
#include <QList>
#include <QPixmap>
#include <QTimer>
#include <QWidget>

#include <functional>

class QPainter;

class EmberLayer : public QWidget {
public:
    // behind parent's other children, as large as parent; heading: the window's title drawn at its top (a dialog
    // without a heading of its own)
    explicit EmberLayer(QWidget* parent, bool heading = false, bool panel = false);
    // true: the embers hold still (a game is running: its frames come first)
    static std::function<bool()> quiet;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    struct Ember {
        float x, y, vx, vy, size, age, life, phase;
    };
    void spawn(Ember& e, bool anywhere);
    void tick();

    QList<Ember> embers_;
    QTimer timer_;
    QElapsedTimer clock_;
    qint64 last_ = 0;
    QPixmap still_;  // the scene without its embers, painted once per size
    bool heading_, panel_;
};

namespace scene {
void install(QWidget* mainWindow);  // once; dialogs are dressed while the scene is on
void setActive(bool on);
bool active();
// the glowing gold line under the chosen word: from x, w wide, its top at y
void glowLine(QPainter& p, qreal x, qreal y, qreal w, qreal strength = 1.0);
}  // namespace scene
