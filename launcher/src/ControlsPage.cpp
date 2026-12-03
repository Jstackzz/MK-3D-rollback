#include "Rows.h"
#include "ControlsPage.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDir>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QStyle>
#include <QVBoxLayout>

#include "WinUtil.h"

namespace {

// Waits for one key, Tab, Enter and Space included: accepted with that key, done(kNoKey) to take the key away, rejected
// by Esc or Cancel.
class KeyDialog : public QDialog {
public:
    static constexpr int kNoKey = 2;

    KeyDialog(const QString& button, const QString& now, QWidget* parent) : QDialog(parent) {
        setWindowTitle(tr("Change key"));
        setModal(true);
        setMinimumWidth(380);
        setFocusPolicy(Qt::StrongFocus);
        auto* v = new QVBoxLayout(this);
        v->setContentsMargins(24, 20, 24, 18);
        v->setSpacing(12);
        v->addWidget(ui::label(tr("Press the key for %1").arg(button), "Big"));
        hint_ = ui::label(now.isEmpty() ? tr("Esc cancels.") : tr("It is %1 now. Esc cancels.").arg(now), "Muted");
        hint_->setWordWrap(true);
        v->addWidget(hint_);
        auto* row = new QHBoxLayout;
        row->addStretch();
        auto* none = new QPushButton(tr("No key"));
        auto* cancel = new QPushButton(tr("Cancel"));
        for (QPushButton* b : {none, cancel}) {
            b->setFocusPolicy(Qt::NoFocus);  // every key comes to the dialog
            b->setAutoDefault(false);
            row->addWidget(b);
        }
        v->addLayout(row);
        connect(none, &QPushButton::clicked, this, [this] { done(kNoKey); });
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    }
    int key() const { return key_; }

protected:
    void showEvent(QShowEvent* event) override {
        QDialog::showEvent(event);
        setFocus();
    }
    bool event(QEvent* event) override {
        if (event->type() == QEvent::ShortcutOverride) {
            event->accept();
            return true;
        }
        if (event->type() != QEvent::KeyPress) return QDialog::event(event);
        const auto* k = static_cast<QKeyEvent*>(event);
        if (k->isAutoRepeat()) return true;
        if (k->key() == Qt::Key_Escape) {
            reject();
        } else if (const int vk = controls::keyFromEvent(k)) {
            key_ = vk;
            accept();
        } else {
            QString name = QKeySequence(k->key()).toString(QKeySequence::NativeText);
            if (name.isEmpty()) name = tr("That key");
            hint_->setText(tr("%1 is kept for Windows or the game; press another key. Esc cancels.").arg(name));
        }
        return true;
    }

private:
    QLabel* hint_;
    int key_ = 0;
};

QString keyText(const QList<int>& keys, int slot) {
    return slot < keys.size() ? controls::keyLabel(keys[slot]) : QStringLiteral("—");
}

// the buttons in the order a player thinks of them: moving, attacks 1 to 4, block, stance change, throw, the rest
using namespace controls;
constexpr Control kOrder[] = {Up,           Down,        Left,  Right, X,     Y,    A,         B,
                              RightTrigger, LeftTrigger, Black, White, Start, Back, LeftThumb, RightThumb};
static_assert(std::size(kOrder) == Count);

}  // namespace

