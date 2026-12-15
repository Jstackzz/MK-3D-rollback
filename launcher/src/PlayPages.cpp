#include "PlayPages.h"

#include "Controls.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHash>
#include <QHeaderView>
#include <QJsonArray>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QShowEvent>
#include <QStackedWidget>
#include <QSignalBlocker>
#include <QStyle>
#include <QTableWidget>
#include <QVBoxLayout>

#include "AppPaths.h"
#include "GameData.h"
#include "Rows.h"
#include "ServerClient.h"
#include "Style.h"

namespace {
const Game* gameOf(const QString& id) { return GameData::instance().game(id); }

constexpr int kRankBadge = 64;   // the Ranked page's badge, pixels tall
constexpr int kBoardBadge = 26;  // the leaderboard's

void fillCharacters(QComboBox* box, const QList<Character>& roster, const QString& select, int fallback = 0) {
    const QSignalBlocker block(box);
    box->clear();
    for (const auto& c : roster) box->addItem(c.name, c.id);
    const int i = box->findData(select);
    box->setCurrentIndex(i >= 0 ? i : qMin(fallback, box->count() - 1));
}

// a game's ranked titles by Elo (welcome's ranks_by_game, from servers of 2026-12-03 on: MK God Prime is Deadly
// Alliance's only), or the ladder every game has (welcome's ranks) from an older server
QJsonArray gameLadder(const QJsonObject& welcome, const QString& game) {
    const QJsonArray own = welcome.value(QStringLiteral("ranks_by_game")).toObject().value(game).toArray();
    return own.isEmpty() ? welcome.value(QStringLiteral("ranks")).toArray() : own;
}

// The ranked titles by Elo as the server names them (a game's ladder, gameLadder, lowest first: each from its Elo up
// to the next one's), a line each: for the tooltips that show the whole ladder
QString rankLadder(const QJsonArray& ranks) {
    QStringList lines;
    for (qsizetype i = 0; i < ranks.size(); ++i) {
        const QJsonObject r = ranks.at(i).toObject();
        const QJsonValue from = r.value(QStringLiteral("from"));
        const QJsonValue next = ranks.at(i + 1).toObject().value(QStringLiteral("from"));  // past the end: undefined
        const QString title = r.value(QStringLiteral("title")).toString();
        if (from.isNull() || from.isUndefined()) lines << QueuePage::tr("%1: below %2").arg(title).arg(next.toInt());
        else if (i + 1 == ranks.size()) lines << QueuePage::tr("%1: %2 and up").arg(title).arg(from.toInt());
        else lines << QueuePage::tr("%1: %2 to %3").arg(title).arg(from.toInt()).arg(next.toInt() - 1);
    }
    return lines.join(QLatin1Char('\n'));
}

// the title a rating holds on the ladder ("" without the server's ladder)
QString rankTitle(const QJsonArray& ranks, int elo) {
    QString title;
    for (const QJsonValue& v : ranks) {
        const QJsonValue from = v.toObject().value(QStringLiteral("from"));
        if (!from.isDouble() || from.toInt() <= elo) title = v.toObject().value(QStringLiteral("title")).toString();
    }
    return title;
}

// a title's place on the ladder, 0 the lowest; -1 for one it does not list
int rankPlace(const QJsonArray& ranks, const QString& title) {
    for (qsizetype i = 0; i < ranks.size(); ++i)
        if (ranks.at(i).toObject().value(QStringLiteral("title")).toString() == title) return int(i);
    return -1;
}

// the next title up from a rating, and the Elo it starts at ("" at the top, or without the server's ladder)
QString nextRank(const QJsonArray& ranks, int elo) {
    for (const QJsonValue& v : ranks) {
        const QJsonValue from = v.toObject().value(QStringLiteral("from"));
        if (from.isDouble() && from.toInt() > elo)
            return QueuePage::tr("%1 at %2").arg(v.toObject().value(QStringLiteral("title")).toString())
                .arg(from.toInt());
    }
    return {};
}

// the next title up as the server says it with a record ("next": its title and the Elo and/or the wins that reach it;
// null at the top), "" for none
QString nextRank(const QJsonValue& next) {
    const QJsonObject n = next.toObject();
    const QString title = n.value(QStringLiteral("title")).toString();
    const QJsonValue elo = n.value(QStringLiteral("elo")), wins = n.value(QStringLiteral("wins"));
    if (title.isEmpty()) return {};
    if (elo.isDouble() && wins.isDouble())
        return QueuePage::tr("%1 at %2 Elo and %3 wins").arg(title).arg(elo.toInt()).arg(wins.toInt());
    if (wins.isDouble()) return QueuePage::tr("%1 at %2 wins").arg(title).arg(wins.toInt());
    return elo.isDouble() ? QueuePage::tr("%1 at %2").arg(title).arg(elo.toInt()) : title;
}

// a game's whole ladder for a tooltip: the titles by Elo, then the highest each count of few wins shows (welcome's
// rank_wins, from servers of 2026-12-02 on; a cap since 2026-12-04, the owner of a record with 4 wins at 580 Elo shown
// Fighter: "make this guy a learner rank since his elo reflects that"); "" without the server's ladder
QString rankTip(const QJsonObject& welcome, const QString& game) {
    const QJsonArray ranks = gameLadder(welcome, game);
    if (ranks.isEmpty()) return {};
    const QJsonArray byWins = welcome.value(QStringLiteral("rank_wins")).toArray();
    if (byWins.isEmpty()) return QueuePage::tr("Ranks by Elo:\n%1").arg(rankLadder(ranks));
    QStringList lines;
    int from = 0;
    for (const QJsonValue& v : byWins) {
        const int to = v.toObject().value(QStringLiteral("wins_to")).toInt();
        const QString title = v.toObject().value(QStringLiteral("title")).toString();
        lines << (from == 0 ? QueuePage::tr("%1: up to %2 ranked wins").arg(title).arg(to)
                            : QueuePage::tr("%1 at most: %2 to %3 ranked wins").arg(title).arg(from).arg(to));
        from = to + 1;
    }
    return QueuePage::tr("Ranks by Elo:\n%1\nHeld back while ranked wins are few:\n%2")
        .arg(rankLadder(ranks)).arg(lines.join(QLatin1Char('\n')));
}
}  // namespace

// --- QueuePage -------------------------------------------------------------------------------------

