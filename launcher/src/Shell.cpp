#include "Shell.h"

#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QRandomGenerator>

#include <cmath>

#include "GameArt.h"
#include "Rows.h"
#include "Style.h"

using theme::px;
using theme::pxf;

std::function<bool()> Backdrop::quiet;

namespace {
float rnd(float from, float to) { return from + float(QRandomGenerator::global()->generateDouble()) * (to - from); }
constexpr int kFadeMs = 700;
constexpr int kStormVeil = 60;  // the storm a little darker than the game draws it, for the words over it
}  // namespace

// --- Backdrop ---------------------------------------------------------------------------------------

Backdrop::Backdrop(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_TransparentForMouseEvents);
    setObjectName(QStringLiteral("Backdrop"));
    parent->installEventFilter(this);
    setGeometry(parent->rect());
    lower();
    timer_.setInterval(40);
    connect(&timer_, &QTimer::timeout, this, &Backdrop::tick);
    timer_.start();
    clock_.start();
}

bool Backdrop::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize) setGeometry(parentWidget()->rect());
    return false;
}

void Backdrop::setArt(const QImage& art) {
    if (art.cacheKey() == artKey_ && art.isNull() == source_.isNull()) return;
    artKey_ = art.cacheKey();
    before_ = art_;
    source_ = art;
    art_ = QPixmap();
    flat_ = QPixmap();
    fade_.start();
    update();
}

void Backdrop::setStorm(storm::Storm* s) {
    storm_ = s;
    if (s) connect(s, &storm::Storm::readyChanged, this, qOverload<>(&QWidget::update));
    update();
}

void Backdrop::spawn(Ember& e, bool anywhere) {
    e.x = rnd(0, float(width()));
    e.y = anywhere ? rnd(0, float(height())) : float(height()) + rnd(0, 30);
    e.vx = rnd(-8, 8);
    e.vy = -rnd(22, 70) * float(theme::scale());
    e.size = rnd(1.0f, 2.6f);
    e.life = rnd(7, 15);
    e.age = anywhere ? rnd(0, e.life) : 0;
    e.phase = rnd(0, 6.28f);
}

void Backdrop::tick() {
    const qint64 now = clock_.elapsed();
    const float dt = qMin(0.1f, float(now - last_) / 1000.0f);
    last_ = now;
    const bool fading = fade_.isValid() && fade_.elapsed() < kFadeMs + 100;
    // only where it is looked at: a hidden or minimized window, one behind a game, or a game running costs nothing
    QWidget* win = window();
    const bool still = !isVisible() || win->isMinimized() || !win->isActiveWindow() || (quiet && quiet());
    if (storm_ && storm_->ready()) {  // the storm moves by itself (Storm::tick): a frame of it now and then
        if (!still || storm_->opacity() < 1) update();
        return;
    }
    if (still && !fading) return;
    const int want = qBound(10, width() * height() / 30000, 60);
    while (embers_.size() < want) {
        Ember e;
        spawn(e, true);
        embers_ << e;
    }
    while (embers_.size() > want) embers_.removeLast();
    if (!still)
        for (Ember& e : embers_) {
            e.age += dt;
            e.x += (e.vx + 9.0f * std::sin(e.phase + e.age * 0.9f)) * dt;
            e.y += e.vy * dt;
            if (e.age > e.life || e.y < -10 || e.x < -10 || e.x > width() + 10) spawn(e, false);
        }
    update();
}

