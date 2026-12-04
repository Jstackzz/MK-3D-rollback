#include "HomeScreen.h"

#include <QApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QVBoxLayout>

#include <cmath>

#include "AppPaths.h"
#include "GameArt.h"
#include "GameData.h"
#include "GamepadNav.h"
#include "MatchController.h"
#include "Rows.h"
#include "ServerClient.h"
#include "Shell.h"
#include "Theme.h"

using theme::px;
using theme::pxf;

namespace {
constexpr int kSlideMs = 6500, kCrossMs = 900;

QString yearOf(const QString& id) {
    return id == QLatin1String("mkda") ? QStringLiteral("2002") : id == QLatin1String("mkd") ? QStringLiteral("2004")
           : id == QLatin1String("mka") ? QStringLiteral("2006") : QString();
}

// a line about each game, in the launcher's own words
QString blurbOf(const QString& id) {
    if (id == QLatin1String("mkda")) return HomeScreen::tr("Three fighting styles a fighter, weapons among them. Where the 3D games began.");
    if (id == QLatin1String("mkd")) return HomeScreen::tr("Death traps, breakers, and Chess and Puzzle Kombat beside the fights.");
    if (id == QLatin1String("mka")) return HomeScreen::tr("Every fighter of the series in one game, and Motor Kombat.");
    return {};
}

// a picture filling a rectangle (cut where it does not fit), `zoom` times closer
void drawCover(QPainter& p, const QRectF& r, const QImage& img, qreal zoom) {
    if (img.isNull()) return;
    const QSizeF s = QSizeF(img.size()).scaled(r.size(), Qt::KeepAspectRatioByExpanding) * zoom;
    p.drawImage(QRectF(r.center().x() - s.width() / 2, r.center().y() - s.height() / 2, s.width(), s.height()), img);
}
}  // namespace

// --- Carousel ---------------------------------------------------------------------------------------

Carousel::Carousel(QWidget* parent) : QWidget(parent) {
    setFocusPolicy(Qt::StrongFocus);
    setProperty("padKeys", true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAccessibleName(QStringLiteral("games"));
    anim_.setDuration(260);
    anim_.setEasingCurve(QEasingCurve::OutCubic);
    connect(&anim_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) {
        pos_ = v.toReal();
        update();
    });
    timer_.setInterval(40);
    connect(&timer_, &QTimer::timeout, this, &Carousel::tick);
    timer_.start();
    slideClock_.start();
    reload();
}

QSize Carousel::sizeHint() const { return {px(1400), px(420)}; }
QSize Carousel::minimumSizeHint() const { return {px(900), px(300)}; }

void Carousel::reload() {
    const QString was = current();
    cards_.clear();
    for (const Game& g : GameData::instance().games()) {
        Card c;
        c.id = g.id;
        c.title = g.title;
        c.shortName = g.shortName;
        c.year = yearOf(g.id);
        c.ready = cfg::gameReady(g.id);
        c.logo = gameart::logo(g.id);
        for (const QString& file : gameart::stills(g.id)) {
            QImage img(file);
            if (img.isNull()) continue;
            if (img.width() > 720) img = img.scaledToWidth(720, Qt::SmoothTransformation);
            c.stills << img.convertToFormat(QImage::Format_RGB32);
        }
        cards_ << c;
    }
    artRevision_ = gameart::revision();
    if (!was.isEmpty()) setCurrent(was, false);
    update();
    emit artChanged();
}

QString Carousel::current() const { return index_ >= 0 && index_ < cards_.size() ? cards_[index_].id : QString(); }

