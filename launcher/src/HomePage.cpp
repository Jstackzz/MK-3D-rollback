#include "HomePage.h"

#include <QDateTime>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QPainter>
#include <QTextBrowser>
#include <QVBoxLayout>

#include "AppPaths.h"
#include "GameData.h"
#include "MatchController.h"
#include "ServerClient.h"
#include "Style.h"
#include "TitleImage.h"

namespace {
const QColor kGold(0xF2, 0xC1, 0x4E), kRed(0xE0, 0x30, 0x3D), kText(0xF4, 0xEE, 0xE6), kMuted(0x9A, 0x92, 0x8A);

QFont bodyFont(qreal points, bool bold = false) {
    QFont f(QStringLiteral("Segoe UI"));
    f.setPointSizeF(points);
    f.setBold(bold);
    return f;
}

// the title a rating has on the server's ladder (welcome's ranks), as the Ranked page names it
QString rankTitle(const QJsonArray& ranks, int elo) {
    QString title;
    for (const QJsonValue& v : ranks) {
        const QJsonValue from = v.toObject().value(QStringLiteral("from"));
        if (!from.isDouble() || from.toInt() <= elo) title = v.toObject().value(QStringLiteral("title")).toString();
    }
    return title;
}

// a button's frame: its fill, and an edge that says focused (gold, a controller's or Tab's), chosen or pointed at
void frame(QPainter& p, const QRectF& r, const QColor& top, const QColor& bottom, const QColor& edge, qreal width) {
    QLinearGradient g(r.topLeft(), r.bottomLeft());
    g.setColorAt(0, top);
    g.setColorAt(1, bottom);
    p.setBrush(g);
    p.setPen(QPen(edge, width));
    p.drawRoundedRect(r, 7, 7);
}
}  // namespace

// --- GameCard ----------------------------------------------------------------------------------------

GameCard::GameCard(const QString& gameId, const QString& title, const QString& edition, QWidget* parent)
    : QAbstractButton(parent), gameId_(gameId), title_(title), edition_(edition) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    setAccessibleName(title);
}

void GameCard::setLogo(const QImage& logo) {
    logo_ = logo;
    update();
}

void GameCard::setReady(bool ready) {
    ready_ = ready;
    setToolTip(ready ? tr("%1: ready to play").arg(title_)
                     : tr("%1 is not set up on this PC yet: choose it to set its folder and build it from your disc")
                           .arg(title_));
    update();
}

void GameCard::enterEvent(QEnterEvent* event) {
    QAbstractButton::enterEvent(event);
    update();
}

void GameCard::leaveEvent(QEvent* event) {
    QAbstractButton::leaveEvent(event);
    update();
}