QueuePage::QueuePage(bool ranked, ServerClient* server, MatchController* controller, QWidget* parent)
    : Page(parent), ranked_(ranked), server_(server), controller_(controller) {
    // The page's controls are the ones it always had, and none of them is shown: the rows, pills and cards of the
    // new layout stand for them (Rows.h), so everything under this block is as it was.
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    views_ = new QStackedWidget;
    root->addWidget(views_);

    // --- what to search for: a panel of rows, the player's record beside it
    auto* setup = new QWidget;
    auto* sv = new QVBoxLayout(setup);
    sv->setContentsMargins(40, 0, 40, 0);
    sv->addStretch(1);
    auto* sh = new QHBoxLayout;
    sh->setSpacing(24);
    sh->addStretch(1);
    rows_ = new RowPanel(nullptr, 1040);
    sh->addWidget(rows_, 0, Qt::AlignTop);
    auto* card = new InfoCard(nullptr, 430);
    sh->addWidget(card, 0, Qt::AlignTop);
    sh->addStretch(1);
    sv->addLayout(sh);
    sv->addStretch(1);
    views_->addWidget(setup);

    mode_ = new QComboBox;
    modeInfo_ = ui::label(QString());
    modeInfo_->setParent(rows_->attic());
    rows_->choice(tr("Mode"), mode_)->liveHelp = [this] { return modeInfo_->text(); };
    pickInGame_ = new QCheckBox(tr("Pick my fighter on the game's own select screen"));
    pickInGame_->setChecked(cfg::pickInGame());
    rows_->toggle(pickInGame_, tr("Pick my fighter in the game"),
                  tr("On: you pick on the game's own select screen when the match starts, with your own controller; "
                     "your opponent picks on theirs. Off: you pick your fighter here."));
    picker_ = new CharacterPicker;
    rows_->choice(tr("Fighter"), picker_, tr("Left and right change your fighter; A shows the whole roster."));
    inGamePick_ = ui::label(QString());
    rows_->note(inGamePick_);

    mmCard_ = new QWidget(rows_->attic());      // the matchmaking rows, and in their place while a series runs
    seriesCard_ = new QWidget(rows_->attic());  // the series: the status panel shows it (updateView)
    seriesTitle_ = ui::label(QString());
    seriesScore_ = ui::label(QString());
    seriesInfo_ = ui::label(QString());
    for (QLabel* l : {seriesTitle_, seriesScore_, seriesInfo_}) l->setParent(rows_->attic());
    rematch_ = new QPushButton(tr("REMATCH"), rows_->attic());
    rematch_->setVisible(!ranked);
    rematch_->setToolTip(tr("Fight again: you both go back to character select and pick (when you both choose it)"));
    leave_ = new QPushButton(ranked ? tr("LEAVE SET") : tr("LEAVE"), rows_->attic());
    seriesCard_->setVisible(false);
    // who there is to meet: the game's players right now, as the server counts them (pushed as they change)
    playersNow_ = ui::label(QString());
    playersInfo_ = ui::label(QString());
    searchers_ = ui::label(QString());
    searchers_->setTextFormat(Qt::PlainText);  // players' names, never markup
    region_ = new QComboBox;
    ui::fillRegions(region_, cfg::region());
    maxPing_ = new QComboBox;
    ui::fillMaxPing(maxPing_, cfg::maxPing());
    rows_->choice(tr("Region"), region_, tr("Where you play from: a search meets players of your region first."));
    rows_->choice(tr("Max ping"), maxPing_, tr("The highest ping a match may have. A long search raises it by itself."));
    strict_ = new QCheckBox(tr("Strict: only opponents within 600 Elo of mine"));
    strict_->setChecked(cfg::strict());
    strict_->setVisible(ranked);
    rows_->toggle(strict_, tr("Strict ranked queue"), tr("On: only opponents at most 600 Elo above or below yours."));
    practice_ = new QCheckBox(tr("Practice while you wait"));
    practice_->setChecked(cfg::practiceWhileWaiting());
    practice_->setToolTip(tr("While the search runs, the game opens its practice: pick your fighter and the dummy "
                             "(every fighter is unlocked there) and train. A match found comes up over it; accept it "
                             "and practice closes while the match's game opens."));
    rows_->toggle(practice_);
    searchAgain_ = new QCheckBox(tr("Search again when a set or series ends"));
    searchAgain_->setChecked(cfg::searchAgain());
    searchAgain_->setToolTip(tr("Once a Ranked set or a Kasual series is over, the same search starts again by "
                                "itself (not when you left it yourself)."));
    rows_->toggle(searchAgain_);
    // ranked: never (the server holds to it too)
    deathTraps_ = new QCheckBox(ranked ? tr("Death traps: always off in Ranked") : tr("Death traps"));
    deathTraps_->setChecked(!ranked && cfg::deathTraps());
    deathTraps_->setEnabled(!ranked);
    deathTraps_->setToolTip(ranked ? tr("Ranked matches never have the arenas' death traps.")
                                   : tr("Arenas whose death traps kill on the spot (the Dead Pool's acid, the Lower "
                                        "Mines' spikes...). Your match has them only when both of you turned them on; "
                                        "either way you meet everyone searching."));
    rows_->toggle(deathTraps_);
    find_ = new QPushButton(tr("FIND MATCH"));
    findRow_ = rows_->button(find_);
    findRow_->primary = true;
    status_ = ui::label(tr("Not searching."));
    rows_->note(status_);
    delayInfo_ = ui::label(QString());
    rows_->note(delayInfo_);
    timer_ = ui::label(QString());
    timer_->setParent(rows_->attic());
    log_ = new LogView(rows_->attic());
    rows_->setHelp(ranked ? tr("Sets against one opponent: the first to win 3 matches takes it, and Elo changes once a "
                               "set. Your opponent is revealed once both have accepted.")
                          : tr("Quick matches against the first player who fits, with a rematch whenever you both "
                               "want one. Wins and losses are recorded; Elo is not touched."));

    // the record: the rank's badge, the figures, and who is there to meet
    recordTitle_ = ui::label(QString());
    card->text(InfoCard::Over, recordTitle_);
    bigBadge_ = ranked ? new QLabel : nullptr;
    rankBadge_ = ranked ? new QLabel : nullptr;
    rank_ = ranked ? ui::label(QString()) : nullptr;
    elo_ = ranked ? ui::label(QStringLiteral("-")) : nullptr;
    wins_ = ui::label(QStringLiteral("-"));
    losses_ = ui::label(QStringLiteral("-"));
    if (ranked) {
        bigBadge_->hide();
        card->picture(bigBadge_);
        card->picture(rankBadge_);
        card->text(InfoCard::Gold, rank_);
        card->figures({{tr("Elo"), elo_}, {tr("Wins"), wins_}, {tr("Losses"), losses_}});
    } else {
        card->figures({{tr("Wins"), wins_}, {tr("Losses"), losses_}});
    }
    card->text(InfoCard::Text, playersNow_);
    card->text(InfoCard::Dim, playersInfo_);
    card->text(InfoCard::Dim, searchers_);

    // --- the search and the series: what is going on in big letters, and the pills that answer it
    auto* during = new QWidget;
    auto* dv = new QVBoxLayout(during);
    dv->setContentsMargins(40, 0, 40, 0);
    dv->addStretch(1);
    auto* dh = new QHBoxLayout;
    dh->addStretch(1);
    panel_ = new StatusPanel;
    dh->addWidget(panel_);
    dh->addStretch(1);
    dv->addLayout(dh);
    dv->addStretch(1);
    views_->addWidget(during);
    using P = MatchController::Phase;
    panel_->over = [this] {
        if (!series_.isEmpty()) return seriesTitle_->text();
        return QStringLiteral("%1  ·  %2").arg(ranked_ ? tr("RANKED") : tr("KASUAL"), mode_->currentText().toUpper());
    };
    panel_->headline = [this] {
        const P p = controller_->phase();
        if (controller_->lastRequest().ranked == ranked_) switch (p) {
                case P::Searching: return tr("SEARCHING");
                case P::Found: return tr("MATCH FOUND");
                case P::Connecting:
                case P::Starting: return tr("CONNECTING");
                case P::Playing: return tr("IN MATCH");
                case P::Reporting:
                case P::Finishing: return tr("MATCH OVER");
                default: break;
            }
        return series_.isEmpty() ? tr("READY") : seriesScore_->text();
    };
    panel_->line = [this] {
        const P p = controller_->phase();
        const bool mine = controller_->lastRequest().ranked == ranked_;
        if (mine && p == P::Searching) {
            const QString who = playersInfo_->isHidden() ? QString() : playersInfo_->text().section(QLatin1Char('\n'), 0, 0);
            return who.isEmpty() ? timer_->text() : timer_->text() + QStringLiteral("   ·   ") + who.toUpper();
        }
        if (!series_.isEmpty()) return mine && p != P::Idle && p != P::Solo ? seriesScore_->text() : QString();
        return status_->text();
    };
    panel_->sub = [this] {
        const P p = controller_->phase();
        if (!series_.isEmpty()) return seriesInfo_->text();
        if (controller_->lastRequest().ranked == ranked_ && p == P::Searching) {
            const QString s = status_->text().section(QLatin1Char('\n'), 1);
            return s.isEmpty() ? (ranked_ ? tr("You meet players near your Elo first, then anyone.") : QString()) : s;
        }
        return log_->lastLine();
    };
    panel_->pulse = [this] {
        const P p = controller_->phase();
        return controller_->lastRequest().ranked == ranked_ && (p == P::Searching || p == P::Connecting || p == P::Starting);
    };
    panel_->add(new Pill(rematch_));
    panel_->add(new Pill(leave_));
    panel_->add(new Pill(find_));
    setupPill_ = panel_->add(new Pill(tr("BACK TO SET-UP")));
    connect(setupPill_, &QAbstractButton::clicked, this, [this] { back(); });

    connect(mode_, &QComboBox::currentIndexChanged, this, [this] {
        cfg::set(key(QStringLiteral("mode")), mode_->currentData());
        refreshRoster();
        updateStats();
        updatePlayers();
    });
    connect(picker_, &CharacterPicker::picked, this, [this](const QString& id) {
        cfg::set(QStringLiteral("ui/%1/%2/character").arg(gameId_, mode_->currentData().toString()), id);
    });
    connect(region_, &QComboBox::currentIndexChanged, this, [this] { cfg::set(QStringLiteral("online/region"), region_->currentData()); });
    connect(maxPing_, &QComboBox::currentIndexChanged, this, [this] { cfg::set(QStringLiteral("online/max_ping"), maxPing_->currentData()); });
    connect(strict_, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("online/strict"), on); });
    connect(practice_, &QCheckBox::toggled, this,
            [](bool on) { cfg::set(QStringLiteral("online/practice_while_waiting"), on); });
    connect(searchAgain_, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("online/search_again"), on); });
    connect(deathTraps_, &QCheckBox::toggled, this, [this](bool on) {
        if (!ranked_) cfg::set(QStringLiteral("online/death_traps"), on);
        updatePlayers();
    });
    connect(pickInGame_, &QCheckBox::toggled, this, [this](bool on) {
        cfg::set(QStringLiteral("online/pick_in_game"), on);
        refreshRoster();
    });
    connect(find_, &QPushButton::clicked, this, [this] {
        const auto p = controller_->phase();
        if (p == MatchController::Phase::Idle) {
            if (leavingLosesSet()) startSearch();  // a new search leaves the series (and a ranked set with it)
        } else if (controller_->lastRequest().ranked == ranked_) {
            controller_->cancelSearch();
        }
    });
    connect(rematch_, &QPushButton::clicked, this, [this] { choose(QStringLiteral("rematch")); });
    connect(leave_, &QPushButton::clicked, this, &QueuePage::leaveSeries);
    connect(controller_, &MatchController::seriesChanged, this, &QueuePage::onSeries);
    seriesClock_.setInterval(1000);
    connect(&seriesClock_, &QTimer::timeout, this, &QueuePage::updateSeries);
    connect(controller_, &MatchController::phaseChanged, this, &QueuePage::onPhase);
    connect(controller_, &MatchController::logLine, this, [this](const QString& t) {
        if (controller_->lastRequest().ranked == ranked_ && controller_->phase() != MatchController::Phase::Solo &&
            controller_->phase() != MatchController::Phase::LocalTest)
            log_->line(t);
    });
    connect(controller_, &MatchController::matchFinished, this, [this](const QJsonObject& r) {
        if (r.value(QStringLiteral("ranked")).toBool() != ranked_) return;
        QString status = r.value(QStringLiteral("status")).toString();
        const QString opp = r.value(QStringLiteral("opponent")).toString();
        QString text;
        if (status == QLatin1String("agreed") && r.contains(QStringLiteral("you_won")))
            text = r.value(QStringLiteral("you_won")).toBool()
                       ? tr("You beat %1 %2 (confirmed by both players)").arg(opp, r.value(QStringLiteral("score")).toString())
                       : tr("You lost to %1 %2 (confirmed by both players)").arg(opp, r.value(QStringLiteral("score")).toString());
        else if (status == QLatin1String("draw"))  // its deciding round drawn: nobody won (PROTOCOL.md 1.9)
            text = tr("Draw with %1 %2: nobody won the match").arg(opp, r.value(QStringLiteral("score")).toString());
        else if (status == QLatin1String("disputed"))
            text = tr("The two reports differ; the match does not count.");
        else if (status == QLatin1String("abandoned") && ranked_)
            text = r.value(QStringLiteral("left_side")).toInt() == r.value(QStringLiteral("side")).toInt()
                       ? tr("You left the match against %1: your game closed during it.").arg(opp)
                       : tr("%1 left the match: their game closed or dropped out.").arg(opp);
        else if (status == QLatin1String("abandoned"))  // Kasual: the rematch is offered again
            text = r.value(QStringLiteral("left_side")).toInt() == r.value(QStringLiteral("side")).toInt()
                       ? tr("Your game closed during the match against %1: it does not count.").arg(opp)
                       : tr("%1's game closed during the match: it does not count.").arg(opp);
        else
            text = tr("Match against %1 ended: %2 (does not count)").arg(opp, status.replace(QLatin1Char('_'), QLatin1Char(' ')));
        const QJsonObject eloObj = r.value(QStringLiteral("elo")).toObject().value(server_->accountName()).toObject();
        if (!eloObj.isEmpty())
            text += tr(", Elo %1 -> %2 (%3%4)").arg(eloObj.value(QStringLiteral("before")).toInt())
                        .arg(eloObj.value(QStringLiteral("after")).toInt())
                        .arg(eloObj.value(QStringLiteral("delta")).toInt() >= 0 ? QStringLiteral("+") : QString())
                        .arg(eloObj.value(QStringLiteral("delta")).toInt());
        log_->line(text);
        server_->send({{QStringLiteral("type"), QStringLiteral("profile")}});
    });
    connect(server_, &ServerClient::loggedIn, this, [this](const QJsonObject& acc) {
        stats_ = acc.value(QStringLiteral("profile")).toObject().value(QStringLiteral("stats")).toObject();
        updateStats();
        updateButton();
    });
    connect(server_, &ServerClient::stateChanged, this, [this] {
        updateButton();
        updatePlayers();
    });
    connect(server_, &ServerClient::message, this, [this](const QJsonObject& m) {
        if (m.value(QStringLiteral("type")).toString() == QLatin1String("online") &&
            m.contains(QStringLiteral("games"))) {
            online_ = m;
            updatePlayers();
        }
        if (m.value(QStringLiteral("type")).toString() == QLatin1String("profile") &&
            m.value(QStringLiteral("name")).toString() == server_->accountName()) {
            stats_ = m.value(QStringLiteral("stats")).toObject();
            updateStats();
        }
    });
    connect(controller_, &MatchController::phaseChanged, this, [this] { updateView(); });
    clock_.setInterval(500);
    connect(&clock_, &QTimer::timeout, this, [this] {
        const int s = controller_->searchSeconds();
        timer_->setText(QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0')));
        // the server raises a long search's max ping by itself: say so beside the phase
        if (controller_->phase() == MatchController::Phase::Searching && controller_->lastRequest().ranked == ranked_) {
            const int raised = controller_->raisedMaxPing();
            status_->setText(raised ? tr("%1\nMax ping raised to %2 ms to find you a match")
                                          .arg(controller_->phaseText()).arg(raised)
                                    : controller_->phaseText());
        }
    });
    updateButton();
    updateView();
}