void Backdrop::paintEvent(QPaintEvent*) {
    const qreal dpr = devicePixelRatioF();
    const qreal w = width(), h = height();
    if (base_.size() != size() * dpr) {
        base_ = QPixmap(size() * dpr);
        base_.setDevicePixelRatio(dpr);
        QPainter s(&base_);
        s.setRenderHint(QPainter::Antialiasing);
        // dark stone with a red haze in it; everything is drawn, nothing is a picture from the games
        QLinearGradient g(0, 0, 0, h);
        g.setColorAt(0.0, QColor(0x14, 0x0e, 0x0b));
        g.setColorAt(0.6, QColor(0x08, 0x06, 0x05));
        g.setColorAt(1.0, QColor(0x02, 0x01, 0x01));
        s.fillRect(rect(), g);
        for (int i = 0; i < 5; ++i) {
            const qreal r = w * (0.30 + 0.06 * i) / 2;
            const QPointF c(w * (i * 0.21 - 0.02) + r, h * (0.15 + 0.18 * (i % 3)) + r);
            QRadialGradient haze(c, r * 1.5);
            QColor col = i % 2 ? QColor(0x4a, 0x0b, 0x0b) : QColor(0x3a, 0x1a, 0x08);
            col.setAlphaF(0.36f);
            haze.setColorAt(0, col);
            col.setAlphaF(0);
            haze.setColorAt(1, col);
            s.fillRect(rect(), haze);
        }
        vignette_ = QPixmap(size() * dpr);
        vignette_.setDevicePixelRatio(dpr);
        vignette_.fill(Qt::transparent);
        QPainter v(&vignette_);
        QRadialGradient vg(QPointF(w / 2, h * 0.45), qMax(w, h) * 0.72);
        vg.setColorAt(0.45, QColor(0, 0, 0, 0));
        vg.setColorAt(1.0, QColor(0, 0, 0, 0xe6));
        v.fillRect(rect(), vg);
        art_ = QPixmap();
        flat_ = QPixmap();
    }
    if (storm_ && storm_->ready()) {
        // Deception's storm, fading in over what was there: dressed at its own small size (a little darker for the
        // words over it, the edges dark as ever), then over the whole window in one go; drawn again only when it moved
        if (stormFrame_.isNull() || stormAt_ != storm_->time() || stormFor_ != size()) {
            stormFrame_ = storm_->frame(size());
            stormAt_ = storm_->time();
            stormFor_ = size();
            if (!stormFrame_.isNull()) {
                if (stormEdges_.size() != stormFrame_.size()) {
                    stormEdges_ = QImage(stormFrame_.size(), QImage::Format_ARGB32_Premultiplied);
                    stormEdges_.fill(Qt::transparent);
                    QPainter e(&stormEdges_);
                    const qreal fw = stormFrame_.width(), fh = stormFrame_.height();
                    QRadialGradient vg(QPointF(fw / 2, fh * 0.45), qMax(fw, fh) * 0.72);
                    vg.setColorAt(0.45, QColor(0, 0, 0, 0));
                    vg.setColorAt(1.0, QColor(0, 0, 0, 0xe6));
                    e.fillRect(stormEdges_.rect(), vg);
                }
                QPainter d(&stormFrame_);
                d.fillRect(stormFrame_.rect(), QColor(0, 0, 0, kStormVeil));
                d.drawImage(0, 0, stormEdges_);
            }
        }
        QPainter p(this);
        const qreal shown = storm_->opacity();
        if (shown < 1) p.drawPixmap(0, 0, flat_.isNull() ? base_ : flat_);
        p.setOpacity(shown);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (!stormFrame_.isNull()) p.drawImage(QRectF(rect()), stormFrame_);
        return;
    }
    if (art_.isNull() && !source_.isNull()) {
        // the game's picture across the window, soft, then darkened
        QImage img = gameart::soft(source_, size()).convertToFormat(QImage::Format_RGB32);
        QPainter a(&img);
        a.fillRect(img.rect(), QColor(0, 0, 0, 148));
        a.end();
        art_ = QPixmap::fromImage(img);
    }
    static const QPixmap spark = [] {
        QPixmap pm(48, 48);
        pm.fill(Qt::transparent);
        QPainter s(&pm);
        QRadialGradient g(QPointF(24, 24), 24);
        g.setColorAt(0, QColor(255, 236, 190, 255));
        g.setColorAt(0.16, QColor(255, 176, 84, 235));
        g.setColorAt(0.4, QColor(255, 120, 40, 70));
        g.setColorAt(1, QColor(255, 90, 20, 0));
        s.fillRect(pm.rect(), g);
        return pm;
    }();
    QPainter p(this);
    const qreal f = fade_.isValid() ? qBound(0.0, fade_.elapsed() / qreal(kFadeMs), 1.0) : 1.0;
    if (f >= 1.0) {
        // nothing fading: the stone, the picture and the dark edges as one picture, one copy a frame
        before_ = QPixmap();
        if (flat_.isNull()) {
            flat_ = base_;
            QPainter c(&flat_);
            if (!art_.isNull()) c.drawPixmap(rect(), art_);
            c.drawPixmap(0, 0, vignette_);
        }
        p.drawPixmap(0, 0, flat_);
    } else {
        p.drawPixmap(0, 0, base_);
        if (!before_.isNull()) {
            p.setOpacity(1.0 - f);
            p.drawPixmap(rect(), before_);
        }
        if (!art_.isNull()) {
            p.setOpacity(f);
            p.drawPixmap(rect(), art_);
        }
        p.setOpacity(1.0);
        p.drawPixmap(0, 0, vignette_);
    }
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    for (const Ember& e : std::as_const(embers_)) {
        const float t = e.age / e.life;
        const float fadeE = t < 0.12f ? t / 0.12f : t > 0.7f ? (1.0f - t) / 0.3f : 1.0f;
        const float flicker = 0.75f + 0.25f * std::sin(e.phase * 3 + e.age * 5.0f);
        const qreal r = e.size * 4.0;
        p.setOpacity(qBound(0.0f, fadeE * flicker * 0.8f, 1.0f));
        p.drawPixmap(QRectF(e.x - r, e.y - r, 2 * r, 2 * r), spark, QRectF(spark.rect()));
    }
    p.setOpacity(1.0);
}