void GameCard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    const QRectF r = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
    const bool on = isChecked(), focus = hasFocus(), hot = underMouse();
    frame(p, r, on ? QColor(0x8A, 0x0E, 0x1A) : hot ? QColor(0x24, 0x1A, 0x1C) : QColor(0x1B, 0x1B, 0x20),
          on ? QColor(0x25, 0x06, 0x0A) : QColor(0x10, 0x10, 0x13),
          focus ? kGold : on ? kRed : hot ? QColor(0xB3, 0x12, 0x1F) : QColor(0x30, 0x30, 0x38), focus || on ? 2 : 1);
    if (on) {  // the chosen game: a gold bar under it
        p.setPen(Qt::NoPen);
        p.setBrush(kGold);
        p.drawRoundedRect(QRectF(r.left() + 14, r.bottom() - 5, r.width() - 28, 3), 1.5, 1.5);
    }
    const qreal side = qMin(qMin<qreal>(height() - 30, 100), width() * 0.3);
    const QRectF box(16, (height() - side) / 2, side, side);
    if (!logo_.isNull()) {
        p.setOpacity(ready_ ? 1.0 : 0.55);
        p.drawImage(box, logo_);
        p.setOpacity(1.0);
    } else {  // not extracted yet: no logo to read from the disc, the game's letters stand in
        p.setPen(QPen(QColor(0x3A, 0x3A, 0x42), 1, Qt::DashLine));
        p.setBrush(QColor(0x0E, 0x0E, 0x11));
        p.drawRoundedRect(box, 6, 6);
        p.setFont(style::headingFont(side / 4.2));
        p.setPen(QColor(0x6A, 0x62, 0x5C));
        p.drawText(box, Qt::AlignCenter, gameId_.toUpper());
    }
    const qreal x = box.right() + 16, w = r.right() - 12 - x;
    // the name on one line, smaller in a narrow card, on two lines (DEADLY / ALLIANCE) in a narrower one
    const QString name = title_.toUpper();
    QFont titleFont = style::headingFont(19);
    const auto fits = [&] { return QFontMetricsF(titleFont).horizontalAdvance(name) <= w; };
    while (!fits() && titleFont.pointSizeF() > 15) titleFont.setPointSizeF(titleFont.pointSizeF() - 1);
    const bool twoLines = !fits() && name.contains(QLatin1Char(' '));
    while (!twoLines && !fits() && titleFont.pointSizeF() > 10) titleFont.setPointSizeF(titleFont.pointSizeF() - 1);
    const qreal titleH = QFontMetricsF(titleFont).lineSpacing() * (twoLines ? 2 : 1);
    qreal y = (height() - (titleH + 4 + 18 + 4 + 20)) / 2.0;
    p.setFont(titleFont);
    p.setPen(focus ? kGold : kText);
    p.drawText(QRectF(x, y, w, titleH), Qt::AlignLeft | Qt::AlignVCenter | (twoLines ? Qt::TextWordWrap : Qt::TextSingleLine), name);
    y += titleH + 4;
    p.setFont(bodyFont(8.5));
    p.setPen(on ? QColor(0xE6, 0xC9, 0xC2) : kMuted);
    p.drawText(QRectF(x, y, w, 18), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetricsF(p.font()).elidedText(edition_, Qt::ElideRight, w));
    y += 18 + 4;
    p.setFont(bodyFont(9, true));
    p.setPen(ready_ ? QColor(0x55, 0xD6, 0x82) : QColor(0xF0, 0xB3, 0x5A));
    const QString state = ready_ ? (on ? tr("●  READY  ·  SELECTED") : tr("●  READY")) : tr("○  NOT SET UP  ·  SET UP");
    p.drawText(QRectF(x, y, w, 20), Qt::AlignLeft | Qt::AlignVCenter,
               QFontMetricsF(p.font()).horizontalAdvance(state) <= w ? state
               : ready_ ? tr("●  READY") : tr("○  SET UP"));
}

// --- HomeTile ----------------------------------------------------------------------------------------

HomeTile::HomeTile(const QString& what, const QString& title, const QString& text, bool large, QWidget* parent)
    : QAbstractButton(parent), what_(what), title_(title), text_(text), large_(large) {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, large ? QSizePolicy::Expanding : QSizePolicy::Fixed);
    setAccessibleName(title);
    if (!large) setToolTip(text);
}

void HomeTile::setLive(const QString& live) {
    if (live == live_) return;
    live_ = live;
    update();
}

void HomeTile::enterEvent(QEnterEvent* event) {
    QAbstractButton::enterEvent(event);
    update();
}

void HomeTile::leaveEvent(QEvent* event) {
    QAbstractButton::leaveEvent(event);
    update();
}

