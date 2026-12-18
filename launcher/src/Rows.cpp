#include "Rows.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QSlider>
#include <QSpinBox>
#include <QTextDocument>
#include <QtMath>
#include <QVBoxLayout>

#include <algorithm>

#include "GamepadNav.h"
#include "Theme.h"

using theme::px;
using theme::pxf;

namespace {
QString plain(const QString& s) {
    if (!Qt::mightBeRichText(s)) return s;
    QTextDocument doc;
    doc.setHtml(s);
    return doc.toPlainText();
}

QFont noteFont() { return theme::font(18, QFont::DemiBold, 0.5); }
}  // namespace

// --- SyncTick ---------------------------------------------------------------------------------------

SyncTick::SyncTick() {
    timer_.setInterval(120);
    connect(&timer_, &QTimer::timeout, this, &SyncTick::tick);
    timer_.start();
}

SyncTick* SyncTick::get() {
    static SyncTick* tick = new SyncTick;
    return tick;
}

// --- PanelFrame -------------------------------------------------------------------------------------

PanelFrame::PanelFrame(QWidget* parent, bool strong) : QWidget(parent), strong_(strong) {}

void PanelFrame::setStrong(bool strong) {
    strong_ = strong;
    update();
}

void PanelFrame::setBare(bool bare) {
    bare_ = bare;
    update();
}

void PanelFrame::paintEvent(QPaintEvent*) {
    if (bare_) return;
    QPainter p(this);
    theme::panelFrame(p, rect(), strong_);
}

// --- Row --------------------------------------------------------------------------------------------

Row::Row(Kind kind, QWidget* parent) : QWidget(parent), kind_(kind) {
    const bool chooses = kind != Info && kind != Header && kind != Note;
    setFocusPolicy(chooses ? Qt::StrongFocus : Qt::NoFocus);
    if (chooses) {
        setProperty("padKeys", true);
        setCursor(Qt::PointingHandCursor);
    }
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    if (kind == Note) {
        QSizePolicy sp(QSizePolicy::Expanding, QSizePolicy::Preferred);
        sp.setHeightForWidth(true);
        setSizePolicy(sp);
    }
}

void Row::rescale() { updateGeometry(); }

bool Row::wanted() const {
    if (model && model->isHidden()) return false;
    if (shown && !shown()) return false;
    if (hideEmpty && value && value().trimmed().isEmpty()) return false;
    return true;
}

bool Row::usable() const { return !model || model->isEnabled(); }

bool Row::takesText() const { return kind_ == Text && inPlace && isEnabled(); }

QString Row::helpText() const {
    if (liveHelp) {
        const QString t = liveHelp();
        if (!t.isEmpty()) return t;
    }
    if (!help.isEmpty()) return help;
    return model ? plain(model->toolTip()) : QString();
}

QString Row::state() const {
    return (label ? label() : QString()) + QLatin1Char('\x1f') + (value ? value() : QString()) + QLatin1Char('\x1f') +
           QString::number(amount ? amount() : 0) + (usable() ? QLatin1Char('1') : QLatin1Char('0'));
}

void Row::trigger() {
    if (!isEnabled()) return;
    if (act) act();
    else if (step) step(1);
    update();
}

QSize Row::sizeHint() const {
    if (kind_ == Header) return {px(400), px(50)};
    if (kind_ == Note) return {px(400), heightForWidth(px(900))};
    return {px(400), px(primary ? 68 : 60)};
}

int Row::heightForWidth(int width) const {
    if (kind_ != Note) return sizeHint().height();
    const QString t = label ? label() : QString();
    const QRect r = QFontMetrics(primary ? theme::font(30, QFont::Black, 2) : noteFont()).boundingRect(QRect(0, 0, qMax(50, width - 2 * px(26)), 10000), Qt::TextWordWrap, t);
    return r.height() + px(16);
}

void Row::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    const QRectF r = rect();
    const bool current = theme::chosen(this);
    const bool on = isEnabled();
    const QString name = (label ? label() : QString());
    const qreal m = pxf(26);
    if (kind_ == Header) {
        p.setFont(theme::font(18, QFont::Bold, 4));
        p.setPen(theme::dim);
        p.drawText(r.adjusted(m, pxf(10), -m, 0), Qt::AlignLeft | Qt::AlignVCenter, name.toUpper());
        const qreal tw = theme::textWidth(p.font(), name.toUpper());
        p.fillRect(QRectF(m + tw + pxf(16), r.center().y() + pxf(5), r.width() - 2 * m - tw - pxf(16), 1), theme::line);
        return;
    }
    if (kind_ == Note) {
        p.setFont(primary ? theme::font(30, QFont::Black, 2) : noteFont());
        p.setPen(primary ? theme::gold : theme::dim);
        p.drawText(r.adjusted(m, pxf(6), -m, -pxf(6)),
                   (primary ? Qt::AlignHCenter : Qt::AlignLeft) | Qt::AlignVCenter | Qt::TextWordWrap, name);
        return;
    }
    if (primary) {
        theme::pill(p, r.adjusted(pxf(2), pxf(4), -pxf(2), -pxf(4)), name.toUpper(), current, on);
        return;
    }
    if (current) {
        p.setPen(QPen(theme::gold, pxf(2)));
        p.setBrush(theme::rowFill);
        p.drawRoundedRect(r.adjusted(pxf(1), pxf(2), -pxf(1), -pxf(2)), pxf(6), pxf(6));
    }
    // from the right: the arrow, the value, the bar, the picture, the other arrow
    qreal x = r.right() - m;
    const bool arrows = kind_ == Choice || kind_ == Slider || kind_ == Toggle;
    const QFont arrowFont = theme::font(18, QFont::Bold);
    const qreal aw = pxf(22);
    leftArrow_ = rightArrow_ = bar_ = QRectF();
    QString v = value ? value() : QString();
    if (kind_ != Text) v = v.toUpper();  // what was typed stays as typed
    QColor vc = kind_ == Info ? theme::dim : theme::gold;
    if (kind_ == Toggle && v == QLatin1String("OFF")) vc = theme::dim;
    const bool typing = kind_ == Text && inPlace && current && on;  // a line typed here: the text cursor shows
    if (kind_ == Text && v.isEmpty()) {
        if (auto* edit = qobject_cast<QLineEdit*>(model.data())) v = edit->placeholderText();
        vc = theme::faint;
        if (typing) v = QString(QChar(0x258f)) + v;  // at the start while nothing is typed
    } else if (typing) {
        v += QChar(0x258f);
    }
    if (!on) vc = theme::faint;
    if (arrows || kind_ == Action || kind_ == Text) {
        rightArrow_ = QRectF(x - aw, r.top(), aw + m, r.height());
        p.setFont(arrowFont);
        p.setPen(kind_ == Action || kind_ == Text ? (on ? theme::gold : theme::faint) : current && on ? theme::gold : QColor(Qt::transparent));
        p.drawText(QRectF(x - aw, r.top(), aw, r.height()), Qt::AlignCenter, kind_ == Text ? QStringLiteral("✎") : QStringLiteral("▶"));
        x -= aw + pxf(14);
    }
    const QFont valueFont = theme::font(23, QFont::Bold, 1);
    const qreal labelWidth = theme::textWidth(theme::font(23, QFont::DemiBold, 2), name.toUpper());
    const qreal room = qMax(pxf(120), x - m - labelWidth - pxf(60) - (kind_ == Slider ? pxf(316) : 0));
    // a line being typed shows its end, where the text cursor is
    const QString shownValue = QFontMetricsF(valueFont).elidedText(v, kind_ == Text && inPlace ? Qt::ElideLeft : Qt::ElideMiddle, room);
    const qreal vw = theme::textWidth(valueFont, shownValue);
    p.setFont(valueFont);
    p.setPen(vc);
    p.drawText(QRectF(x - vw - 2, r.top(), vw + 4, r.height()), Qt::AlignRight | Qt::AlignVCenter, shownValue);
    x -= vw + pxf(16);
    if (kind_ == Slider) {
        const QRectF bar(x - pxf(300), r.center().y() - pxf(6), pxf(300), pxf(12));
        bar_ = bar.adjusted(0, -pxf(16), 0, pxf(16));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x2b, 0x24, 0x20));
        p.drawRoundedRect(bar, bar.height() / 2, bar.height() / 2);
        const int a = qBound(0, amount ? amount() : 0, 100);
        if (a > 0) {
            QLinearGradient g(bar.left(), 0, bar.right(), 0);
            g.setColorAt(0, theme::redDeep);
            g.setColorAt(1, on ? theme::red : theme::faint);
            p.setBrush(g);
            p.drawRoundedRect(QRectF(bar.left(), bar.top(), qMax(bar.height(), bar.width() * a / 100.0), bar.height()),
                              bar.height() / 2, bar.height() / 2);
        }
        x -= pxf(316);
    }
    if (picture) {
        const QPixmap pm = picture();
        if (!pm.isNull()) {
            const QSizeF s = pm.deviceIndependentSize();
            p.drawPixmap(QPointF(x - s.width(), r.center().y() - s.height() / 2), pm);
            x -= s.width() + pxf(12);
        }
    }
    if (arrows) {
        leftArrow_ = QRectF(x - aw - pxf(10), r.top(), aw + pxf(20), r.height());
        p.setFont(arrowFont);
        p.setPen(current && on ? theme::gold : QColor(Qt::transparent));
        p.drawText(QRectF(x - aw, r.top(), aw, r.height()), Qt::AlignCenter, QStringLiteral("◀"));
        x -= aw + pxf(14);
    }
    QFont lf = theme::font(23, QFont::DemiBold, 2);
    p.setFont(lf);
    p.setPen(!on ? theme::faint : current ? QColor(Qt::white) : theme::text);
    p.drawText(QRectF(m, r.top(), qMax(10.0, x - m), r.height()), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetricsF(lf).elidedText(name.toUpper(), Qt::ElideRight, qMax(10.0, x - m)));
}

