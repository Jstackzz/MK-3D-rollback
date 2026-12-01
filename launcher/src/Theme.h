#pragma once
// The launcher's look, after MK Arcade Online's (its Theme.qml): the colours, the typeface (Bahnschrift, the one
// Windows ships; nothing of it is in the package), the lettering in gold metal, and the controller button hints.
// Everything is measured for a 1920x1080 screen and scaled to the window (px).

#include <QColor>
#include <QFont>
#include <QPointF>
#include <QRectF>
#include <QString>

class QPainter;
class QWidget;

namespace theme {
inline const QColor bg{0x07, 0x06, 0x05}, panel{0x15, 0x11, 0x0f}, panelHi{0x22, 0x1a, 0x16}, line{0x3d, 0x2f, 0x27},
    text{0xf1, 0xe8, 0xda}, dim{0xa5, 0x9a, 0x8b}, faint{0x6e, 0x65, 0x5a}, red{0xd0, 0x18, 0x1f},
    redDeep{0x5c, 0x0a, 0x0c}, gold{0xee, 0xbd, 0x55}, goldLight{0xff, 0xe9, 0xa8}, goldDeep{0x8b, 0x5e, 0x1a},
    good{0x7c, 0xcf, 0x6a}, bad{0xff, 0x5a, 0x4f}, rowFill{0x2a, 0x17, 0x14};

// the widget is the one chosen in its window: it has the focus, or would have it were its window in front (a
// window behind a game or under a popup still shows where the choice stands)
bool chosen(const QWidget* w);
qreal scale();
// the window's size gives the scale; true when it changed (the widgets then lay themselves out again: retheme)
bool setScaleFor(int width, int height);
void retheme();  // every widget's size and picture again, after the scale changed
int px(qreal v);
qreal pxf(qreal v);
QString family();
QFont font(qreal pixels, QFont::Weight weight = QFont::Bold, qreal spacing = 0);
qreal textWidth(const QFont& f, const QString& s);

// lettering in a gold gradient over a dark outline, with an ember glow behind it
void goldText(QPainter& p, const QRectF& r, int flags, const QString& text, const QFont& f, bool glow = true);
// a rounded panel: `strong` the gold-edged one of an overlay
void panelFrame(QPainter& p, const QRectF& r, bool strong = false);
// a pill button as MK Arcade Online's ModeButton
void pill(QPainter& p, const QRectF& r, const QString& label, bool current, bool enabled = true, const QString& tag = {});

// a controller's button, or the key that does the same when no controller is plugged in
enum class Glyph { Accept, Back, Option, TabLeft, TabRight, Start, Dpad, LeftRight };
void setPads(int count);  // GamepadNav: how many controllers are plugged in
int pads();
qreal glyphWidth(Glyph g, qreal size);
void drawGlyph(QPainter& p, const QPointF& topLeft, Glyph g, qreal size);
}  // namespace theme