ControlsPage::ControlsPage(QWidget* parent) : Page(parent) {
    using namespace controls;
    // the page's own controls, none of them shown: the rows stand for them (Rows.h)
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(40, 0, 40, 0);
    outer->addStretch(1);
    auto* across = new QHBoxLayout;
    across->addStretch(1);
    auto* rows = new RowPanel(nullptr, 1300);
    across->addWidget(rows);
    across->addStretch(1);
    outer->addLayout(across);
    outer->addStretch(1);

    // versus: whose controller is player 2's
    rows->header(tr("Versus"));
    player2_ = new QComboBox;
    player2_->setToolTip(tr("Which controller plays as player 2 in OFFLINE VERSUS (and on the second port anywhere). A running "
                            "game follows it within a second."));
    rows->choice(tr("Player 2's controller"), player2_);
    connect(player2_, &QComboBox::activated, this, [this] {
        map_.player2 = player2_->currentData().toString();
        store();
        showMap();
        say(map_.player2.isEmpty() ? tr("Player 2: the second controller plugged in.") : tr("Player 2: %1.").arg(map_.player2));
    });

    // keyboard: each Xbox button and its keys
    rows->header(tr("Keyboard"));
    keyboard_ = new QCheckBox(tr("Play with the keyboard as player 1 (while the game's window is in front)"));
    rows->toggle(keyboard_, tr("Keyboard as player 1"), tr("While the game's window is in front, the keyboard plays as player 1."));
    for (int row = 0; row < Count; ++row) {
        const int c = kOrder[row];
        names_[c] = new QLabel(rows->attic());
        for (int slot = 0; slot < kKeysPerButton; ++slot) {
            auto* b = new QPushButton(rows->attic());
            connect(b, &QPushButton::clicked, this, [this, c, slot] { pickKey(c, slot); });
            keyButtons_[c][slot] = b;
        }
        // one row a button: its key, and its second key after it
        auto* r = new Row(Row::Action);
        r->model = keyButtons_[c][0];
        r->label = [this, c] { return names_[c]->text(); };
        r->value = [this, c] {
            QStringList keys;
            for (QPushButton* b : keyButtons_[c])
                if (b->text() != QStringLiteral("—")) keys << b->text();
            return keys.isEmpty() ? QStringLiteral("—") : keys.join(QStringLiteral("   ·   "));
        };
        r->act = [this, c] {
            QStringList options;
            for (int slot = 0; slot < kKeysPerButton; ++slot)
                options << (slot == 0 ? tr("Change its key (%1)") : tr("Change its second key (%1)")).arg(keyButtons_[c][slot]->text());
            overlay::askChoice(window(), names_[c]->text(), options, 0, [this, c](int slot) {
                if (slot >= 0 && slot < kKeysPerButton && keyButtons_[c][slot]->isEnabled()) keyButtons_[c][slot]->click();
            });
        };
        r->help = tr("A key does one thing: giving it to another button takes it from the one that had it.");
        rows->add(r);
    }
    auto* resetKeys = new QPushButton(tr("Default keys"));
    rows->button(resetKeys, tr("The keyboard's keys as they came."));

    // controllers: each button of a PC controller and what it presses
    rows->header(tr("Controller"));
    const QList<Source>& all = sources();
    for (int i = 0; i < all.size(); ++i) {
        auto* box = new QComboBox;
        box->addItem(tr("Nothing"), -1);
        for (int c : kOrder) box->addItem(name(c), c);
        box->setToolTip(all[i].hint);
        connect(box, &QComboBox::currentIndexChanged, this, [this, i, box] {
            map_.presses[i] = box->currentData().toInt();
            store();
            showMap();
        });
        pressBoxes_ << box;
        rows->choice(all[i].label, box);
    }
    unpressed_ = ui::label(QString(), "Warning");
    rows->note(unpressed_);
    auto* resetPad = new QPushButton(tr("Default buttons"));
    rows->button(resetPad, tr("What each controller button presses, as it came."));
    rows->note(tr("What a button does is the game's default layout, as on the Xbox: X, Y, A and B are attacks 1 to 4, "
                  "the right trigger blocks, the left trigger changes stance, Black throws. Each game's own controller "
                  "options can move them: Deadly Alliance and Deception keep yours online; Armageddon plays online "
                  "matches with its default layout, so change what your buttons press here instead."));
    status_ = ui::label(QString(), "Muted");
    rows->note(status_);
    rows->setHelp(tr("For all three games, on this PC: they only change what your own keys and buttons press, so they "
                     "work the same in online matches. A running game picks up a change within a second."));

    connect(keyboard_, &QCheckBox::toggled, this, [this](bool on) {
        map_.keyboard = on;
        store();
        showMap();
    });
    connect(resetKeys, &QPushButton::clicked, this, [this] {
        const Map d = defaults();
        map_.keys = d.keys;
        map_.keyboard = true;
        store();
        showMap();
        say(tr("The keyboard has its default keys again."));
    });
    connect(resetPad, &QPushButton::clicked, this, [this] {
        map_.presses = defaults().presses;
        store();
        showMap();
        say(tr("The controller has its default buttons again."));
    });

    map_ = load();
    relabel();
    showMap();
}

void ControlsPage::setGame(const QString& gameId) {
    Page::setGame(gameId);
    relabel();
    showMap();
}