void HomeTile::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const QRectF r = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -1.5);
    const bool focus = hasFocus(), hot = underMouse(), down = isDown();
    const QColor accent = gold_ ? QColor(0xE8, 0xB0, 0x4B) : QColor(0xD0, 0x14, 0x2A);
    frame(p, r, down ? QColor(0x4A, 0x0A, 0x10) : hot || focus ? QColor(0x3A, 0x0B, 0x11) : QColor(0x1D, 0x1D, 0x22),
          down ? QColor(0x2C, 0x0A, 0x0E) : hot || focus ? QColor(0x17, 0x0A, 0x0C) : QColor(0x11, 0x11, 0x14),
          focus ? kGold : hot ? kRed : QColor(0x30, 0x30, 0x38), focus ? 2 : 1);
    if (!large_) {
        p.setFont(style::headingFont(12));
        p.setPen(focus ? kGold : hot ? QColor(Qt::white) : QColor(0xCF, 0xC7, 0xBE));
        p.drawText(r, Qt::AlignCenter, title_);
        return;
    }
    // the accent down its left side
    p.setPen(Qt::NoPen);
    p.setBrush(accent);
    p.drawRoundedRect(QRectF(r.left() + 6, r.top() + 12, 4, r.height() - 24), 2, 2);
    const qreal x = r.left() + 22, w = r.width() - 36;
    QFont titleFont = style::headingFont(qBound(17.0, height() / 6.0, 30.0));
    while (QFontMetricsF(titleFont).horizontalAdvance(title_) > w && titleFont.pointSizeF() > 12)
        titleFont.setPointSizeF(titleFont.pointSizeF() - 1);
    p.setFont(titleFont);
    p.setPen(focus ? kGold : gold_ ? QColor(0xF6, 0xD9, 0x8B) : kText);
    const qreal titleH = QFontMetricsF(titleFont).height();
    p.drawText(QRectF(x, r.top() + 12, w, titleH), Qt::AlignLeft | Qt::AlignVCenter, title_);
    p.setFont(bodyFont(height() > 170 ? 10.5 : 9.5));
    p.setPen(QColor(0xB5, 0xAC, 0xA3));
    const qreal liveH = 22;
    p.drawText(QRectF(x, r.top() + 14 + titleH, w, r.height() - 30 - titleH - liveH), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
               text_);
    if (!live_.isEmpty()) {
        p.setFont(bodyFont(9, true));
        p.setPen(accent.lighter(gold_ ? 110 : 150));
        p.drawText(QRectF(x, r.bottom() - 8 - liveH, w, liveH), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetricsF(p.font()).elidedText(live_, Qt::ElideRight, w));
    }
}

// --- HomePage ----------------------------------------------------------------------------------------

