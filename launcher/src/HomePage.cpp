#include "HomePage.h"

#include <QDateTime>
#include <QEvent>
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
#include "Scene.h"
#include "ServerClient.h"
#include "Style.h"
#include "TitleImage.h"

namespace {
const QColor kGold(0xFF, 0xDE, 0x8C), kText(0xF4, 0xEE, 0xE6), kDim(0xA8, 0xA2, 0x9A), kMuted(0x8F, 0x8A, 0x84);

QFont bodyFont(qreal points, bool bold = false) {
    QFont f(QStringLiteral("Segoe UI"));
    f.setPointSizeF(points);
    f.setBold(bold);
    return f;
}

// the menus' capitals, spaced as the games set theirs
QFont capsFont(qreal points, qreal spacing, bool bold = false) {
    QFont f = style::headingFont(points, bold);
    f.setLetterSpacing(QFont::AbsoluteSpacing, spacing);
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
    setToolTip(ready ? tr("%1 (%2): ready to play").arg(title_, edition_)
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

// no box: the game's logo, its name under it, and the gold line under the one chosen
void GameCard::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform | QPainter::TextAntialiasing);
    const bool on = isChecked(), focus = hasFocus(), hot = underMouse();
    const qreal side = qMin<qreal>(height() - 66, qMin<qreal>(width() - 20, 104));
    const QRectF box((width() - side) / 2, 4, side, side);
    if (!logo_.isNull()) {
        p.setOpacity(on ? 1.0 : hot || focus ? 0.85 : ready_ ? 0.5 : 0.28);
        p.drawImage(box, logo_);
        p.setOpacity(1.0);
    } else {  // not extracted yet: no logo to read from the disc, the game's letters stand in
        p.setFont(capsFont(side / 5.2, 2, true));
        p.setPen(on ? QColor(0xD2, 0xA8, 0x51) : QColor(0x5E, 0x5A, 0x55));
        p.drawText(box, Qt::AlignCenter, gameId_.toUpper());
        p.setPen(QPen(on ? QColor(0xD2, 0xA8, 0x51, 150) : QColor(0x4A, 0x46, 0x40), 1));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(box.adjusted(6, 6, -6, -6));
    }
    const QString name = title_.toUpper();
    QFont f = capsFont(11.5, 2, true);
    while (QFontMetricsF(f).horizontalAdvance(name) > width() - 6 && f.pointSizeF() > 8) f.setPointSizeF(f.pointSizeF() - 0.5);
    p.setFont(f);
    p.setPen(focus ? kGold : on || hot ? QColor(Qt::white) : kDim);
    const qreal y = box.bottom() + 8;
    p.drawText(QRectF(0, y, width(), 24), Qt::AlignHCenter | Qt::AlignVCenter, name);
    const qreal tw = QFontMetricsF(f).horizontalAdvance(name) + 36;
    if (on) scene::glowLine(p, (width() - tw) / 2, y + 27, tw);
    else if (focus) scene::glowLine(p, (width() - tw) / 2, y + 27, tw, 0.45);
    p.setFont(bodyFont(8.5, true));
    p.setPen(ready_ ? (on ? QColor(0x7B, 0xD9, 0x9A) : QColor(0x5E, 0x9A, 0x70)) : QColor(0xF0, 0xB3, 0x5A));
    p.drawText(QRectF(0, y + 34, width(), 18), Qt::AlignHCenter | Qt::AlignVCenter, ready_ ? tr("READY") : tr("NOT SET UP  ·  SET UP"));
}

// --- HomeTile ----------------------------------------------------------------------------------------

HomeTile::HomeTile(const QString& what, const QString& title, const QString& text, bool large, QWidget* parent)
    : QAbstractButton(parent), what_(what), title_(title), text_(text), large_(large) {
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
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

// a word of the menu: grey until it is pointed at or focused, then white over the glowing gold line
void HomeTile::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
    const bool focus = hasFocus(), hot = underMouse(), down = isDown();
    if (!large_) {
        const QFont f = capsFont(10, 1.5);
        p.setFont(f);
        p.setPen(down ? kGold : focus || hot ? QColor(Qt::white) : kDim);
        p.drawText(QRectF(2, 0, width() - 2, height() - 8), Qt::AlignLeft | Qt::AlignVCenter, title_);
        const qreal tw = qMin<qreal>(width(), QFontMetricsF(f).horizontalAdvance(title_) + 22);
        if (focus || hot) scene::glowLine(p, 0, height() - 7, tw, focus ? 1.0 : 0.5);
        return;
    }
    QFont f = capsFont(20, 3);
    while (QFontMetricsF(f).horizontalAdvance(title_) > width() - 8 && f.pointSizeF() > 13) f.setPointSizeF(f.pointSizeF() - 1);
    p.setFont(f);
    p.setPen(down ? kGold : focus || hot ? QColor(Qt::white) : gold_ ? QColor(0xD9, 0xC9, 0xA4) : kDim);
    p.drawText(QRectF(2, 0, width() - 2, 34), Qt::AlignLeft | Qt::AlignVCenter, title_);
    const qreal tw = qMin<qreal>(width(), QFontMetricsF(f).horizontalAdvance(title_) + 44);
    if (focus || hot) scene::glowLine(p, 0, 36, tw, focus ? 1.0 : 0.5);
    if (!live_.isEmpty()) {
        const QFont small = bodyFont(8.5, true);
        p.setFont(small);
        p.setPen(focus || hot ? QColor(0xE8, 0xC4, 0x74) : kMuted);
        p.drawText(QRectF(3, 41, width() - 4, 16), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetricsF(small).elidedText(live_.toUpper(), Qt::ElideRight, width() - 6));
    }
}

// --- HomePage ----------------------------------------------------------------------------------------

HomePage::HomePage(ServerClient* server, MatchController* controller, QWidget* parent)
    : Page(parent), server_(server), controller_(controller) {
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(64, 14, 48, 16);
    root->setSpacing(56);

    // the menu: the ways to play, large; what the one chosen is; the rest of the launcher, small
    auto* left = new QVBoxLayout;
    left->setSpacing(0);
    left->addStretch(2);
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
        left->addWidget(t);
    }
    left->addSpacing(10);
    hint_ = ui::label(QString(), "HomeHint");
    hint_->setWordWrap(true);
    hint_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    hint_->setFixedHeight(44);
    left->addWidget(hint_);
    left->addSpacing(14);
    auto* more = new QGridLayout;
    more->setHorizontalSpacing(18);
    more->setVerticalSpacing(4);
    const QList<Play> rest = {
        {"leaderboard", tr("LEADERBOARD"), tr("The ranked ladder and King of the Hill's Respect Points.")},
#ifdef MK3D_JUKEBOX
        {"jukebox", tr("JUKEBOX"), tr("Your own music in the games.")},
#endif
        {"controls", tr("CONTROLS"), tr("Buttons for keyboards, controllers and fight sticks.")},
        {"settings", tr("SETTINGS"), tr("Display, sound, network, game folders and the server.")},
        {"build", tr("SET UP GAMES"), tr("Add a game from your own disc, build it again, change its folder.")},
        {"support", tr("SUPPORT"), tr("The project's channels.")},
    };
    for (int i = 0; i < rest.size(); ++i) {
        auto* t = new HomeTile(QLatin1String(rest[i].what), rest[i].title, rest[i].text, false);
        tiles_ << t;
        more->addWidget(t, i / 3, i % 3);
    }
    left->addLayout(more);
    left->addStretch(3);
    auto* leftBox = new QWidget;
    leftBox->setLayout(left);
    left->setContentsMargins(0, 0, 0, 0);
    leftBox->setFixedWidth(456);
    root->addWidget(leftBox);