// --- TopBar -----------------------------------------------------------------------------------------

TopBar::TopBar(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setMouseTracking(true);
    connect(SyncTick::get(), &SyncTick::tick, this, [this, pads = -1]() mutable {
        if (pads != theme::pads()) {  // a controller plugged in or out: the home says how many
            pads = theme::pads();
            update();
        }
    });
}

void TopBar::rescale() { updateGeometry(); }

QSize TopBar::sizeHint() const { return {px(800), px(home_ ? 112 : 186)}; }

void TopBar::setHome(bool home) {
    if (home_ == home) return;
    home_ = home;
    updateGeometry();
    update();
}

void TopBar::setTitles(const QString& over, const QString& title) {
    if (over_ == over && title_ == title) return;
    over_ = over;
    title_ = title;
    update();
}

void TopBar::setAccount(const QColor& dot, const QString& text, const QString& more, const QString& rank, bool signedIn) {
    dot_ = dot;
    account_ = text;
    more_ = more;
    rank_ = rank;
    signedIn_ = signedIn;
    update();
}

void TopBar::setActivity(const QString& text) {
    if (activity_ == text) return;
    activity_ = text;
    update();
}

void TopBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    const qreal side = pxf(home_ ? 64 : 96);
    if (home_) {
        // the brand
        const QFont mk = theme::font(46, QFont::Black, 4);
        const qreal mw = theme::textWidth(mk, QStringLiteral("MK3D"));
        const QRectF mr(side, pxf(34), mw + pxf(8), pxf(60));
        theme::goldText(p, mr, Qt::AlignLeft, QStringLiteral("MK3D"), mk, false);
        p.setFont(theme::font(22, QFont::Bold, 6));
        p.setPen(theme::text);
        p.drawText(QRectF(mr.right() + pxf(14), mr.top(), pxf(400), mr.height()), Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("ONLINE"));
    } else {
        p.setFont(theme::font(22, QFont::Bold, 4));
        p.setPen(theme::dim);
        p.drawText(QRectF(side, pxf(46), width() - 2 * side, pxf(30)), Qt::AlignLeft | Qt::AlignVCenter, over_.toUpper());
        theme::goldText(p, QRectF(side, pxf(78), width() * 0.62 - side, pxf(100)), Qt::AlignLeft, title_.toUpper(),
                        theme::font(84, QFont::Black, 8));
    }
    // the account chip, and before it what is going on
    const QFont af = theme::font(20, QFont::Bold, 2), mf = theme::font(18, QFont::DemiBold, 1);
    const qreal ch = pxf(52);
    const qreal top = home_ ? pxf(34) : pxf(80);
    const QPixmap badge = signedIn_ && !rank_.isEmpty() ? style::trimmed(style::rankBadge(rank_, px(36))) : QPixmap();
    const qreal bw = badge.isNull() ? 0 : badge.deviceIndependentSize().width() + pxf(10);
    QString more = more_;
    if (home_) {
        const QString pads = theme::pads() > 1 ? QStringLiteral("%1 CONTROLLERS").arg(theme::pads())
                             : theme::pads() == 1 ? QStringLiteral("1 CONTROLLER") : QStringLiteral("KEYBOARD");
        more = more.isEmpty() ? pads : more + QStringLiteral("   ·   ") + pads;
    }
    const qreal aw = theme::textWidth(af, account_), mw = more.isEmpty() ? 0 : theme::textWidth(mf, more) + pxf(14);
    const qreal cw = pxf(18) + pxf(14) + pxf(12) + bw + aw + mw + pxf(20);
    chip_ = QRectF(width() - side - cw, top, cw, ch);
    p.setPen(QPen(signedIn_ ? theme::goldDeep : theme::line, pxf(2)));
    p.setBrush(QColor(0x10, 0x0c, 0x0b, 0xd0));
    p.drawRoundedRect(chip_, ch / 2, ch / 2);
    qreal x = chip_.left() + pxf(18);
    p.setPen(Qt::NoPen);
    p.setBrush(dot_);
    p.drawEllipse(QRectF(x, chip_.center().y() - pxf(7), pxf(14), pxf(14)));
    x += pxf(14) + pxf(12);
    if (!badge.isNull()) {
        p.drawPixmap(QPointF(x, chip_.center().y() - badge.deviceIndependentSize().height() / 2), badge);
        x += bw;
    }
    p.setFont(af);
    p.setPen(signedIn_ ? theme::gold : theme::text);
    p.drawText(QRectF(x, chip_.top(), aw + 4, ch), Qt::AlignLeft | Qt::AlignVCenter, account_);
    x += aw + pxf(14);
    if (!more.isEmpty()) {
        p.setFont(mf);
        p.setPen(theme::dim);
        p.drawText(QRectF(x, chip_.top(), mw, ch), Qt::AlignLeft | Qt::AlignVCenter, more);
    }
    activityChip_ = QRectF();
    if (!activity_.isEmpty()) {
        const qreal room = chip_.left() - pxf(20) - (home_ ? pxf(520) : width() * 0.42);
        const QString shown = QFontMetricsF(mf).elidedText(activity_.toUpper(), Qt::ElideRight, qMax(pxf(120), room - pxf(40)));
        const qreal tw = theme::textWidth(mf, shown) + pxf(40);
        activityChip_ = QRectF(chip_.left() - pxf(16) - tw, top, tw, ch);
        p.setPen(QPen(theme::red, pxf(2)));
        p.setBrush(QColor(0x2a, 0x0c, 0x0c, 0xd8));
        p.drawRoundedRect(activityChip_, ch / 2, ch / 2);
        p.setFont(mf);
        p.setPen(theme::text);
        p.drawText(activityChip_, Qt::AlignCenter, shown);
    }
}