void Carousel::setCurrent(const QString& gameId, bool animate) {
    for (int i = 0; i < cards_.size(); ++i)
        if (cards_[i].id == gameId) {
            if (i == index_ && qFuzzyCompare(pos_ + 1, qreal(i) + 1)) return;
            // the short way round
            const int n = int(cards_.size());
            qreal from = pos_;
            while (i - from > n / 2.0) from += n;
            while (from - i > n / 2.0) from -= n;
            index_ = i;
            slide_ = 0;
            slideClock_.restart();
            anim_.stop();
            if (animate && isVisible()) {
                anim_.setStartValue(from);
                anim_.setEndValue(qreal(i));
                anim_.start();
            } else {
                pos_ = i;
            }
            update();
            emit artChanged();
            return;
        }
}

void Carousel::step(int d) {
    const int n = int(cards_.size());
    if (n < 2) return;
    const QString id = cards_[(index_ + d + n) % n].id;
    setCurrent(id);
    emit picked(id);
}

QImage Carousel::art() const {
    if (index_ < 0 || index_ >= cards_.size()) return {};
    const Card& c = cards_[index_];
    if (!c.stills.isEmpty()) return c.stills[slide_ % c.stills.size()];
    return c.logo;
}

// how far a card stands from the middle, in cards: the games go round, so each is at most half of them away
qreal Carousel::offsetOf(int i) const {
    const int n = int(cards_.size());
    qreal d = i - pos_;
    while (d > n / 2.0) d -= n;
    while (d <= -n / 2.0) d += n;
    return d;
}

QRectF Carousel::cardRect(qreal offset, qreal* scaleOut, qreal* opacityOut) const {
    const qreal titleRoom = pxf(64);
    const qreal cw = qMin(pxf(520), (height() - titleRoom - pxf(16)) * 4.0 / 3.0);
    const qreal ch = cw * 3 / 4;
    const qreal a = qMin(1.0, qAbs(offset));
    const qreal scale = 1.0 - 0.18 * a;
    if (scaleOut) *scaleOut = scale;
    // the far side of the ring fades out where a card changes sides
    if (opacityOut) *opacityOut = (1.0 - 0.4 * a) * qBound(0.0, (cards_.size() / 2.0 - qAbs(offset)) / 0.4, 1.0);
    const qreal cx = width() / 2.0 + offset * (cw - pxf(10)) * 0.96;
    const qreal top = qMax(pxf(8), (height() - ch - titleRoom) / 2) + ch * (1 - scale) / 2;
    return QRectF(cx - cw * scale / 2, top, cw * scale, ch * scale);
}

void Carousel::tick() {
    if (artRevision_ != gameart::revision()) reload();  // a new still of a game being played
    if (!isVisible() || index_ < 0 || index_ >= cards_.size()) return;
    QWidget* win = window();
    if (win->isMinimized() || (Backdrop::quiet && Backdrop::quiet())) return;
    const Card& c = cards_[index_];
    if (c.stills.isEmpty()) return;
    if (c.stills.size() > 1 && slideClock_.elapsed() > kSlideMs) {
        slide_ = (slide_ + 1) % int(c.stills.size());
        slideClock_.restart();
        emit artChanged();
    }
    update();
}