// A line typed in the row (no on-screen keyboard): the keyboard's text goes to the end of the control's text, as it
// did into the on-screen keyboard's field. True when the key was taken. The arrows still move the choice and Tab the
// focus; Esc clears what was typed, and goes back (the page's Esc) once there is nothing to clear.
bool Row::typeInPlace(QKeyEvent* event) {
    auto* edit = qobject_cast<QLineEdit*>(model.data());
    if (!edit) return false;
    switch (event->key()) {
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Select:  // A on a controller: it sends what is typed (nothing can be typed with a controller alone)
            trigger();
            return true;
        default: break;
    }
    QString text = edit->text();
    const QString before = text;
    const int most = edit->maxLength();
    const auto add = [&](const QString& t) {
        for (const QChar c : t)
            if (c.isPrint() && text.size() < most) text += c;
    };
    // AltGr arrives as Ctrl+Alt on Windows: the letters it makes are text
    const Qt::KeyboardModifiers mods = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier);
    if (event->key() == Qt::Key_Escape) {
        if (text.isEmpty()) return false;
        text.clear();
    } else if (event->key() == Qt::Key_Backspace) {
        text.chop(1);
    } else if (event->matches(QKeySequence::Paste)) {
        add(QApplication::clipboard()->text().simplified());
    } else if (!mods || mods == (Qt::ControlModifier | Qt::AltModifier)) {
        const QString typed = event->text();
        if (!std::any_of(typed.cbegin(), typed.cend(), [](QChar c) { return c.isPrint(); })) return false;  // Tab, Delete
        add(typed);
    } else {
        return false;
    }
    if (text != before) {
        edit->setText(text);
        emit edit->textEdited(text);
    }
    update();
    return true;
}

void Row::keyPressEvent(QKeyEvent* event) {
    if (kind_ == Text && inPlace && isEnabled() && typeInPlace(event)) return;
    switch (event->key()) {
        case Qt::Key_Left:
        case Qt::Key_Right: {
            const int d = event->key() == Qt::Key_Left ? -1 : 1;
            if (step && isEnabled() && step(d)) update();
            else GamepadNav::moveFocus(this, d, 0);
            return;
        }
        case Qt::Key_Up: GamepadNav::moveFocus(this, 0, -1); return;
        case Qt::Key_Down: GamepadNav::moveFocus(this, 0, 1); return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Space:
        case Qt::Key_Select: trigger(); return;
        default: break;
    }
    // a text row: typing starts the keyboard with that letter
    if (kind_ == Text && isEnabled() && !event->text().isEmpty() && event->text().at(0).isPrint() &&
        !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
        trigger();
        if (QWidget* over = GamepadNav::scopeIn(window())) {
            QKeyEvent again(QEvent::KeyPress, event->key(), event->modifiers(), event->text());
            QApplication::sendEvent(over, &again);
        }
        return;
    }
    QWidget::keyPressEvent(event);
}

void Row::mousePressEvent(QMouseEvent* event) {
    if (focusPolicy() == Qt::NoFocus || !isEnabled() || event->button() != Qt::LeftButton) return;
    setFocus(Qt::MouseFocusReason);
    const QPointF at = event->position();
    if (kind_ == Text && inPlace) {  // a click chooses the line: the keyboard types into it, nothing comes up
        update();
        return;
    }
    if (kind_ == Slider && bar_.contains(at) && setAmount) {
        setAmount(qBound(0, qRound((at.x() - bar_.left()) * 100 / bar_.width()), 100));
    } else if (step && kind_ != Action && kind_ != Text && leftArrow_.contains(at)) {
        step(-1);
    } else if (step && kind_ != Action && kind_ != Text && rightArrow_.contains(at)) {
        step(1);
    } else {
        trigger();
    }
    update();
}

void Row::enterEvent(QEnterEvent* event) {
    QWidget::enterEvent(event);
    // the choice follows the mouse, unless an overlay is up over this row
    if (focusPolicy() != Qt::NoFocus && isEnabled() && !GamepadNav::scopeIn(window())) setFocus(Qt::MouseFocusReason);
}