void TopBar::mousePressEvent(QMouseEvent* event) {
    if (chip_.contains(event->position())) emit accountPressed();
    else if (activityChip_.contains(event->position())) emit activityPressed();
}

void TopBar::mouseMoveEvent(QMouseEvent* event) {
    const bool hot = chip_.contains(event->position()) || activityChip_.contains(event->position());
    setCursor(hot ? Qt::PointingHandCursor : Qt::ArrowCursor);
}

// --- PromptBar --------------------------------------------------------------------------------------

PromptBar::PromptBar(QWidget* parent) : QWidget(parent) {
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(SyncTick::get(), &SyncTick::tick, this, [this] {
        if (pads_ != theme::pads()) {  // the hints follow what the player holds
            pads_ = theme::pads();
            update();
        }
    });
}

void PromptBar::rescale() { updateGeometry(); }

QSize PromptBar::sizeHint() const { return {px(800), px(70)}; }

void PromptBar::setPrompts(const QList<Prompt>& prompts) {
    bool same = prompts.size() == prompts_.size();
    for (qsizetype i = 0; same && i < prompts.size(); ++i)
        same = prompts[i].glyph == prompts_[i].glyph && prompts[i].text == prompts_[i].text;
    if (same) return;
    prompts_ = prompts;
    update();
}

void PromptBar::setNote(const QString& note) {
    note_ = note;
    update();
}

void PromptBar::setUpdate(const QString& text) {
    update_ = text;
    update();
}

