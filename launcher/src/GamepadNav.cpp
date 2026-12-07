#include "GamepadNav.h"

#include "AppPaths.h"
#include "Controls.h"
#include "Theme.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QKeyEvent>
#include <QLineEdit>
#include <QMainWindow>
#include <QPointer>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTextEdit>

#include <SDL3/SDL.h>

#include <algorithm>

#include <windows.h>

namespace {

constexpr int kTickMs = 16;
constexpr qint64 kQuietMs = 250;                         // after a launcher window came to the front
constexpr qint64 kRepeatDelayMs = 380, kRepeatMs = 110;  // a direction held
constexpr int kStickOn = 20000, kStickOff = 12000;       // the left stick as directions (pushed, let go)

// the foreground window is one of this launcher's: what the controllers do is meant for it (the games read them too,
// in the background, and the launcher must not act on what a player does in a game)
bool AnyWindow() {
    static const bool anyWindow = qEnvironmentVariableIsSet("MK3D_PAD_ANY_WINDOW");  // tests on Qt's offscreen platform
    return anyWindow;
}

// the window the controller steers: the active one (on the offscreen platform none is active once a popup closed:
// the popup that is up, else the main window)
QWidget* FrontWindow() {
    if (QWidget* w = QApplication::activeWindow()) return w;
    if (!AnyWindow()) return nullptr;
    if (QWidget* w = QApplication::activeModalWidget()) return w;
    QWidget* main = nullptr;
    for (QWidget* w : QApplication::topLevelWidgets()) {
        if (!w->isVisible()) continue;
        if (qobject_cast<QDialog*>(w)) return w;
        if (qobject_cast<QMainWindow*>(w)) main = w;
    }
    return main;
}

QWidget* FocusIn(QWidget* window) {
    QWidget* f = QApplication::focusWidget();
    if (f && f->window() == window) return f;
    return window ? window->focusWidget() : nullptr;
}

QList<QPointer<QWidget>> g_scopes;

bool LauncherInFront() {
    if (AnyWindow()) return FrontWindow() != nullptr;
    if (!QApplication::activeWindow()) return false;
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

// what the focus can go to: the controls, not the logs and texts to read
bool Navigable(QWidget* w) {
    if (!w->isVisible() || !w->isEnabled() || !(w->focusPolicy() & Qt::TabFocus)) return false;
    if (qobject_cast<QPlainTextEdit*>(w) || qobject_cast<QTextEdit*>(w)) return false;
    if (w->property("padKeys").toBool()) return true;  // the launcher's own rows, pills and overlays
    return qobject_cast<QAbstractButton*>(w) || qobject_cast<QComboBox*>(w) || qobject_cast<QAbstractItemView*>(w) ||
           qobject_cast<QLineEdit*>(w) || qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QAbstractSlider*>(w);
}

void SendKey(QWidget* to, int key) {
    QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier), up(QEvent::KeyRelease, key, Qt::NoModifier);
    QApplication::sendEvent(to, &down);
    QApplication::sendEvent(to, &up);
}

QRect InWindow(QWidget* w, QWidget* window) { return QRect(w->mapTo(window, QPoint(0, 0)), w->size()); }

}  // namespace

GamepadNav::GamepadNav(QObject* parent) : QObject(parent) {
    // the games' settings (runtime core/input.cpp): XInput devices as gamepads, PlayStation and Switch pads through
    // HIDAPI, the rest through Windows.Gaming.Input, read in the background as well
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_WGI, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_RAWINPUT, "0");
    SDL_SetHint(SDL_HINT_XINPUT_ENABLED, "1");
    SDL_SetHint(SDL_HINT_JOYSTICK_DIRECTINPUT, "0");
    ready_ = SDL_Init(SDL_INIT_GAMEPAD);
    if (!ready_) return;
    openPads();
    sinceOpen_.start();
    timer_.setInterval(kTickMs);
    connect(&timer_, &QTimer::timeout, this, &GamepadNav::tick);
    timer_.start();
}