void Carousel::paintCard(QPainter& p, const Card& card, const QRectF& r, qreal scale, bool current) {
    const qreal radius = pxf(10) * scale;
    const qreal bw = current ? pxf(3) : 1;
    if (current) {  // a soft gold light around the chosen one
        for (int i = 3; i >= 1; --i) {
            QColor glow = theme::gold;
            glow.setAlpha(theme::chosen(this) ? 40 - i * 8 : 26 - i * 6);
            p.setPen(QPen(glow, pxf(4) * i));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(r.adjusted(-pxf(3), -pxf(3), pxf(3), pxf(3)), radius + pxf(4), radius + pxf(4));
        }
    }
    QPainterPath clip;
    clip.addRoundedRect(r, radius, radius);
    p.save();
    p.setClipPath(clip);
    p.fillRect(r, QColor(0x0b, 0x09, 0x08));
    if (!card.stills.isEmpty()) {
        // the game's own pictures, one after the other, each drifting closer
        const int n = int(card.stills.size());
        const int at = current ? slide_ % n : 0;
        const qreal t = current ? qMin(1.0, slideClock_.elapsed() / qreal(kSlideMs)) : 0.0;
        drawCover(p, r, card.stills[at], 1.0 + 0.07 * t);
        const qint64 left = kSlideMs - slideClock_.elapsed();
        if (current && n > 1 && left < kCrossMs) {
            p.setOpacity(p.opacity() * qBound(0.0, 1.0 - left / qreal(kCrossMs), 1.0));
            drawCover(p, r, card.stills[(at + 1) % n], 1.0);
        }
    } else if (!card.logo.isNull()) {
        // no picture of it yet: its logo from the player's disc, in a dim light
        QRadialGradient g(r.center(), r.width() * 0.6);
        g.setColorAt(0, QColor(0x2a, 0x17, 0x10));
        g.setColorAt(1, QColor(0x0b, 0x09, 0x08));
        p.fillRect(r, g);
        const qreal side = r.height() * 0.62;
        p.drawImage(QRectF(r.center().x() - side / 2, r.center().y() - side / 2 - r.height() * 0.04, side, side), card.logo);
    } else {
        // nothing of the game on this PC yet: its short name, large
        QFont f = theme::font(84 * scale, QFont::Black, 4);
        p.setFont(f);
        p.setPen(theme::goldDeep);
        p.drawText(r, Qt::AlignCenter, card.id.toUpper());
    }
    p.restore();
    p.save();
    p.setClipPath(clip);
    QLinearGradient shade(0, r.top() + r.height() * 0.6, 0, r.bottom());
    shade.setColorAt(0, QColor(0, 0, 0, 0));
    shade.setColorAt(1, QColor(0, 0, 0, 0xc0));
    p.fillRect(QRectF(r.left(), r.top() + r.height() * 0.6, r.width(), r.height() * 0.4), shade);
    p.setFont(theme::font(18 * scale, QFont::DemiBold, 1));
    p.setPen(theme::dim);
    p.drawText(r.adjusted(pxf(14), 0, 0, -pxf(12)), Qt::AlignLeft | Qt::AlignBottom, card.year);
    if (!card.ready) {
        const QFont tf = theme::font(15 * scale, QFont::Bold, 1);
        const QString tag = tr("NOT SET UP");
        const qreal tw = theme::textWidth(tf, tag) + pxf(18);
        const QRectF tr_(r.right() - pxf(12) - tw, r.bottom() - pxf(12) - pxf(30) * scale, tw, pxf(30) * scale);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0xb0, 0x10, 0x0a));
        p.drawRoundedRect(tr_, pxf(4), pxf(4));
        p.setFont(tf);
        p.setPen(Qt::white);
        p.drawText(tr_, Qt::AlignCenter, tag);
    }
    p.restore();
    p.setPen(QPen(current ? theme::gold : theme::line, bw));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(bw / 2, bw / 2, -bw / 2, -bw / 2), radius, radius);
    QFont tf = theme::font(24, QFont::Bold, 2);
    p.setFont(tf);
    p.setPen(current ? theme::text : theme::dim);
    p.drawText(QRectF(r.left() - pxf(60), r.bottom() + pxf(12), r.width() + pxf(120), pxf(36)), Qt::AlignHCenter | Qt::AlignVCenter,
               card.shortName.toUpper());
}

void Carousel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    // the far ones first, the chosen one over them
    QList<int> order;
    for (int i = 0; i < cards_.size(); ++i) order << i;
    std::sort(order.begin(), order.end(), [this](int a, int b) { return qAbs(offsetOf(a)) > qAbs(offsetOf(b)); });
    for (int i : std::as_const(order)) {
        qreal scale = 1, opacity = 1;
        const QRectF r = cardRect(offsetOf(i), &scale, &opacity);
        if (opacity <= 0.01) continue;
        p.setOpacity(opacity);
        paintCard(p, cards_[i], r, scale, i == index_ && qAbs(offsetOf(i)) < 0.5);
    }
}

