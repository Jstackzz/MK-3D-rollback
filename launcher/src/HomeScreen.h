#pragma once
// The home, after MK Arcade Online's: the chosen game's title, year, a line about it and whether it is ready; the
// three games as a carousel of cards, the chosen one in the middle in a gold frame showing pictures of the player's own
// game (GameArt.h), its neighbours dimmed at the sides; and under them one row of pills for what to do with it:
// PLAY ONLINE, OFFLINE VERSUS, CONTROLS, OPTIONS, JUKEBOX, LEADERBOARD, PLAYERS ONLINE, QUIT. LB / RB (Page Up /
// Page Down) change the game from anywhere. It decides nothing itself: MainWindow opens what a pill names.

#include <QElapsedTimer>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QTimer>
#include <QVariantAnimation>

#include "Widgets.h"

class Pill;
class PillRow;
class MatchController;
class ServerClient;

class Carousel : public QWidget {
    Q_OBJECT
public:
    explicit Carousel(QWidget* parent = nullptr);
    void setCurrent(const QString& gameId, bool animate = true);
    QString current() const;
    void step(int d);
    void reload();          // the games' pictures and whether each is set up, again
    QImage art() const;     // the chosen game's picture now, for the backdrop
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void picked(const QString& gameId);
    void activated();   // A on it, or a click on the chosen card
    void artChanged();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    struct Card {
        QString id, title, shortName, year;
        bool ready = false;
        QImage logo;
        QList<QImage> stills;
    };
    QRectF cardRect(qreal offset, qreal* scale = nullptr, qreal* opacity = nullptr) const;
    qreal offsetOf(int i) const;
    void paintCard(QPainter& p, const Card& card, const QRectF& r, qreal scale, bool current);
    void tick();
    QList<Card> cards_;
    int index_ = 0;
    qreal pos_ = 0;
    QVariantAnimation anim_;
    QTimer timer_;
    QElapsedTimer slideClock_;
    int slide_ = 0;
    int artRevision_ = -1;
};

class HomeScreen : public Page {
    Q_OBJECT
public:
    HomeScreen(ServerClient* server, MatchController* controller, QWidget* parent = nullptr);
    void setGame(const QString& gameId) override;
    void refreshGames();
    void focusFirst() override;
    void stepGame(int d);
    QImage art() const;
    void setNews(const QString& text);  // one line under the game's status: the server's word, an update's

signals:
    void gamePicked(const QString& gameId);
    // a pill: "play", "versus", "controls", "options", "jukebox", "quit" (development: "online")
    void open(const QString& what);
    void artChanged();

public slots:
    void rescale();

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    ServerClient* server_;
    MatchController* controller_;
    Carousel* carousel_;
    PillRow* pills_;
    QWidget* info_;
    QString news_;
    QJsonObject online_;
    QPointer<QWidget> lastPill_;
};