// Which of the page's two screens shows: the set-up, or what is going on (this queue's search, match or series). Once
// a search has run, that screen stays (READY, with FIND MATCH to search again) until B or BACK TO SET-UP.
void QueuePage::updateView() {
    using P = MatchController::Phase;
    const P p = controller_->phase();
    const bool mine = controller_->lastRequest().ranked == ranked_;
    const bool busy = mine && p != P::Idle && p != P::Solo && p != P::LocalTest && p != P::Watching;
    const bool series = !series_.isEmpty();
    if (rematch_->isHidden() == (series && !ranked_)) rematch_->setVisible(series && !ranked_);
    if (leave_->isHidden() == series) leave_->setVisible(series);
    if (busy || series) stay_ = true;
    setupPill_->setEnabled(!busy && !series);
    const int want = busy || series || stay_ ? 1 : 0;
    if (views_->currentIndex() == want) return;
    QWidget* f = window() ? window()->focusWidget() : nullptr;
    const bool inside = f && isAncestorOf(f);
    views_->setCurrentIndex(want);
    if (inside || isVisible()) QTimer::singleShot(0, this, [this] {
            if (isVisible()) focusFirst();
        });
    emit screenChanged();
}

bool QueuePage::back() {
    using P = MatchController::Phase;
    const P p = controller_->phase();
    const bool busy = controller_->lastRequest().ranked == ranked_ && p != P::Idle && p != P::Solo && p != P::LocalTest &&
                      p != P::Watching;
    if (views_->currentIndex() != 1 || busy || !series_.isEmpty()) return false;  // up a level: a search runs on
    stay_ = false;
    updateView();
    return true;
}