void PromptBar::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    QLinearGradient g(0, 0, 0, height());
    g.setColorAt(0, QColor(0, 0, 0, 0));
    g.setColorAt(1, QColor(0, 0, 0, 0xcc));
    p.fillRect(rect(), g);
    const QFont f = theme::font(20, QFont::DemiBold, 1.5);
    const qreal gs = pxf(32);
    qreal x = width() - pxf(64);
    hit_.clear();
    for (qsizetype i = prompts_.size() - 1; i >= 0; --i) {
        const QString t = prompts_[i].text.toUpper();
        const qreal tw = theme::textWidth(f, t), gw = theme::glyphWidth(prompts_[i].glyph, gs);
        x -= tw;
        p.setFont(f);
        p.setPen(theme::text);
        p.drawText(QRectF(x, 0, tw + 4, height()), Qt::AlignLeft | Qt::AlignVCenter, t);
        x -= (t.isEmpty() ? 0 : pxf(10)) + gw;
        theme::drawGlyph(p, QPointF(x, (height() - gs) / 2), prompts_[i].glyph, gs);
        hit_.prepend(QRectF(x - pxf(4), 0, gw + pxf(10) + tw + pxf(8), height()));
        // a hint with no words stands with the next one (LB RB GAME)
        x -= i > 0 && prompts_[i - 1].text.isEmpty() ? pxf(8) : pxf(34);
    }
    qreal lx = pxf(64);
    if (!note_.isEmpty()) {
        const QFont nf = theme::font(16, QFont::DemiBold, 1);
        p.setFont(nf);
        p.setPen(theme::faint);
        p.drawText(QRectF(lx, 0, pxf(400), height()), Qt::AlignLeft | Qt::AlignVCenter, note_);
        lx += theme::textWidth(nf, note_) + pxf(20);
    }
    updateRect_ = QRectF();
    if (!update_.isEmpty()) {
        const QFont uf = theme::font(16, QFont::Bold, 1.5);
        const qreal tw = theme::textWidth(uf, update_) + pxf(28);
        updateRect_ = QRectF(lx, (height() - pxf(36)) / 2, tw, pxf(36));
        p.setPen(QPen(theme::gold, pxf(2)));
        p.setBrush(QColor(0x5a, 0x09, 0x0c));
        p.drawRoundedRect(updateRect_, pxf(6), pxf(6));
        p.setFont(uf);
        p.setPen(Qt::white);
        p.drawText(updateRect_, Qt::AlignCenter, update_);
    }
}

void PromptBar::mousePressEvent(QMouseEvent* event) {
    if (updateRect_.contains(event->position())) {
        emit updatePressed();
        return;
    }
    for (qsizetype i = 0; i < hit_.size() && i < prompts_.size(); ++i)
        if (hit_[i].contains(event->position())) {
            emit pressed(int(prompts_[i].glyph));
            return;
        }
}

// --- Toast ------------------------------------------------------------------------------------------

Toast::Toast(QWidget* parent) : QWidget(parent) {
    parent->installEventFilter(this);
    setCursor(Qt::PointingHandCursor);
    hide();
}

void Toast::say(const QString& text, bool warn) {
    text_ = text;
    warn_ = warn;
    place();
    raise();
    show();
    update();
}

void Toast::setBottom(int margin) {
    bottom_ = margin;
    place();
}

void Toast::place() {
    QWidget* pw = parentWidget();
    const QFont f = theme::font(20, QFont::DemiBold, 0.5);
    const int maxW = qMin(pw->width() - px(120), px(760));
    const QRect tr = QFontMetrics(f).boundingRect(QRect(0, 0, maxW - px(60), 4000), Qt::TextWordWrap | Qt::AlignHCenter, text_);
    const int w = qMin(maxW, tr.width() + px(70)), h = tr.height() + px(30);
    setGeometry((pw->width() - w) / 2, bottom_, w, h);
}

bool Toast::eventFilter(QObject* watched, QEvent* event) {
    if (watched == parentWidget() && event->type() == QEvent::Resize && isVisible()) place();
    return false;
}

void Toast::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    p.setPen(QPen(warn_ ? theme::bad : theme::goldDeep, pxf(2)));
    p.setBrush(warn_ ? QColor(0x4a, 0x0c, 0x0e, 0xf0) : QColor(0x10, 0x0c, 0x0b, 0xf0));
    p.drawRoundedRect(QRectF(rect()).adjusted(1, 1, -1, -1), pxf(10), pxf(10));
    p.setFont(theme::font(20, QFont::DemiBold, 0.5));
    p.setPen(theme::text);
    p.drawText(rect().adjusted(px(30), px(12), -px(30), -px(12)), Qt::AlignCenter | Qt::TextWordWrap, text_);
}

void Toast::mousePressEvent(QMouseEvent*) { hide(); }
