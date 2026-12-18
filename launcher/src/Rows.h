#pragma once
// The new layout's pieces, after MK Arcade Online's screens: a centred dark panel of rows (label on the left, value in
// gold on the right, the chosen row in a gold outline, a help line under the panel), pill buttons, a status panel
// (SEARCHING, MATCH FOUND), and the overlays a row opens: the on-screen keyboard and a list to choose from.
//
// A row stands for an ordinary control (a combo box, a check box, a button, a line edit, a label) that is never shown:
// the pages keep their own logic, written against those controls, and the row shows what the control says and does
// what a press on it would. Every 120 ms the rows look at their controls again (SyncTick), so whatever a page does to
// one (its text, enabled, hidden) shows without the page knowing about rows.
//
// The mouse, the keyboard and a controller reach all of it alike: the arrows (the d-pad) move the choice, left and
// right change a value, Enter (A) presses, Esc (B) goes back (GamepadNav).

#include <QAbstractButton>
#include <QList>
#include <QPair>
#include <QPixmap>
#include <QPointer>
#include <QStringList>
#include <QTimer>
#include <QWidget>

#include <functional>

class QCheckBox;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QLineEdit;
class QListWidget;
class QScrollArea;
class QSlider;
class QSpinBox;
class QVBoxLayout;

class SyncTick : public QObject {
    Q_OBJECT
public:
    static SyncTick* get();

signals:
    void tick();

private:
    SyncTick();
    QTimer timer_;
};

// a rounded dark panel around whatever is laid out in it
class PanelFrame : public QWidget {
    Q_OBJECT
public:
    explicit PanelFrame(QWidget* parent = nullptr, bool strong = false);
    void setStrong(bool strong);
    void setBare(bool bare);  // nothing drawn: what is in it stands in another panel already

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    bool strong_;
    bool bare_ = false;
};

class Row : public QWidget {
    Q_OBJECT
public:
    enum Kind { Action, Choice, Toggle, Text, Slider, Info, Header, Note };
    explicit Row(Kind kind, QWidget* parent = nullptr);
    Kind kind() const { return kind_; }

    // what it shows and does (the panel's builders set them)
    std::function<QString()> label, value;
    std::function<bool(int)> step;       // left / right: true when it took it
    std::function<void()> act;           // A, Enter, a click
    std::function<int()> amount;         // Slider: 0 to 100 along its bar
    std::function<void(int)> setAmount;  // Slider: a click along its bar
    std::function<bool()> shown;         // false: the row is left out
    std::function<QPixmap()> picture;    // before the value (a rank badge)
    QPointer<QWidget> model;             // the control it stands for: left out when that is hidden, grey when disabled
    QString help;                        // the help line while it is chosen (the control's tooltip otherwise)
    std::function<QString()> liveHelp;   // ... when it changes with what the page shows
    bool primary = false;                // the screen's main action: centred, in red when chosen (a note: large, gold)
    bool hideEmpty = false;              // left out while its value is empty
    bool inPlace = false;                // Text: typed in the row itself, with the keyboard only (RowPanel::typed)

    bool wanted() const;
    bool takesText() const;  // a row that types: its letters are text, never a button
    bool usable() const;
    QString helpText() const;
    QString state() const;  // what it paints, to notice a change
    void trigger();
    QSize sizeHint() const override;
    bool hasHeightForWidth() const override { return kind_ == Note; }
    int heightForWidth(int width) const override;
    QString lastState;

public slots:
    void rescale();

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    bool typeInPlace(QKeyEvent* event);
    Kind kind_;
    QRectF leftArrow_, rightArrow_, bar_;
};

class RowPanel : public QWidget {
    Q_OBJECT
public:
    // width: its widest, in the 1920-wide design's pixels
    explicit RowPanel(QWidget* parent = nullptr, int width = 1200);

    Row* action(const QString& label, std::function<void()> act, const QString& help = {});
    Row* button(QAbstractButton* model, const QString& help = {});  // its text the label, a press clicks it
    Row* choice(const QString& label, QComboBox* model, const QString& help = {});
    Row* choice(const QString& label, QListWidget* model, const QString& help = {});
    Row* toggle(QAbstractButton* model, const QString& label = {}, const QString& help = {});  // a check box
    Row* text(const QString& label, QLineEdit* model, const QString& help = {}, std::function<void()> done = {});
    // a line typed in the row itself, on the keyboard and never on the on-screen one (the lobby's chat): letters,
    // Backspace and Ctrl+V edit the end of the control's text, Esc clears it, Enter (A on a controller) runs `done`
    Row* typed(const QString& label, QLineEdit* model, const QString& help = {}, std::function<void()> done = {});
    Row* number(const QString& label, QSpinBox* model, const QString& help = {});
    Row* slider(const QString& label, QSlider* model, const QString& help = {});
    Row* info(const QString& label, QLabel* model);
    Row* info(const QString& label, std::function<QString()> value);
    Row* header(const QString& text);
    Row* note(QLabel* model);
    Row* note(const QString& text);
    Row* add(Row* row);
    // a widget of its own among the rows (a table, a log)
    void addWidget(QWidget* widget, int stretch = 0);