void Row::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    for (QWidget* w = parentWidget(); w; w = w->parentWidget()) {
        if (auto* area = qobject_cast<QScrollArea*>(w)) area->ensureWidgetVisible(this, 0, px(30));
        if (auto* panel = qobject_cast<RowPanel*>(w)) {
            panel->rowChosen(this);
            break;
        }
    }
    update();
}

void Row::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

// --- RowPanel ---------------------------------------------------------------------------------------

namespace {
// as tall as its rows, scrolling only when the window has no room for them
class RowScroll : public QScrollArea {
public:
    using QScrollArea::QScrollArea;
    QSize sizeHint() const override {
        const QSize s = widget() ? widget()->sizeHint() : QSize(100, 100);
        return {s.width(), s.height() + px(6)};
    }
    QSize minimumSizeHint() const override { return {px(260), px(130)}; }
};
}  // namespace

RowPanel::RowPanel(QWidget* parent, int width) : QWidget(parent), width_(width) {
    outer_ = new QVBoxLayout(this);
    outer_->setContentsMargins(0, 0, 0, 0);
    frame_ = new PanelFrame(this);
    inner_ = new QVBoxLayout(frame_);
    scroll_ = new RowScroll(frame_);
    scroll_->setObjectName(QStringLiteral("RowScroll"));
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setFocusPolicy(Qt::NoFocus);
    scroll_->viewport()->setAutoFillBackground(false);
    scroll_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Maximum);
    content_ = new QWidget;
    content_->setObjectName(QStringLiteral("RowContent"));
    content_->setAutoFillBackground(false);
    rows_ = new QVBoxLayout(content_);
    rows_->setContentsMargins(0, 0, 0, 0);
    scroll_->setWidget(content_);
    inner_->addWidget(scroll_);
    outer_->addWidget(frame_);
    help_ = new QLabel(this);
    help_->setObjectName(QStringLiteral("HelpLine"));
    help_->setWordWrap(true);
    help_->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    help_->setTextFormat(Qt::PlainText);
    outer_->addWidget(help_);
    attic_ = new QWidget(this);
    attic_->hide();
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    rescale();
    connect(SyncTick::get(), &SyncTick::tick, this, [this] {
        if (isVisible()) sync();
    });
}

void RowPanel::rescale() {
    setMaximumWidth(px(width_));
    const int pad = framed_ ? px(16) : 0;
    inner_->setContentsMargins(pad, pad, px(framed_ ? 8 : 0), pad);
    rows_->setSpacing(px(2));
    outer_->setSpacing(px(12));
    help_->setFont(theme::font(19, QFont::DemiBold, 0.5));
    help_->setFixedHeight(QFontMetrics(help_->font()).lineSpacing() * 2 + 4);
    for (Row* r : std::as_const(all_)) r->updateGeometry();
    scroll_->updateGeometry();
    updateGeometry();
}

QSize RowPanel::sizeHint() const {
    const QSize s = QWidget::sizeHint();
    return {px(width_), s.height()};
}

void RowPanel::adopt(QWidget* model) {
    if (model && !model->parentWidget()) model->setParent(attic_);
}

Row* RowPanel::add(Row* row) {
    row->setParent(content_);
    rows_->addWidget(row);
    all_ << row;
    adopt(row->model);
    return row;
}

void RowPanel::addWidget(QWidget* widget, int stretch) { rows_->addWidget(widget, stretch); }

Row* RowPanel::make(Row::Kind kind, const QString& label, QWidget* model, const QString& help) {
    auto* r = new Row(kind);
    r->label = [label] { return label; };
    r->model = model;
    r->help = help;
    return add(r);
}

Row* RowPanel::action(const QString& label, std::function<void()> act, const QString& help) {
    Row* r = make(Row::Action, label, nullptr, help);
    r->act = std::move(act);
    return r;
}

Row* RowPanel::button(QAbstractButton* model, const QString& help) {
    Row* r = make(Row::Action, QString(), model, help);
    r->label = [model] {  // a button that stays pressed (Ready) says so
        const QString t = model->text().remove(QLatin1Char('&'));
        return model->isCheckable() && model->isChecked() ? QStringLiteral("✔  ") + t : t;
    };
    r->act = [model] { model->click(); };
    return r;
}

Row* RowPanel::choice(const QString& label, QComboBox* model, const QString& help) {
    Row* r = make(Row::Choice, label, model, help);
    r->value = [model] { return model->currentText(); };
    const auto pick = [model](int i) {
        if (i < 0 || i >= model->count() || i == model->currentIndex()) return;
        model->setCurrentIndex(i);
        emit model->activated(i);
    };
    r->step = [model, pick](int d) {
        const int n = model->count();
        if (n > 1) pick((model->currentIndex() + d + n) % n);
        return true;
    };
    r->act = [this, r, model, label, pick] {
        if (model->count() <= 4) {  // a few: the next one; many: the list of them
            r->step(1);
            return;
        }
        QStringList names;
        for (int i = 0; i < model->count(); ++i) names << model->itemText(i);
        overlay::askChoice(window(), label, names, model->currentIndex(), pick);
    };
    return r;
}

Row* RowPanel::choice(const QString& label, QListWidget* model, const QString& help) {
    Row* r = make(Row::Choice, label, model, help);
    r->value = [model] { return model->currentItem() ? model->currentItem()->text() : QString(); };
    r->step = [model](int d) {
        const int n = model->count();
        if (n > 1) model->setCurrentRow((model->currentRow() + d + n) % n);
        return true;
    };
    r->act = [this, model, label] {
        QStringList names;
        for (int i = 0; i < model->count(); ++i) names << model->item(i)->text();
        overlay::askChoice(window(), label, names, model->currentRow(), [model](int i) { model->setCurrentRow(i); });
    };
    return r;
}

Row* RowPanel::toggle(QAbstractButton* model, const QString& label, const QString& help) {
    Row* r = make(Row::Toggle, label, model, help);
    if (label.isEmpty()) r->label = [model] { return model->text().remove(QLatin1Char('&')); };
    r->value = [model] { return model->isChecked() ? QStringLiteral("ON") : QStringLiteral("OFF"); };
    r->act = [model] { model->click(); };
    r->step = [model](int d) {
        if ((d > 0) != model->isChecked()) model->click();
        return true;
    };
    return r;
}

Row* RowPanel::text(const QString& label, QLineEdit* model, const QString& help, std::function<void()> done) {
    Row* r = make(Row::Text, label, model, help);
    r->value = [model] {
        return model->echoMode() == QLineEdit::Normal ? model->text() : QString(model->text().size(), QChar(0x2022));
    };
    r->act = [this, model, label, done] {
        overlay::TextOptions o;
        o.secret = model->echoMode() != QLineEdit::Normal;
        o.maxLength = qMin(model->maxLength(), 256);
        overlay::askText(window(), label, model->text(), o, [model, done](const QString& t) {
            model->setText(t);
            emit model->textEdited(t);
            emit model->editingFinished();
            if (done) done();
        });
    };
    return r;
}