HomePage::HomePage(ServerClient* server, MatchController* controller, QWidget* parent)
    : Page(parent), server_(server), controller_(controller) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(28, 16, 28, 18);
    root->setSpacing(24);

    auto* left = new QVBoxLayout;
    left->setSpacing(10);
    auto* gamesHeading = ui::label(tr("CHOOSE YOUR GAME"), "HomeHeading");
    ui::letterSpacing(gamesHeading, 2);
    left->addWidget(gamesHeading);
    auto* gameRow = new QHBoxLayout;
    gameRow->setSpacing(12);
    for (const Game& g : GameData::instance().games()) {
        auto* card = new GameCard(g.id, g.shortName, g.edition);
        connect(card, &QAbstractButton::clicked, this, [this, card] {
            card->setChecked(true);  // a second press never clears the choice
            emit gamePicked(card->gameId());
        });
        cards_ << card;
        gameRow->addWidget(card);
    }
    left->addLayout(gameRow);
    left->addSpacing(8);
    playHeading_ = ui::label(tr("CHOOSE YOUR KOMBAT"), "HomeHeading");
    ui::letterSpacing(playHeading_, 2);
    left->addWidget(playHeading_);
    auto* grid = new QGridLayout;
    grid->setSpacing(12);
    struct Play { const char* what; QString title, text; };
    const QList<Play> plays = {
        {"ranked", tr("RANKED"), tr("Sets for Elo and your rank badge. First to win the set climbs the ladder.")},
        {"casual", tr("KASUAL"), tr("Quick matches with rematches. Nothing to lose, every mode.")},
        {"lobby", tr("LOBBIES"), tr("Browse and join lobbies, play friends by code, chat and spectate.")},
        {"koth", tr("KING OF THE HILL"), tr("Winner stays on. Wait in line, watch, and rate each win.")},
        {"practice", tr("ONLINE PRACTICE"), tr("Train with a friend: no timer, health refills, both can pause.")},
        {"single", tr("SINGLE PLAYER"), tr("The whole game offline: arcade, practice with frame data, versus.")},
    };
    for (int i = 0; i < plays.size(); ++i) {
        auto* t = new HomeTile(QLatin1String(plays[i].what), plays[i].title, plays[i].text, true);
        t->setGold(i == 0);
        tiles_ << t;
        grid->addWidget(t, i / 3, i % 3);
    }
    left->addLayout(grid, 1);
    root->addLayout(left, 1);

    auto* right = new QVBoxLayout;
    right->setSpacing(10);
    auto* newsHeading = ui::label(tr("KOMBAT NEWS"), "HomeHeading");
    ui::letterSpacing(newsHeading, 2);
    right->addWidget(newsHeading);
    onlineLine_ = ui::label(QString(), "HomeOnline");
    onlineLine_->setWordWrap(true);
    right->addWidget(onlineLine_);
    news_ = new QTextBrowser;
    news_->setObjectName(QStringLiteral("News"));
    news_->setOpenExternalLinks(true);
    news_->setFocusPolicy(Qt::NoFocus);  // a controller's d-pad goes from tile to tile, past the text
    right->addWidget(news_, 1);
    auto* moreHeading = ui::label(tr("THE REST OF THE LAUNCHER"), "HomeHeading");
    ui::letterSpacing(moreHeading, 2);
    right->addWidget(moreHeading);
    auto* more = new QGridLayout;
    more->setSpacing(8);
    const QList<Play> rest = {
        {"leaderboard", tr("LEADERBOARD"), tr("The ranked ladder and King of the Hill's Respect Points")},
#ifdef MK3D_JUKEBOX
        {"jukebox", tr("JUKEBOX"), tr("Your own music in the games")},
#endif
        {"controls", tr("CONTROLS"), tr("Buttons for keyboards, controllers and fight sticks")},
        {"settings", tr("SETTINGS"), tr("Display, sound, network, game folders and the server")},
        {"build", tr("SET UP GAMES"), tr("Add a game from your own disc, build it again, change its folder")},
        {"support", tr("SUPPORT"), tr("The project's channels")},
    };
    for (int i = 0; i < rest.size(); ++i) {
        auto* t = new HomeTile(QLatin1String(rest[i].what), rest[i].title, rest[i].text, false);
        tiles_ << t;
        more->addWidget(t, i / 2, i % 2);
    }
    right->addLayout(more);
    auto* rightBox = new QWidget;
    rightBox->setLayout(right);
    right->setContentsMargins(0, 0, 0, 0);
    rightBox->setFixedWidth(336);
    root->addWidget(rightBox);

    for (HomeTile* t : tiles_) connect(t, &QAbstractButton::clicked, this, [this, t] { emit open(t->what()); });

    connect(server_, &ServerClient::loggedIn, this, [this](const QJsonObject& acc) {
        stats_ = acc.value(QStringLiteral("profile")).toObject().value(QStringLiteral("stats")).toObject();
        updateLive();
    });
    connect(server_, &ServerClient::stateChanged, this, [this] {
        updateLive();
        updateNews();
    });
    connect(server_, &ServerClient::message, this, [this](const QJsonObject& m) {
        const QString type = m.value(QStringLiteral("type")).toString();
        if (type == QLatin1String("online")) {
            online_ = m;
            updateLive();
        } else if (type == QLatin1String("profile") && m.value(QStringLiteral("name")).toString() == server_->accountName()) {
            stats_ = m.value(QStringLiteral("stats")).toObject();
            updateLive();
        } else if (type == QLatin1String("welcome")) {
            motd_ = m.value(QStringLiteral("motd")).toString();
            updateNews();
        }
    });
    connect(controller_, &MatchController::phaseChanged, this, [this] { updateLive(); });
    refreshGames();
    updateLive();
    updateNews();
}

HomeTile* HomePage::tile(const QString& what) const {
    for (HomeTile* t : tiles_)
        if (t->what() == what) return t;
    return nullptr;
}

void HomePage::setGame(const QString& gameId) {
    Page::setGame(gameId);
    for (GameCard* c : cards_) c->setChecked(c->gameId() == gameId);
    const Game* g = GameData::instance().game(gameId);
    playHeading_->setText(g ? tr("CHOOSE YOUR KOMBAT  ·  %1").arg(g->shortName.toUpper()) : tr("CHOOSE YOUR KOMBAT"));
    updateLive();
}

