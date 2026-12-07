#pragma once
// The launcher with a controller, through SDL3 as the games read theirs (XInput, Windows.Gaming.Input and HIDAPI:
// Xbox and PlayStation pads, fight sticks): while a launcher window is in front, the d-pad or the left stick moves the
// focus to the nearest control that way (or moves within a list or table first), A presses it, B backs out of a
// dialog (never the match-found or rematch prompt: a match should not go by a slip), LB / RB switch pages and START
// finds a match on a queue page. A window that comes up over a game ignores the buttons held from the game until they
// are let go. While a match is played or a game is open (`paused`) the buttons are the game's alone, wherever the
// focus is: a launcher left in front by a game that could not take the focus must not act on a fight's presses, nor
// on what the player does in the game's menus (the mouse and the keyboard still work in the launcher then). The one
// exception (2.0.12): the launcher's lobby, up in front of the player's game for a lobby made or joined there, is
// steered with the controller, and the game's menu leaves the presses to it meanwhile (MainWindow, ui.json
// launcher_pad).

#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QTimer>

#include <functional>

class QWidget;
struct SDL_Gamepad;

class GamepadNav : public QObject {
    Q_OBJECT
public:
    explicit GamepadNav(QObject* parent = nullptr);
    ~GamepadNav() override;

    // what LB / RB (-1 / +1) and START do in the main window
    std::function<void(int)> onPage;
    std::function<void()> onStart;
    std::function<void()> onBack;  // B in the main window (the new launcher: back to its home)
    std::function<bool()> paused;
    std::function<void()> onOption;  // Y in the main window
    // the focus from a control to the nearest one that way, as the d-pad moves it (the arrow keys of the launcher's
    // own rows and pills do the same)
    static void moveFocus(QWidget* from, int dx, int dy);
    // an overlay inside a window (the on-screen keyboard, a list to choose from): while it is up the focus stays in
    // it, B closes it (Esc to it), START is its Enter and Y its Backspace
    static void pushScope(QWidget* overlay);
    static void popScope(QWidget* overlay);
    static QWidget* scopeIn(QWidget* window);
    // a dialog that B leaves alone (its own buttons decide)
    static void keepFromBack(QWidget* dialog);
    // the controllers steer the launcher now: one of its windows is in front and nothing pauses it (`paused`)
    bool inFront() const { return front_; }

signals:
    void frontChanged(bool front);  // inFront() changed

private:
    enum Button { Up, Down, Left, Right, A, B, Start, PrevPage, NextPage, Option, kButtons };
    void tick();
    void openPads();
    unsigned readButtons();
    void press(Button b);
    void pressNow(Button b);
    void move(int dx, int dy);
    static void moveFrom(QWidget* window, QWidget* from, int dx, int dy);
    void activate();

    QTimer timer_;
    QList<SDL_Gamepad*> pads_;
    QElapsedTimer sinceOpen_, sinceFront_, held_[kButtons];
    bool ready_ = false, front_ = false;
    unsigned raw_ = 0;      // every controller's buttons together, last tick
    unsigned last_ = 0;     // the ones that counted last tick
    unsigned latched_ = 0;  // held when a launcher window came to the front: they count once let go
    int repeats_[kButtons] = {};
};
