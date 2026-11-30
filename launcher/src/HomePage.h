#pragma once
// The new launcher's home: the three games as big choices (each one's logo from the player's own disc), the ways to
// play as large tiles, the news (the server's message of the day, its notices, an update's notes) and the rest of the
// launcher as small tiles. Every choice is a button, so the mouse, the keyboard and a controller (GamepadNav) reach
// them alike. It decides nothing itself: MainWindow opens what a tile names.

#include <QAbstractButton>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QStringList>

#include "Widgets.h"

class QLabel;
class QTextBrowser;
class MatchController;
class ServerClient;

// a game as a big choice: its logo, its name, and whether it is set up on this PC
class GameCard : public QAbstractButton {
    Q_OBJECT
public:
    GameCard(const QString& gameId, const QString& title, const QString& edition, QWidget* parent = nullptr);
    QString gameId() const { return gameId_; }
    void setLogo(const QImage& logo);
    void setReady(bool ready);
    QSize sizeHint() const override { return {300, 132}; }
    QSize minimumSizeHint() const override { return {220, 116}; }

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QString gameId_, title_, edition_;
    QImage logo_;
    bool ready_ = false;
};

// a way to play (large: a name, what it is, and a line that changes with the server's counts) or a part of the
// launcher (small: a name)
class HomeTile : public QAbstractButton {
    Q_OBJECT
public:
    HomeTile(const QString& what, const QString& title, const QString& text, bool large, QWidget* parent = nullptr);
    QString what() const { return what_; }
    void setLive(const QString& live);
    void setGold(bool gold) { gold_ = gold; }  // the ranked tile's accent
    QSize sizeHint() const override { return large_ ? QSize(250, 128) : QSize(150, 44); }
    QSize minimumSizeHint() const override { return large_ ? QSize(200, 104) : QSize(120, 40); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QString what_, title_, text_, live_;
    bool large_, gold_ = false;
};

class HomePage : public Page {
    Q_OBJECT
public:
    HomePage(ServerClient* server, MatchController* controller, QWidget* parent = nullptr);
    void setGame(const QString& gameId) override;
    void refreshGames();  // each game's logo and whether it is set up (after a build, or a folder changed)
    void focusFirst();    // the focus on a tile, so a controller's d-pad starts from the home's choices
    // an update the server offers (Updater::usable's release, {} for none): its notes lead the news
    void setUpdate(const QJsonObject& release);
    void addNews(const QString& text, bool warn);  // a notice of the server's, kept for this run

signals:
    void gamePicked(const QString& gameId);
    // a tile: "ranked", "casual", "lobby", "koth", "practice", "single", "leaderboard", "jukebox", "controls",
    // "settings", "build", "support"
    void open(const QString& what);

protected:
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void updateLive();
    void updateNews();
    HomeTile* tile(const QString& what) const;

    ServerClient* server_;
    MatchController* controller_;
    QList<GameCard*> cards_;
    QList<HomeTile*> tiles_;
    QLabel* playHeading_;
    QLabel* onlineLine_;
    QTextBrowser* news_;
    QJsonObject stats_, online_, update_;
    QString motd_;
    bool focusedOnce_ = false;
    QStringList notices_;
};