void QueuePage::focusFirst() {
    if (views_->currentIndex() == 1) {
        panel_->focusFirst();
        return;
    }
    rows_->sync();
    if (findRow_->isEnabled() && !findRow_->isHidden()) findRow_->setFocus(Qt::OtherFocusReason);
    else rows_->focusFirst();
}

QString QueuePage::key(const QString& what) const {
    return QStringLiteral("ui/%1/%2/%3").arg(ranked_ ? QStringLiteral("ranked") : QStringLiteral("casual"), gameId_, what);
}

void QueuePage::pressFind() {
    if (!find_->isHidden() && find_->isEnabled()) find_->click();
}

void QueuePage::showEvent(QShowEvent* event) {
    const QSignalBlocker block(practice_), blockAgain(searchAgain_), blockTraps(deathTraps_);
    practice_->setChecked(cfg::practiceWhileWaiting());  // the other queue page may have changed it
    searchAgain_->setChecked(cfg::searchAgain());
    if (!ranked_) deathTraps_->setChecked(cfg::deathTraps());
    // opened afresh with nothing going on: the set-up
    if (controller_->phase() == MatchController::Phase::Idle && series_.isEmpty()) stay_ = false;
    updateView();
    Page::showEvent(event);
}

void QueuePage::setGame(const QString& gameId) {
    Page::setGame(gameId);
    refreshModes();
}

void QueuePage::refreshModes() {
    const Game* g = gameOf(gameId_);
    if (!g) return;
    const QSignalBlocker block(mode_);
    mode_->clear();
    for (const auto& m : g->onlineModes())
        if (!m.lobbyOnly && (!ranked_ || m.ranked)) mode_->addItem(m.name, m.id);  // Online Practice: a lobby's
    const int i = mode_->findData(cfg::get(key(QStringLiteral("mode"))).toString());
    mode_->setCurrentIndex(i >= 0 ? i : 0);
    refreshRoster();
    updateStats();
    updatePlayers();
}

void QueuePage::refreshRoster() {
    const Game* g = gameOf(gameId_);
    if (!g) return;
    const QString modeId = mode_->currentData().toString();
    const GameMode* m = g->mode(modeId);
    modeInfo_->setText(m ? m->description : QString());
    {
        const QSignalBlocker block(pickInGame_);
        pickInGame_->setChecked(cfg::pickInGame());  // the other queue page may have changed it
    }
    // the mode's own: always on the game's select screen (Chess Kombat's teams, Puzzle Kombat's fighters)
    const bool always = m && m->picksInGame();
    const bool inGame = always || pickInGame_->isChecked();
    deathTraps_->setVisible(m && m->deathTraps);
    pickInGame_->setVisible(!always);
    picker_->setVisible(!inGame);
    inGamePick_->setVisible(inGame);
    inGamePick_->setText(always && m->inGameTeam ? tr("Teams are picked inside the game for this mode.")
                         : always ? tr("Fighters are picked inside the game for this mode: you pick yours on the "
                                       "game's select screen at every match, with your own controller.")
                                  : tr("You pick your fighter on the game's select screen when the match starts, with "
                                       "your own controller; your opponent picks on theirs."));
    picker_->setRoster(g->roster(modeId), cfg::get(QStringLiteral("ui/%1/%2/character").arg(gameId_, modeId)).toString());
    delayInfo_->setText((cfg::autoDelay() ? tr("Input delay %1 frame(s), more at a high ping; game UDP port %2 "
                                               "(change in Settings)")
                                          : tr("Input delay %1 frame(s), game UDP port %2 (change in Settings)"))
                            .arg(qMax(ranked_ ? 1 : 0, cfg::inputDelay())).arg(cfg::gamePort()));
}

void QueuePage::updateStats() {
    const Game* g = gameOf(gameId_);
    const QString modeId = mode_->currentData().toString();
    recordTitle_->setText(tr("YOUR RECORD  |  %1 %2").arg(g ? g->shortName.toUpper() : QString(), mode_->currentText().toUpper()));
    const QJsonObject entry = stats_.value(gameId_).toObject().value(modeId).toObject()
                                  .value(ranked_ ? QStringLiteral("ranked") : QStringLiteral("casual")).toObject();
    const bool online = server_->isLoggedIn();
    if (elo_) elo_->setText(online ? QString::number(entry.value(QStringLiteral("elo")).toInt(1500)) : QStringLiteral("-"));
    wins_->setText(online ? QString::number(entry.value(QStringLiteral("wins")).toInt()) : QStringLiteral("-"));
    losses_->setText(online ? QString::number(entry.value(QStringLiteral("losses")).toInt()) : QStringLiteral("-"));
    if (rank_) {
        // a mode never played has no entry: the title of the Elo everyone starts with, from the ladder
        const QJsonArray ranks = gameLadder(server_->welcome(), gameId_);
        const int elo = entry.value(QStringLiteral("elo")).toInt(1500);
        const QString title = entry.contains(QStringLiteral("title")) ? entry.value(QStringLiteral("title")).toString()
                                                                      : rankTitle(ranks, elo);
        // the server's next title up (by wins, then by Elo); an older server's record has none: the ladder's
        const QString next = entry.contains(QStringLiteral("next")) ? nextRank(entry.value(QStringLiteral("next")))
                                                                    : nextRank(ranks, elo);
        rank_->setText(!online || title.isEmpty() ? QString()
                       : next.isEmpty()           ? tr("RANK: %1").arg(title.toUpper())
                                                  : tr("RANK: %1\nnext: %2").arg(title.toUpper(), next));
        rank_->setToolTip(rankTip(server_->welcome(), gameId_));
        const qreal scale = style::rankScale(title, gameId_);
        const QPixmap badge = online ? style::rankBadge(title, qRound(kRankBadge * scale), scale > 1, style::rankLonger(title, gameId_)) : QPixmap();
        QLabel* shown = scale > 1 ? bigBadge_ : rankBadge_;  // a larger one beside the figures, as wide as it shows
        QLabel* other = shown == bigBadge_ ? rankBadge_ : bigBadge_;
        shown->setPixmap(scale > 1 ? style::trimmed(badge) : badge);
        shown->setVisible(!badge.isNull());
        shown->setToolTip(rank_->toolTip());
        other->clear();
        other->hide();
    }
}

bool QueuePage::startSearch(const QString& mode, const QString& character) {
    if (!mode.isEmpty()) {
        const int i = mode_->findData(mode);
        if (i >= 0) mode_->setCurrentIndex(i);
    }
    if (!character.isEmpty()) picker_->selectId(character);
    const Game* g = gameOf(gameId_);
    const GameMode* m = g ? g->mode(mode_->currentData().toString()) : nullptr;
    if (!g || !m) return false;
    QueueRequest req;
    req.game = gameId_;
    req.mode = m->id;
    req.ranked = ranked_;
    req.region = region_->currentData().toString();
    req.maxPing = maxPing_->currentData().toInt();
    req.strict = ranked_ && strict_->isChecked();
    req.character = m->picksInGame() || cfg::pickInGame() ? QString() : picker_->currentId();
    req.delay = qMax(ranked_ ? 1 : 0, cfg::inputDelay());
    req.deathTraps = !ranked_ && (!m->deathTraps || deathTraps_->isChecked());
    QString error;
    if (!controller_->findMatch(req, &error)) {
        log_->line(error);
        QMessageBox::warning(this, tr("Cannot search"), error);
        return false;
    }
    log_->line(tr("Searching: %1 %2 as %3 in %4, max ping %5").arg(g->shortName, m->name,
               m->picksInGame() && m->inGameTeam ? tr("in-game team")
               : req.character.isEmpty()         ? tr("a fighter picked in the game")
                                                 : picker_->currentName(),
               GameData::regionName(req.region), maxPing_->currentText()));
    return true;
}

void QueuePage::onPhase(MatchController::Phase, const QString& text) {
    if (controller_->lastRequest().ranked == ranked_) status_->setText(text);
    updateButton();
    updateSeries();
    updatePlayers();  // this player's own search is in the counts while it runs
}