void Carousel::keyPressEvent(QKeyEvent* event) {
    switch (event->key()) {
        case Qt::Key_Left: step(-1); return;
        case Qt::Key_Right: step(1); return;
        case Qt::Key_Down:
        case Qt::Key_Return:
        case Qt::Key_Enter:
        case Qt::Key_Select: emit activated(); return;
        case Qt::Key_Up: return;
        default: QWidget::keyPressEvent(event);
    }
}

void Carousel::mousePressEvent(QMouseEvent* event) {
    setFocus(Qt::MouseFocusReason);
    for (int i = 0; i < cards_.size(); ++i) {
        const qreal off = offsetOf(i);
        if (!cardRect(off).contains(event->position())) continue;
        if (i == index_) {
            emit activated();
        } else {
            setCurrent(cards_[i].id);
            emit picked(cards_[i].id);
        }
        return;
    }
}

void Carousel::focusInEvent(QFocusEvent* event) {
    QWidget::focusInEvent(event);
    update();
}

void Carousel::focusOutEvent(QFocusEvent* event) {
    QWidget::focusOutEvent(event);
    update();
}

// --- HomeScreen -------------------------------------------------------------------------------------

HomeScreen::HomeScreen(ServerClient* server, MatchController* controller, QWidget* parent)
    : Page(parent), server_(server), controller_(controller) {
    auto* v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    info_ = new QWidget;  // the room the game's title block is painted in
    v->addWidget(info_);
    carousel_ = new Carousel;
    v->addWidget(carousel_, 1);
    pills_ = new PillRow;
    pills_->setSpacing(14);
    struct PillSpec { const char* what; QString label; QString tag; };
    QList<PillSpec> pills = {{"play", tr("PLAY\nONLINE"), QString()},
                             {"versus", tr("OFFLINE\nVERSUS"), QStringLiteral("2P")},
                             {"controls", tr("CONTROLS"), QString()}, {"options", tr("OPTIONS"), QString()},
                             {"jukebox", tr("JUKEBOX"), QString()},   {"leaderboard", tr("LEADERBOARD"), QString()},
                             {"players", tr("PLAYERS\nONLINE"), QString()}, {"quit", tr("QUIT"), QString()}};
    // development: the launcher's own online screens (the tests' and the transition's; online play is in the games)
    if (cfg::devOnlinePages()) pills.insert(pills.size() - 1, {"online", tr("ONLINE"), QStringLiteral("DEV")});
    for (const auto& s : pills) {
#ifndef MK3D_JUKEBOX
        if (QLatin1String(s.what) == QLatin1String("jukebox")) continue;
#endif
        auto* pill = new Pill(s.label);
        pill->setTag(s.tag);
        // eight of them since PLAYERS ONLINE: a little narrower than a Pill's own, to fit the home's 1680 wide
        pill->setMinWidth(170);
        pill->setPadding(44);
        pill->setProperty("what", QString::fromLatin1(s.what));
        pill->setAccessibleName(QString(s.label).replace(QLatin1Char('\n'), QLatin1Char(' ')));
        const QString what = QString::fromLatin1(s.what);
        connect(pill, &QAbstractButton::clicked, this, [this, what, pill] {
            lastPill_ = pill;
            emit open(what);
        });
        pills_->add(pill);
    }
    v->addWidget(pills_);
    v->addSpacing(1);
    rescale();
    connect(carousel_, &Carousel::picked, this, &HomeScreen::gamePicked);
    connect(carousel_, &Carousel::activated, this, [this] { pills_->focusFirst(); });
    connect(carousel_, &Carousel::artChanged, this, &HomeScreen::artChanged);
    connect(server_, &ServerClient::message, this, [this](const QJsonObject& m) {
        if (m.value(QStringLiteral("type")).toString() == QLatin1String("online")) {
            online_ = m;
            update();
        }
    });
    connect(server_, &ServerClient::stateChanged, this, [this] { update(); });
}