Row* RowPanel::typed(const QString& label, QLineEdit* model, const QString& help, std::function<void()> done) {
    Row* r = make(Row::Text, label, model, help);
    r->inPlace = true;
    r->value = [model] { return model->text(); };
    r->act = [done] {  // Enter, A
        if (done) done();
    };
    return r;
}

Row* RowPanel::number(const QString& label, QSpinBox* model, const QString& help) {
    Row* r = make(Row::Choice, label, model, help);
    r->value = [model] { return model->text(); };
    r->step = [model](int d) {
        model->setValue(model->value() + d * model->singleStep());
        return true;
    };
    r->act = [this, model, label] {
        overlay::TextOptions o;
        o.maxLength = 6;
        overlay::askText(window(), label, QString::number(model->value()), o, [model](const QString& t) {
            bool ok = false;
            const int v = t.trimmed().toInt(&ok);
            if (ok) model->setValue(v);
        });
    };
    return r;
}

Row* RowPanel::slider(const QString& label, QSlider* model, const QString& help) {
    Row* r = make(Row::Slider, label, model, help);
    r->value = [model] { return QStringLiteral("%1%").arg(model->value()); };
    r->amount = [model] {
        const int span = qMax(1, model->maximum() - model->minimum());
        return (model->value() - model->minimum()) * 100 / span;
    };
    r->setAmount = [model](int percent) {
        const int step = qMax(1, model->singleStep());
        const int v = model->minimum() + (model->maximum() - model->minimum()) * percent / 100;
        model->setValue((v + step / 2) / step * step);
    };
    r->step = [model](int d) {
        model->setValue(model->value() + d * model->singleStep());
        return true;
    };
    return r;
}

Row* RowPanel::info(const QString& label, QLabel* model) {
    Row* r = make(Row::Info, label, model, QString());
    r->value = [model] { return plain(model->text()).simplified(); };
    return r;
}

Row* RowPanel::info(const QString& label, std::function<QString()> value) {
    Row* r = make(Row::Info, label, nullptr, QString());
    r->value = std::move(value);
    return r;
}

Row* RowPanel::header(const QString& text) { return make(Row::Header, text, nullptr, QString()); }

Row* RowPanel::note(QLabel* model) {
    Row* r = make(Row::Note, QString(), model, QString());
    r->label = [model] { return plain(model->text()); };
    r->shown = [model] { return !model->text().trimmed().isEmpty(); };
    return r;
}

Row* RowPanel::note(const QString& text) { return make(Row::Note, text, nullptr, QString()); }

void RowPanel::setHelp(const QString& fallback) {
    fallback_ = fallback;
    if (!current_ || !current_->hasFocus()) help_->setText(fallback_);  // no look at the rows: a page may not be built yet
}

void RowPanel::setHelpShown(bool on) { help_->setVisible(on); }

void RowPanel::setFramed(bool on) {
    framed_ = on;
    frame_->setBare(!on);
    rescale();
}

void RowPanel::rowChosen(Row* row) {
    current_ = row;
    const QString t = row ? row->helpText() : QString();
    help_->setText(t.isEmpty() ? fallback_ : t);
}

bool RowPanel::hasFocusInside() const {
    QWidget* f = window() ? window()->focusWidget() : nullptr;
    return f && isAncestorOf(f);
}

void RowPanel::focusFirst() {
    sync();
    for (Row* r : std::as_const(all_))
        if (!r->isHidden() && r->isEnabled() && r->focusPolicy() != Qt::NoFocus) {
            r->setFocus(Qt::OtherFocusReason);
            scroll_->verticalScrollBar()->setValue(0);
            return;
        }
}

void RowPanel::sync() {
    bool laidOut = false;
    for (Row* r : std::as_const(all_)) {
        const bool want = r->wanted();
        if (r->isHidden() == want) {
            r->setVisible(want);
            laidOut = true;
        }
        const bool usable = r->usable();
        if (r->isEnabled() != usable) r->setEnabled(usable);
        const QString st = r->state();
        if (st != r->lastState) {
            r->lastState = st;
            if (r->kind() == Row::Note) {
                r->updateGeometry();
                laidOut = true;
            }
            r->update();
        }
    }
    if (laidOut) {
        scroll_->updateGeometry();
        updateGeometry();
    }
    // a bar only when rows are really out of sight, not for a pixel or two
    const bool over = content_->sizeHint().height() > scroll_->viewport()->height() + px(8);
    const Qt::ScrollBarPolicy policy = over ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff;
    if (scroll_->verticalScrollBarPolicy() != policy) scroll_->setVerticalScrollBarPolicy(policy);
    Row* cur = current_ && current_->hasFocus() ? current_.data() : nullptr;
    const QString t = cur ? cur->helpText() : QString();
    const QString want = t.isEmpty() ? fallback_ : t;
    if (help_->text() != want) help_->setText(want);
}

void RowPanel::showEvent(QShowEvent* event) {
    sync();
    QWidget::showEvent(event);
}

// --- Pill -------------------------------------------------------------------------------------------

Pill::Pill(const QString& text, QWidget* parent) : QAbstractButton(parent) {
    setText(text);
    init();
}

Pill::Pill(QAbstractButton* model, QWidget* parent) : QAbstractButton(parent), model_(model) {
    init();
    setText(model->text().remove(QLatin1Char('&')).toUpper());
    connect(this, &QAbstractButton::clicked, this, [this] {
        if (model_) model_->click();
    });
    connect(SyncTick::get(), &SyncTick::tick, this, [this] {
        if (!model_) return;
        const QString t = model_->text().remove(QLatin1Char('&')).toUpper();
        if (t != text()) {
            setText(t);
            updateGeometry();
        }
        if (isEnabled() != model_->isEnabled()) setEnabled(model_->isEnabled());
        if (isHidden() == !model_->isHidden()) setVisible(!model_->isHidden());
        if (toolTip() != model_->toolTip()) setToolTip(model_->toolTip());
    });
}

void Pill::init() {
    setFocusPolicy(Qt::StrongFocus);
    setCursor(Qt::PointingHandCursor);
    setProperty("padKeys", true);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
}

void Pill::setTag(const QString& tag) {
    tag_ = tag;
    update();
}

QSize Pill::sizeHint() const {
    int w = 0;  // by its widest line (theme::pill draws a label of two lines smaller, so this is room enough)
    for (const QString& line : text().split(QLatin1Char('\n')))
        w = qMax(w, int(theme::textWidth(theme::font(24, QFont::Bold, 2.5), line)) + px(padding_));
    return {qMax(px(minWidth_), w), px(66)};
}

void Pill::paintEvent(QPaintEvent*) {
    QPainter p(this);
    theme::pill(p, QRectF(rect()).adjusted(0, pxf(8), 0, 0), text(), theme::chosen(this) || isDown(), isEnabled(), tag_);
}