// How many play this game right now (the server's online counts, docs/PROTOCOL.md 1.6): any of searching, in a match
// or a series, in a lobby; and how many of those searching wait in this page's queue (the mode, Kasual or Ranked; the
// death traps keep no one apart, so both choices' searches), the ones a search here can meet, this player's own search
// left out.
void QueuePage::updatePlayers() {
    const Game* g = gameOf(gameId_);
    const QJsonObject game = online_.value(QStringLiteral("games")).toObject().value(gameId_).toObject();
    const bool show = g && server_->isOnline() && !game.isEmpty();
    playersNow_->setVisible(show);
    playersInfo_->setVisible(show);
    searchers_->setVisible(false);
    if (!show) return;
    const QString modeId = mode_->currentData().toString();
    const auto queueName = [](const QString& game, const QString& mode, bool ranked) {
        return QStringLiteral("%1/%2/%3").arg(game, mode, ranked ? QStringLiteral("ranked") : QStringLiteral("casual"));
    };
    const QString queue = queueName(gameId_, modeId, ranked_);
    const QueueRequest r = controller_->lastRequest();
    const bool mine = controller_->phase() == MatchController::Phase::Searching &&
                      queueName(r.game, r.mode, r.ranked) == queue;
    int searching = game.value(QStringLiteral("searching")).toInt();
    const QJsonObject queues = online_.value(QStringLiteral("queues")).toObject();
    int here = queues.value(queue).toInt() + (ranked_ ? 0 : queues.value(queue + QStringLiteral("/no-traps")).toInt());
    if (mine) {
        searching = qMax(0, searching - 1);
        here = qMax(0, here - 1);
    }
    const QString queueText = QStringLiteral("%1 %2").arg(ranked_ ? tr("Ranked") : tr("Kasual"), mode_->currentText());
    QString search;
    if (searching == 0) search = mine ? tr("only you searching") : tr("nobody searching");
    else if (here == searching) search = (mine ? tr("you and %1 more searching for %2") : tr("%1 searching for %2")).arg(searching).arg(queueText);
    else if (here == 0) search = (mine ? tr("you and %1 more searching, none for %2") : tr("%1 searching, none for %2")).arg(searching).arg(queueText);
    else search = (mine ? tr("you and %1 more searching, %2 of them for %3") : tr("%1 searching, %2 of them for %3"))
                      .arg(searching).arg(here).arg(queueText);
    playersNow_->setText(tr("%1 playing %2 right now").arg(game.value(QStringLiteral("playing")).toInt()).arg(g->shortName));
    playersInfo_->setText(tr("%1\n%2 in matches  ·  %3 in lobbies")
                              .arg(search)
                              .arg(game.value(QStringLiteral("matches")).toInt())
                              .arg(game.value(QStringLiteral("lobbies")).toInt()));
    // who searches, game by game (this page's first, each game's longest waiting first), this player left out; what each
    // one searches for (Kasual or Ranked, the mode) in the tooltip
    constexpr int kNamesPerGame = 5;
    QHash<QString, QStringList> names;  // game id -> who searches it
    QStringList games, details;
    for (const auto& v : online_.value(QStringLiteral("searchers")).toArray()) {
        const QJsonObject s = v.toObject();
        const QString name = s.value(QStringLiteral("name")).toString();
        const QString id = s.value(QStringLiteral("game")).toString();
        if (name.isEmpty() || name == server_->accountName()) continue;
        if (!games.contains(id)) games << id;
        names[id] << name;
        // its queue: <game>/<mode>/<casual|ranked>[/no-traps]
        const QStringList q = s.value(QStringLiteral("queue")).toString().split(QLatin1Char('/'));
        const Game* sg = gameOf(id);
        const GameMode* sm = sg ? sg->mode(q.value(1)) : nullptr;
        details << tr("%1: %2, %3 %4%5")
                       .arg(name, sg ? sg->shortName : id,
                            q.value(2) == QLatin1String("ranked") ? tr("Ranked") : tr("Kasual"),
                            sm ? sm->name : q.value(1),
                            q.value(3) == QLatin1String("no-traps") ? tr(", no death traps") : QString());
    }
    if (games.removeOne(gameId_)) games.prepend(gameId_);
    QStringList parts;
    for (const QString& id : std::as_const(games)) {
        const QStringList& who = names[id];
        const Game* sg = gameOf(id);
        QString list = who.mid(0, kNamesPerGame).join(QStringLiteral(", "));
        if (who.size() > kNamesPerGame) list += tr(" and %1 more").arg(who.size() - kNamesPerGame);
        parts << QStringLiteral("%1: %2").arg(sg ? sg->shortName : id, list);
    }
    searchers_->setVisible(!parts.isEmpty());
    searchers_->setText(tr("Searching now: %1").arg(parts.join(QStringLiteral("  ·  "))));
    searchers_->setToolTip(details.join(QLatin1Char('\n')));
}

void QueuePage::onSeries(const QJsonObject& s) {
    if (s.value(QStringLiteral("ranked")).toBool() != ranked_) return;  // the other queue's
    if (!s.value(QStringLiteral("lobby")).toString().isEmpty()) return;  // a private match's: its room has it (LobbyPage)
    if (s.value(QStringLiteral("state")).toString() == QLatin1String("over")) {
        log_->line(seriesOverText(s));
        series_ = {};
        chosen_.clear();
        seriesClock_.stop();
        seriesCard_->setVisible(false);
        mmCard_->setVisible(true);
        server_->send({{QStringLiteral("type"), QStringLiteral("profile")}});  // the record, a set's Elo
        emit seriesCard({}, {}, {}, {}, false);
        updateView();
        return;
    }
    if (s.value(QStringLiteral("state")).toString() != QLatin1String("between") ||
        s.value(QStringLiteral("series")) != series_.value(QStringLiteral("series")))
        chosen_.clear();
    series_ = s;
    seriesSince_.start();
    mmCard_->setVisible(false);
    seriesCard_->setVisible(true);
    seriesClock_.start();
    updateSeries();
    updateView();
}

void QueuePage::choose(const QString& choice) {
    if (series_.isEmpty() || !chosen_.isEmpty()) return;
    chosen_ = choice;
    controller_->seriesReady(true, choice);
    updateSeries();
}

void QueuePage::leaveSeries() {
    if (leavingLosesSet()) controller_->seriesReady(false);
}

void QueuePage::updateSeries() {
    if (series_.isEmpty()) return;
    const QString opp = series_.value(QStringLiteral("opponent")).toString();
    const bool between = series_.value(QStringLiteral("state")).toString() == QLatin1String("between");
    const bool youReady = series_.value(QStringLiteral("you_ready")).toBool() || !chosen_.isEmpty();
    const bool themReady = series_.value(QStringLiteral("them_ready")).toBool();
    // a kombat series' next match, ranked too, is picked again on the game's select screen (the server's
    // SELECT_SCREEN_MODES)
    const bool select = series_.value(QStringLiteral("mode")).toString() == QLatin1String("kombat");
    const int left = qMax(0, series_.value(QStringLiteral("seconds_left")).toInt() -
                                 static_cast<int>(seriesSince_.elapsed() / 1000));
    seriesTitle_->setText(ranked_ ? tr("SET  |  FIRST TO %1  |  VS %2")
                                        .arg(series_.value(QStringLiteral("need")).toInt()).arg(opp.toUpper())
                                  : tr("KASUAL  |  VS %1").arg(opp.toUpper()));
    seriesScore_->setText(tr("YOU %1 - %2 %3").arg(series_.value(QStringLiteral("you")).toInt())
                              .arg(series_.value(QStringLiteral("them")).toInt()).arg(opp.toUpper()));
    // a ranked set's next match in kombat: the last match's winner keeps their fighter, the loser picks again
    const QString keeps = series_.value(QStringLiteral("keeps")).toString();
    const QString oppTitle = series_.value(QStringLiteral("opponent_title")).toString();
    const int number = series_.value(QStringLiteral("played")).toInt() + 1;
    QString info;
    if (!between)
        info = oppTitle.isEmpty() ? tr("Match %1 against %2 under way.").arg(number).arg(opp)
                                  : tr("Match %1 against %2 (%3) under way.").arg(number).arg(opp, oppTitle);
    else if (ranked_ && !keeps.isEmpty())
        info = (keeps == server_->accountName()
                    ? tr("You keep your fighter, %1 picks again: the next match starts as soon as both games are ready "
                         "(%2 s). Leaving the set now counts as losing it.").arg(opp)
                    : tr("%1 keeps their fighter, you pick yours again: the next match starts as soon as both games "
                         "are ready (%2 s). Leaving the set now counts as losing it.").arg(opp))
                   .arg(left);
    else if (ranked_)
        info = (select ? tr("The next match starts at character select as soon as both games are ready (%1 s). "
                            "Leaving the set now counts as losing it.")
                       : tr("The next match starts as soon as both games are ready (%1 s). Leaving the set now "
                            "counts as losing it."))
                   .arg(left);
    else if (youReady && themReady)
        info = select ? tr("Starting: character select...") : tr("Starting the rematch...");
    else if (youReady)  // one line at the smallest window (the buttons' tooltips say what each does)
        info = tr("Rematch chosen: waiting for %1 (%2 s).").arg(opp).arg(left);
    else if (themReady)
        info = tr("%1 wants a rematch! (%2 s)").arg(opp).arg(left);
    else if (select)
        info = tr("Rematch? Back to character select (%1 s)").arg(left);
    else
        info = tr("Rematch? (%1 s)").arg(left);
    seriesInfo_->setText(info);
    rematch_->setEnabled(between && !youReady);
    leave_->setEnabled(between);
    emit seriesCard(series_, seriesTitle_->text(), seriesScore_->text(), info, between && !youReady);
}