GamepadNav::~GamepadNav() {
    for (SDL_Gamepad* p : pads_) SDL_CloseGamepad(p);
    if (ready_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

void GamepadNav::keepFromBack(QWidget* dialog) { dialog->setProperty("padKeepsFromBack", true); }

// the controllers plugged in now (checked once a second): new ones opened, gone ones closed
void GamepadNav::openPads() {
    for (qsizetype i = pads_.size() - 1; i >= 0; i--)
        if (!SDL_GamepadConnected(pads_[i])) {
            SDL_CloseGamepad(pads_[i]);
            pads_.removeAt(i);
        }
    controls::mapRaphnetPads();
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; i++) {
        const bool open = std::any_of(pads_.cbegin(), pads_.cend(), [&](SDL_Gamepad* p) { return SDL_GetGamepadID(p) == ids[i]; });
        if (!open)
            if (SDL_Gamepad* p = SDL_OpenGamepad(ids[i])) pads_.append(p);
    }
    SDL_free(ids);
    theme::setPads(int(pads_.size()));
}

// every controller's buttons together (any of them steers the launcher)
unsigned GamepadNav::readButtons() {
    SDL_UpdateGamepads();
    unsigned out = 0;
    auto set = [&out](Button b, bool on) {
        if (on) out |= 1u << b;
    };
    for (SDL_Gamepad* p : pads_) {
        auto on = [p](SDL_GamepadButton b) { return SDL_GetGamepadButton(p, b); };
        // the stick past kStickOn turns a direction on, back under kStickOff off
        auto stick = [this](int value, Button b) { return value > ((raw_ & (1u << b)) ? kStickOff : kStickOn); };
        const int x = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY);
        set(Up, on(SDL_GAMEPAD_BUTTON_DPAD_UP) || stick(-y, Up));
        set(Down, on(SDL_GAMEPAD_BUTTON_DPAD_DOWN) || stick(y, Down));
        set(Left, on(SDL_GAMEPAD_BUTTON_DPAD_LEFT) || stick(-x, Left));
        set(Right, on(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || stick(x, Right));
        set(A, on(SDL_GAMEPAD_BUTTON_SOUTH));  // A, Cross
        set(B, on(SDL_GAMEPAD_BUTTON_EAST));   // B, Circle
        set(Start, on(SDL_GAMEPAD_BUTTON_START));
        set(PrevPage, on(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER));
        set(NextPage, on(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER));
        set(Option, on(SDL_GAMEPAD_BUTTON_NORTH));  // Y, Triangle
    }
    // development (MK3D_PAD_SCRIPT=down,right,a,b,lb,...): those presses as a controller's, one every 800 ms from 5 s
    // after the start, for tests on a PC with no controller on (with MK3D_PAD_ANY_WINDOW on the offscreen platform)
    static const QStringList script = qEnvironmentVariable("MK3D_PAD_SCRIPT").toLower().split(QLatin1Char(','), Qt::SkipEmptyParts);
    if (!script.isEmpty()) {
        out = 0;  // the script alone: a controller on the PC under test (its owner's hands) stays out of it
        static QElapsedTimer since;
        if (!since.isValid()) since.start();
        static const QStringList names = {QStringLiteral("up"), QStringLiteral("down"), QStringLiteral("left"),
                                          QStringLiteral("right"), QStringLiteral("a"), QStringLiteral("b"),
                                          QStringLiteral("start"), QStringLiteral("lb"), QStringLiteral("rb"),
                                          QStringLiteral("y")};
        const qint64 t = since.elapsed() - 5000;
        const int step = t < 0 ? -1 : int(t / 800);
        if (step >= 0 && step < script.size() && t % 800 < 250) {
            const int b = int(names.indexOf(script[step].trimmed()));
            if (b >= 0) out |= 1u << b;
        }
    }
    return out;
}

void GamepadNav::tick() {
    if (sinceOpen_.elapsed() > 1000) {
        openPads();
        sinceOpen_.restart();
    }
    const unsigned now = readButtons();
    raw_ = now;
    const bool front = LauncherInFront() && !(paused && paused());
    if (front && !front_) sinceFront_.start();  // a launcher window came up, over a game maybe
    const bool changed = front != front_;
    front_ = front;
    if (changed) emit frontChanged(front);
    if (!front) {
        last_ = 0;
        latched_ = now;  // held from the game: counts once let go
        return;
    }
    if (sinceFront_.elapsed() < kQuietMs) latched_ |= now;
    latched_ &= now;
    const unsigned active = now & ~latched_;
    for (int i = 0; i < kButtons; i++) {
        const unsigned bit = 1u << i;
        if ((active & bit) && !(last_ & bit)) {
            held_[i].start();
            repeats_[i] = 0;
            press(Button(i));
        } else if ((active & bit) && i <= Right) {  // a direction held repeats
            const qint64 t = held_[i].elapsed();
            const int due = t < kRepeatDelayMs ? 0 : 1 + int((t - kRepeatDelayMs) / kRepeatMs);
            if (due > repeats_[i]) {
                repeats_[i] = due;
                press(Button(i));
            }
        }
    }
    last_ = active;
}

void GamepadNav::pushScope(QWidget* overlay) { g_scopes.append(overlay); }

void GamepadNav::popScope(QWidget* overlay) { g_scopes.removeAll(QPointer<QWidget>(overlay)); }

QWidget* GamepadNav::scopeIn(QWidget* window) {
    for (qsizetype i = g_scopes.size() - 1; i >= 0; --i) {
        QWidget* w = g_scopes[i];
        if (!w) g_scopes.removeAt(i);
        else if (w->isVisible() && w->window() == window) return w;
    }
    return nullptr;
}

// A press is acted on from the event loop, not from inside the tick: what it does may open a popup that runs its own
// loop (the account window, a question), and a timer does not fire again while its own handler has not returned, so
// the controller would be dead inside that popup.
void GamepadNav::press(Button b) {
    QTimer::singleShot(0, this, [this, b] { pressNow(b); });
}

void GamepadNav::pressNow(Button b) {
    QWidget* window = FrontWindow();
    // an open list (a combo box's): arrows, Enter and Esc as on the keyboard
    if (QWidget* popup = QApplication::activePopupWidget()) {
        static const int keys[kButtons] = {Qt::Key_Up, Qt::Key_Down, 0, 0, Qt::Key_Return, Qt::Key_Escape, 0, 0, 0, 0};
        if (keys[b]) SendKey(popup->focusWidget() ? popup->focusWidget() : popup, keys[b]);
        return;
    }
    if (!window) return;
    const bool dialog = qobject_cast<QDialog*>(window) != nullptr;
    QWidget* scope = scopeIn(window);
    QWidget* focus = FocusIn(window);
    if (scope && focus && focus != scope && !scope->isAncestorOf(focus)) focus = nullptr;
    switch (b) {
        case Up: move(0, -1); break;
        case Down: move(0, 1); break;
        case Left: move(-1, 0); break;
        case Right: move(1, 0); break;
        case A: activate(); break;
        case B:
            if (scope) SendKey(scope, Qt::Key_Escape);
            else if (dialog && !window->property("padKeepsFromBack").toBool()) SendKey(window, Qt::Key_Escape);
            else if (!dialog && onBack) onBack();
            break;
        case Start:
            if (scope) SendKey(focus ? focus : scope, Qt::Key_Return);
            else if (!dialog && onStart) onStart();
            break;
        case Option:
            if (scope) SendKey(focus ? focus : scope, Qt::Key_Backspace);
            else if (!dialog && onOption) onOption();
            break;
        case PrevPage:
        case NextPage:
            if (!dialog && !scope && onPage) onPage(b == PrevPage ? -1 : 1);
            break;
        default: break;
    }
    // development (MK3D_PAD_SCRIPT): where each press left the focus, for the log
    if (qEnvironmentVariableIsSet("MK3D_PAD_SCRIPT")) {
        QWidget* win = FrontWindow();
        QWidget* f = FocusIn(win);
        auto* btn = qobject_cast<QAbstractButton*>(f);
        applog::write(QStringLiteral("pad: button %1, window \"%2\", focus \"%3\"").arg(int(b))
                          .arg(win ? win->windowTitle() : QString(),
                               !f ? QString() : !f->accessibleName().isEmpty() ? f->accessibleName()
                                                : btn ? btn->text() : QString::fromLatin1(f->metaObject()->className())));
    }
}

// the d-pad: the launcher's own rows, pills and overlays take it as arrow keys (a row's left and right change its
// value; what they do not use moves the focus, moveFocus); a list or table moves its own current item first, as far
// as its edge; anything else hands the focus to the nearest control that way
void GamepadNav::move(int dx, int dy) {
    QWidget* window = FrontWindow();
    if (!window) return;
    QWidget* scope = scopeIn(window);
    QWidget* from = FocusIn(window);
    if (from && (!Navigable(from) || (scope && from != scope && !scope->isAncestorOf(from)))) from = nullptr;
    const int key = dx < 0 ? Qt::Key_Left : dx > 0 ? Qt::Key_Right : dy < 0 ? Qt::Key_Up : Qt::Key_Down;
    if (from && from->property("padKeys").toBool()) {
        SendKey(from, key);
        return;
    }
    if (auto* view = qobject_cast<QAbstractItemView*>(from)) {
        const QModelIndex before = view->currentIndex();
        SendKey(view, key);
        if (before.isValid() && view->currentIndex() != before) return;
    }
    moveFrom(window, from, dx, dy);
}

void GamepadNav::moveFocus(QWidget* from, int dx, int dy) {
    if (from) moveFrom(from->window(), from, dx, dy);
}

// the focus to the nearest control that way: along the direction edge to edge, off to the side counting three times
// (0 when they overlap that way)
void GamepadNav::moveFrom(QWidget* window, QWidget* from, int dx, int dy) {
    QWidget* scope = scopeIn(window);
    QWidget* best = nullptr;
    double bestScore = 0;
    QList<QWidget*> all = (scope ? scope : window)->findChildren<QWidget*>();
    if (scope) all.prepend(scope);
    if (!from) {  // nothing focused yet: the window's default button, or the first control from the top left
        for (QWidget* w : all)
            if (auto* b = qobject_cast<QPushButton*>(w); b && b->isDefault() && Navigable(b)) best = b;
        if (!best)
            for (QWidget* w : all) {
                if (!Navigable(w)) continue;
                const QPoint c = InWindow(w, window).center();
                const double score = c.y() * 4.0 + c.x();
                if (!best || score < bestScore) {
                    best = w;
                    bestScore = score;
                }
            }
    } else {
        const QRect r0 = InWindow(from, window);
        QWidget* candidate = nullptr;
        for (QWidget* w : all) {
            if (w == from || !Navigable(w) || w->isAncestorOf(from) || from->isAncestorOf(w)) continue;
            const QRect r = InWindow(w, window);
            int along, side;
            if (dx) {
                along = dx > 0 ? r.left() - r0.right() : r0.left() - r.right();
                side = std::max({0, r.top() - r0.bottom(), r0.top() - r.bottom()});
            } else {
                along = dy > 0 ? r.top() - r0.bottom() : r0.top() - r.bottom();
                side = std::max({0, r.left() - r0.right(), r0.left() - r.right()});
            }
            if (along < -4) continue;  // not that way
            const double score = std::max(0, along) + side * 3.0;
            if (!candidate || score < bestScore) {
                candidate = w;
                bestScore = score;
            }
        }
        best = candidate;
    }
    if (!best) return;
    best->setFocus(Qt::TabFocusReason);
    for (QWidget* p = best->parentWidget(); p; p = p->parentWidget())
        if (auto* area = qobject_cast<QScrollArea*>(p)) area->ensureWidgetVisible(best, 24, 24);
}

// A: the focused control as a click would (a combo box opens its list); with none, the focus comes first
void GamepadNav::activate() {
    QWidget* window = FrontWindow();
    QWidget* w = FocusIn(window);
    QWidget* scope = window ? scopeIn(window) : nullptr;
    if (!w || !Navigable(w) || (scope && w != scope && !scope->isAncestorOf(w))) {
        move(0, 1);
        return;
    }
    if (w->property("padKeys").toBool()) SendKey(w, Qt::Key_Select);
    else if (auto* b = qobject_cast<QAbstractButton*>(w)) b->animateClick();
    else if (auto* c = qobject_cast<QComboBox*>(w)) c->showPopup();
    else SendKey(w, Qt::Key_Return);
}
