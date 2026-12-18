#include "MainWindow.h"

#include "Upnp.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QButtonGroup>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProcessEnvironment>
#include <QPushButton>
#include <QStackedWidget>
#include <QTextEdit>
#include <QTimer>
#include <QVBoxLayout>

#include "AppPaths.h"
#include "Controls.h"
#include "ControlsPage.h"
#ifdef MK3D_JUKEBOX
#include "JukeboxPage.h"
#endif
#include "Dialogs.h"
#include "GameData.h"
#include "GamepadNav.h"
#include "GameProcess.h"
#include "GameArt.h"
#include "HomeScreen.h"
#include "Jukebox.h"
#include "OnlinePage.h"
#include "Rows.h"
#include "Shell.h"
#include "Storm.h"
#include "Theme.h"
#include "LobbyPage.h"
#include "MatchController.h"
#include "MenuBridge.h"
#include "ReportSender.h"
#include "Scene.h"
#include "PlayPages.h"
#include "ServerClient.h"
#include "Style.h"
#include "TitleImage.h"
#include "PlayersPage.h"
#include "SupportPage.h"
#include "ToolPages.h"
#include "Updater.h"
#include "Widgets.h"
#include "WinUtil.h"

namespace {
#ifdef MK3D_JUKEBOX
enum PageIndex { kRanked, kCasual, kLobby, kSingle, kJukebox, kLeaderboard, kBuild, kControls, kSettings, kSupport, kHome, kOnline, kPlayers };
const char* kPageNames[] = {"ranked", "casual",   "lobby",    "single",   "jukebox",
                            "leaderboard", "build", "controls", "settings", "support", "home", "online", "players"};
#else
enum PageIndex { kRanked, kCasual, kLobby, kSingle, kLeaderboard, kBuild, kControls, kSettings, kSupport, kHome, kOnline, kPlayers };
const char* kPageNames[] = {"ranked", "casual", "lobby", "single", "leaderboard", "build", "controls", "settings", "support", "home", "online", "players"};
#endif

// the title a rating has on the server's ladder (welcome's ranks)
QString rankTitle(const QJsonArray& ranks, int elo) {
    QString title;
    for (const QJsonValue& v : ranks) {
        const QJsonValue from = v.toObject().value(QStringLiteral("from"));
        if (!from.isDouble() || from.toInt() <= elo) title = v.toObject().value(QStringLiteral("title")).toString();
    }
    return title;
}
}  // namespace

// A page that keeps its own layout (the Jukebox, the set-up screen) in the new layout: a panel around it, with room at
// its sides. In the classic launcher, just the page.
class PageHolder : public QWidget {
public:
    explicit PageHolder(QWidget* page) {
        auto* v = new QVBoxLayout(this);
        v->addWidget(page);
        setFramed(false);
    }
    void setFramed(bool on) {
        framed_ = on;
        const int side = on ? theme::px(70) : 0;
        layout()->setContentsMargins(side, 0, side, on ? theme::px(8) : 0);
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (!framed_) return;
        QPainter p(this);
        theme::panelFrame(p, layout()->contentsRect());
    }

private:
    bool framed_ = false;
};

namespace {
// the pages' names over them, in the order of PageIndex
QString pageTitle(int index) {
    static const char* names[] = {"RANKED", "KASUAL", "LOBBIES", "SINGLE PLAYER",
#ifdef MK3D_JUKEBOX
                                  "JUKEBOX",
#endif
                                  "LEADERBOARD", "SET UP GAMES", "CONTROLS", "OPTIONS", "SOCIALS", "HOME", "ONLINE",
                                  "PLAYERS ONLINE"};
    return index >= 0 && index < int(std::size(names)) ? QString::fromLatin1(names[index]) : QString();
}
}  // namespace

