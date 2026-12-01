#pragma once
// The new launcher's home, a game's main menu in the scene (Scene.h): the ways to play as a menu of large words, the
// rest of the launcher as small ones, the three games to choose from (each one's logo from the player's own disc)
// and the news (the server's message of the day, its notices, an update's notes). No boxes: the word pointed at or
// focused turns white over a glowing gold line. Every choice is a button, so the mouse, the keyboard and a controller (GamepadNav) reach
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
    QSize sizeHint() const override { return {180, 176}; }
    QSize minimumSizeHint() const override { return {130, 176}; }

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
    QString text() const { return text_; }
    void setLive(const QString& live);
    void setGold(bool gold) { gold_ = gold; }  // the ranked tile's accent
    QSize sizeHint() const override { return large_ ? QSize(440, 66) : QSize(130, 34); }
    QSize minimumSizeHint() const override { return large_ ? QSize(300, 66) : QSize(110, 34); }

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
    bool eventFilter(QObject* watched, QEvent* event) override;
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
    QLabel* hint_;  // what the menu's word pointed at or focused is
    QLabel* onlineLine_;
    QTextBrowser* news_;
    QJsonObject stats_, online_, update_;
    QString motd_;
    bool focusedOnce_ = false;
    QStringList notices_;
};