void Pill::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_Left: GamepadNav::moveFocus(this, -1, 0); return;
        case Qt::Key_Right: GamepadNav::moveFocus(this, 1, 0); return;
        case Qt::Key_Up: GamepadNav::moveFocus(this, 0, -1); return;
        case Qt::Key_Down: GamepadNav::moveFocus(this, 0, 1); return;
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Select: click(); return;
        default: QAbstractButton::keyPressEvent(event);
    }
}

void Pill::enterEvent(QEnterEvent* event) {
    QAbstractButton::enterEvent(event);
    if (isEnabled() && !GamepadNav::scopeIn(window())) setFocus(Qt::MouseFocusReason);
}

void Pill::focusInEvent(QFocusEvent* event) {
    QAbstractButton::focusInEvent(event);
    update();
}

void Pill::focusOutEvent(QFocusEvent* event) {
    QAbstractButton::focusOutEvent(event);
    update();
}

// --- GoldTitle --------------------------------------------------------------------------------------

GoldTitle::GoldTitle(std::function<QString()> text, int size, QWidget* parent)
    : QWidget(parent), text_(std::move(text)), size_(size) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(SyncTick::get(), &SyncTick::tick, this, [this] {
        if (!isVisible()) return;
        const QString t = text_ ? text_() : QString();
        if (t != last_) {
            last_ = t;
            update();
        }
    });
}

QSize GoldTitle::sizeHint() const { return {px(600), px(size_ * 1.35)}; }

void GoldTitle::paintEvent(QPaintEvent*) {
    QPainter p(this);
    theme::goldText(p, rect(), Qt::AlignHCenter, (text_ ? text_() : QString()).toUpper(), theme::font(size_, QFont::Black, size_ / 11.0));
}

// --- InfoCard ---------------------------------------------------------------------------------------

InfoCard::InfoCard(QWidget* parent, int width) : QWidget(parent), width_(width) {
    attic_ = new QWidget(this);
    attic_->hide();
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);
    connect(SyncTick::get(), &SyncTick::tick, this, [this] {
        if (!isVisible()) return;
        const QString st = state();
        if (st != last_) {
            last_ = st;
            updateGeometry();
            update();
        }
    });
}

void InfoCard::rescale() { updateGeometry(); }

void InfoCard::text(Style style, std::function<QString()> text) {
    Part part;
    part.style = style;
    part.text = std::move(text);
    parts_ << part;
}

void InfoCard::text(Style style, QLabel* model) {
    if (!model->parentWidget()) model->setParent(attic_);
    text(style, [model] { return model->isHidden() ? QString() : plain(model->text()); });
}

void InfoCard::picture(std::function<QPixmap()> picture) {
    Part part;
    part.kind = 1;
    part.picture = std::move(picture);
    parts_ << part;
}

void InfoCard::picture(QLabel* model) {
    if (!model->parentWidget()) model->setParent(attic_);
    picture([model] { return model->isHidden() ? QPixmap() : model->pixmap(); });
}

void InfoCard::figures(const QList<QPair<QString, QLabel*>>& figures) {
    Part part;
    part.kind = 2;
    part.figures = figures;
    for (const auto& f : figures)
        if (!f.second->parentWidget()) f.second->setParent(attic_);
    parts_ << part;
}

QString InfoCard::state() const {
    QString st;
    for (const Part& part : parts_) {
        if (part.kind == 0) st += part.text();
        else if (part.kind == 1) st += QString::number(part.picture().cacheKey());
        else
            for (const auto& f : part.figures) st += f.second->text();
        st += QChar(0x1f);
    }
    return st;
}

// the parts one under the other; with a painter they are drawn, without one only measured
qreal InfoCard::layoutParts(QPainter* p) const {
    const qreal m = pxf(26), w = px(width_) - 2 * m;
    qreal y = pxf(26);
    for (const Part& part : parts_) {
        if (part.kind == 1) {
            const QPixmap pm = part.picture();
            if (pm.isNull()) continue;
            QSizeF s = pm.deviceIndependentSize();
            // wider than the card (an MK rank's badge): shrunk to 0.85 of its width (the owner: those badges
            // "fifteen percent smaller")
            if (s.width() > w) s *= 0.85 * w / s.width();
            if (p) p->drawPixmap(QRectF(QPointF(m + (w - s.width()) / 2, y), s), pm, QRectF(pm.rect()));
            y += s.height() + pxf(12);
        } else if (part.kind == 2) {
            const qreal each = w / qMax<qsizetype>(1, part.figures.size());
            const QFont big = theme::font(40, QFont::Black, 1), cap = theme::font(15, QFont::Bold, 2);
            for (qsizetype i = 0; p && i < part.figures.size(); ++i) {
                const QRectF r(m + each * i, y, each, pxf(48));
                p->setFont(big);
                p->setPen(theme::text);
                p->drawText(r, Qt::AlignCenter, part.figures[i].second->text());
                p->setFont(cap);
                p->setPen(theme::dim);
                p->drawText(QRectF(r.left(), r.bottom(), each, pxf(24)), Qt::AlignCenter, part.figures[i].first.toUpper());
            }
            y += pxf(48 + 24 + 14);
        } else {
            const QString t = part.text().trimmed();
            if (t.isEmpty()) continue;
            const QFont f = part.style == Over   ? theme::font(18, QFont::Bold, 3)
                            : part.style == Big  ? theme::font(34, QFont::Black, 2)
                            : part.style == Gold ? theme::font(24, QFont::Bold, 2)
                            : part.style == Dim  ? theme::font(17, QFont::DemiBold, 0.5)
                                                 : theme::font(19, QFont::DemiBold, 0.5);
            const QString shown = part.style == Over || part.style == Big || part.style == Gold ? t.toUpper() : t;
            const qreal h = QFontMetricsF(f).boundingRect(QRectF(0, 0, w, 10000), Qt::TextWordWrap | Qt::AlignHCenter, shown).height();
            if (p) {
                p->setFont(f);
                p->setPen(part.style == Gold ? theme::gold : part.style == Over || part.style == Dim ? theme::dim : theme::text);
                p->drawText(QRectF(m, y, w, h), Qt::TextWordWrap | Qt::AlignHCenter, shown);
            }
            y += h + pxf(part.style == Over ? 10 : 12);
        }
    }
    return y + pxf(14);
}

QSize InfoCard::sizeHint() const { return {px(width_), qRound(layoutParts(nullptr))}; }

void InfoCard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    theme::panelFrame(p, rect());
    layoutParts(&p);
}

// --- PillRow ----------------------------------------------------------------------------------------

PillRow::PillRow(QWidget* parent) : QWidget(parent) {
    row_ = new QHBoxLayout(this);
    row_->setContentsMargins(0, 0, 0, 0);
    row_->addStretch();
    row_->addStretch();
    rescale();
}

void PillRow::rescale() { row_->setSpacing(px(spacing_)); }