MainWindow::MainWindow(const LaunchOptions& opts, QWidget* parent)
    : QMainWindow(parent), opts_(opts), server_(new ServerClient(this)), controller_(new MatchController(server_, this)) {
    setWindowTitle(tr("Project 3DO"));
    setWindowIcon(style::appIcon());
    setMinimumSize(1120, 720);
    resize(1320, 820);
    theme::setScaleFor(1320, 820);  // before anything is laid out: every size follows it

    if (!opts_.server.isEmpty()) cfg::set(QStringLiteral("server/address"), opts_.server);
    if (!opts_.fingerprint.isEmpty())
        cfg::set(QStringLiteral("server/fingerprint"), ServerClient::normalizeFingerprint(opts_.fingerprint));
    if (!opts_.practice.isEmpty())
        cfg::set(QStringLiteral("online/practice_while_waiting"), opts_.practice != QLatin1String("off"));
    if (!opts_.searchAgain.isEmpty())
        cfg::set(QStringLiteral("online/search_again"), opts_.searchAgain != QLatin1String("off"));
    if (!opts_.deathTraps.isEmpty())
        cfg::set(QStringLiteral("online/death_traps"), opts_.deathTraps != QLatin1String("off"));

    auto* root = new QWidget;
    root->setObjectName(QStringLiteral("Root"));
    auto* v = new QVBoxLayout(root);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);
    backdrop_ = new Backdrop(root);
    scene::install(this);
    // the embers hold still while a game runs: its frames come first
    Backdrop::quiet = [this] {
        for (GameProcess* g : controller_->runningGames())
            if (g && g->isRunning()) return true;
        return false;
    };
    // Deception's menu storm behind every screen, its music, rain and thunder through all of them (Storm.h); not a
    // sound while any game is open or a song is previewed, nor in the classic launcher (nothing set up yet)
    storm::Storm::silent = [this] { return setupMode_ || GameProcess::anyOpen() || jukebox::Preview::anyPlaying(); };
    storm_ = new storm::Storm(this);
    backdrop_->setStorm(storm_);
    classicHeader_ = buildHeader();
    v->addWidget(classicHeader_);
    top_ = new TopBar;
    v->addWidget(top_);
    connect(top_, &TopBar::accountPressed, this, &MainWindow::onAccountButton);
    connect(top_, &TopBar::activityPressed, this, &MainWindow::openActivity);
    nav_ = buildNav();
    v->addWidget(nav_);
    notice_ = new QLabel;
    notice_->setWordWrap(true);
    notice_->hide();
    v->addWidget(notice_);
    // F3 in a game: what it drew goes to the server for the developers
    auto* reports = new ReportSender(server_, [this] { return controller_->runningGames(); }, this);
    connect(reports, &ReportSender::logLine, this, [this](const QString& text) {
        applog::write(QStringLiteral("report: ") + text);
        showNotice(text, false);
    });

    stack_ = new QStackedWidget;
    ranked_ = new QueuePage(true, server_, controller_);
    casual_ = new QueuePage(false, server_, controller_);
    settings_ = new SettingsPage(server_);
    build_ = new BuildPage;
    pages_ = {ranked_, casual_, new LobbyPage(server_, controller_), new SinglePlayerPage(controller_),
#ifdef MK3D_JUKEBOX
              new JukeboxPage,
#endif
              new LeaderboardPage(server_), build_, new ControlsPage, settings_, new SupportPage};
    home_ = new HomeScreen(server_, controller_);
    pages_ << home_;  // kHome, after the pages the classic launcher has
    onlinePage_ = new OnlinePage(server_);
    pages_ << onlinePage_;  // kOnline
    pages_ << new PlayersPage(server_);  // kPlayers
    connect(home_, &HomeScreen::gamePicked, this, &MainWindow::selectGame);
    connect(home_, &HomeScreen::open, this, &MainWindow::openFromHome);
    connect(home_, &HomeScreen::artChanged, this, [this] { backdrop_->setArt(home_->art()); });
    connect(onlinePage_, &OnlinePage::open, this, &MainWindow::openFromOnline);
    connect(settings_, &SettingsPage::open, this, &MainWindow::openFromSettings);
    for (int i = 0; i < pages_.size(); ++i) {
        Page* p = pages_[i];
        connect(p, &Page::screenChanged, this, &MainWindow::updateTitles);
        // the pages that keep their own layout stand in a panel
        bool own = i == kBuild;
#ifdef MK3D_JUKEBOX
        own = own || i == kJukebox;
#endif
        if (own) {
            auto* holder = new PageHolder(p);
            holders_ << holder;
            stack_->addWidget(holder);
        } else {
            stack_->addWidget(p);
        }
    }
    v->addWidget(stack_, 1);
    footer_ = buildFooter();
    v->addWidget(footer_);
    prompts_ = new PromptBar;
    v->addWidget(prompts_);
    connect(prompts_, &PromptBar::pressed, this, &MainWindow::onPrompt);
    connect(prompts_, &PromptBar::updatePressed, this, [this] { showUpdateDialog(false); });
    prompts_->setNote(QStringLiteral("v" MK3D_LAUNCHER_VERSION));
    toast_ = new Toast(root);
    setCentralWidget(root);
    // the pictures of the games' windows earlier versions took for the home: none any more (GameArt.h)
    gameart::dropStills();
    connect(qApp, &QApplication::focusChanged, this, [this] { updatePrompts(); });
    connect(SyncTick::get(), &SyncTick::tick, this, &MainWindow::ensureChoice);
    resheet_.setSingleShot(true);
    connect(&resheet_, &QTimer::timeout, this, [this] {
        if (!setupMode_) qApp->setStyleSheet(style::layoutSheet());
    });

    // the game port on the router, as long as the launcher runs (one-PC tests stay on loopback and skip it)
    upnp_ = new UpnpMapper(this);
    const QString standInRouter = cfg::get(QStringLiteral("dev/upnp_location")).toString();
    if (!standInRouter.isEmpty()) upnp_->setLocation(QUrl(standInRouter));
    if (opts_.upnpProbe)
        upnp_->map(static_cast<quint16>(cfg::gamePort()), true);
    else if (cfg::upnp() && !cfg::udpLoopback())
        upnp_->map(static_cast<quint16>(cfg::gamePort()));
    settings_->setUpnp(upnp_);

    connect(settings_, &SettingsPage::reconnectRequested, this, &MainWindow::connectServer);
    connect(casual_, &QueuePage::seriesCard, this, &MainWindow::onKasualSeries);
    // standby: the match's game up for an accepted match, then single player again where it stood
    connect(controller_, &MatchController::gameShown, this, &MainWindow::focusGame);
    connect(controller_, &MatchController::soloResumed, this, [this] {
        GameProcess* solo = controller_->solo();
        const bool front = solo && winutil::bringProcessToFront(solo->pid());
        applog::write(QStringLiteral("popup: single player %1").arg(front ? QStringLiteral("in front again")
                                                                         : QStringLiteral("not brought to the front")));
    });
    connect(controller_, &MatchController::soloStarted, this, &MainWindow::frontSoloWhenUp);
    // the launcher with a controller: LB / RB the pages, START finds a match on a queue page
    pad_ = new GamepadNav(this);
    pad_->onPage = [this](int step) { stepGame(step); };
    pad_->onBack = [this] { goBack(); };  // B: back a screen (Esc on the keyboard: keyPressEvent)
    pad_->onOption = [this] {             // Y on the home: the settings
        if (!setupMode_ && stack_->currentIndex() == kHome) openFromHome(QStringLiteral("options"));
    };
    pad_->onStart = [this] { pressStart(); };
    // not while a match is played, nor (2.0.1) while a game is open at all: players steered the launcher behind
    // their game without meaning to. But the launcher's lobby, up in front of the player's game for a lobby made or
    // joined there (2.0.12), is steered with the controller: the game's menu leaves the presses to it meanwhile
    // (ui.json launcher_pad, asked at each write and written again at once when it changes)
    pad_->paused = [this] { return controller_->inMatch() || (controller_->gameOpen() && !lobbyHasPad()); };
    controller_->menuBridge()->launcherPad = [this] { return pad_->inFront() && controller_->gameOpen(); };
    controller_->menuBridge()->lobbyPopUps = [this] { return lobbyPopUps_; };  // the game's lobby hint: ON or OFF
    connect(pad_, &GamepadNav::frontChanged, this, [this](bool front) {
        const bool lobby = front && controller_->gameOpen();
        if (lobby == padToLobby_) return;
        padToLobby_ = lobby;
        applog::write(lobby ? QStringLiteral("pad: the launcher's lobby has the controller")
                            : QStringLiteral("pad: the controller is the game's again"));
        controller_->menuBridge()->refresh();
    });
    soloFrontTimer_.setInterval(400);
    connect(&soloFrontTimer_, &QTimer::timeout, this, [this] {
        GameProcess* solo = controller_->solo();
        const MatchController::Phase p = controller_->phase();
        // not over a match found (its prompt is up) or a match: that froze single player, which comes back by itself
        const bool waiting = p == MatchController::Phase::Searching || p == MatchController::Phase::Solo;
        if (!solo || !waiting || ++soloFrontTries_ > 75) {
            soloFrontTimer_.stop();
            return;
        }
        if (!winutil::bringProcessToFront(solo->pid())) return;  // no window yet
        soloFrontTimer_.stop();
        applog::write(QStringLiteral("popup: %1 in front").arg(controller_->soloIsPractice() ? QStringLiteral("practice")
                                                                                            : QStringLiteral("single player")));
    });
    // PLAYERS ONLINE (docs/PROTOCOL.md 1.14): whenever the game shown or the game open changes, the server hears it
    presenceTimer_.setInterval(1000);
    connect(&presenceTimer_, &QTimer::timeout, this, &MainWindow::sendPresence);
    presenceTimer_.start();
    connect(server_, &ServerClient::stateChanged, this, [this](ServerClient::State st) {
        if (st != ServerClient::State::LoggedIn) presenceSent_.clear();  // told again after the next login
        else sendPresence();
        updateFooter();
        updateAccountButton();
        if (st == ServerClient::State::Online) {
            cliLogin();
            QTimer::singleShot(0, this, &MainWindow::askForAccount);  // out of the socket's signal first
        }
    });
    // in-app updates (Updater): offered from the server's messages, installed once nothing uses the games
    updater_ = new Updater(this);
    connect(updater_, &Updater::progress, this, [this](const QString& text, int percent) {
        if (updateDialog_) updateDialog_->setProgress(text, percent);
    });
    connect(updater_, &Updater::failed, this, [this](const QString& text) {
        installPending_ = false;
        if (updateDialog_) updateDialog_->setFailed(text);
        else showNotice(text, true);
    });
    connect(updater_, &Updater::readyToInstall, this, &MainWindow::installUpdateWhenFree);
    connect(updater_, &Updater::installed, this, [this](const QString& version, bool started) {
        if (!started)
            QMessageBox::information(this, tr("Project 3DO %1").arg(version),
                                     tr("Project 3DO is now %1: start it again.").arg(version));
        close();
    });
    auto whenFree = [this] {
        QTimer::singleShot(0, this, [this] {  // out of the signal
            if (installPending_) {
                installUpdateWhenFree();
            } else if (offerPending_ && gamesBusy().isEmpty() && !updater_->busy()) {
                offerPending_ = false;
                showUpdateDialog(offerRequired_);
            }
        });
    };
    connect(controller_, &MatchController::phaseChanged, this, whenFree);
    // The player's game started: once its window is up the launcher steps aside, minimized, so nothing of it shows
    // while the game runs, not even for the moment the game takes to start again for a match (its window gone). It
    // comes back when the game closes (MenuBridge::onGameEnded). The player's game closed: what waited for it
    // (afterGame), and an update offered while it was open.
    stepAsideTimer_.setInterval(400);
    connect(&stepAsideTimer_, &QTimer::timeout, this, [this] {
        GameProcess* g = controller_->game();
        if (!behindGame() || !g || ++stepAsideTries_ > 150) {
            stepAsideTimer_.stop();
            return;
        }
        if (!winutil::processHasWindow(g->pid())) return;  // no window yet: the launcher stays where the player saw it
        stepAsideTimer_.stop();
        putAway();
        applog::write(QStringLiteral("popup: the game is up, the launcher %1 behind it")
                          .arg(lobbyAside_ ? QStringLiteral("open") : QStringLiteral("minimized")));
    });
    gameFrontTimer_.setInterval(250);
    connect(&gameFrontTimer_, &QTimer::timeout, this, &MainWindow::keepGameFront);
    connect(controller_, &MatchController::playerGameChanged, this, [this, whenFree](bool running) {
        if (running) {
            stepAsideTries_ = 0;
            stepAsideTimer_.start();
            updateLobbyKeys();
            return;
        }
        lobbyOverGame_ = lobbyEnterPending_ = lobbyAside_ = false;  // no game to step aside for (its lobby is left)
        setLobbyPopUps(false);
        QTimer::singleShot(0, this, [this] {
            if (behindGame()) return;
            const QList<std::function<void()>> waiting = std::exchange(afterGame_, {});
            for (const auto& fn : waiting) fn();
        });
        whenFree();
    });
    connect(controller_, &MatchController::gameStatusChanged, this, whenFree);
    // F1 in the player's game, in a lobby: the launcher's lobby in front of the game (showLobbyOverGame), and from
    // then on after every match of that lobby (lobbyPopUps_); F1 on that lobby puts it away and turns that off
    // (lobbyF1). A match on (watched) goes first, in the game.
    connect(controller_->menuBridge(), &MenuBridge::lobbyFrontAsked, this, [this] { lobbyF1(false); });
    // out of the lobby (its Leave here or in the game, the game closed, the connection lost): the launcher's lobby up
    // over the game steps aside, and the launcher is not left on the lobbies' list for the next time it shows
    if (auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]))
        connect(lobby, &Page::screenChanged, this, [this, lobby] {
            if (lobby->inLobby()) {
                updateLobbyKeys();
                return;
            }
            lobbyEnterPending_ = false;  // a new lobby: no pop-ups until F1 again
            setLobbyPopUps(false);
            const bool over = std::exchange(lobbyOverGame_, false);
            const bool aside = std::exchange(lobbyAside_, false);  // left open behind the game: minimized now
            if (!std::exchange(lobbyForGame_, false)) return;
            if (stack_->currentIndex() == kLobby && !setupMode_ && !cfg::devOnlinePages()) selectPage(kHome);
            if (over || (aside && winutil::inFront(this))) {
                stepAsideToGame(QStringLiteral("the lobby left"));
            } else if (aside && controller_->playerGameRunning() && !isMinimized()) {
                showMinimized();  // whatever the player has in front stays there
                applog::write(QStringLiteral("popup: the lobby left: the launcher minimized behind the game"));
            }
        });
    // the keyboard's B on that lobby (eventFilter): before the widget with the focus, which may want the letter
    qApp->installEventFilter(this);
    connect(build_, &BuildPage::busyChanged, this, whenFree);
    connect(build_, &BuildPage::busyChanged, this, [this](bool busy) {
        if (!busy) updateGameLogos();  // a game just extracted brings its logo
        // the first game built: the new launcher (out of the signal: an extraction goes straight on to the build)
        QTimer::singleShot(0, this, [this] {
            if (build_->busy()) return;
            home_->refreshGames();
            checkSetupDone(true);
        });
    });
    setupPoll_.setInterval(2000);  // a game's folder set by hand in Settings counts too
    connect(&setupPoll_, &QTimer::timeout, this, [this] {
        if (!build_->busy()) checkSetupDone(false);
    });
    Updater::cleanUp();  // what an update set aside, once free; the old launcher may still be closing:
    if (!opts_.updatedFrom.isEmpty())
        for (int s : {2, 5, 10, 20}) QTimer::singleShot(s * 1000, this, [] { Updater::cleanUp(); });
    connect(server_, &ServerClient::message, this, &MainWindow::onServerMessage);
    connect(server_, &ServerClient::connectionError, this, [this](const QString& text) {
        lastError_ = text;
        updateFooter();
        if (text.contains(QLatin1String("fingerprint"))) showNotice(text, true);
    });
    connect(server_, &ServerClient::untrustedCertificate, this, [this](const QString& fp) {
        afterGame(QStringLiteral("Trust this server?"), [this, fp] {
            const auto answer = QMessageBox::question(
                this, tr("Trust this server?"),
                tr("The server at %1 presented a certificate with SHA-256 fingerprint\n\n%2\n\n"
                   "Trust it only if this is the fingerprint the server's operator published.")
                    .arg(cfg::serverAddress(), ServerClient::prettyFingerprint(fp)));
            if (answer == QMessageBox::Yes) {
                cfg::set(QStringLiteral("server/fingerprint"), fp);
                connectServer();
            }
        });
    });
    connect(server_, &ServerClient::loggedIn, this, [this](const QJsonObject& acc) {
        stats_ = acc.value(QStringLiteral("profile")).toObject().value(QStringLiteral("stats")).toObject();
        updateAccountButton();
        updateFooter();
        if (cfg::get(QStringLiteral("account/remember"), true).toBool() && opts_.user.isEmpty()) {
            cfg::set(QStringLiteral("account/token"), acc.value(QStringLiteral("token")).toString());
            cfg::set(QStringLiteral("account/name"), acc.value(QStringLiteral("name")).toString());
        }
        QTimer::singleShot(300, this, &MainWindow::cliQueue);
        QTimer::singleShot(300, this, &MainWindow::cliLobby);
        if (!opts_.snapDir.isEmpty() && opts_.lobby.isEmpty() && stack_->currentIndex() == kLobby)
            QTimer::singleShot(800, this, &MainWindow::snapCreateLobby);
    });
    connect(server_, &ServerClient::resumeFailed, this, [this] {
        cfg::set(QStringLiteral("account/token"), QString());
        showNotice(tr("Your saved login expired; sign in again."), false);
    });
    connect(server_, &ServerClient::kicked, this, [this](const QString& text) {
        showNotice(text + tr(" Reconnect from Settings to sign in here again."), true);
    });
    connect(controller_, &MatchController::matchFound, this, &MainWindow::onMatchFound);
    connect(controller_, &MatchController::phaseChanged, this, [this](MatchController::Phase p, const QString& text) {
        phaseText_->setText(text);
        updateActivity();
        updatePrompts();
        if (p != MatchController::Phase::Found && matchDialog_) matchDialog_->done(2);
        if (p == MatchController::Phase::Starting) alertTaskbar();
        // --lobby: the next match's ready waited for the game to finish the last one
        if (p == MatchController::Phase::Idle && !opts_.lobby.isEmpty() && !cliLastLobby_.isEmpty())
            cliLobbyMessage(cliLastLobby_);
        // a lobby match is over and its game played the ending: the lobby comes back in front, Ready focused, so a
        // player on a controller readies up for the next one (A, or START anywhere on the page). Only with the
        // developer switch's pages (a match game of the launcher's own): the player's game has its lobby in its
        // ONLINE menu, and the launcher's lobby came up over it after every King of the Hill match (2.0.9)
        if (p == MatchController::Phase::Idle && wasInMatch_ && !controller_->playerSession() && !behindGame()) {
            auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
            // Online Practice: the players stay ready and the next match brings both to the select screen by
            // itself, so the game stays in front
            if (lobby && lobby->inLobby() && !lobby->lobbyOnly() && controller_->series().isEmpty()) {
                selectPage(kLobby);
                popUp(this);
                lobby->focusReady();
            }
        }
        // the launcher's lobby up over the player's game: a match begins (played, or watched), in the game, and the
        // launcher steps aside for it. After F1 its lobby comes back in front after every match, as 2.0.9 did for the
        // matches of a lobby (Online Practice's not: its next one starts by itself, the game in front)
        if (controller_->inMatch() && !wasInMatch_) {
            if (lobbyOverGame_) stepAsideToGame(QStringLiteral("a match begins"));
            gameFrontPid_ = gameFrontTries_ = 0;
            if (lobbyAside_) gameFrontTimer_.start();
        }
        if (p == MatchController::Phase::Idle && wasInMatch_ && lobbyPopUps_) {
            const auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
            // (a private match's after-match menu is up in the game: nothing over it)
            if (lobby && lobby->inLobby() && !lobby->lobbyOnly() && controller_->series().isEmpty()) lobbyEnterPending_ = true;
        }
        if (p == MatchController::Phase::Idle && lobbyEnterPending_)
            QTimer::singleShot(300, this, &MainWindow::showLobbyOverGame);
        wasInMatch_ = controller_->inMatch();
    });
    connect(controller_, &MatchController::seriesChanged, this, [this](const QJsonObject& s) {
        if ((opts_.queue.isEmpty() && s.value(QStringLiteral("lobby")).toString().isEmpty()) ||
            (opts_.queue.isEmpty() && opts_.lobby.isEmpty()) || s.value(QStringLiteral("ranked")).toBool() ||
            s.value(QStringLiteral("state")).toString() != QLatin1String("between") ||
            s.value(QStringLiteral("you_ready")).toBool())
            return;
        // tests of the game's after-match menu (MK3D_TEST_GAME_CHOICE): the game answers, not this
        if (controller_->choiceInGame() && qEnvironmentVariableIsSet("MK3D_TEST_GAME_CHOICE")) return;
        if (cliRematches_ >= opts_.rematches) {
            if (opts_.leaveSeries) {
                applog::write(QStringLiteral("cli: leaving the series"));
                QTimer::singleShot(2000, this, [this] { controller_->seriesReady(false); });
            }
            return;
        }
        const QStringList& choices = opts_.rematchChoices;
        const QString choice = choices.isEmpty() ? QStringLiteral("rematch")
                                                 : choices.value(qMin(cliRematches_, int(choices.size()) - 1));
        cliRematches_++;
        applog::write(QStringLiteral("cli: rematch %1 of %2 (%3)").arg(cliRematches_).arg(opts_.rematches).arg(choice));
        QTimer::singleShot(2000, this, [this, choice] { controller_->seriesReady(true, choice); });
    });
    connect(controller_, &MatchController::gameStatusChanged, this, [this](const QString& s) {
        gameText_->setText(tr("Game: %1").arg(s));
    });
    connect(controller_, &MatchController::matchCancelled, this, [this](const QString& reason, bool requeued) {
        if (!requeued && reason != QLatin1String("declined")) showNotice(tr("Match cancelled (%1).").arg(reason), false);
    });

    noticeTimer_.setSingleShot(true);
    connect(&noticeTimer_, &QTimer::timeout, this, [this] {
        notice_->hide();
        toast_->hide();
    });

    QString startGame = opts_.game.isEmpty() ? cfg::get(QStringLiteral("ui/game"), QStringLiteral("mkd")).toString() : opts_.game;
    if (!GameData::instance().game(startGame)) startGame = QStringLiteral("mkd");
    // no game set up on this PC (a first run): the classic launcher, on BUILD GAME; else the new one, on its home
    setupMode_ = true;
    for (const Game& g : GameData::instance().games())
        if (cfg::gameReady(g.id)) setupMode_ = false;
    applog::write(QStringLiteral("launcher: %1").arg(setupMode_ ? QStringLiteral("no game set up yet, the classic launcher")
                                                                : QStringLiteral("the new launcher")));
    if (setupMode_) setupPoll_.start();
    selectGame(startGame);
    int startPage = setupMode_ ? kBuild : kHome;
    const QString pageName = opts_.page;
    for (int i = 0; i < (setupMode_ ? int(kHome) : int(pages_.size())); ++i)
        if (pageName == QLatin1String(kPageNames[i])) startPage = i;
    if (pageName == QLatin1String("practice")) startPage = kSingle;  // its name before 0.1.3
    if (opts_.queue == QLatin1String("casual")) startPage = kCasual;
    if (opts_.queue == QLatin1String("ranked")) startPage = kRanked;
    if (opts_.localTest) startPage = kSingle;
    if (!opts_.extractImage.isEmpty()) startPage = kBuild;
    selectPage(startPage);
    if (setupMode_ && opts_.page.isEmpty() && opts_.queue.isEmpty() && opts_.lobby.isEmpty() && !opts_.localTest)
        QTimer::singleShot(600, this, [this] {
            if (setupMode_)
                showNotice(tr("Welcome to Project 3DO. Set up a game first: BUILD GAME takes the disc image of your own legally owned copy "
                              "(SETTINGS has the game folders). Once a game is ready, the launcher's home opens."),
                           false);
        });
    // development: --snap-dir with MK3D_SNAP_SIZE=<width>x<height>, the window that size (its smallest: 1120x720)
    if (const QStringList wh = qEnvironmentVariable("MK3D_SNAP_SIZE").split(QLatin1Char('x')); wh.size() == 2 && !opts_.snapDir.isEmpty())
        resize(wh[0].toInt(), wh[1].toInt());
    // development: --snap-dir with MK3D_SNAP_EVERY=<ms>, a picture of the window that often (tick-NN.png, 40 at most)
    if (const int every = qEnvironmentVariableIntValue("MK3D_SNAP_EVERY"); every > 0 && !opts_.snapDir.isEmpty()) {
        auto* ticks = new QTimer(this);
        connect(ticks, &QTimer::timeout, this, [this, ticks, n = 0]() mutable {
            ++n;
            QPixmap shot = grab();
            // a popup over the window, drawn where it stands: the launcher as the player sees it
            for (QWidget* dlg : QApplication::topLevelWidgets())
                if (dlg != this && dlg->isVisible() && dlg->inherits("QDialog")) {
                    QPainter p(&shot);
                    p.drawPixmap(QPoint((width() - dlg->width()) / 2, (height() - dlg->height()) / 2), dlg->grab());
                }
            QDir().mkpath(opts_.snapDir);
            shot.save(QDir(opts_.snapDir).filePath(QStringLiteral("tick-%1.png").arg(n, 2, 10, QLatin1Char('0'))));
            if (n >= 40) ticks->stop();
        });
        ticks->start(qMax(200, every));
    }
    // development: --snap-dir with --page, a picture of that page once the window is up
    if (!opts_.snapDir.isEmpty() && !opts_.page.isEmpty())
        QTimer::singleShot(1500, this, [this] { snap(QStringLiteral("page-") + QLatin1String(kPageNames[stack_->currentIndex()])); });
    if (opts_.localTest)
        QTimer::singleShot(500, this, [this] {
            QString err;
            if (!controller_->startLocalTest(gameId_, QStringLiteral("kombat"), QStringLiteral("Scorpion"),
                                             QStringLiteral("SubZero"), &err))
                applog::write(QStringLiteral("cli: local test failed: %1").arg(err));
        });
    if (!opts_.extractImage.isEmpty())
        QTimer::singleShot(500, this, [this] { build_->extractImage(opts_.extractImage); });

    server_->setResumeToken(opts_.user.isEmpty() ? cfg::get(QStringLiteral("account/token")).toString() : QString());
    updateFooter();
    updateAccountButton();
    if (cfg::get(QStringLiteral("server/auto_connect"), true).toBool() || !opts_.server.isEmpty())
        QTimer::singleShot(0, this, &MainWindow::connectServer);
    // Smart App Control blocks every game this launcher starts: say so before the player builds or plays one
    applog::write(QStringLiteral("Smart App Control: %1").arg(winutil::smartAppControl()));
    if (winutil::smartAppControl() == 1) QTimer::singleShot(400, this, &MainWindow::warnSmartAppControl);
    if (!opts_.updatedFrom.isEmpty()) {
        applog::write(QStringLiteral("update: now %1, from %2").arg(QStringLiteral(MK3D_LAUNCHER_VERSION), opts_.updatedFrom));
        showNotice(tr("Project 3DO is now %1 (it was %2). The games you have played prepare their code for it next, "
                      "one at a time: a minute or two each.")
                       .arg(QStringLiteral(MK3D_LAUNCHER_VERSION), opts_.updatedFrom),
                   false);
    }
    // a game whose code an update left behind (or an update unpacked by hand) builds it now, not on its next start
    connect(controller_, &MatchController::codePrepChanged, this, [this](const QString& text, bool) {
        showNotice(text, false);
    });
    QTimer::singleShot(opts_.updatedFrom.isEmpty() ? 1500 : 6000, this, [this] { controller_->prepareStaleCode(); });
}