void ControlsPage::relabel() {
    using namespace controls;
    for (int c = 0; c < Count; ++c) {
        names_[c]->setText(name(c));
        for (QPushButton* b : keyButtons_[c]) b->setToolTip(tr("Click, then press the key for %1").arg(name(c)));
    }
    for (QComboBox* box : std::as_const(pressBoxes_)) {
        const QSignalBlocker block(box);
        for (int c = 0; c < Count; ++c) box->setItemText(box->findData(c), name(c));
    }
}

void ControlsPage::showEvent(QShowEvent* event) {
    Page::showEvent(event);
    map_ = controls::load();  // someone may have edited the file
    showMap();
    say(tr("Kept in %1").arg(QDir::toNativeSeparators(controls::file())));
}

void ControlsPage::showMap() {
    using namespace controls;
    {  // the controllers plugged in now, and the saved choice even when it is not (it takes its port when it is)
        const QSignalBlocker block(player2_);
        player2_->clear();
        player2_->addItem(tr("The second controller plugged in"), QString());
        const QStringList names = connectedControllers();
        if (!map_.player2.isEmpty() && !names.contains(map_.player2))
            player2_->addItem(tr("%1 (not plugged in)").arg(map_.player2), map_.player2);
        for (const QString& n : names) player2_->addItem(n, n);
        player2_->setCurrentIndex(qMax(0, player2_->findData(map_.player2)));
    }
    {
        const QSignalBlocker block(keyboard_);
        keyboard_->setChecked(map_.keyboard);
    }
    for (int c = 0; c < Count; ++c)
        for (int slot = 0; slot < kKeysPerButton; ++slot) {
            QPushButton* b = keyButtons_[c][slot];
            b->setText(keyText(map_.keys[c], slot));
            // the second key once there is a first
            b->setEnabled(map_.keyboard && slot <= map_.keys[c].size());
        }
    QStringList unpressed;
    for (int c : kOrder)
        if (!map_.presses.contains(c)) unpressed << name(c);
    for (int i = 0; i < pressBoxes_.size(); ++i) {
        const QSignalBlocker block(pressBoxes_[i]);
        pressBoxes_[i]->setCurrentIndex(qMax(0, pressBoxes_[i]->findData(map_.presses.value(i, -1))));
    }
    unpressed_->setText(unpressed.isEmpty() ? QString()
                                            : tr("No button of the controller presses %1.").arg(unpressed.join(QStringLiteral(", "))));
    unpressed_->setVisible(!unpressed.isEmpty());
}

void ControlsPage::pickKey(int control, int slot) {
    using namespace controls;
    const QList<int>& before = map_.keys[control];
    KeyDialog dlg(name(control), slot < before.size() ? keyLabel(before[slot]) : QString(), this);
    winutil::useDarkTitleBar(&dlg);
    const int result = dlg.exec();
    QList<int>& keys = map_.keys[control];
    if (result == KeyDialog::kNoKey) {
        if (slot < keys.size()) keys.removeAt(slot);
        store();
        showMap();
        say(tr("%1 has one key less.").arg(name(control)));
        return;
    }
    if (result != QDialog::Accepted) return;
    const int vk = dlg.key();
    QString tookFrom;
    for (int c = 0; c < Count; ++c)
        if (c != control && map_.keys[c].removeAll(vk) > 0) tookFrom = name(c);
    const int at = qMin(slot, int(keys.size()));
    if (at < keys.size()) keys[at] = vk;
    else keys.append(vk);
    for (int i = 0; i < keys.size(); ++i)  // it was this button's other key
        if (i != at && keys[i] == vk) {
            keys.removeAt(i);
            break;
        }
    store();
    showMap();
    if (tookFrom.isEmpty()) say(tr("%1 presses %2.").arg(keyLabel(vk), name(control)));
    else say(tr("%1 presses %2 now, no longer %3.").arg(keyLabel(vk), name(control), tookFrom));
}

void ControlsPage::store() {
    QString error;
    if (!controls::save(map_, &error)) say(error, true);
}

void ControlsPage::say(const QString& text, bool warn) {
    status_->setObjectName(warn ? QStringLiteral("Warning") : QStringLiteral("Muted"));
    status_->style()->unpolish(status_);
    status_->style()->polish(status_);
    status_->setText(text);
}