void PillRow::setSpacing(int designPx) {
    spacing_ = designPx;
    rescale();
}

Pill* PillRow::add(Pill* pill) {
    pill->setParent(this);
    row_->insertWidget(row_->count() - 1, pill);
    pills_ << pill;
    return pill;
}

void PillRow::focusFirst() {
    for (Pill* p : std::as_const(pills_))
        if (!p->isHidden() && p->isEnabled()) {
            p->setFocus(Qt::OtherFocusReason);
            return;
        }
}

// --- StatusPanel ------------------------------------------------------------------------------------

StatusPanel::StatusPanel(QWidget* parent, bool strong) : QWidget(parent), strong_(strong) {
    v_ = new QVBoxLayout(this);
    v_->addStretch(1);
    pills_ = new PillRow(this);
    v_->addWidget(pills_);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    rescale();
    pulseTimer_.setInterval(50);
    connect(&pulseTimer_, &QTimer::timeout, this, [this] {
        ++phase_;
        update();
    });
    connect(SyncTick::get(), &SyncTick::tick, this, [this] {
        if (!isVisible()) {
            pulseTimer_.stop();
            return;
        }
        const bool beat = pulse && pulse();
        if (beat != pulseTimer_.isActive()) beat ? pulseTimer_.start() : pulseTimer_.stop();
        const QString st = state();
        if (st != last_) {
            last_ = st;
            update();
        }
    });
}

void StatusPanel::rescale() {
    v_->setContentsMargins(px(50), px(40), px(50), px(44));
    setMaximumWidth(px(1200));
    updateGeometry();
}

QSize StatusPanel::sizeHint() const { return {px(1200), px(540)}; }

Pill* StatusPanel::add(Pill* pill) { return pills_->add(pill); }

void StatusPanel::focusFirst() { pills_->focusFirst(); }

QString StatusPanel::state() const {
    const QChar sep(0x1f);
    return (over ? over() : QString()) + sep + (headline ? headline() : QString()) + sep + (line ? line() : QString()) +
           sep + (sub ? sub() : QString()) + sep + QString::number(progress ? progress() : -1);
}

void StatusPanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    if (framed_) theme::panelFrame(p, rect(), strong_);
    const qreal m = pxf(50);
    const qreal w = width() - 2 * m;
    const qreal bottom = pills_->geometry().top() - pxf(10);
    // the texts stand together in the middle of the room above the pills
    const QString o = over ? over() : QString(), h = headline ? headline() : QString();
    const QString l = line ? line() : QString(), s = sub ? sub() : QString();
    const QPixmap pic = picture ? picture() : QPixmap();
    const int bar = progress ? progress() : -1;
    const bool beat = pulse && pulse();
    const QFont of = theme::font(22, QFont::Bold, 4), hf = theme::font(68, QFont::Black, 5);
    const QFont lf = theme::font(26, QFont::Bold, 2), sf = theme::font(20, QFont::DemiBold, 1);
    const auto wrapped = [w](const QFont& f, const QString& t) {
        return t.isEmpty() ? 0.0 : QFontMetricsF(f).boundingRect(QRectF(0, 0, w, 10000), Qt::TextWordWrap | Qt::AlignHCenter, t).height();
    };
    const qreal gap = pxf(14);
    const qreal oh = o.isEmpty() ? 0 : QFontMetricsF(of).height(), hh = h.isEmpty() ? 0 : QFontMetricsF(hf).height();
    const qreal lh = wrapped(lf, l), sh = wrapped(sf, s);
    const qreal ph = pic.isNull() ? 0 : pic.deviceIndependentSize().height();
    const qreal extra = bar >= 0 ? pxf(34) : beat ? pxf(50) : 0;
    qreal total = 0;
    for (qreal part : {oh, ph, hh, lh, sh, extra})
        if (part > 0) total += part + gap;
    qreal y = qMax(pxf(24), pxf(30) + (bottom - pxf(30) - total) / 2);
    if (oh > 0) {
        p.setFont(of);
        p.setPen(theme::dim);
        p.drawText(QRectF(m, y, w, oh), Qt::AlignCenter, o);
        y += oh + gap;
    }
    if (ph > 0) {
        p.drawPixmap(QPointF((width() - pic.deviceIndependentSize().width()) / 2, y), pic);
        y += ph + gap;
    }
    if (hh > 0) {
        theme::goldText(p, QRectF(m, y, w, hh), Qt::AlignHCenter, h, hf);
        y += hh + gap;
    }
    if (lh > 0) {
        p.setFont(lf);
        p.setPen(theme::text);
        p.drawText(QRectF(m, y, w, lh), Qt::AlignHCenter | Qt::TextWordWrap, l);
        y += lh + gap;
    }
    if (sh > 0) {
        p.setFont(sf);
        p.setPen(theme::dim);
        p.drawText(QRectF(m, y, w, sh), Qt::AlignHCenter | Qt::TextWordWrap, s);
        y += sh + gap;
    }
    if (bar >= 0) {
        const QRectF r(m + w * 0.15, y + pxf(10), w * 0.7, pxf(12));
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x2b, 0x24, 0x20));
        p.drawRoundedRect(r, r.height() / 2, r.height() / 2);
        QLinearGradient g(r.left(), 0, r.right(), 0);
        g.setColorAt(0, theme::redDeep);
        g.setColorAt(1, theme::red);
        p.setBrush(g);
        if (bar > 0) p.drawRoundedRect(QRectF(r.left(), r.top(), qMax(r.height(), r.width() * qMin(bar, 1000) / 1000.0), r.height()), r.height() / 2, r.height() / 2);
    } else if (beat) {
        // five dots, one after the other
        const qreal d = pxf(18), step = pxf(36);
        const qreal x0 = width() / 2.0 - step * 2 - d / 2;
        for (int i = 0; i < 5; ++i) {
            const int t = ((phase_ * 50) - i * 140) % 1260;
            qreal a = 0.2;
            if (t >= 0 && t < 350) a = 0.2 + 0.8 * t / 350.0;
            else if (t >= 350 && t < 700) a = 1.0 - 0.8 * (t - 350) / 350.0;
            QColor c = theme::red;
            c.setAlphaF(float(a));
            p.setPen(Qt::NoPen);
            p.setBrush(c);
            p.drawEllipse(QRectF(x0 + i * step, y + pxf(14), d, d));
        }
    }
}

// --- overlays ---------------------------------------------------------------------------------------

