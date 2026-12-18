#pragma once
// Reusable pieces: page base class, cards, the character grid, a timestamped log view.

#include <QFrame>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QWidget>

#include "GameData.h"
#include "Rows.h"

class QLabel;
class QLineEdit;
class QVBoxLayout;
class QComboBox;

// A page of the main stack; told when the header's game selector changes.
class Page : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    virtual void setGame(const QString& gameId) { gameId_ = gameId; }
    QString gameId() const { return gameId_; }
    // the new layout: the big title over the page while one of its own screens shows (empty: the page's name),
    // B / Esc inside it (true: the page took it, a screen of its own closed), and where the focus goes when it opens
    virtual QString screenTitle() const { return {}; }
    virtual bool back() { return false; }
    virtual void focusFirst();

signals:
    void screenChanged();  // its title or its screen changed

protected:
    QString gameId_ = QStringLiteral("mkd");
};

namespace ui {
QFrame* card(const QString& title, QVBoxLayout** body, QWidget* parent = nullptr);
QLabel* label(const QString& text, const char* objectName = nullptr, QWidget* parent = nullptr);
QWidget* pageHeader(const QString& title, const QString& subtitle, QLabel** subtitleOut = nullptr);
void letterSpacing(QWidget* w, qreal pixels);
void fillRegions(QComboBox* box, const QString& select);
void fillMaxPing(QComboBox* box, int select);
QWidget* statTile(const QString& caption, QLabel** valueOut);
}  // namespace ui

class CharacterPicker : public QListWidget {
    Q_OBJECT
public:
    explicit CharacterPicker(QWidget* parent = nullptr);
    void setRoster(const QList<Character>& roster, const QString& select = {});
    QString currentId() const;
    QString currentName() const;
    void selectId(const QString& id);

signals:
    void picked(const QString& id);
};

class LogView : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit LogView(QWidget* parent = nullptr);
    void line(const QString& text);
    QString lastLine() const { return last_; }  // without its time: what a screen with no room for the log shows

signals:
    // a plain left click in the text: not a drag that selected some (that stays to copy), not the scroll bar's
    void clicked();

protected:
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;

private:
    QString last_;
    QPoint pressAt_;
    bool pressed_ = false;  // the left button went down in the text
};

// The chat box of PLAYERS ONLINE and of the lobby, one widget for both: a panel titled CHAT with the log, the line to
// type under it with SEND beside it, and a note line for what the server said. The line is a real text box, typed on
// the keyboard (never the on-screen one): Enter in it, or SEND, says submitted() and the page sends text(). A click in
// the log puts the cursor in the line.
class ChatPanel : public PanelFrame {
    Q_OBJECT
public:
    explicit ChatPanel(const QString& placeholder, QWidget* parent = nullptr);
    LogView* log() const { return log_; }
    QLineEdit* input() const { return input_; }
    QLabel* note() const { return note_; }

signals:
    void submitted();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    LogView* log_;
    QLineEdit* input_;
    QLabel* note_;
};