QString QueuePage::seriesOverText(const QJsonObject& s) const {
    const QString me = server_->accountName();
    const QString opp = s.value(QStringLiteral("opponent")).toString();
    const QString outcome = s.value(QStringLiteral("outcome")).toString();
    const QString score = QStringLiteral("%1-%2").arg(s.value(QStringLiteral("you")).toInt())
                              .arg(s.value(QStringLiteral("them")).toInt());
    const bool iLeft = s.value(QStringLiteral("left")).toString() == me;
    QString text;
    if (!ranked_) {
        if (outcome == QLatin1String("left"))
            text = iLeft ? tr("You left the series against %1 (%2).").arg(opp, score)
                         : tr("%1 left the series (%2).").arg(opp, score);
        else if (outcome == QLatin1String("disconnected"))
            text = tr("The connection to %1 was lost: the series is over (%2).").arg(opp, score);
        else
            text = tr("No rematch with %1 (%2).").arg(opp, score);
    } else if (outcome == QLatin1String("won")) {
        text = s.value(QStringLiteral("winner")).toString() == me ? tr("You won the set against %1, %2!").arg(opp, score)
                                                                   : tr("%1 won the set, %2.").arg(opp, score);
    } else if (outcome == QLatin1String("forfeit")) {
        text = iLeft ? tr("You left the set against %1 at %2: it counts as a loss.").arg(opp, score)
                     : tr("%1 left the set at %2: you win it.").arg(opp, score);
    } else {
        text = tr("The set against %1 ended without a result (%2): no Elo change.").arg(opp, score);
    }
    const QJsonObject e = s.value(QStringLiteral("elo")).toObject().value(me).toObject();
    if (!e.isEmpty()) {
        const int delta = e.value(QStringLiteral("delta")).toInt();
        text += tr(" Elo %1 -> %2 (%3%4).").arg(e.value(QStringLiteral("before")).toInt())
                    .arg(e.value(QStringLiteral("after")).toInt())
                    .arg(delta >= 0 ? QStringLiteral("+") : QString()).arg(delta);
        // the title the set left (by wins, then by Elo), and whether it is another one: up or down the ladder (a set
        // won can end below it, at the win that hands the title to the Elo); by the Elo's change for a title the
        // ladder does not list
        const QString was = e.value(QStringLiteral("title_before")).toString();
        const QString now = e.value(QStringLiteral("title_after")).toString();
        if (!now.isEmpty() && was != now) {
            const QJsonArray ranks = gameLadder(server_->welcome(), s.value(QStringLiteral("game")).toString(gameId_));
            const int from = rankPlace(ranks, was), to = rankPlace(ranks, now);
            const bool up = from >= 0 && to >= 0 ? to > from : delta > 0;
            text += (up ? tr(" Ranked up to %1!") : tr(" Ranked down to %1.")).arg(now);
        } else if (!now.isEmpty())
            text += tr(" Rank: %1.").arg(now);
    }
    return text;
}

bool QueuePage::leavingLosesSet() {
    const QJsonObject s = controller_->series();
    if (s.isEmpty() || !s.value(QStringLiteral("ranked")).toBool() ||
        s.value(QStringLiteral("you")).toInt() + s.value(QStringLiteral("them")).toInt() == 0)
        return true;
    return QMessageBox::question(this, tr("Leave the set?"),
                                 tr("You are in a ranked set against %1 (%2-%3, first to %4). Leaving it now counts "
                                    "as losing the set, with its Elo. Leave anyway?")
                                     .arg(s.value(QStringLiteral("opponent")).toString())
                                     .arg(s.value(QStringLiteral("you")).toInt())
                                     .arg(s.value(QStringLiteral("them")).toInt())
                                     .arg(s.value(QStringLiteral("need")).toInt())) == QMessageBox::Yes;
}

void QueuePage::updateButton() {
    using P = MatchController::Phase;
    const P p = controller_->phase();
    const bool mine = controller_->lastRequest().ranked == ranked_;
    const bool active = p == P::Searching || p == P::Found || p == P::Connecting;
    find_->setProperty("searching", active && mine);
    if (p == P::Idle || p == P::Solo) {  // single player keeps running while a search does (standby)
        find_->setText(tr("FIND MATCH"));
        find_->setEnabled(server_->isLoggedIn());
        const QString signIn = tr("Sign in to search for matches.");
        if (!server_->isLoggedIn()) status_->setText(signIn);
        else if (status_->text() == signIn) status_->clear();  // signed in since
        clock_.stop();
        timer_->clear();
    } else if (active && mine) {
        find_->setText(tr("CANCEL SEARCH"));
        find_->setEnabled(true);
        if (!clock_.isActive()) clock_.start();
    } else {
        find_->setText(p == P::Playing || p == P::Starting || p == P::Finishing ? tr("IN MATCH") : tr("BUSY"));
        find_->setEnabled(false);
        clock_.stop();
        timer_->clear();
    }
    find_->style()->unpolish(find_);
    find_->style()->polish(find_);
}

// --- SinglePlayerPage ------------------------------------------------------------------------------