void MainWindow::warnSmartAppControl() {
    QMessageBox box(QMessageBox::Warning, tr("Smart App Control is on"), GameProcess::smartAppControlHelp(false),
                    QMessageBox::Ok, this);
    QPushButton* open = box.addButton(tr("Open Windows Security"), QMessageBox::ActionRole);
    box.exec();
    if (box.clickedButton() == open) QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:windowsdefender")));
}

QWidget* MainWindow::buildHeader() {
    auto* header = new QWidget;
    header->setObjectName(QStringLiteral("Header"));
    header->setAttribute(Qt::WA_StyledBackground);
    auto* h = new QHBoxLayout(header);
    h->setContentsMargins(24, 14, 24, 14);
    h->setSpacing(16);
    auto* emblem = new QLabel;
    emblem->setObjectName(QStringLiteral("Emblem"));
    emblem->setPixmap(style::logo(76));
    h->addWidget(emblem);

    auto* titles = new QVBoxLayout;
    titles->setSpacing(0);
    auto* titleRow = new QHBoxLayout;
    titleRow->setSpacing(12);
    auto* main = ui::label(QStringLiteral("PROJECT 3DO"), "TitleMain");
    ui::letterSpacing(main, 3);
    titleRow->addWidget(main);
    titleRow->addStretch();
    titles->addLayout(titleRow);
    auto* tag = ui::label(tr("NATIVE PC KOMBAT  ·  ROLLBACK NETPLAY  ·  BUILT FROM YOUR OWN DISC"), "Tagline");
    ui::letterSpacing(tag, 3);
    titles->addWidget(tag);
    h->addLayout(titles);
    h->addStretch();

    auto* right = new QVBoxLayout;
    right->setSpacing(10);
    auto* accountRow = new QHBoxLayout;
    accountRow->addStretch();
    account_ = new QPushButton;
    account_->setObjectName(QStringLiteral("AccountButton"));
    account_->setCursor(Qt::PointingHandCursor);
    connect(account_, &QPushButton::clicked, this, &MainWindow::onAccountButton);
    accountRow->addWidget(account_);
    right->addLayout(accountRow);
    auto* games = new QHBoxLayout;
    games->setSpacing(0);
    gameGroup_ = new QButtonGroup(this);
    gameGroup_->setExclusive(false);  // each game has a button in both looks: selectGame checks them
    for (const Game& g : GameData::instance().games()) {
        auto* b = new QPushButton(g.shortName.toUpper());
        b->setObjectName(QStringLiteral("GameButton"));
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        b->setToolTip(QStringLiteral("%1 (%2)").arg(g.title, g.edition));
        b->setProperty("gameId", g.id);
        ui::letterSpacing(b, 1);
        gameGroup_->addButton(b);
        games->addWidget(b);
    }
    connect(gameGroup_, &QButtonGroup::buttonClicked, this, [this](QAbstractButton* b) {
        selectGame(b->property("gameId").toString());
    });
    updateGameLogos();
    right->addLayout(games);
    h->addLayout(right);
    return header;
}

void MainWindow::updateGameLogos() {
    for (QAbstractButton* b : gameGroup_->buttons()) {
        const QImage logo = titleimage::forGame(b->property("gameId").toString());
        const Game* g = GameData::instance().game(b->property("gameId").toString());
        const QString name = g ? g->shortName.toUpper() : b->text().trimmed();
        b->setIcon(logo.isNull() ? QIcon() : QIcon(QPixmap::fromImage(logo)));
        b->setIconSize(QSize(22, 22));
        b->setText(logo.isNull() ? name : QStringLiteral(" ") + name);  // a little room after the logo
        // never narrower than its name: a button laid out while hidden (the top bar's, behind the home) kept the
        // width it had before the sheet's font, and cut the longest name
        b->ensurePolished();
        b->setMinimumWidth(b->fontMetrics().horizontalAdvance(b->text()) + 34 + (logo.isNull() ? 0 : 26));
    }
}

QWidget* MainWindow::buildNav() {
    auto* nav = new QWidget;
    nav->setObjectName(QStringLiteral("NavBar"));
    nav->setAttribute(Qt::WA_StyledBackground);
    auto* h = new QHBoxLayout(nav);
    h->setContentsMargins(16, 0, 16, 0);
    h->setSpacing(2);
    navGroup_ = new QButtonGroup(this);
    navGroup_->setExclusive(true);
    const QStringList names = {tr("RANKED"), tr("KASUAL"), tr("LOBBY"), tr("SINGLE PLAYER"),
#ifdef MK3D_JUKEBOX
                               tr("JUKEBOX"),
#endif
                               tr("LEADERBOARD"), tr("BUILD GAME"), tr("CONTROLS"), tr("SETTINGS"), tr("SOCIALS")};
    for (int i = 0; i < names.size(); ++i) {
        auto* b = new QPushButton(names[i]);
        b->setObjectName(QStringLiteral("NavButton"));
        b->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Preferred);  // never squeezed into a cut-off name
        b->setCheckable(true);
        b->setCursor(Qt::PointingHandCursor);
        ui::letterSpacing(b, 1.5);
        navGroup_->addButton(b, i);
        if (i == kBuild) h->addStretch();
        h->addWidget(b);
    }
    connect(navGroup_, &QButtonGroup::idClicked, this, &MainWindow::selectPage);
    return nav;
}