    // the games, and the news
    auto* right = new QVBoxLayout;
    right->setSpacing(8);
    right->addSpacing(6);
    auto* gamesHeading = ui::label(tr("CHOOSE YOUR GAME"), "HomeHeading");
    ui::letterSpacing(gamesHeading, 3);
    right->addWidget(gamesHeading);
    auto* gameRow = new QHBoxLayout;
    gameRow->setSpacing(8);
    for (const Game& g : GameData::instance().games()) {
        auto* card = new GameCard(g.id, g.shortName, g.edition);
        connect(card, &QAbstractButton::clicked, this, [this, card] {
            card->setChecked(true);  // a second press never clears the choice
            emit gamePicked(card->gameId());
        });
        cards_ << card;
        gameRow->addWidget(card);
    }
    right->addLayout(gameRow);
    right->addSpacing(14);
    playHeading_ = ui::label(tr("KOMBAT NEWS"), "HomeHeading");
    ui::letterSpacing(playHeading_, 3);
    right->addWidget(playHeading_);
    onlineLine_ = ui::label(QString(), "HomeOnline");
    onlineLine_->setWordWrap(true);
    right->addWidget(onlineLine_);
    news_ = new QTextBrowser;
    news_->setObjectName(QStringLiteral("News"));
    news_->setOpenExternalLinks(true);
    news_->setFocusPolicy(Qt::NoFocus);  // a controller's d-pad goes from word to word, past the text
    news_->viewport()->setAutoFillBackground(false);
    right->addWidget(news_, 1);
    root->addLayout(right, 1);

    for (HomeTile* t : tiles_) {
        connect(t, &QAbstractButton::clicked, this, [this, t] { emit open(t->what()); });
        t->installEventFilter(this);  // the one pointed at or focused: what it is, under the menu
    }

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

bool HomePage::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::FocusIn || event->type() == QEvent::Enter)
        if (auto* t = qobject_cast<HomeTile*>(watched)) hint_->setText(t->text());
    return Page::eventFilter(watched, event);
}

HomeTile* HomePage::tile(const QString& what) const {
    for (HomeTile* t : tiles_)
        if (t->what() == what) return t;
    return nullptr;
}

void HomePage::setGame(const QString& gameId) {
    Page::setGame(gameId);
    for (GameCard* c : cards_) c->setChecked(c->gameId() == gameId);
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
    const auto head = [](const QString& text, const char* color = "#D2A851") {
        return QStringLiteral("<p style='margin:0 0 4px 0; color:%1; font-family:\"%2\"; font-size:10pt; letter-spacing:2px'>%3</p>")
            .arg(QLatin1String(color), style::headingFamily(), text.toHtmlEscaped());
    };
    const auto para = [](const QString& text) {
        return QStringLiteral("<p style='margin:0 0 14px 0; color:#BDB7AE'>%1</p>").arg(text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    };
    if (!update_.isEmpty()) {
        html += head(tr("UPDATE %1 IS OUT").arg(update_.value(QStringLiteral("version")).toString()), "#FFDE8C");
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