SinglePlayerPage::SinglePlayerPage(MatchController* controller, QWidget* parent) : Page(parent), controller_(controller) {
    // the page's own controls, none of them shown: the rows stand for them (Rows.h)
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 0, 40, 0);
    root->addStretch(1);
    auto* across = new QHBoxLayout;
    across->addStretch(1);
    auto* rows = new RowPanel(nullptr, 1200);
    rows_ = rows;
    across->addWidget(rows);
    across->addStretch(1);
    root->addLayout(across);
    root->addStretch(1);
    title_ = ui::label(QString());
    title_->setParent(rows->attic());
    play_ = new QPushButton(tr("PLAY"));
    practice_ = new QPushButton(tr("PRACTICE"));
    versus_ = new QPushButton(tr("OFFLINE VERSUS"));
    close_ = new QPushButton(tr("Close the game"));
    const auto busyOr = [](QPushButton* b, const QString& help) {
        return [b, help] { return b->toolTip().isEmpty() ? help : b->toolTip(); };
    };
    rows->button(play_)->liveHelp = busyOr(play_, tr("The whole game on this PC with its own menus, as on the console: "
                                                     "arcade, practice, its other modes. What you unlock and set is "
                                                     "saved in the game's folder."));
    rows->button(practice_)->liveHelp = busyOr(practice_, tr("Straight to practice's select screen with every fighter "
                                                             "unlocked: pick yours, then the dummy, with one "
                                                             "controller."));
    rows->button(versus_)->liveHelp = busyOr(versus_, tr("Straight to the two-player select screen with every fighter, "
                                                         "costume and stage unlocked: player 1 on the first controller "
                                                         "(and the keyboard), player 2 on the controller chosen below."));
    player2_ = new QComboBox;
    player2_->setToolTip(tr("Which controller plays as player 2 in OFFLINE VERSUS (and on the second port anywhere). Saved in the "
                            "controls file; a running game follows it within a second."));
    rows->choice(tr("Player 2's controller"), player2_);
    auto* p2Refresh = new QPushButton(tr("Look for controllers again"));
    rows->button(p2Refresh, tr("A controller plugged in just now joins the list."));
    rows->button(close_, tr("Closes the single-player game the launcher started."));
    fillPlayer2();
    connect(p2Refresh, &QPushButton::clicked, this, &SinglePlayerPage::fillPlayer2);
    connect(player2_, &QComboBox::currentIndexChanged, this, [this] {
        if (player2_->signalsBlocked()) return;
        controls::Map m = controls::load();
        const QString name = player2_->currentData().toString();
        if (m.player2 == name) return;
        m.player2 = name;
        QString err;
        if (!controls::save(m, &err)) log_->line(err);
        else log_->line(name.isEmpty() ? tr("Player 2: the second controller plugged in") : tr("Player 2: %1").arg(name));
    });
    exeInfo_ = ui::label(QString());
    rows->note(exeInfo_);
    rows->note(tr("You can search for an online match while you play: when one is found, accept it over your game. "
                  "Single player waits frozen through the match and the rematches after it, then carries on where "
                  "you left it; practice closes."));

    testMode_ = new QComboBox;
    testP1_ = new QComboBox;
    testP2_ = new QComboBox;
    auto* test = new QPushButton(tr("Local test"));
    auto* testStop = new QPushButton(tr("Stop both"));
    if (paths::isPackage()) {  // a player package has no use for it
        for (QWidget* w : std::initializer_list<QWidget*>{testMode_, testP1_, testP2_, test, testStop}) w->setParent(rows->attic());
    } else {
        rows->header(tr("Local test (development)"));
        rows->choice(tr("Mode"), testMode_);
        rows->choice(tr("Player 1"), testP1_);
        rows->choice(tr("Player 2"), testP2_);
        rows->button(test, tr("Starts two game instances on this PC connected over loopback (UDP %1 and %2) with "
                              "matching start lines. No server involved.")
                               .arg(cfg::localTestPort(1)).arg(cfg::localTestPort(2)));
        rows->button(testStop);
    }
    status_ = ui::label(tr("Idle."));
    rows->note(status_);
    log_ = new LogView(rows->attic());
    auto* last = new Row(Row::Note);
    last->label = [this] { return log_->lastLine(); };
    rows->add(last);
    rows->setHelp(tr("The whole game on this PC, as on the console."));

    auto start = [this](bool practice, bool versus) {
        QString err;
        if (!controller_->startSolo(gameId_, &err, practice, versus)) {
            log_->line(err);
            QMessageBox::warning(this, practice ? tr("Practice") : versus ? tr("Versus") : tr("Single player"), err);
        }
    };
    connect(play_, &QPushButton::clicked, this, [start] { start(false, false); });
    connect(practice_, &QPushButton::clicked, this, [start] { start(true, false); });
    connect(versus_, &QPushButton::clicked, this, [start] { start(false, true); });
    connect(close_, &QPushButton::clicked, controller_, &MatchController::stopSolo);
    connect(test, &QPushButton::clicked, this, [this] {
        QString err;
        if (!controller_->startLocalTest(gameId_, testMode_->currentData().toString(), testP1_->currentData().toString(),
                                         testP2_->currentData().toString(), &err)) {
            log_->line(err);
            QMessageBox::warning(this, tr("Local test"), err);
        }
    });
    connect(testStop, &QPushButton::clicked, controller_, &MatchController::stopLocalTest);
    connect(testMode_, &QComboBox::currentIndexChanged, this, &SinglePlayerPage::refreshTestRoster);
    connect(controller_, &MatchController::logLine, this, [this](const QString& t) {
        const auto p = controller_->phase();
        if (p == MatchController::Phase::Solo || p == MatchController::Phase::LocalTest ||
            t.startsWith(QLatin1String("Local test")) || t.startsWith(QLatin1String("Single player")) ||
            t.startsWith(QLatin1String("Practice")) || t.startsWith(QLatin1String("Standby")))
            log_->line(t);
    });
    connect(controller_, &MatchController::gameStatusChanged, this, [this](const QString& s) {
        status_->setText(tr("Game: %1").arg(s));
        updateButtons();  // single player opened or closed while a search runs (standby: no phase change)
    });
    connect(controller_, &MatchController::phaseChanged, this, &SinglePlayerPage::updateButtons);
    updateButtons();
}

QString SinglePlayerPage::press(const QString& what) {
    QPushButton* b = what == QLatin1String("practice") ? practice_ : what == QLatin1String("versus") ? versus_ : play_;
    if (!b->isEnabled())
        return !b->toolTip().isEmpty() ? b->toolTip() : tr("A game is open already: close it first (SINGLE PLAYER, Close the game).");
    b->click();
    return {};
}

void SinglePlayerPage::updateButtons() {
    const bool open = controller_->soloRunning();
    const bool practicing = controller_->soloIsPractice();
    const auto p = controller_->phase();
    const bool idle = p == MatchController::Phase::Idle || p == MatchController::Phase::Searching;  // standby
    const QString busy = !open && !idle ? tr("Busy: %1").arg(controller_->phaseText()) : QString();
    const bool versus = controller_->soloIsVersus();
    play_->setText(open && !practicing && !versus ? tr("PLAYING") : tr("PLAY"));
    play_->setEnabled(!open && idle);
    play_->setToolTip(busy);
    practice_->setText(practicing ? tr("PRACTICING") : tr("PRACTICE"));
    practice_->setEnabled(!open && idle);
    practice_->setToolTip(busy);
    versus_->setText(versus ? tr("PLAYING OFFLINE VERSUS") : tr("OFFLINE VERSUS"));
    versus_->setEnabled(!open && idle);
    versus_->setToolTip(busy);
    close_->setEnabled(open);
}

void SinglePlayerPage::setGame(const QString& gameId) {
    Page::setGame(gameId);
    const Game* g = gameOf(gameId);
    if (!g) return;
    title_->setText(g->title);
    {
        const QSignalBlocker block(testMode_);
        testMode_->clear();
        for (const auto& m : g->onlineModes())
            if (!m.lobbyOnly) testMode_->addItem(m.name, m.id);
    }
    refreshTestRoster();
    const QString exe = cfg::gameExe(gameId);
    exeInfo_->setText(QFileInfo::exists(exe) ? tr("Game: %1").arg(QDir::toNativeSeparators(exe))
                                             : tr("Game not built yet: %1 (see Build game)").arg(QDir::toNativeSeparators(exe)));
}

// the controllers plugged in now, and the saved choice even when it is not (it takes its port when it is)
void SinglePlayerPage::fillPlayer2() {
    const QSignalBlocker block(player2_);
    const QString saved = controls::load().player2;
    player2_->clear();
    player2_->addItem(tr("The second controller plugged in"), QString());
    QStringList names = controls::connectedControllers();
    if (!saved.isEmpty() && !names.contains(saved)) player2_->addItem(tr("%1 (not plugged in)").arg(saved), saved);
    for (const QString& n : names) player2_->addItem(n, n);
    const int at = player2_->findData(saved);
    player2_->setCurrentIndex(at < 0 ? 0 : at);
}

void SinglePlayerPage::refreshTestRoster() {
    const Game* g = gameOf(gameId_);
    if (!g) return;
    const QList<Character> roster = g->roster(testMode_->currentData().toString());
    fillCharacters(testP1_, roster, QStringLiteral("Scorpion"));
    fillCharacters(testP2_, roster, QStringLiteral("SubZero"));
}

// --- LeaderboardPage -------------------------------------------------------------------------------