QWidget* MainWindow::buildFooter() {
    auto* footer = new QWidget;
    footer->setObjectName(QStringLiteral("Footer"));
    footer->setAttribute(Qt::WA_StyledBackground);
    auto* h = new QHBoxLayout(footer);
    h->setContentsMargins(16, 6, 16, 6);
    h->setSpacing(14);
    connDot_ = new QLabel(QStringLiteral("●"));
    connDot_->setObjectName(QStringLiteral("Dot"));
    connText_ = new QLabel;
    onlineText_ = new QLabel;
    phaseText_ = new QLabel;
    gameText_ = new QLabel(tr("Game: not running"));
    auto* version = new QLabel(QStringLiteral("v" MK3D_LAUNCHER_VERSION));
    updateButton_ = new QPushButton;
    updateButton_->setObjectName(QStringLiteral("Primary"));
    updateButton_->setProperty("compact", true);
    updateButton_->hide();
    connect(updateButton_, &QPushButton::clicked, this, [this] { showUpdateDialog(false); });
    h->addWidget(connDot_);
    h->addWidget(connText_);
    h->addWidget(onlineText_);
    h->addStretch();
    h->addWidget(phaseText_);
    h->addWidget(gameText_);
    h->addWidget(updateButton_);
    h->addWidget(version);
    return footer;
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    if (!darkApplied_) {
        winutil::useDarkTitleBar(this);
        darkApplied_ = true;
    }
}

void MainWindow::sendPresence() {
    if (!server_->isLoggedIn() || !server_->serverHas(QStringLiteral("players"))) return;
    QString playing;
    for (GameProcess* g : controller_->runningGames())
        if (g && g->isRunning()) {
            playing = g->gameId();
            break;
        }
    const QString key = gameId_ + QLatin1Char('|') + playing;
    if (key == presenceSent_) return;
    presenceSent_ = key;
    server_->send({{QStringLiteral("type"), QStringLiteral("presence")}, {QStringLiteral("game"), gameId_},
                   {QStringLiteral("playing"), playing}});
}

void MainWindow::selectGame(const QString& id) {
    gameId_ = id;
    cfg::set(QStringLiteral("ui/game"), id);
    for (QAbstractButton* b : gameGroup_->buttons()) b->setChecked(b->property("gameId").toString() == id);
    for (Page* p : pages_) p->setGame(id);
    updatePlayerCard();
    updateTitles();
    const Game* g = GameData::instance().game(id);
    setWindowTitle(g ? tr("Project 3DO - %1").arg(g->title) : tr("Project 3DO"));
}

void MainWindow::selectPage(int index) {
    if (index < 0 || index >= pages_.size()) return;
    if (index >= kHome && setupMode_) return;  // the classic launcher has no home
    // where the choice stood on the screen left: coming back to it finds it there
    const int was = stack_->currentIndex();
    QWidget* f = focusWidget();
    if (was >= 0 && was < pages_.size() && was != index && f && pages_[was]->isAncestorOf(f)) focusMemo_[was] = f;
    stack_->setCurrentIndex(index);
    if (QAbstractButton* b = navGroup_->button(index)) b->setChecked(true);
    cfg::set(QStringLiteral("ui/page"), QLatin1String(kPageNames[index]));
    applyShell();
    if (setupMode_) return;
    QTimer::singleShot(0, this, [this, index] {
        if (stack_->currentIndex() != index) return;
        Page* page = pages_[index];
        QWidget* now = focusWidget();
        // in the page already (the lobby's Ready after a match)
        if (!(now && now->isVisible() && page->isAncestorOf(now))) {
            QWidget* memo = focusMemo_.value(index);
            if (memo && memo->isVisible() && memo->isEnabled() && page->isAncestorOf(memo)) memo->setFocus(Qt::OtherFocusReason);
            else page->focusFirst();
        }
        updatePrompts();
    });
}

void MainWindow::connectServer() {
    lastError_.clear();
    server_->connectTo(cfg::serverAddress(), cfg::fingerprint());
}

void MainWindow::updateFooter() {
    QString color = QStringLiteral("#6A6560"), text;
    switch (server_->state()) {
    case ServerClient::State::Offline:
        color = QStringLiteral("#B3121F");
        text = lastError_.isEmpty() ? tr("Offline") : tr("Offline: %1").arg(lastError_);
        break;
    case ServerClient::State::Connecting:
        color = QStringLiteral("#F0B35A");
        text = tr("Connecting to %1...").arg(cfg::serverAddress());
        break;
    case ServerClient::State::Online:
        color = QStringLiteral("#E8C25A");
        text = tr("Connected to %1 (not signed in)").arg(cfg::serverAddress());
        break;
    case ServerClient::State::LoggedIn:
        color = QStringLiteral("#3FC66B");
        text = tr("Connected to %1 as %2").arg(cfg::serverAddress(), server_->accountName());
        break;
    }
    connDot_->setStyleSheet(QStringLiteral("color: %1;").arg(color));
    connText_->setText(text);
    if (!server_->isOnline()) {
        onlineText_->clear();
    } else if (!online_.isEmpty()) {
        const int queued = online_.value(QStringLiteral("queued")).toInt();
        onlineText_->setText(tr("%1 online  ·  %2 searching  ·  %3 in matches")
                                 .arg(online_.value(QStringLiteral("count")).toInt())
                                 .arg(queued)
                                 .arg(online_.value(QStringLiteral("playing")).toInt()));
    }
    updatePlayerCard();  // the top bar's chip says who is online too
}

void MainWindow::updateAccountButton() {
    if (server_->isLoggedIn())
        account_->setText(QStringLiteral("●  %1").arg(server_->accountName()));
    else
        account_->setText(server_->isOnline() ? tr("SIGN IN") : tr("OFFLINE"));
    updatePlayerCard();
}

// The account chip in the top bar: the server's state, who is signed in with their rank's badge and Elo in the game
// chosen (ranked Kombat's), and how many are online. A press opens the account's choices or the sign-in window.
void MainWindow::updatePlayerCard() {
    if (!top_ || !onlinePage_) return;
    onlinePage_->setStats(stats_);
    const QString onlineText = server_->isOnline() && !online_.isEmpty()
                                   ? tr("%1 ONLINE").arg(online_.value(QStringLiteral("count")).toInt()) : QString();
    if (!server_->isLoggedIn()) {
        const ServerClient::State st = server_->state();
        top_->setAccount(st == ServerClient::State::Offline ? theme::bad : theme::gold,
                         st == ServerClient::State::Online ? tr("NOT SIGNED IN")
                         : st == ServerClient::State::Connecting ? tr("CONNECTING...") : tr("OFFLINE"),
                         onlineText, QString(), false);
        return;
    }
    // ranked Kombat's rating in the game chosen (one never played: the rating everyone starts with)
    const QJsonObject e = stats_.value(gameId_).toObject().value(QStringLiteral("kombat")).toObject()
                              .value(QStringLiteral("ranked")).toObject();
    const int elo = e.value(QStringLiteral("elo")).toInt(1500);
    const QString title = e.contains(QStringLiteral("title")) ? e.value(QStringLiteral("title")).toString()
                                                              : rankTitle(server_->welcome().value(QStringLiteral("ranks")).toArray(), elo);
    QString more = tr("%1 ELO").arg(elo);
    if (!onlineText.isEmpty()) more += QStringLiteral("   ·   ") + onlineText;
    top_->setAccount(theme::good, server_->accountName().toUpper(), more, title, true);
}

// what is going on (a search, a match found, a match, a game running), said in the top bar on every screen: a press
// opens its page
void MainWindow::updateActivity() {
    if (!top_) return;
    const MatchController::Phase p = controller_->phase();
    // not on the queue's own screen, which says it in big letters
    const int cur = stack_ ? stack_->currentIndex() : -1;
    const bool there = (cur == kRanked || cur == kCasual) && (cur == kRanked) == controller_->lastRequest().ranked &&
                       p != MatchController::Phase::Solo && p != MatchController::Phase::LocalTest;
    top_->setActivity(setupMode_ || there || p == MatchController::Phase::Idle ? QString() : controller_->phaseText());
}

// the new layout always has something chosen, so a controller's next press does what the player sees: when the
// choice went away with what it was on (a pill that left, a screen that changed), the screen's first one
void MainWindow::ensureChoice() {
    if (setupMode_ || !stack_ || !isVisible()) return;
    updateTitles();  // a lobby's name, a group of settings: whatever the screen is called now
    if (GamepadNav::scopeIn(this)) return;
    QWidget* f = focusWidget();
    Page* page = pages_[stack_->currentIndex()];
    if (f && f->isVisible() && f->isEnabled() && page->isAncestorOf(f)) return;
    page->focusFirst();
}

void MainWindow::openActivity() {
    const MatchController::Phase p = controller_->phase();
    auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
    // the new layout has no screen for it (online play is in the games' own menus): the game in front again
    if (!cfg::devOnlinePages()) {
        GameProcess* game = controller_->solo() ? controller_->solo() : controller_->game();
        if (game && game->pid()) winutil::bringProcessToFront(game->pid());
        return;
    }
    if (p == MatchController::Phase::Solo || p == MatchController::Phase::LocalTest) openPage(kSingle);
    else if (lobby && lobby->inLobby()) openPage(kLobby);
    else openPage(controller_->lastRequest().ranked ? kRanked : kCasual);
}

void MainWindow::applyShell() {
    const int cur = stack_ ? stack_->currentIndex() : -1;
    // the classic launcher keeps its own look; the new one is the layout, its popups overlays in it
    if (sheetFor_ != int(setupMode_)) {
        sheetFor_ = int(setupMode_);
        scene::setActive(!setupMode_);
        qApp->setStyleSheet(setupMode_ ? style::sheet() : style::layoutSheet());
        for (PageHolder* h : std::as_const(holders_)) h->setFramed(!setupMode_);
        // a page's own heading: the top bar says it in the new layout
        for (Page* p : std::as_const(pages_))
            for (QLabel* l : p->findChildren<QLabel*>(QStringLiteral("PageTitle"))) l->setVisible(setupMode_);
    }
    backdrop_->setVisible(!setupMode_);
    classicHeader_->setVisible(setupMode_);
    nav_->setVisible(setupMode_);
    footer_->setVisible(setupMode_);
    top_->setVisible(!setupMode_);
    prompts_->setVisible(!setupMode_);
    if (setupMode_) toast_->hide();
    else notice_->hide();
    top_->setHome(cur == kHome);
    updateTitles();
    updateActivity();
    backdrop_->setArt(home_->art());
}

// the small line and the big title over a screen
void MainWindow::updateTitles() {
    if (!top_ || !stack_ || stack_->currentIndex() < 0) return;
    const int cur = stack_->currentIndex();
    const Game* g = GameData::instance().game(gameId_);
    const QString game = g ? g->title : QString();
    QString title = pages_[cur]->screenTitle();
    const bool inside = !title.isEmpty();  // one of the page's own screens
    QString over = game;
    if (cur == kRanked || cur == kCasual || cur == kLeaderboard || cur == kPlayers) over = game + tr("  ·  ONLINE");
    else if (cur == kLobby) over = game + (inside ? tr("  ·  ONLINE  ·  LOBBY") : tr("  ·  ONLINE"));
    else if (cur == kSupport) over = tr("PROJECT 3DO  ·  OPTIONS");
    else if (cur == kBuild) over = game + tr("  ·  OPTIONS");
    else if (cur == kSettings) over = inside ? tr("PROJECT 3DO  ·  OPTIONS") : tr("PROJECT 3DO  ·  v%1").arg(QStringLiteral(MK3D_LAUNCHER_VERSION));
    top_->setTitles(over, inside ? title : pageTitle(cur));
    updatePrompts();
}

