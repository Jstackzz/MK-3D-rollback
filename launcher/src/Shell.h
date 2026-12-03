#pragma once
// What stands around every screen of the new layout: the backdrop (Deception's menu storm once the player has
// Deception set up, Storm.h; else the chosen game's picture across the whole window, soft and dark, over drawn stone
// and embers), the top bar (the brand on the home; elsewhere a small line over a big gold title, and the account chip),
// the prompt bar of button hints along the bottom, and the toast for notices.

#include <QElapsedTimer>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <functional>

#include "Storm.h"
#include "Theme.h"

class Backdrop : public QWidget {
public:
    explicit Backdrop(QWidget* parent);
    // the picture behind everything (null: none), fading in over the one before
    void setArt(const QImage& art);
    // Deception's storm (Storm.h): once it is ready it is the backdrop, in place of the picture and the embers
    void setStorm(storm::Storm* s);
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
    QElapsedTimer clock_, fade_;
    qint64 last_ = 0;
    QPixmap base_, vignette_, art_, before_, flat_;
    QImage source_;
    QImage stormFrame_, stormEdges_;  // the storm as last drawn, dressed; its dark edges, at its own small size
    double stormAt_ = -1;  // ... at that storm time
    QSize stormFor_;  // ... for this size
    qint64 artKey_ = 0;
    QPointer<storm::Storm> storm_;
};

class TopBar : public QWidget {
    Q_OBJECT
public:
    explicit TopBar(QWidget* parent = nullptr);
    void setHome(bool home);
    void setTitles(const QString& over, const QString& title);
    // the account chip: its dot, its text, the dimmer words after it, the player's rank badge
    void setAccount(const QColor& dot, const QString& text, const QString& more, const QString& rank, bool signedIn);
    void setActivity(const QString& text);  // a search, a match, a game running; "" for none
    QSize sizeHint() const override;

signals:
    void accountPressed();
    void activityPressed();

public slots:
    void rescale();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;

private:
    bool home_ = false, signedIn_ = false;
    QString over_, title_, account_, more_, rank_, activity_;
    QColor dot_;
    QRectF chip_, activityChip_;
};

struct Prompt {
    theme::Glyph glyph;
    QString text;
};

class PromptBar : public QWidget {
    Q_OBJECT
public:
    explicit PromptBar(QWidget* parent = nullptr);
    void setPrompts(const QList<Prompt>& prompts);
    void setNote(const QString& note);      // at the left: the version
    void setUpdate(const QString& text);    // beside it, a pill to press: "UPDATE TO 2.0.0"; "" for none
    QSize sizeHint() const override;

signals:
    void pressed(int glyph);  // a hint clicked: as that button
    void updatePressed();

public slots:
    void rescale();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    QList<Prompt> prompts_;
    QList<QRectF> hit_;
    QString note_, update_;
    QRectF updateRect_;
    int pads_ = -1;
};

class Toast : public QWidget {
public:
    explicit Toast(QWidget* parent);
    void say(const QString& text, bool warn);
    void setBottom(int margin);  // how far under the window's top edge it stands

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    void place();
    QString text_;
    bool warn_ = false;
    int bottom_ = 16;
};