void HomePage::refreshGames() {
    for (GameCard* c : cards_) {
        c->setLogo(titleimage::forGame(c->gameId()));
        c->setReady(cfg::gameReady(c->gameId()));
    }
}

void HomePage::focusFirst() {
    QWidget* w = focusWidget();
    // where the player left it; the first time, RANKED (the stack gave the focus to the page's first control)
    if (focusedOnce_ && w && w->isVisible() && w->hasFocus()) return;
    focusedOnce_ = true;
    if (HomeTile* t = tile(QStringLiteral("ranked"))) t->setFocus(Qt::OtherFocusReason);
}

void HomePage::showEvent(QShowEvent* event) {
    Page::showEvent(event);
    refreshGames();
    updateLive();
}

void HomePage::setUpdate(const QJsonObject& release) {
    update_ = release;
    updateNews();
}

void HomePage::addNews(const QString& text, bool warn) {
    if (text.trimmed().isEmpty()) return;
    const QString line = QStringLiteral("<span style='color:#8E8780'>%1</span>&nbsp; <span style='color:%2'>%3</span>")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("HH:mm")),
                                  warn ? QStringLiteral("#F0B35A") : QStringLiteral("#E9E4DC"), text.toHtmlEscaped());
    if (!notices_.isEmpty() && notices_.first().endsWith(line.mid(line.indexOf(QLatin1String("&nbsp;"))))) return;  // said twice
    notices_.prepend(line);
    while (notices_.size() > 12) notices_.removeLast();
    updateNews();
}

void HomePage::updateLive() {
    const Game* g = GameData::instance().game(gameId_);
    const bool in = server_->isLoggedIn();
    const QJsonObject game = online_.value(QStringLiteral("games")).toObject().value(gameId_).toObject();
    const QJsonObject queues = online_.value(QStringLiteral("queues")).toObject();
    const auto searching = [&](bool ranked) {
        int n = 0;
        const QString tail = ranked ? QStringLiteral("/ranked") : QStringLiteral("/casual");
        for (auto it = queues.begin(); it != queues.end(); ++it)
            if (it.key().startsWith(gameId_ + QLatin1Char('/')) && (it.key().endsWith(tail) || (!ranked && it.key().endsWith(tail + QStringLiteral("/no-traps")))))
                n += it.value().toInt();
        const QueueRequest r = controller_->lastRequest();  // not this player's own search
        if (controller_->phase() == MatchController::Phase::Searching && r.game == gameId_ && r.ranked == ranked) n = qMax(0, n - 1);
        return n;
    };
    const auto waiting = [](int n) { return n == 0 ? tr("nobody searching") : tr("%1 searching now").arg(n); };
    const QString signIn = server_->isOnline() ? tr("Sign in to play online") : tr("Not connected");
    const QJsonObject kombat = stats_.value(gameId_).toObject().value(QStringLiteral("kombat")).toObject();
    if (HomeTile* t = tile(QStringLiteral("ranked"))) {
        const QJsonObject e = kombat.value(QStringLiteral("ranked")).toObject();
        const int elo = e.value(QStringLiteral("elo")).toInt(1500);
        const QString title = e.contains(QStringLiteral("title")) ? e.value(QStringLiteral("title")).toString()
                                                                  : rankTitle(server_->welcome().value(QStringLiteral("ranks")).toArray(), elo);
        t->setLive(!in ? signIn
                       : e.isEmpty() ? tr("Unranked  ·  %1").arg(waiting(searching(true)))
                                     : tr("%1  ·  %2 Elo  ·  %3").arg(title.toUpper()).arg(elo).arg(waiting(searching(true))));
    }
    if (HomeTile* t = tile(QStringLiteral("casual"))) {
        const QJsonObject e = kombat.value(QStringLiteral("casual")).toObject();
        t->setLive(!in ? signIn
                       : tr("%1 W  ·  %2 L  ·  %3").arg(e.value(QStringLiteral("wins")).toInt())
                             .arg(e.value(QStringLiteral("losses")).toInt()).arg(waiting(searching(false))));
    }
    if (HomeTile* t = tile(QStringLiteral("lobby")))
        t->setLive(!in ? signIn : game.isEmpty() ? QString() : tr("%1 in lobbies  ·  %2 in matches")
                                                                   .arg(game.value(QStringLiteral("lobbies")).toInt())
                                                                   .arg(game.value(QStringLiteral("matches")).toInt()));
    if (HomeTile* t = tile(QStringLiteral("koth")))
        t->setLive(!in ? signIn : server_->serverHas(QStringLiteral("koth")) ? tr("Create one, or join one in Lobbies")
                                                                             : tr("Not on this server"));
    if (HomeTile* t = tile(QStringLiteral("practice"))) t->setLive(!in ? signIn : tr("Create it, share its code"));
    if (HomeTile* t = tile(QStringLiteral("single")))
        t->setLive(controller_->soloRunning() ? tr("Running now") : g && cfg::gameReady(gameId_) ? tr("No sign-in needed") : tr("Set this game up first"));
    if (!server_->isOnline()) {
        onlineLine_->setText(tr("Not connected to the server."));
    } else {
        QString line = tr("%1 online  ·  %2 searching  ·  %3 in matches")
                           .arg(online_.value(QStringLiteral("count")).toInt())
                           .arg(online_.value(QStringLiteral("queued")).toInt())
                           .arg(online_.value(QStringLiteral("playing")).toInt());
        if (g && !game.isEmpty()) line += tr("\n%1 playing %2 right now").arg(game.value(QStringLiteral("playing")).toInt()).arg(g->shortName);
        onlineLine_->setText(line);
    }
}

