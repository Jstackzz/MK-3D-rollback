#pragma once
// Account sign-in/registration, the match-found accept prompt, the Kasual rematch prompt, lobby creation, and the
// update offer.

#include <QDialog>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>

#include "GameData.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class ServerClient;

class LoginDialog : public QDialog {
    Q_OBJECT
public:
    explicit LoginDialog(ServerClient* server, const QString& lastName, QWidget* parent = nullptr);
    bool remember() const;
    QString name() const;
    void askForNewAccount();  // opened by itself on a PC with no account yet: a new one, and why it is asked

private:
    void setRegistering(bool on);
    void submit();
    void onMessage(const QJsonObject& msg);

    ServerClient* server_;
    QLabel* title_;
    QLabel* intro_;
    QLabel* error_;
    QLineEdit* name_;
    QLineEdit* password_;
    QLineEdit* confirm_;
    QLabel* confirmLabel_;
    QCheckBox* remember_;
    QPushButton* submit_;
    QPushButton* switch_;
    bool registering_ = false;
    int pendingId_ = -1;
    QPointer<QWidget> firstRow_;  // the name's row
};

class MatchFoundDialog : public QDialog {
    Q_OBJECT
public:
    // rankText: ranked, the player's own rank and Elo (the opponent's stay hidden until both accept)
    MatchFoundDialog(const QJsonObject& found, const QString& gameTitle, const QString& modeName,
                     const QString& characterName, const QString& rankText = {}, QWidget* parent = nullptr);
    QString matchId() const { return matchId_; }

private:
    QString matchId_;
    QProgressBar* bar_;
    QLabel* countdown_;
    QTimer tick_;
    qint64 deadlineMs_ = 0;
};

// After a Kasual match, over the game once it has played the match's end: the score against the opponent and what
// comes next, REMATCH (in kombat both go back to character select and pick again, when both choose it) or LEAVE, as
// on the Kasual page's series card, which it mirrors
class RematchDialog : public QDialog {
    Q_OBJECT
public:
    explicit RematchDialog(QWidget* parent = nullptr);
    // the card's state: its title, score and info line, whether a choice can still be made
    void update(const QString& title, const QString& score, const QString& info, bool canChoose);

signals:
    void chose(const QString& choice);  // "rematch" or "leave"

private:
    QLabel* title_;
    QLabel* score_;
    QLabel* info_;
    QPushButton* rematch_;
};

// A newer release the server names (Updater): what it is and what is new, UPDATE NOW or LATER; while it downloads and
// installs, how far it is (CANCEL until the files go in). `required`: this launcher is too old for the server;
// `blocker`: why it cannot update itself (UPDATE NOW opens the release's page instead).
class UpdateDialog : public QDialog {
    Q_OBJECT
public:
    UpdateDialog(const QJsonObject& release, bool required, const QString& blocker, QWidget* parent = nullptr);
    void setProgress(const QString& text, int percent);  // percent -1: no measure
    void setWaiting(const QString& text);                // downloaded; installs once the match or the game is over
    void setFailed(const QString& text);                 // nothing changed: TRY AGAIN or LATER

signals:
    void updateNow();
    void cancelRequested();

private:
    QLabel* status_;
    QProgressBar* bar_;
    QPushButton* now_;
    QPushButton* later_;
    bool running_ = false;
    bool barShown_ = false;  // the progress bar shows (the status panel draws it)
};

class CreateLobbyDialog : public QDialog {
    Q_OBJECT
public:
    // kingOfTheHill: the server has King of the Hill lobbies (the box is greyed out otherwise; Online Practice has none)
    CreateLobbyDialog(const Game& game, const QString& defaultName, bool kingOfTheHill, QWidget* parent = nullptr);
    QString name() const;
    QString mode() const;
    QString password() const;
    int rounds() const;
    bool deathTraps() const;
    bool kingOfTheHill() const;
    // opened for one kind of lobby (the home's tiles): "koth" King of the Hill ticked, "practice" Online Practice
    // alone (nothing to set but the button); the King of the Hill box is then not saved as the next lobby's default
    void preset(const Game& game, const QString& kind);
    // opened for a lobby that is there already, by its host (docs/PROTOCOL.md 1.10.5): its mode, rounds, death traps
    // and King of the Hill as they are now (a private match's rounds alone), and Save
    void change(const QJsonObject& lobby);
    bool offersDeathTraps() const;  // the mode chosen has them

private:
    QLineEdit* name_;
    QComboBox* mode_;
    QLineEdit* password_;
    QComboBox* rounds_;
    QCheckBox* deathTraps_;
    QCheckBox* koth_;
    QPushButton* ok_ = nullptr;
};