    QWidget* attic() const { return attic_; }  // the controls the rows stand for live here, never shown
    void setHelp(const QString& fallback);     // the help line while no row with help is chosen
    void setHelpShown(bool on);
    void setFramed(bool on);
    void focusFirst();
    bool hasFocusInside() const;
    void sync();
    QSize sizeHint() const override;

public slots:
    void rescale();

protected:
    void showEvent(QShowEvent* event) override;

private:
    friend class Row;
    void rowChosen(Row* row);
    Row* make(Row::Kind kind, const QString& label, QWidget* model, const QString& help);
    void adopt(QWidget* model);

    int width_;
    PanelFrame* frame_;
    QScrollArea* scroll_;
    QWidget* content_;
    QVBoxLayout* rows_;
    QVBoxLayout* outer_;
    QVBoxLayout* inner_;
    QLabel* help_;
    QWidget* attic_;
    QList<Row*> all_;
    QString fallback_;
    QPointer<Row> current_;
    bool framed_ = true;
};

class Pill : public QAbstractButton {
    Q_OBJECT
public:
    explicit Pill(const QString& text, QWidget* parent = nullptr);
    // stands for a button never shown: its text, enabled and hidden; a press clicks it
    explicit Pill(QAbstractButton* model, QWidget* parent = nullptr);
    void setTag(const QString& tag);
    void setMinWidth(int designPx) { minWidth_ = designPx; }
    void setPadding(int designPx) { padding_ = designPx; }
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void focusInEvent(QFocusEvent* event) override;
    void focusOutEvent(QFocusEvent* event) override;

private:
    void init();
    QPointer<QAbstractButton> model_;
    QString tag_;
    int minWidth_ = 190, padding_ = 56;
};

// lettering in gold metal: a dialog's heading
class GoldTitle : public QWidget {
    Q_OBJECT
public:
    explicit GoldTitle(std::function<QString()> text, int size = 56, QWidget* parent = nullptr);
    QSize sizeHint() const override;

public slots:
    void rescale() { updateGeometry(); }

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::function<QString()> text_;
    int size_;
    QString last_;
};

// a panel of things to read, one under the other in the middle: a small line, large figures, a picture (a rank
// badge), words. Each stands for a label never shown, or asks for its text.
class InfoCard : public QWidget {
    Q_OBJECT
public:
    enum Style { Over, Big, Gold, Text, Dim };
    explicit InfoCard(QWidget* parent = nullptr, int width = 440);
    void text(Style style, std::function<QString()> text);
    void text(Style style, QLabel* model);  // left out while it is hidden or empty
    void picture(std::function<QPixmap()> picture);
    void picture(QLabel* model);
    // large figures side by side, each over its caption
    void figures(const QList<QPair<QString, QLabel*>>& figures);
    QWidget* attic() const { return attic_; }
    QSize sizeHint() const override;

public slots:
    void rescale();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    struct Part {
        int kind = 0;  // 0 text, 1 picture, 2 figures
        Style style = Text;
        std::function<QString()> text;
        std::function<QPixmap()> picture;
        QList<QPair<QString, QLabel*>> figures;
    };
    qreal layoutParts(QPainter* p) const;
    QString state() const;
    QList<Part> parts_;
    QWidget* attic_;
    int width_;
    QString last_;
};

// a row of pills, centred
class PillRow : public QWidget {
    Q_OBJECT
public:
    explicit PillRow(QWidget* parent = nullptr);
    Pill* add(Pill* pill);
    void setSpacing(int designPx);
    QList<Pill*> pills() const { return pills_; }
    void focusFirst();

public slots:
    void rescale();

private:
    QHBoxLayout* row_;
    QList<Pill*> pills_;
    int spacing_ = 22;
};

// what is going on, in big letters, with the lines under it and the pills that answer it: SEARCHING / 0:12 / CANCEL
class StatusPanel : public QWidget {
    Q_OBJECT
public:
    explicit StatusPanel(QWidget* parent = nullptr, bool strong = false);
    std::function<QString()> over, headline, line, sub;
    std::function<bool()> pulse;
    std::function<int()> progress;  // 0 to 1000 along a bar, -1 for none
    std::function<QPixmap()> picture;
    Pill* add(Pill* pill);
    PillRow* pillRow() const { return pills_; }
    void setFramed(bool on) { framed_ = on; update(); }
    void focusFirst();
    QSize sizeHint() const override;

public slots:
    void rescale();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QString state() const;
    PillRow* pills_;
    QVBoxLayout* v_;
    QTimer pulseTimer_;
    QString last_;
    bool strong_, framed_ = true;
    int phase_ = 0;
};

namespace overlay {
struct TextOptions {
    bool secret = false;
    int maxLength = 64;
};
// the on-screen keyboard over a window: A types the key the d-pad is on, Y deletes, START (or OK) finishes, B leaves
// without changing anything; a keyboard types into it directly (Ctrl+V pastes)
void askText(QWidget* window, const QString& title, const QString& text, const TextOptions& options,
             std::function<void(const QString&)> done);
// a list to choose from over a window
void askChoice(QWidget* window, const QString& title, const QStringList& options, int current,
               std::function<void(int)> picked);
bool closeTop(QWidget* window);  // B / Esc with an overlay up: it closes; false when none is
}  // namespace overlay