void HomePage::updateNews() {
    QString html;
    const auto head = [](const QString& text, const char* color = "#E8B04B") {
        return QStringLiteral("<p style='margin:0 0 4px 0; color:%1; font-family:\"%2\"; font-size:13pt'>%3</p>")
            .arg(QLatin1String(color), style::headingFamily(), text.toHtmlEscaped());
    };
    const auto para = [](const QString& text) {
        return QStringLiteral("<p style='margin:0 0 12px 0'>%1</p>").arg(text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    };
    if (!update_.isEmpty()) {
        html += head(tr("UPDATE %1 IS OUT").arg(update_.value(QStringLiteral("version")).toString()), "#E31D2B");
        const QString notes = update_.value(QStringLiteral("notes")).toString().trimmed();
        html += para(notes.isEmpty() ? tr("Press UPDATE at the bottom of the window to install it.")
                                     : notes.left(900) + tr("\n\nPress UPDATE at the bottom of the window to install it."));
    }
    if (!motd_.isEmpty()) html += head(tr("FROM THE SERVER")) + para(motd_);
    if (!notices_.isEmpty())
        html += head(tr("NOTICES")) + QStringLiteral("<p style='margin:0 0 12px 0'>%1</p>").arg(notices_.join(QStringLiteral("<br>")));
    if (!server_->isOnline())
        html += head(tr("OFFLINE")) + para(tr("The news comes from the server. Single player works without it; choose your name "
                                              "at the top right to connect."));
    else if (update_.isEmpty())
        html += head(tr("MK3D ONLINE %1").arg(QStringLiteral(MK3D_LAUNCHER_VERSION))) + para(tr("You have the newest version."));
    html += head(tr("WITH A CONTROLLER")) +
            para(tr("D-pad or left stick: move.  A: choose.  B: back to this screen.\nLB / RB: the next screen.  START: find a "
                    "match on Ranked and Kasual, ready up in a lobby."));
    news_->setHtml(html);
}

void HomePage::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), QColor(0x0C, 0x0C, 0x0E));
    // a red glow from the top left, as the header's, and the project's own logo faint in the corner
    QRadialGradient glow(QPointF(0, 0), width() * 0.75);
    glow.setColorAt(0, QColor(0x5A, 0x08, 0x10, 150));
    glow.setColorAt(1, QColor(0x0C, 0x0C, 0x0E, 0));
    p.fillRect(rect(), glow);
    const QPixmap mark = style::logo(qMin(height() - 80, 460));
    if (!mark.isNull()) {
        p.setOpacity(0.05);
        const QSizeF s = mark.deviceIndependentSize();
        p.drawPixmap(QPointF(width() - 336 - 60 - s.width(), height() - s.height() - 10), mark);
    }
}