// the button hints along the bottom, for what is chosen now
void MainWindow::updatePrompts() {
    if (!prompts_ || !stack_ || setupMode_ || stack_->currentIndex() < 0) return;
    using G = theme::Glyph;
    QList<Prompt> p;
    const int cur = stack_->currentIndex();
    QWidget* f = focusWidget();
    if (GamepadNav::scopeIn(this)) {
        p = {{G::Accept, tr("Select")}, {G::Back, tr("Cancel")}};
    } else if (cur == kHome) {
        if (qobject_cast<Carousel*>(f)) p = {{G::LeftRight, tr("Game")}, {G::Accept, tr("Choose")}, {G::Option, tr("Options")}};
        else p = {{G::TabLeft, tr("Prev game")}, {G::TabRight, tr("Next game")}, {G::Accept, tr("Select")}, {G::Option, tr("Options")}};
    } else {
        if (auto* row = qobject_cast<Row*>(f)) {
            const Row::Kind k = row->kind();
            if (k == Row::Choice || k == Row::Slider || k == Row::Toggle) p << Prompt{G::LeftRight, tr("Change")};
            // a line typed in its row (the lobby's chat) is typed on the keyboard: a controller's A only sends it
            p << Prompt{G::Accept, k == Row::Text ? (row->inPlace ? tr("Send") : tr("Type")) : k == Row::Toggle ? tr("Switch") : tr("Select")};
        } else {
            p << Prompt{G::Accept, tr("Select")};
        }
        auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
        if (theme::pads() > 0 && (cur == kRanked || cur == kCasual))
            p << Prompt{G::Start, controller_->phase() == MatchController::Phase::Searching ? tr("Cancel search") : tr("Find match")};
        if (theme::pads() > 0 && cur == kLobby && lobby && lobby->inLobby()) p << Prompt{G::Start, tr("Ready")};
        if (cur != kSettings && cur != kSupport && cur != kControls) p << Prompt{G::TabLeft, QString()} << Prompt{G::TabRight, tr("Game")};
        p << Prompt{G::Back, tr("Back")};
    }
    prompts_->setPrompts(p);
}