void HomeScreen::rescale() {
    info_->setFixedHeight(px(236));
    layout()->setContentsMargins(0, 0, 0, px(22));
    updateGeometry();
}

void HomeScreen::setGame(const QString& gameId) {
    Page::setGame(gameId);
    carousel_->setCurrent(gameId);
    update();
}

void HomeScreen::refreshGames() {
    gameart::bump();  // a game just extracted brings its logo
    carousel_->reload();
    update();
}

void HomeScreen::stepGame(int d) { carousel_->step(d); }

QImage HomeScreen::art() const { return carousel_->art(); }

void HomeScreen::setNews(const QString& text) {
    news_ = text.simplified();
    update();
}

void HomeScreen::focusFirst() {
    QWidget* f = window() ? window()->focusWidget() : nullptr;
    if (f && isAncestorOf(f) && f->isVisible()) return;
    if (lastPill_ && lastPill_->isEnabled()) lastPill_->setFocus(Qt::OtherFocusReason);
    else pills_->focusFirst();
}

void HomeScreen::showEvent(QShowEvent* event) {
    Page::showEvent(event);
    carousel_->reload();
}

void HomeScreen::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const Game* g = GameData::instance().game(gameId_);
    if (!g) return;
    const qreal x = pxf(96), w = width() - 2 * x;
    qreal y = pxf(14);
    theme::goldText(p, QRectF(x, y, w, pxf(84)), Qt::AlignLeft, g->title.toUpper(), theme::font(68, QFont::Black, 3));
    y += pxf(84 + 4);
    p.setFont(theme::font(22, QFont::DemiBold, 3));
    p.setPen(theme::dim);
    const QString year = yearOf(g->id);
    p.drawText(QRectF(x, y, w, pxf(30)), Qt::AlignLeft | Qt::AlignVCenter,
               (year.isEmpty() ? g->edition : year + QStringLiteral("   ·   ") + g->edition).toUpper());
    y += pxf(30 + 8);
    p.setFont(theme::font(22, QFont::Normal));
    p.setPen(theme::text);
    p.drawText(QRectF(x, y, w, pxf(30)), Qt::AlignLeft | Qt::AlignVCenter, blurbOf(g->id));
    y += pxf(30 + 10);
    const bool ready = cfg::gameReady(g->id);
    QString status = ready ? tr("READY") : tr("NOT SET UP ON THIS PC  ·  PLAY ONLINE SETS IT UP");
    // who plays it right now, as the server counts them
    const QJsonObject counts = online_.value(QStringLiteral("games")).toObject().value(g->id).toObject();
    if (ready && server_->isOnline() && !counts.isEmpty())
        status += tr("   ·   %1 PLAYING NOW   ·   %2 SEARCHING")
                      .arg(counts.value(QStringLiteral("playing")).toInt()).arg(counts.value(QStringLiteral("searching")).toInt());
    const QFont sf = theme::font(17, QFont::Bold, 2);
    p.setPen(Qt::NoPen);
    p.setBrush(ready ? theme::good : theme::bad);
    p.drawEllipse(QRectF(x, y + pxf(13) - pxf(6), pxf(12), pxf(12)));
    p.setFont(sf);
    p.setPen(ready ? theme::good : theme::bad);
    p.drawText(QRectF(x + pxf(22), y, w, pxf(26)), Qt::AlignLeft | Qt::AlignVCenter, status);
    y += pxf(26 + 8);
    if (!news_.isEmpty()) {
        const QFont nf = theme::font(17, QFont::DemiBold, 0.5);
        p.setFont(nf);
        p.setPen(theme::dim);
        p.drawText(QRectF(x, y, w, pxf(26)), Qt::AlignLeft | Qt::AlignVCenter, QFontMetricsF(nf).elidedText(news_, Qt::ElideRight, w));
    }
}