LeaderboardPage::LeaderboardPage(ServerClient* server, QWidget* parent) : Page(parent), server_(server) {
    // the page's own controls; the two rows stand for the boxes (Rows.h), the table is the table
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(70, 0, 70, 6);
    auto* frame = new PanelFrame;
    root->addWidget(frame, 1);
    auto* v = new QVBoxLayout(frame);
    v->setContentsMargins(18, 14, 18, 12);
    v->setSpacing(8);
    auto* rows = new RowPanel(nullptr, 4000);
    rows->setFramed(false);
    rows->setHelpShown(false);
    v->addWidget(rows);
    mode_ = new QComboBox;
    by_ = new QComboBox;
    by_->addItem(tr("By Elo"), QStringLiteral("elo"));
    by_->addItem(tr("By Respect Points"), QStringLiteral("respect"));
    by_->setToolTip(tr("Respect Points: after each King of the Hill match its spectators rate the winner from 1 to "
                       "10, and every rating adds to the winner's points in that game and mode."));
    auto* refreshBtn = new QPushButton(tr("Refresh"), rows->attic());
    rows->choice(tr("Mode"), mode_);
    rows->choice(tr("Order"), by_);
    me_ = ui::label(QString(), "Big");
    meBadge_ = new QLabel;
    meBadge_->hide();
    table_ = new QTableWidget(0, 8);
    table_->setHorizontalHeaderLabels({tr("#"), tr("Player"), tr("Rank"), tr("Elo"), tr("Wins"), tr("Losses"),
                                       tr("Win %"), tr("Respect")});
    table_->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);  // the badge and "Grandmaster"
    table_->verticalHeader()->setDefaultSectionSize(kBoardBadge + 10);  // room for the rank badges
    table_->verticalHeader()->hide();
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setShowGrid(false);
    v->addWidget(table_, 1);
    auto* foot = new QHBoxLayout;
    foot->addWidget(meBadge_);
    foot->addWidget(me_);
    foot->addStretch();
    info_ = ui::label(QString(), "Muted");
    foot->addWidget(info_);
    v->addLayout(foot);
    connect(refreshBtn, &QPushButton::clicked, this, &LeaderboardPage::refresh);
    connect(mode_, &QComboBox::currentIndexChanged, this, &LeaderboardPage::refresh);
    connect(by_, &QComboBox::currentIndexChanged, this, &LeaderboardPage::refresh);
    connect(server_, &ServerClient::message, this, &LeaderboardPage::onMessage);
    connect(server_, &ServerClient::stateChanged, this, [this](ServerClient::State s) {
        if (s == ServerClient::State::Online || s == ServerClient::State::LoggedIn) refresh();
    });
}

void LeaderboardPage::setGame(const QString& gameId) {
    Page::setGame(gameId);
    const Game* g = gameOf(gameId);
    if (!g) return;
    {
        const QSignalBlocker block(mode_);
        mode_->clear();
        for (const auto& m : g->onlineModes())
            if (m.ranked) mode_->addItem(m.name, m.id);
    }
    refresh();
}

void LeaderboardPage::setOrder(const QString& by) {
    const int at = by_->findData(by);
    if (at >= 0 && at != by_->currentIndex()) by_->setCurrentIndex(at);  // refreshes
}

void LeaderboardPage::refresh() {
    if (!server_->isOnline()) {
        info_->setText(tr("Offline."));
        return;
    }
    // Respect Points come with the server's King of the Hill lobbies
    const bool respect = server_->serverHas(QStringLiteral("koth"));
    by_->setVisible(respect);
    table_->setColumnHidden(7, !respect);
    if (!respect && by_->currentIndex() != 0) {
        const QSignalBlocker block(by_);
        by_->setCurrentIndex(0);
    }
    server_->send({{QStringLiteral("type"), QStringLiteral("leaderboard")}, {QStringLiteral("game"), gameId_},
                   {QStringLiteral("mode"), mode_->currentData().toString()}, {QStringLiteral("limit"), 100},
                   {QStringLiteral("by"), by_->currentData().toString()}});
}

void LeaderboardPage::onMessage(const QJsonObject& msg) {
    // a server from before King of the Hill sends no `by`: its board is by Elo
    const QString by = msg.value(QStringLiteral("by")).toString(QStringLiteral("elo"));
    if (msg.value(QStringLiteral("type")).toString() != QLatin1String("leaderboard") ||
        msg.value(QStringLiteral("game")).toString() != gameId_ ||
        msg.value(QStringLiteral("mode")).toString() != mode_->currentData().toString() ||
        by != by_->currentData().toString())
        return;
    const bool byRespect = by == QLatin1String("respect");
    const QJsonArray rows = msg.value(QStringLiteral("rows")).toArray();
    table_->setRowCount(static_cast<int>(rows.size()));
    for (int i = 0; i < rows.size(); ++i) {
        const QJsonObject r = rows.at(i).toObject();
        const int w = r.value(QStringLiteral("wins")).toInt(), l = r.value(QStringLiteral("losses")).toInt();
        const QStringList cells = {QString::number(r.value(QStringLiteral("rank")).toInt()),
                                   r.value(QStringLiteral("name")).toString(),
                                   r.value(QStringLiteral("title")).toString(),
                                   QString::number(r.value(QStringLiteral("elo")).toInt()),
                                   QString::number(w),
                                   QString::number(l),
                                   w + l ? QStringLiteral("%1%").arg(100 * w / (w + l)) : QStringLiteral("-"),
                                   QString::number(r.value(QStringLiteral("respect")).toInt())};
        for (int c = 0; c < cells.size(); ++c) {
            auto* item = new QTableWidgetItem(cells[c]);
            item->setTextAlignment(c == 1 || c == 2 ? (Qt::AlignLeft | Qt::AlignVCenter) : Qt::AlignCenter);
            if (r.value(QStringLiteral("name")).toString() == server_->accountName()) item->setForeground(QColor(0xff, 0x5a, 0x66));
            // the rank: its badge, then its name
            if (c == 2) {
                const qreal scale = style::rankScale(cells[c], gameId_);
                if (const QPixmap badge = style::rankBadge(cells[c], qRound(kBoardBadge * scale), scale > 1,
                                                                    style::rankLonger(cells[c], gameId_));
                    !badge.isNull())
                    item->setData(Qt::DecorationRole, badge);
            }
            if (c == 7 && r.contains(QStringLiteral("ratings")))
                item->setToolTip(r.value(QStringLiteral("ratings")).toInt() == 1
                                     ? tr("From 1 rating")
                                     : tr("From %1 ratings").arg(r.value(QStringLiteral("ratings")).toInt()));
            table_->setItem(i, c, item);
        }
        // a larger badge (Eldest God's, the MK ranks') gets a row as tall as it needs; the rest keep the
        // table's own
        table_->setRowHeight(
            i, qRound(kBoardBadge * style::rankScale(r.value(QStringLiteral("title")).toString(), gameId_)) + 8);
    }
    // every rank's wins and Elo, from the server's ladder
    if (QTableWidgetItem* head = table_->horizontalHeaderItem(2))
        head->setToolTip(rankTip(server_->welcome(), gameId_));
    if (QTableWidgetItem* head = table_->horizontalHeaderItem(7))
        head->setToolTip(tr("Respect Points in this game and mode: what King of the Hill spectators gave each win, "
                            "0 to 10 each"));
    const QJsonObject me = msg.value(QStringLiteral("me")).toObject();
    me_->setText(me.isEmpty()  ? QString()
                 : byRespect ? tr("You: #%1  |  %2 Respect").arg(me.value(QStringLiteral("rank")).toInt())
                                   .arg(me.value(QStringLiteral("respect")).toInt())
                             : tr("You: #%1  |  %2  |  %3").arg(me.value(QStringLiteral("rank")).toInt())
                                   .arg(me.value(QStringLiteral("elo")).toInt())
                                   .arg(me.value(QStringLiteral("title")).toString()));
    const QString myTitle = me.value(QStringLiteral("title")).toString();
    const qreal myScale = style::rankScale(myTitle, gameId_);
    const QPixmap myBadge = me.isEmpty() ? QPixmap() : style::rankBadge(myTitle, qRound(36 * myScale), myScale > 1, style::rankLonger(myTitle, gameId_));
    meBadge_->setPixmap(myBadge);
    meBadge_->setVisible(!myBadge.isNull());
    const int total = msg.value(QStringLiteral("total")).toInt();
    info_->setText(!byRespect   ? tr("%1 ranked players").arg(total)
                   : total == 1 ? tr("1 player with Respect Points")
                                : tr("%1 players with Respect Points").arg(total));
}