// a hint clicked: as that button
void MainWindow::onPrompt(int glyph) {
    switch (theme::Glyph(glyph)) {
        case theme::Glyph::Back: goBack(); break;
        case theme::Glyph::TabLeft: stepGame(-1); break;
        case theme::Glyph::TabRight: stepGame(1); break;
        case theme::Glyph::Start: pressStart(); break;
        case theme::Glyph::Option:
            if (pad_->onOption) pad_->onOption();
            break;
        case theme::Glyph::Accept:
            if (QWidget* f = focusWidget()) {
                QKeyEvent down(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(f, &down);
            }
            break;
        default: break;
    }
}

// B, Esc: an overlay closes, else one of the page's own screens, else the screen it was opened from
void MainWindow::goBack() {
    if (overlay::closeTop(this)) return;
    if (!stack_) return;
    const int cur = stack_->currentIndex();
    if (pages_[cur]->back()) {  // the classic launcher too: out of a group of settings
        updateTitles();
        return;
    }
    // the lobby made or joined in the player's game: back to the game, still in the lobby (Leave leaves it)
    if (cur == kLobby && lobbyForGame_ && controller_->playerGameRunning()) {
        stepAsideToGame(QStringLiteral("back to the game"), true);
        return;
    }
    if (setupMode_ || cur == kHome) return;
    const bool online = cur == kRanked || cur == kCasual || cur == kLobby || cur == kLeaderboard;
    const bool options = cur == kBuild || cur == kSupport;
    selectPage(parent_.value(cur, online ? int(kOnline) : options ? int(kSettings) : int(kHome)));
}

// forward to a screen: B comes back to the one it was opened from
void MainWindow::openPage(int index) {
    const int cur = stack_->currentIndex();
    if (index == cur) return;
    if (index != kHome && cur >= 0 && parent_.value(cur, -1) != index) parent_[index] = cur;
    selectPage(index);
}

// LB / RB, Page Up / Page Down: the game before or after (the classic launcher: its tabs)
void MainWindow::stepGame(int step) {
    if (lobbyShown()) return;  // the lobby's game is open under it: no other game is chosen meanwhile
    if (setupMode_) {
        const int n = int(kHome);
        selectPage((stack_->currentIndex() + step + n) % n);
        return;
    }
    home_->stepGame(step);
}

// START: finds a match on a queue's screen, readies up in a lobby
void MainWindow::pressStart() {
    Page* page = pages_[stack_->currentIndex()];
    if (auto* queue = qobject_cast<QueuePage*>(page)) queue->pressFind();
    else if (auto* lobby = qobject_cast<LobbyPage*>(page)) lobby->pressReady();
}

void MainWindow::keyPressEvent(QKeyEvent* event) {
    if (setupMode_ && event->key() == Qt::Key_Escape) {
        goBack();
        return;
    }
    if (!setupMode_) switch (event->key()) {
            case Qt::Key_Escape: goBack(); return;
            case Qt::Key_PageUp: stepGame(-1); return;
            case Qt::Key_PageDown: stepGame(1); return;
            case Qt::Key_F5: pressStart(); return;
            case Qt::Key_F2:
                if (pad_->onOption) pad_->onOption();
                return;
            case Qt::Key_Up:
            case Qt::Key_Down:
            case Qt::Key_Left:
            case Qt::Key_Right:
            case Qt::Key_Return:
            case Qt::Key_Enter:  // nothing chosen (a click on the backdrop): the screen's first choice
                pages_[stack_->currentIndex()]->focusFirst();
                return;
            default: break;
        }
    QMainWindow::keyPressEvent(event);
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (theme::setScaleFor(width(), height())) {
        theme::retheme();
        resheet_.start(140);  // the sheet's sizes once the dragging rests
    }
    if (toast_) toast_->setBottom(theme::px(20));
}

void MainWindow::checkSetupDone(bool goHome) {
    if (!setupMode_) return;
    const Game* ready = nullptr;
    for (const Game& g : GameData::instance().games())
        if (!ready && cfg::gameReady(g.id)) ready = &g;
    if (!ready) return;
    setupMode_ = false;
    setupPoll_.stop();
    applog::write(QStringLiteral("launcher: %1 is set up, the new launcher from here").arg(ready->id));
    home_->refreshGames();
    updateGameLogos();
    if (!cfg::gameReady(gameId_)) selectGame(ready->id);
    if (goHome) selectPage(kHome);
    else applyShell();
    showNotice(tr("%1 is ready. This is the launcher's home from now on; OPTIONS, SET UP GAMES adds another game or "
                  "builds one again.").arg(ready->title),
               false);
}

// a pill of the home
void MainWindow::openFromHome(const QString& what) {
    if (what == QLatin1String("quit")) {
        close();
    } else if (what == QLatin1String("play")) {
        playGame(gameId_, false);
    } else if (what == QLatin1String("versus")) {
        playGame(gameId_, true);
    } else if (what == QLatin1String("options")) {
        settings_->showSection(0);
        openPage(kSettings);
    } else if (what == QLatin1String("leaderboard")) {  // the server's ladder: it needs the connection, no account
        if (server_->state() == ServerClient::State::Offline) connectServer();
        openPage(kLeaderboard);
    } else if (what == QLatin1String("players")) {  // PLAYERS ONLINE: the server's room for this game
        if (server_->state() == ServerClient::State::Offline) connectServer();
        openPage(kPlayers);
    } else if (what == QLatin1String("online")) {  // the developer switch's pill (cfg::devOnlinePages)
        if (server_->state() == ServerClient::State::Offline) connectServer();
        openPage(kOnline);
    } else {
        for (int i = 0; i < pages_.size(); ++i)
            if (what == QLatin1String(kPageNames[i])) openPage(i);
    }
}

// PLAY ONLINE and OFFLINE VERSUS: the game with its own menus, as on the console (versus: straight to its two-player
// select screen). The launcher stays open behind it, connected and signed in, for the game's own ONLINE menu to talk
// to: this is the one place the new layout starts a game from, and where that link goes in. True: the game is starting.
bool MainWindow::playGame(const QString& gameId, bool versus) {
    const Game* g = GameData::instance().game(gameId);
    if (!cfg::gameReady(gameId)) {  // not on this PC yet: its set-up
        showNotice(tr("%1 is not set up on this PC yet. Build it here from the disc image of your own legally owned copy.").arg(g ? g->title : gameId), false);
        openPage(kBuild);
        return false;
    }
    if (controller_->soloRunning()) {  // one game at a time: the one that is open, in front again
        GameProcess* solo = controller_->solo();
        if (solo) winutil::bringProcessToFront(solo->pid());
        showNotice(tr("A game is open already: it is in front again. Close it to start another."), false);
        return false;
    }
    // online play needs the launcher connected and signed in while the game runs
    if (server_->state() == ServerClient::State::Offline && cfg::get(QStringLiteral("server/auto_connect"), true).toBool())
        connectServer();
    if (controller_->playerGameRunning()) {  // the player's own game with its ONLINE menu is the one game
        showNotice(tr("A game is open already. Close it to start another."), false);
        return false;
    }
    // PLAY ONLINE in a game whose own main menu has ONLINE (kOnlineMenuGames) starts the player's game: one game for
    // single player and online, which the launcher serves from behind (MatchController::startPlayerGame, MenuBridge).
    // The other games, and OFFLINE VERSUS, start as plain single player until their menu is proven.
    static const QStringList kOnlineMenuGames = {QStringLiteral("mkd"), QStringLiteral("mka"), QStringLiteral("mkda")};
    const bool online = !versus && kOnlineMenuGames.contains(gameId);
    QString error;
    if (!(online ? controller_->startPlayerGame(gameId, &error) : controller_->startSolo(gameId, &error, false, versus))) {
        showNotice(error, true);
        return false;
    }
    applog::write(QStringLiteral("play: %1 started from the home%2").arg(gameId, versus ? QStringLiteral(" (versus)") : online ? QStringLiteral(" (with its online menu)") : QString()));
    showNotice(versus ? tr("%1 is starting: offline versus, player 2 on the controller chosen in CONTROLS.").arg(g ? g->title : gameId)
                      : tr("%1 is starting.").arg(g ? g->title : gameId), false);
    return true;
}

// a row of ONLINE
void MainWindow::openFromOnline(const QString& what) {
    if (what == QLatin1String("account")) {
        onAccountButton();
        return;
    }
    if (what == QLatin1String("leaderboard")) {
        openPage(kLeaderboard);
        return;
    }
    // the ways to play need the account: the sign-in window first
    if (!server_->isLoggedIn()) {
        onAccountButton();
        if (!server_->isLoggedIn()) return;
    }
    if (what == QLatin1String("ranked")) openPage(kRanked);
    else if (what == QLatin1String("casual")) openPage(kCasual);
    else if (what == QLatin1String("lobby")) openPage(kLobby);
    else if (what == QLatin1String("koth") || what == QLatin1String("practice")) {
        openPage(kLobby);
        auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
        if (lobby && !lobby->inLobby()) QTimer::singleShot(0, lobby, [lobby, what] { lobby->openCreate(what); });
    }
}

// a row of SETTINGS that leads elsewhere
void MainWindow::openFromSettings(const QString& what) {
    if (what == QLatin1String("controls")) openPage(kControls);
    else if (what == QLatin1String("build")) openPage(kBuild);
    else if (what == QLatin1String("support")) openPage(kSupport);
    else if (what == QLatin1String("account")) onAccountButton();
    else if (what == QLatin1String("update")) {
        if (!update_.isEmpty()) showUpdateDialog(false);
        else showNotice(server_->isOnline() ? tr("Project 3DO %1 is the newest release the server knows.").arg(QStringLiteral(MK3D_LAUNCHER_VERSION))
                                            : tr("Not connected: the server names a newer release once the launcher is."), false);
    }
}

void MainWindow::onAccountButton() {
    if (server_->isLoggedIn()) {
        const bool inMatch = controller_->inMatch();
        overlay::askChoice(this, tr("Signed in as %1").arg(server_->accountName()),
                           {inMatch ? tr("Sign out (after the match)") : tr("Sign out"), tr("Stay signed in")}, 1,
                           [this](int choice) {
                               if (choice != 0 || controller_->inMatch()) return;
                               server_->logout();
                               cfg::set(QStringLiteral("account/token"), QString());
                           });
        return;
    }
    if (!server_->isOnline()) {
        connectServer();
        showNotice(tr("Connecting to %1...").arg(cfg::serverAddress()), false);
        return;
    }
    openAccountDialog(false);
}

// a launcher that never signed in on this PC opens the account window by itself the first time it is connected in a
// run, to make one; not for the command line's sign-in or the development runs that open with a task
void MainWindow::askForAccount() {
    if (askedForAccount_ || !opts_.user.isEmpty() || opts_.localTest || !opts_.extractImage.isEmpty()) return;
    if (server_->state() != ServerClient::State::Online) return;
    if (!cfg::get(QStringLiteral("account/token")).toString().isEmpty() ||
        !cfg::get(QStringLiteral("account/name")).toString().isEmpty())
        return;
    askedForAccount_ = true;
    applog::write(QStringLiteral("account: none on this PC yet, asking for one"));
    openAccountDialog(true);
}

void MainWindow::openAccountDialog(bool firstTime) {
    LoginDialog dlg(server_, cfg::get(QStringLiteral("account/name")).toString(), this);
    if (firstTime) dlg.askForNewAccount();
    winutil::useDarkTitleBar(&dlg);
    if (dlg.exec() == QDialog::Accepted) {
        cfg::set(QStringLiteral("account/remember"), dlg.remember());
        cfg::set(QStringLiteral("account/name"), dlg.name());
        cfg::set(QStringLiteral("account/token"), dlg.remember() ? server_->account().value(QStringLiteral("token")).toString()
                                                                 : QString());
    }
}

void MainWindow::snap(const QString& name) {
    QDir().mkpath(opts_.snapDir);
    const QString path = QDir(opts_.snapDir).filePath(name + QStringLiteral(".png"));
    const QWidget* nav = findChild<QWidget*>(QStringLiteral("NavBar"));
    applog::write(QStringLiteral("snap: %1 %2 (window %3x%4, at least %5 wide, the tab row %6)")
                      .arg(path, grab().save(path) ? QStringLiteral("saved") : QStringLiteral("failed"))
                      .arg(width()).arg(height()).arg(minimumWidth()).arg(nav ? nav->minimumSizeHint().width() : 0));
}

// development: what the Create lobby window offers against this server (as it opens, then as the Online Practice
// window), then the leaderboard's pictures in both orders
void MainWindow::snapCreateLobby() {
    const Game* g = GameData::instance().game(gameId_);
    if (!g) return;
    auto* dlg = new CreateLobbyDialog(*g, tr("%1's lobby").arg(server_->accountName()),
                                      server_->serverHas(QStringLiteral("koth")), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    dlg->show();
    const auto save = [this, dlg](const QString& name) {
        QDir().mkpath(opts_.snapDir);
        const QString path = QDir(opts_.snapDir).filePath(name + QStringLiteral(".png"));
        applog::write(QStringLiteral("snap: %1 %2").arg(path, dlg->grab().save(path) ? QStringLiteral("saved")
                                                                                     : QStringLiteral("failed")));
    };
    QTimer::singleShot(400, dlg, [this, dlg, save, g] {
        save(QStringLiteral("create-lobby"));
        dlg->preset(*g, QStringLiteral("practice"));
        QTimer::singleShot(400, dlg, [this, dlg, save] {
            save(QStringLiteral("create-lobby-practice"));
            dlg->close();
            selectPage(kLeaderboard);
            if (auto* board = qobject_cast<LeaderboardPage*>(pages_[kLeaderboard])) board->refresh();
        });
    });
}

void MainWindow::onServerMessage(const QJsonObject& msg) {
    const QString type = msg.value(QStringLiteral("type")).toString();
    if (!opts_.lobby.isEmpty()) cliLobbyMessage(msg);
    // --snap-dir: the lobby each time what it shows changes (the line, the king, a rating), the leaderboard by Elo and
    // then by Respect Points
    if (!opts_.snapDir.isEmpty() && snaps_ < 60) {
        if (type == QLatin1String("lobby")) {
            const QJsonObject lb = msg.value(QStringLiteral("lobby")).toObject();
            QStringList key{lb.value(QStringLiteral("state")).toString(), lb.value(QStringLiteral("king")).toString(),
                            lb.value(QStringLiteral("rating")).toObject().value(QStringLiteral("match")).toString()};
            for (const auto& v : lb.value(QStringLiteral("members")).toArray()) {
                const QJsonObject m = v.toObject();
                key << QStringLiteral("%1/%2/%3/%4").arg(m.value(QStringLiteral("name")).toString())
                           .arg(int(m.value(QStringLiteral("spectator")).toBool()))
                           .arg(m.value(QStringLiteral("line")).toInt())
                           .arg(int(m.value(QStringLiteral("ready")).toBool()));
            }
            if (key.join(QLatin1Char('|')) != snapKey_) {
                snapKey_ = key.join(QLatin1Char('|'));
                const QString name = QStringLiteral("lobby-%1").arg(++snaps_, 2, 10, QLatin1Char('0'));
                QTimer::singleShot(400, this, [this, name] { snap(name); });
            }
        } else if (type == QLatin1String("leaderboard") && stack_->currentIndex() == kLeaderboard) {
            const QString by = msg.value(QStringLiteral("by")).toString(QStringLiteral("elo"));
            ++snaps_;
            QTimer::singleShot(400, this, [this, by] {
                snap(QStringLiteral("leaderboard-") + by);
                if (by == QLatin1String("elo"))
                    if (auto* board = qobject_cast<LeaderboardPage*>(pages_[kLeaderboard])) board->setOrder(QStringLiteral("respect"));
            });
        }
    }
    if (type == QLatin1String("welcome") && msg.contains(QStringLiteral("update")))
        offerUpdate(msg.value(QStringLiteral("update")), false);
    else if (type == QLatin1String("update"))
        offerUpdate(msg, false);
    else if (type == QLatin1String("error") && msg.value(QStringLiteral("code")).toString() == QLatin1String("client_outdated"))
        offerUpdate(msg.value(QStringLiteral("update")), true);
    if (type == QLatin1String("profile") && msg.value(QStringLiteral("name")).toString() == server_->accountName()) {
        stats_ = msg.value(QStringLiteral("stats")).toObject();
        updatePlayerCard();
    }
    if (type == QLatin1String("online")) {
        online_ = msg;
        updateFooter();
    } else if (type == QLatin1String("welcome")) {
        online_ = QJsonObject{{QStringLiteral("count"), msg.value(QStringLiteral("online"))}};
        updateFooter();
        const QString motd = msg.value(QStringLiteral("motd")).toString();
        if (!motd.isEmpty()) {
            home_->setNews(motd);
            showNotice(motd, false);
        }
        server_->send({{QStringLiteral("type"), QStringLiteral("online")}});
    } else if (type == QLatin1String("notice")) {
        home_->setNews(msg.value(QStringLiteral("text")).toString());
        showNotice(msg.value(QStringLiteral("text")).toString(), msg.value(QStringLiteral("level")).toString() == QLatin1String("warn"));
    } else if (cliLoginId_ >= 0 && msg.value(QStringLiteral("id")).toInt(-2) == cliLoginId_) {
        cliLoginId_ = -1;
        if (type == QLatin1String("error")) {
            const QString code = msg.value(QStringLiteral("code")).toString();
            applog::write(QStringLiteral("cli: login failed: %1").arg(code));
            if (code == QLatin1String("name_taken") && !cliTriedRegister_) {
                cliTriedRegister_ = true;
                const QString pw = QProcessEnvironment::systemEnvironment().value(opts_.passwordEnv);
                cliLoginId_ = server_->login(opts_.user, pw);
            }
        }
    }
}

void MainWindow::onMatchFound(const QJsonObject& found) {
    // the player's own game shows the match found, the accept and what follows in its online menu (MenuBridge); once
    // it is the way (playerSession), the launcher shows none of it, with the game or without
    if (controller_->playerGameRunning() || controller_->playerSession()) return;
    if (!found.value(QStringLiteral("accept_required")).toBool()) {
        const QString opponent = found.value(QStringLiteral("opponent")).toObject().value(QStringLiteral("name")).toString();
        showNotice(found.contains(QStringLiteral("series")) ? tr("Next match against %1 starting.").arg(opponent)
                                                            : tr("Lobby match starting against %1.").arg(opponent),
                   false);
        if (rematchDialog_) {  // both chose: back to the game for it
            rematchDialog_->close();
            focusGame();
        }
        return;
    }
    const Game* g = GameData::instance().game(found.value(QStringLiteral("game")).toString());
    const GameMode* m = g ? g->mode(found.value(QStringLiteral("mode")).toString()) : nullptr;
    const QueueRequest req = controller_->lastRequest();
    if (matchDialog_) matchDialog_->done(2);
    // ranked: the rank this player searched with (the server's queued reply)
    const QJsonObject queued = controller_->lastQueued();
    const QString rank = found.value(QStringLiteral("ranked")).toBool() && queued.contains(QStringLiteral("title"))
                             ? tr("Your rank: %1 (%2 Elo)").arg(queued.value(QStringLiteral("title")).toString())
                                   .arg(queued.value(QStringLiteral("elo")).toInt())
                             : QString();
    auto* dlg = new MatchFoundDialog(found, g ? g->title : QString(), m ? m->name : QString(),
                                     g ? g->characterName(req.character) : req.character, rank, this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    GamepadNav::keepFromBack(dlg);  // B, an attack button, never declines
    // over the games, and in front again whenever a game window takes the front: a match found the moment the search
    // began pops up before the match's game (or practice) opens its window, which covered it for the rest of its
    // countdown, the controller's A going to the game
    dlg->setWindowFlag(Qt::WindowStaysOnTopHint);
    auto* keepFront = new QTimer(dlg);
    keepFront->setInterval(400);
    connect(keepFront, &QTimer::timeout, dlg, [dlg, pulls = 0]() mutable {
        if (!dlg->isVisible() || winutil::inFront(dlg)) return;
        const bool front = winutil::bringToFront(dlg);
        if (++pulls <= 3)
            applog::write(QStringLiteral("popup: Match found %1 again").arg(front ? QStringLiteral("in front")
                                                                                 : QStringLiteral("not in front")));
    });
    keepFront->start();
    matchDialog_ = dlg;
    connect(dlg, &QDialog::finished, this, [this](int result) {
        if (controller_->phase() != MatchController::Phase::Found) return;
        if (result == QDialog::Accepted) {
            controller_->accept();
            focusGame();  // the match comes to the game: no switching back to it
        } else if (result == QDialog::Rejected) {
            controller_->decline();
        }
    });
    if (opts_.autoAcceptSeconds >= 0)
        QTimer::singleShot(opts_.autoAcceptSeconds * 1000, dlg, [dlg] { dlg->accept(); });
    // heard over the game the player waits in (tools/py/make_chime.py)
    if (cfg::matchSound())
        applog::write(winutil::playWav(QStringLiteral(":/sounds/match-found.wav"))
                          ? QStringLiteral("sound: match found chime")
                          : QStringLiteral("sound: the match found chime could not play"));
    popUp(dlg);  // over the game the player waits in
    alertTaskbar();
}

void MainWindow::onKasualSeries(const QJsonObject& series, const QString& title, const QString& score,
                                const QString& info, bool canChoose) {
    const QString state = series.value(QStringLiteral("state")).toString();
    // the choice is made in the game, on its after-match menu: no prompt over it
    if (state == QLatin1String("between") && (controller_->choiceInGame() || controller_->playerSession())) {
        if (rematchDialog_) rematchDialog_->close();
        return;
    }
    if (state != QLatin1String("between")) {
        if (rematchDialog_) {
            rematchDialog_->close();
            // it ended without a next match (no rematch in time, the other left): the launcher says so, unless
            // single player comes back in front of it (standby)
            if (series.isEmpty() && !controller_->soloRunning()) popUp(this);
        }
        return;
    }
    const QString key = series.value(QStringLiteral("series")).toString() + QLatin1Char('/') +
                        QString::number(series.value(QStringLiteral("played")).toInt());
    // once per match, when the game has played its end (the finisher, a fatality, the winner's pose) and is ready
    if (!rematchDialog_ && rematchShownFor_ != key && controller_->phase() == MatchController::Phase::Idle) {
        rematchShownFor_ = key;
        auto* dlg = new RematchDialog(this);
        dlg->setAttribute(Qt::WA_DeleteOnClose);
        GamepadNav::keepFromBack(dlg);
        rematchDialog_ = dlg;
        connect(dlg, &RematchDialog::chose, this, [this](const QString& choice) {
            if (choice == QLatin1String("leave")) {
                casual_->leaveSeries();
                if (rematchDialog_) rematchDialog_->close();
            } else {
                casual_->choose(choice);  // the prompt stays, waiting for the other player, until the match starts
            }
        });
        dlg->update(title, score, info, canChoose);
        popUp(dlg);
        alertTaskbar();
        return;
    }
    if (rematchDialog_) rematchDialog_->update(title, score, info, canChoose);
}

bool MainWindow::behindGame() const { return controller_->playerGameRunning(); }

void MainWindow::afterGame(const QString& what, std::function<void()> fn) {
    if (!behindGame()) {
        fn();
        return;
    }
    applog::write(QStringLiteral("popup: %1 waits for the game to close").arg(what));
    afterGame_ << std::move(fn);
}

void MainWindow::alertTaskbar() {
    if (!behindGame()) QApplication::alert(this);
}

void MainWindow::popUp(QWidget* dialog) {
    if (behindGame()) {  // never over the player's game: its own menu says what this would have
        applog::write(QStringLiteral("popup: %1 kept behind the game").arg(dialog->windowTitle()));
        return;
    }
    if (isMinimized()) showNormal();  // a dialog of a minimized window stays hidden
    const bool front = winutil::bringToFront(dialog);
    applog::write(QStringLiteral("popup: %1 %2").arg(dialog->windowTitle(), front ? QStringLiteral("in front")
                                                                                 : QStringLiteral("not in front")));
}

void MainWindow::frontSoloWhenUp() {
    soloFrontTries_ = 0;
    soloFrontTimer_.start();
}

void MainWindow::focusGame() {
    GameProcess* g = controller_->game();
    if (!g || !g->pid()) return;
    const bool front = winutil::bringProcessToFront(g->pid());
    applog::write(QStringLiteral("popup: the game %1").arg(front ? QStringLiteral("in front again")
                                                                 : QStringLiteral("not brought to the front")));
}

void MainWindow::showLobbyOverGame() {
    if (!lobbyEnterPending_) return;
    auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
    if (!lobby || !lobby->inLobby() || !controller_->playerGameRunning()) {  // left already, or the game closed
        lobbyEnterPending_ = false;
        return;
    }
    if (controller_->inMatch()) return;  // a match on, watched in the game: the lobby once it is over (phaseChanged)
    lobbyEnterPending_ = lobbyAside_ = false;
    lobbyOverGame_ = lobbyForGame_ = true;  // before it has the front (changeEvent)
    selectPage(kLobby);
    // restored as it was before it was minimized (maximized stays maximized)
    if (isMinimized()) setWindowState((windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
    const bool front = winutil::bringToFront(this);
    lobby->focusReady();
    applog::write(QStringLiteral("popup: the lobby in front of the game%1")
                      .arg(front ? QString() : QStringLiteral(" (the foreground not given)")));
}

// F1 flips between the two (2.0.18, the owner's "toggle between the launcher and not the launcher as many times as
// you want in lobbies with the F1 key"): pressed in the game it always brings the lobby up, and on after every match
// from then on; pressed on the lobby it always puts it away, the player back in the game and still in the lobby, and
// no more after every match. (2.0.15's F1 was a switch for after every match alone: pressed in the game while on, it
// turned that off and brought nothing up, so F1 seemed to work every other time.)
void MainWindow::lobbyF1(bool onPage) {
    setLobbyPopUps(!onPage);
    applog::write(QStringLiteral("keys: F1 %1, the lobby after every match %2")
                      .arg(onPage ? QStringLiteral("on the lobby") : QStringLiteral("in the game"),
                           onPage ? QStringLiteral("off") : QStringLiteral("on")));
    lobbyEnterPending_ = !onPage;
    if (lobbyEnterPending_) QTimer::singleShot(0, this, &MainWindow::showLobbyOverGame);
    else stepAsideToGame(QStringLiteral("F1, the lobby after every match off"));
}

void MainWindow::setLobbyPopUps(bool on) {
    if (lobbyPopUps_ != on) {
        lobbyPopUps_ = on;
        controller_->menuBridge()->refresh();
    }
    updateLobbyKeys();
}

// the lobby's line for the player's game: the keys back to it, and F1's switch (not Online Practice's: its next match
// starts by itself, the game in front)
void MainWindow::updateLobbyKeys() {
    auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
    if (!lobby) return;
    QString text;
    if (lobby->inLobby() && controller_->playerGameRunning()) {
        const controls::Map m = controls::load();
        const QString b = m.keyboard && !m.keys[controls::B].isEmpty() ? controls::keyName(m.keys[controls::B].first())
                                                                       : QString();
        const QString back = b.isEmpty() || b == QLatin1String("Esc") ? tr("B or Esc") : tr("B, Esc or %1").arg(b);
        if (lobby->lobbyOnly())
            text = tr("%1 puts this page away: back to the game, still in the lobby.").arg(back);
        else if (lobbyPopUps_)
            text = tr("This page after every match: ON, the launcher stays open. %1 minimizes it until the next match is "
                      "over; F1 minimizes it and turns it off.")
                       .arg(back);
        else
            text = tr("This page after every match: OFF. %1 or F1 puts it away; F1 in the game brings it up and turns "
                      "it on.")
                       .arg(back);
    }
    lobby->setGameKeys(text);
}

// the game in front first (the launcher has the foreground to hand over), then the launcher minimized behind it, or
// left open there (staysOpen) unless the player asked
void MainWindow::stepAsideToGame(const QString& why, bool asked) {
    lobbyOverGame_ = false;
    if (!controller_->playerGameRunning() || isMinimized()) return;
    focusGame();
    putAway(asked);
    applog::write(QStringLiteral("popup: %1: the launcher %2 behind the game")
                      .arg(why, lobbyAside_ ? QStringLiteral("open") : QStringLiteral("minimized")));
}

bool MainWindow::staysOpen() const {
    const auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
    return lobbyPopUps_ && lobby && lobby->inLobby() && !lobby->lobbyOnly();
}

void MainWindow::putAway(bool asked) {
    lobbyAside_ = !asked && staysOpen() && !isMinimized();
    if (!lobbyAside_ && !isMinimized()) showMinimized();
}

// A match on, the launcher left open: the window Windows goes to when the game's closes, as it does when the game
// starts again for a match (a side mode's, MatchController::matchGame), and the new one may come up without the front.
// Only ever taken from the launcher's own window, and once for each game: a player who goes to the launcher, or to
// another program, during the match is left there.
void MainWindow::keepGameFront() {
    if (!controller_->inMatch() || !lobbyAside_) {
        gameFrontTimer_.stop();
        return;
    }
    const GameProcess* g = controller_->playerGameRunning() ? controller_->game() : nullptr;
    const qint64 pid = g ? g->pid() : 0;
    if (!pid || pid == gameFrontPid_) return;
    if (winutil::processInFront(pid)) {
        gameFrontPid_ = pid;
    } else if (winutil::inFront(this) && winutil::processHasWindow(pid)) {
        if (++gameFrontTries_ > 40) gameFrontTimer_.stop();  // Windows will not have it
        else focusGame();
    }
}

// F1's setting on, and the player goes to the launcher with no match on (a click on it left open behind the game, or
// restored after they minimized it): its lobby is up over the game as F1 brings it, the controller's too, and the next
// match puts the game in front of it. In a match it stays aside, and the controller the game's.
void MainWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() != QEvent::ActivationChange && event->type() != QEvent::WindowStateChange) return;
    if (!lobbyPopUps_ || lobbyOverGame_ || !isActiveWindow() || controller_->inMatch() || !staysOpen() || !lobbyShown())
        return;
    lobbyAside_ = false;
    lobbyOverGame_ = lobbyForGame_ = true;
    applog::write(QStringLiteral("popup: the player went to the launcher's lobby"));
}

bool MainWindow::lobbyHasPad() const { return lobbyShown() && !lobbyAside_; }

bool MainWindow::lobbyShown() const {
    if (!stack_ || stack_->currentIndex() != kLobby || isMinimized() || !controller_->playerGameRunning()) return false;
    const auto* lobby = qobject_cast<LobbyPage*>(pages_[kLobby]);
    return lobby && lobby->inLobby();
}

namespace {
// a box the keyboard types into: its letters are text, never a button
bool TakesText(const QObject* o) {
    if (const auto* e = qobject_cast<const QLineEdit*>(o)) return !e->isReadOnly();
    if (const auto* e = qobject_cast<const QTextEdit*>(o)) return !e->isReadOnly();
    if (const auto* e = qobject_cast<const QPlainTextEdit*>(o)) return !e->isReadOnly();
    if (const auto* c = qobject_cast<const QComboBox*>(o)) return c->isEditable();
    if (const auto* r = qobject_cast<const Row*>(o)) return r->takesText();  // the lobby's chat, typed in its row
    return qobject_cast<const QAbstractSpinBox*>(o) != nullptr;
}
}  // namespace

// The lobby up over the player's game (2.0.12): the key the games' controls make B (L unless changed in CONTROLS) is
// B here too, back to the game and still in the lobby, as the controller's B and Esc: the owner's "if you press L in
// game on your keyboard it doesn't show up the launcher lobby all the launcher it just minimizes it". Taken before the
// widget with the focus gets it (a list would look for an item with that letter), but never from typing (an
// on-screen keyboard is an overlay that types what is pressed; the chat is typed in its row; a text box) nor when the
// keyboard does not play in the games. The game reads its keys only while its own window is in front (the runtime's
// MergeKeyboard), so the press is the launcher's alone.
// F1 there puts it away, and it comes up no more after every match (F1 in the game brings it up again: lobbyF1).
bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (event->type() == QEvent::KeyPress && lobbyShown()) {
        const auto* key = static_cast<const QKeyEvent*>(event);
        const auto* w = qobject_cast<const QWidget*>(watched);
        if (key->key() == Qt::Key_F1 && w && w->window() == this && !key->isAutoRepeat() && !GamepadNav::scopeIn(this)) {
            lobbyF1(true);
            return true;
        }
    }
    if (event->type() == QEvent::KeyPress && lobbyForGame_ && lobbyShown()) {
        const auto* key = static_cast<const QKeyEvent*>(event);
        const auto* w = qobject_cast<const QWidget*>(watched);
        if (w && w->window() == this && !key->isAutoRepeat() && !GamepadNav::scopeIn(this) && !TakesText(w)) {
            const int vk = controls::keyFromEvent(key);
            const controls::Map m = controls::load();
            if (vk && m.keyboard && m.keys[controls::B].contains(vk)) {
                applog::write(QStringLiteral("keys: %1, the games' B, on the lobby").arg(controls::keyName(vk)));
                goBack();
                return true;
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

// once a run (LATER leaves the footer's button to come back to it), every time when this launcher is too old for the
// server; --auto-update installs it without asking (tests)
void MainWindow::offerUpdate(const QJsonValue& value, bool required) {
    const QJsonObject release = Updater::usable(value);
    if (release.isEmpty()) return;
    const QString version = release.value(QStringLiteral("version")).toString();
    applog::write(QStringLiteral("update: %1 offered%2").arg(version, required ? QStringLiteral(", needed to play online") : QString()));
    update_ = release;
    prompts_->setUpdate(tr("UPDATE TO %1").arg(version));
    settings_->setUpdateText(tr("UPDATE TO %1").arg(version));
    home_->setNews(tr("Project 3DO %1 is out: UPDATE, at the bottom left, or OPTIONS.").arg(version));
    updateButton_->setText(tr("UPDATE TO %1").arg(version));
    updateButton_->show();
    if (updater_->busy()) return;
    if (opts_.autoUpdate && Updater::blocker().isEmpty()) {
        startUpdate();
        return;
    }
    if (updateDialog_ || (updateDismissed_ == version && !required)) return;
    if (!gamesBusy().isEmpty()) {  // not over a match or a game: once it is over
        offerPending_ = true;
        offerRequired_ = offerRequired_ || required;
        return;
    }
    showUpdateDialog(required);
}

QString MainWindow::gamesBusy() const {
    if (behindGame()) return tr("you close the game");
    if (controller_->soloRunning()) return tr("you close your single-player game (Single player, Close the game)");
    if (controller_->phase() != MatchController::Phase::Idle) return tr("this is over: %1").arg(controller_->phaseText());
    if (build_->busy()) return tr("Build game is done");
    if (controller_->preparingCode()) return tr("the games are prepared for this version");
    return {};
}

void MainWindow::showUpdateDialog(bool required) {
    if (updateDialog_) {
        popUp(updateDialog_);
        return;
    }
    auto* dlg = new UpdateDialog(update_, required, Updater::blocker(), this);
    dlg->setAttribute(Qt::WA_DeleteOnClose);
    updateDialog_ = dlg;
    connect(dlg, &UpdateDialog::updateNow, this, &MainWindow::startUpdate);
    connect(dlg, &UpdateDialog::cancelRequested, this, [this] {
        installPending_ = false;
        updater_->cancel();
    });
    connect(dlg, &QDialog::rejected, this, [this] {
        updateDismissed_ = update_.value(QStringLiteral("version")).toString();
        installPending_ = false;
        updater_->cancel();  // closed while it downloaded: nothing installed
    });
    popUp(dlg);
    alertTaskbar();
}

void MainWindow::startUpdate() {
    if (updater_->busy() || update_.isEmpty()) return;
    updater_->start(update_);
}

// The downloaded release goes in once nothing uses the games' files: no match, search or watched match under way and
// no single-player game open (the game waiting at its hold point for a match closes first). Then the new launcher
// starts and this one closes (Updater::installed).
void MainWindow::installUpdateWhenFree() {
    if (!updater_->busy()) {
        installPending_ = false;
        return;
    }
    if (const QString busy = gamesBusy(); !busy.isEmpty()) {
        installPending_ = true;
        if (updateDialog_) updateDialog_->setWaiting(tr("Downloaded. It goes in once %1.").arg(busy));
        return;
    }
    installPending_ = false;
    controller_->shutdown();
    updater_->install();
}

void MainWindow::showNotice(const QString& text, bool warn) {
    if (!setupMode_) {  // the new layout: a toast over the prompt bar
        toast_->setBottom(theme::px(20));
        toast_->say(text, warn);
        noticeTimer_.start(qBound(6000, int(text.size()) * 90, 20000));
        return;
    }
    notice_->setText(text);
    notice_->setStyleSheet(warn ? QStringLiteral("background:#5A0911; color:#FFFFFF; padding:8px 24px; font-weight:600;")
                                : QStringLiteral("background:#1C1C22; color:#F0E6D8; padding:8px 24px; border-bottom:1px solid #8E0E1C;"));
    notice_->show();
    noticeTimer_.start(20000);
}

void MainWindow::cliLogin() {
    if (opts_.user.isEmpty() || server_->isLoggedIn() || cliLoginId_ >= 0) return;
    const QString pw = QProcessEnvironment::systemEnvironment().value(opts_.passwordEnv);
    if (pw.isEmpty()) {
        applog::write(QStringLiteral("cli: %1 is not set; not signing in").arg(opts_.passwordEnv));
        return;
    }
    cliTriedRegister_ = !opts_.registerAccount;
    cliLoginId_ = opts_.registerAccount ? server_->registerAccount(opts_.user, pw) : server_->login(opts_.user, pw);
    applog::write(QStringLiteral("cli: signing in as %1").arg(opts_.user));
}

void MainWindow::cliQueue() {
    if (opts_.queue.isEmpty() || cliQueued_ || !server_->isLoggedIn()) return;
    if (opts_.solo && !controller_->soloRunning()) {  // standby: single player first, then the search beside it
        QString err;
        if (!controller_->startSolo(gameId_, &err)) applog::write(QStringLiteral("cli: single player: %1").arg(err));
    }
    cliQueued_ = true;
    QueuePage* page = opts_.queue == QLatin1String("ranked") ? ranked_ : casual_;
    selectPage(opts_.queue == QLatin1String("ranked") ? kRanked : kCasual);
    applog::write(QStringLiteral("cli: queueing %1 %2 %3").arg(opts_.queue, gameId_, opts_.mode));
    page->startSearch(opts_.mode, opts_.character);
    if (opts_.cancelSearchSeconds >= 0)
        QTimer::singleShot(opts_.cancelSearchSeconds * 1000, this, [this] {
            applog::write(QStringLiteral("cli: cancelling the search"));
            controller_->cancelSearch();
        });
}

// --lobby host: create the lobby; --lobby join: look for it by name until it is there, then join; both mark themselves
// ready once two are in, and the host starts the match once both are ready (one match); --lobby watch: join it as a
// spectator, whose game plays the lobby's matches
void MainWindow::cliLobby() {
    if (opts_.lobby.isEmpty() || cliLobbyBegun_ || !server_->isLoggedIn()) return;
    cliLobbyBegun_ = true;
    selectPage(kLobby);
    const QString name = opts_.lobbyName.isEmpty() ? QStringLiteral("e2e lobby") : opts_.lobbyName;
    const QString mode = opts_.mode.isEmpty() ? QStringLiteral("kombat") : opts_.mode;
    if (opts_.lobby == QLatin1String("host")) {
        applog::write(QStringLiteral("cli: creating %1lobby \"%2\" for %3 %4")
                          .arg(opts_.koth ? QStringLiteral("King of the Hill ") : QString(), name, gameId_, mode));
        QJsonObject create{{QStringLiteral("type"), QStringLiteral("lobby_create")},
                           {QStringLiteral("name"), name},
                           {QStringLiteral("game"), gameId_},
                           {QStringLiteral("mode"), mode},
                           {QStringLiteral("password"), QString()},
                           {QStringLiteral("rounds"), 3},
                           {QStringLiteral("region"), cfg::region()},
                           {QStringLiteral("character"), opts_.character},
                           {QStringLiteral("death_traps"), cfg::deathTraps()}};
        if (opts_.koth) create.insert(QStringLiteral("koth"), true);
        if (opts_.duel) create.insert(QStringLiteral("duel"), true);
        server_->send(create);
        return;
    }
    applog::write(QStringLiteral("cli: looking for lobby \"%1\"").arg(name));
    cliLobbyPoll_ = new QTimer(this);
    connect(cliLobbyPoll_, &QTimer::timeout, this, [this] {
        // --lobby-code-file: the host's code, joined by the code (a lobby the list leaves out)
        if (!opts_.lobbyCodeFile.isEmpty()) {
            QFile f(opts_.lobbyCodeFile);
            const QString code = f.open(QIODevice::ReadOnly) ? QString::fromLatin1(f.readAll()).trimmed() : QString();
            if (code.isEmpty() || cliLobbyJoined_) return;
            cliLobbyJoined_ = true;
            cliLobbyPoll_->stop();
            const bool watch = opts_.lobby == QLatin1String("watch");
            applog::write(QStringLiteral("cli: %1 lobby %2 by its code").arg(watch ? QStringLiteral("watching") : QStringLiteral("joining"), code));
            server_->send({{QStringLiteral("type"), QStringLiteral("lobby_join")},
                           {QStringLiteral("lobby"), code},
                           {QStringLiteral("password"), QString()},
                           {QStringLiteral("character"), opts_.character},
                           {QStringLiteral("spectate"), watch}});
            return;
        }
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_list")}, {QStringLiteral("game"), gameId_}});
    });
    cliLobbyPoll_->start(1000);
}

void MainWindow::cliLobbyMessage(const QJsonObject& msg) {
    const QString type = msg.value(QStringLiteral("type")).toString();
    const QString name = opts_.lobbyName.isEmpty() ? QStringLiteral("e2e lobby") : opts_.lobbyName;
    const bool watch = opts_.lobby == QLatin1String("watch");
    if (type == QLatin1String("lobbies") && (opts_.lobby == QLatin1String("join") || watch) && !cliLobbyJoined_) {
        for (const auto& v : msg.value(QStringLiteral("lobbies")).toArray()) {
            const QJsonObject lb = v.toObject();
            // King of the Hill: a lobby whose places are taken has a line to wait in
            if (lb.value(QStringLiteral("name")).toString() != name ||
                (!watch && !lb.value(QStringLiteral("koth")).toBool() &&
                 lb.value(QStringLiteral("state")).toString() != QLatin1String("open")))
                continue;
            cliLobbyJoined_ = true;
            if (cliLobbyPoll_) cliLobbyPoll_->stop();
            const QString code = lb.value(QStringLiteral("id")).toString();
            applog::write(QStringLiteral("cli: %1 lobby %2").arg(watch ? QStringLiteral("watching") : QStringLiteral("joining"), code));
            server_->send({{QStringLiteral("type"), QStringLiteral("lobby_join")},
                           {QStringLiteral("lobby"), code},
                           {QStringLiteral("password"), QString()},
                           {QStringLiteral("character"), opts_.character},
                           {QStringLiteral("spectate"), watch}});
            break;
        }
        return;
    }
    if (type != QLatin1String("lobby")) return;
    cliLastLobby_ = msg;
    const QJsonObject lobby = msg.value(QStringLiteral("lobby")).toObject();
    if (opts_.lobby == QLatin1String("host") && !opts_.lobbyCodeFile.isEmpty() && !cliLobbyCodeWritten_) {
        cliLobbyCodeWritten_ = true;
        QFile f(opts_.lobbyCodeFile);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(lobby.value(QStringLiteral("id")).toString().toLatin1());
        applog::write(QStringLiteral("cli: lobby code %1 in %2").arg(lobby.value(QStringLiteral("id")).toString(), opts_.lobbyCodeFile));
    }
    // --rate: a spectator of a King of the Hill match rates its winner, as a player would once their game has shown
    // the match's end (the launcher in front again)
    const QJsonObject rating = lobby.value(QStringLiteral("rating")).toObject();
    if (opts_.rate >= 0 && !rating.isEmpty() && rating.value(QStringLiteral("match")).toString() != cliRatedMatch_ &&
        rating.value(QStringLiteral("raters")).toArray().contains(server_->accountName()) &&
        !rating.value(QStringLiteral("rated")).toArray().contains(server_->accountName()) && !controller_->inMatch()) {
        cliRatedMatch_ = rating.value(QStringLiteral("match")).toString();
        applog::write(QStringLiteral("cli: rating %1's win %2").arg(rating.value(QStringLiteral("winner")).toString())
                          .arg(opts_.rate));
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_rate")}, {QStringLiteral("match"), cliRatedMatch_},
                       {QStringLiteral("score"), opts_.rate}});
    }
    if (watch) return;  // a spectator never readies
    QJsonArray members;  // the players: spectators neither ready nor play
    bool mePlaying = false;  // King of the Hill: one waiting in line readies once it is their turn
    for (const auto& v : lobby.value(QStringLiteral("members")).toArray()) {
        if (v.toObject().value(QStringLiteral("spectator")).toBool()) continue;
        members.append(v);
        mePlaying = mePlaying || v.toObject().value(QStringLiteral("name")).toString() == server_->accountName();
    }
    if (lobby.value(QStringLiteral("state")).toString() == QLatin1String("in_match")) {
        // --leave-lobby-in-match: out that many seconds into the first match, which is still under way
        if (opts_.leaveLobbyInMatch > 0 && !cliLobbyInMatch_ && !cliLobbyLeft_ && cliLobbyDone_ == 0) {
            const QString id = lobby.value(QStringLiteral("id")).toString();
            QTimer::singleShot(opts_.leaveLobbyInMatch * 1000, this, [this, id] {
                if (cliLobbyLeft_ || !cliLobbyInMatch_) return;
                cliLobbyLeft_ = true;
                applog::write(QStringLiteral("cli: leaving lobby %1 in its match").arg(id));
                controller_->stopWatching();
                server_->send({{QStringLiteral("type"), QStringLiteral("lobby_leave")}});
            });
        }
        cliLobbyInMatch_ = true;
        return;
    }
    if (cliLobbyInMatch_) {  // the lobby is open again: that match is over
        cliLobbyInMatch_ = false;
        cliLobbyDone_++;
        applog::write(QStringLiteral("cli: lobby match %1 of %2 over").arg(cliLobbyDone_).arg(opts_.lobbyMatches));
    }
    // --leave-lobby: out as soon as the last match is over, while the game may still play its end
    if (opts_.leaveLobby && cliLobbyDone_ >= opts_.lobbyMatches && !cliLobbyLeft_) {
        cliLobbyLeft_ = true;
        applog::write(QStringLiteral("cli: leaving lobby %1").arg(lobby.value(QStringLiteral("id")).toString()));
        controller_->stopWatching();
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_leave")}});
        return;
    }
    if (members.size() < 2 || !mePlaying || cliLobbyDone_ >= opts_.lobbyMatches) return;
    if (controller_->phase() != MatchController::Phase::Idle) return;  // the game still plays the last match's end
    bool all_ready = true, me_ready = false;
    for (const auto& v : members) {
        const QJsonObject m = v.toObject();
        const bool ready = m.value(QStringLiteral("ready")).toBool();
        all_ready = all_ready && ready;
        if (m.value(QStringLiteral("name")).toString() == server_->accountName()) me_ready = ready;
    }
    if (!me_ready && cliLobbyReadyFor_ != cliLobbyDone_) {
        cliLobbyReadyFor_ = cliLobbyDone_;
        applog::write(QStringLiteral("cli: ready in lobby %1").arg(lobby.value(QStringLiteral("id")).toString()));
        server_->send({{QStringLiteral("type"), QStringLiteral("lobby_ready")}, {QStringLiteral("ready"), true},
                       {QStringLiteral("delay"), cfg::inputDelay()}, {QStringLiteral("relay"), cfg::hideIp()},
                       {QStringLiteral("hide_always"), cfg::hideIpAlways()}});
    }
    // both ready: the server starts the match after its countdown
    if (opts_.lobby == QLatin1String("host") && all_ready && cliLobbyStarts_ == cliLobbyDone_) {
        cliLobbyStarts_++;
        applog::write(QStringLiteral("cli: both ready, the lobby's match %1 counts down").arg(cliLobbyStarts_));
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    controller_->shutdown();
    server_->disconnectFromServer();
    event->accept();
}