namespace {

// over a whole window, dimming it: the focus stays in it until it closes
class Overlay : public QWidget {
public:
    explicit Overlay(QWidget* window) : QWidget(window) {
        setObjectName(QStringLiteral("Overlay"));
        window->installEventFilter(this);
        setGeometry(window->rect());
        previous_ = window->focusWidget();
        inDialog_ = qobject_cast<QDialog*>(window) != nullptr;
        setFocusPolicy(Qt::StrongFocus);
    }
    void open(QWidget* focus) {
        GamepadNav::pushScope(this);
        raise();
        show();
        (focus ? focus : this)->setFocus(Qt::OtherFocusReason);
    }
    void finish() {
        if (closed_) return;
        closed_ = true;
        GamepadNav::popScope(this);
        hide();
        if (previous_ && previous_->isVisible()) previous_->setFocus(Qt::OtherFocusReason);
        deleteLater();
    }

protected:
    virtual QRectF panelRect() const = 0;
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == parentWidget() && event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
        return false;
    }
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        if (inDialog_) {  // over a popup: its whole face, in its own frame
            p.fillRect(rect(), theme::panel);
            const qreal bw = pxf(3);
            p.setPen(QPen(theme::gold, bw));
            p.drawRect(QRectF(rect()).adjusted(bw / 2, bw / 2, -bw / 2, -bw / 2));
            return;
        }
        p.fillRect(rect(), QColor(0, 0, 0, 0xd0));
        theme::panelFrame(p, panelRect(), true);
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (!panelRect().contains(event->position())) finish();
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape) finish();
    }
    // a popup too small for what the overlay shows grows for it, about its middle
    void needSize(const QSizeF& size) {
        QWidget* w = parentWidget();
        if (!inDialog_ || (w->width() >= size.width() && w->height() >= size.height())) return;
        const QPoint middle = w->geometry().center();
        const QSize grown(qMax(w->width(), qCeil(size.width())), qMax(w->height(), qCeil(size.height())));
        w->setMinimumSize(grown);
        w->resize(grown);
        w->move(middle.x() - grown.width() / 2, middle.y() - grown.height() / 2);
        setGeometry(w->rect());
    }
    bool closed_ = false;
    bool inDialog_ = false;

private:
    QPointer<QWidget> previous_;
};

class KeyboardOverlay : public Overlay {
public:
    KeyboardOverlay(QWidget* window, const QString& title, const QString& text, const overlay::TextOptions& options,
                    std::function<void(const QString&)> done)
        : Overlay(window), title_(title), text_(text), options_(options), done_(std::move(done)) {
        setProperty("padKeys", true);
        setMouseTracking(true);
        rows_ = {{QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("3"), QStringLiteral("4"), QStringLiteral("5"),
                  QStringLiteral("6"), QStringLiteral("7"), QStringLiteral("8"), QStringLiteral("9"), QStringLiteral("0")},
                 {QStringLiteral("Q"), QStringLiteral("W"), QStringLiteral("E"), QStringLiteral("R"), QStringLiteral("T"),
                  QStringLiteral("Y"), QStringLiteral("U"), QStringLiteral("I"), QStringLiteral("O"), QStringLiteral("P")},
                 {QStringLiteral("A"), QStringLiteral("S"), QStringLiteral("D"), QStringLiteral("F"), QStringLiteral("G"),
                  QStringLiteral("H"), QStringLiteral("J"), QStringLiteral("K"), QStringLiteral("L"), QStringLiteral("-")},
                 {QStringLiteral("Z"), QStringLiteral("X"), QStringLiteral("C"), QStringLiteral("V"), QStringLiteral("B"),
                  QStringLiteral("N"), QStringLiteral("M"), QStringLiteral("."), QStringLiteral(":"), QStringLiteral("_")},
                 {QStringLiteral("SHIFT"), QStringLiteral("SPACE"), QStringLiteral("DEL"), QStringLiteral("OK")}};
        row_ = 1;
        needSize(panelRect().size() + QSizeF(pxf(24), pxf(24)));
    }

protected:
    QRectF panelRect() const override {
        const qreal w = pxf(1080), h = pxf(70 + 22 + 18 + 70 + 18 + 5 * 80 + 18 + 30 + 40);
        return QRectF((width() - w) / 2, (height() - h) / 2, w, h);
    }
    QString keyText(const QString& k) const { return k.size() == 1 && !shifted_ ? k.toLower() : k; }
    // where each key is drawn
    QRectF keyRect(int row, int col) const {
        const QRectF panel = panelRect();
        const qreal gap = pxf(10), kh = pxf(70);
        const QStringList& keys = rows_[row];
        qreal total = 0;
        for (const QString& k : keys) total += (k.size() > 1 ? pxf(190) : pxf(86)) + gap;
        total -= gap;
        qreal x = panel.center().x() - total / 2;
        for (int i = 0; i < col; ++i) x += (keys[i].size() > 1 ? pxf(190) : pxf(86)) + gap;
        const qreal y = panel.top() + pxf(35 + 22 + 18 + 70 + 18) + row * (kh + gap);
        return QRectF(x, y, keys[col].size() > 1 ? pxf(190) : pxf(86), kh);
    }
    void press(const QString& k) {
        if (k == QLatin1String("DEL")) text_.chop(1);
        else if (k == QLatin1String("OK")) {
            const auto done = done_;
            const QString t = text_;
            finish();
            if (done) done(t);
            return;
        } else if (k == QLatin1String("SHIFT")) shifted_ = !shifted_;
        else if (k == QLatin1String("SPACE")) add(QStringLiteral(" "));
        else add(keyText(k));
        update();
    }
    void add(const QString& t) {
        for (const QChar c : t)
            if (c.isPrint() && text_.size() < options_.maxLength) text_ += c;
    }
    void paintEvent(QPaintEvent* event) override {
        Overlay::paintEvent(event);
        QPainter p(this);
        p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const QRectF panel = panelRect();
        p.setFont(theme::font(22, QFont::Bold, 2));
        p.setPen(theme::dim);
        p.drawText(QRectF(panel.left() + pxf(50), panel.top() + pxf(35), panel.width() - pxf(100), pxf(22)),
                   Qt::AlignLeft | Qt::AlignVCenter, title_.toUpper());
        const QRectF field(panel.left() + pxf(50), panel.top() + pxf(35 + 22 + 18), panel.width() - pxf(100), pxf(70));
        p.setPen(QPen(theme::line, 1));
        p.setBrush(QColor(0x0b, 0x09, 0x08));
        p.drawRoundedRect(field, pxf(6), pxf(6));
        QFont ff = theme::font(34, QFont::DemiBold, 2);
        const QString shown = (options_.secret ? QString(text_.size(), QChar(0x2022)) : text_) + QChar(0x258f);
        p.setFont(ff);
        p.setPen(theme::text);
        p.drawText(field.adjusted(pxf(20), 0, -pxf(20), 0), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetricsF(ff).elidedText(shown, Qt::ElideLeft, field.width() - pxf(40)));
        for (int r = 0; r < rows_.size(); ++r)
            for (int c = 0; c < rows_[r].size(); ++c) {
                const QString& k = rows_[r][c];
                const bool sel = r == row_ && c == col_;
                const QRectF kr = keyRect(r, c);
                p.setPen(QPen(sel ? theme::gold : theme::line, pxf(2)));
                p.setBrush(sel ? theme::red : k == QLatin1String("SHIFT") && shifted_ ? QColor(0x3a, 0x2a, 0x12) : QColor(0x1c, 0x16, 0x14));
                p.drawRoundedRect(kr, pxf(6), pxf(6));
                p.setFont(theme::font(26, QFont::Bold));
                p.setPen(Qt::white);
                p.drawText(kr, Qt::AlignCenter, keyText(k));
            }
        // what the buttons do
        const struct { theme::Glyph g; const char* text; } hints[] = {{theme::Glyph::Accept, "TYPE"}, {theme::Glyph::Option, "DELETE"},
                                                                     {theme::Glyph::Start, "DONE"}, {theme::Glyph::Back, "CANCEL"}};
        const QFont hf = theme::font(18, QFont::DemiBold, 1);
        const qreal gs = pxf(30);
        qreal total = 0;
        for (const auto& h : hints) total += theme::glyphWidth(h.g, gs) + pxf(8) + theme::textWidth(hf, QLatin1String(h.text)) + pxf(28);
        qreal x = panel.center().x() - (total - pxf(28)) / 2;
        const qreal y = panel.bottom() - pxf(35) - gs;
        for (const auto& h : hints) {
            theme::drawGlyph(p, QPointF(x, y), h.g, gs);
            x += theme::glyphWidth(h.g, gs) + pxf(8);
            p.setFont(hf);
            p.setPen(theme::dim);
            const qreal tw = theme::textWidth(hf, QLatin1String(h.text));
            p.drawText(QRectF(x, y, tw + 2, gs), Qt::AlignLeft | Qt::AlignVCenter, QLatin1String(h.text));
            x += tw + pxf(28);
        }
    }
    void keyPressEvent(QKeyEvent* event) override {
        const int n = int(rows_.size());
        switch (event->key()) {
            case Qt::Key_Escape: finish(); return;
            case Qt::Key_Left: col_ = (col_ + int(rows_[row_].size()) - 1) % int(rows_[row_].size()); break;
            case Qt::Key_Right: col_ = (col_ + 1) % int(rows_[row_].size()); break;
            case Qt::Key_Up:
            case Qt::Key_Down: {
                // to the key above or below where this one is drawn
                const qreal x = keyRect(row_, col_).center().x();
                row_ = (row_ + (event->key() == Qt::Key_Up ? n - 1 : 1)) % n;
                int best = 0;
                for (int c = 0; c < rows_[row_].size(); ++c)
                    if (qAbs(keyRect(row_, c).center().x() - x) < qAbs(keyRect(row_, best).center().x() - x)) best = c;
                col_ = best;
                break;
            }
            case Qt::Key_Select: press(rows_[row_][col_]); return;
            case Qt::Key_Backspace: press(QStringLiteral("DEL")); return;
            case Qt::Key_Return:
            case Qt::Key_Enter: press(QStringLiteral("OK")); return;
            default:
                if (event->matches(QKeySequence::Paste)) add(QApplication::clipboard()->text().simplified());
                else if (!(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) add(event->text());
                break;
        }
        update();
    }
    void mousePressEvent(QMouseEvent* event) override {
        for (int r = 0; r < rows_.size(); ++r)
            for (int c = 0; c < rows_[r].size(); ++c)
                if (keyRect(r, c).contains(event->position())) {
                    row_ = r;
                    col_ = c;
                    press(rows_[r][c]);
                    return;
                }
        Overlay::mousePressEvent(event);
    }

private:
    QString title_, text_;
    overlay::TextOptions options_;
    std::function<void(const QString&)> done_;
    QList<QStringList> rows_;
    int row_ = 0, col_ = 0;
    bool shifted_ = false;
};

class ChoiceOverlay : public Overlay {
public:
    ChoiceOverlay(QWidget* window, const QString& title, const QStringList& options, int current,
                  std::function<void(int)> picked)
        : Overlay(window), title_(title), picked_(std::move(picked)) {
        list_ = new QListWidget(this);
        list_->setObjectName(QStringLiteral("ChoiceList"));
        list_->setFrameShape(QFrame::NoFrame);
        list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_->setFont(theme::font(23, QFont::Bold, 1));
        for (const QString& o : options) {
            auto* item = new QListWidgetItem(o, list_);
            item->setSizeHint(QSize(100, px(54)));
            item->setTextAlignment(Qt::AlignCenter);
        }
        list_->setCurrentRow(qBound(0, current, qMax(0, int(options.size()) - 1)));
        count_ = int(options.size());
        const auto pick = [this](QListWidgetItem* item) {
            const int row = list_->row(item);
            const auto picked = picked_;
            finish();
            if (picked) picked(row);
        };
        connect(list_, &QListWidget::itemActivated, this, pick);
        connect(list_, &QListWidget::itemClicked, this, pick);
        needSize(QSizeF(pxf(800), qMin<qreal>(pxf(700), pxf(50 + 34 + 20 + 40) + count_ * px(54) + pxf(40))));
        place();
    }
    QWidget* list() const { return list_; }

protected:
    QRectF panelRect() const override {
        const qreal w = pxf(760);
        const qreal h = qMin<qreal>(height() - pxf(80), pxf(50 + 34 + 20) + count_ * px(54) + pxf(40));
        return QRectF((width() - w) / 2, (height() - h) / 2, w, h);
    }
    void place() {
        const QRectF r = panelRect();
        list_->setGeometry(QRectF(r.left() + pxf(30), r.top() + pxf(40 + 34 + 16), r.width() - pxf(60), r.height() - pxf(40 + 34 + 16 + 30)).toRect());
        list_->scrollToItem(list_->currentItem(), QAbstractItemView::PositionAtCenter);
    }
    void resizeEvent(QResizeEvent* event) override {
        Overlay::resizeEvent(event);
        place();
    }
    void paintEvent(QPaintEvent* event) override {
        Overlay::paintEvent(event);
        QPainter p(this);
        const QRectF r = panelRect();
        p.setFont(theme::font(22, QFont::Bold, 4));
        p.setPen(theme::dim);
        p.drawText(QRectF(r.left(), r.top() + pxf(36), r.width(), pxf(34)), Qt::AlignCenter, title_.toUpper());
    }

private:
    QString title_;
    std::function<void(int)> picked_;
    QListWidget* list_;
    int count_ = 0;
};

}  // namespace

namespace overlay {

void askText(QWidget* window, const QString& title, const QString& text, const TextOptions& options,
             std::function<void(const QString&)> done) {
    if (!window) return;
    auto* o = new KeyboardOverlay(window, title, text, options, std::move(done));
    o->open(nullptr);
}

void askChoice(QWidget* window, const QString& title, const QStringList& options, int current,
               std::function<void(int)> picked) {
    if (!window || options.isEmpty()) return;
    auto* o = new ChoiceOverlay(window, title, options, current, std::move(picked));
    o->open(o->list());
}

bool closeTop(QWidget* window) {
    QWidget* scope = GamepadNav::scopeIn(window);
    if (!scope) return false;
    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(scope, &esc);
    return true;
}

}  // namespace overlay
