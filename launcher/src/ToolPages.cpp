#include "ToolPages.h"

#include <QCheckBox>
#include <QCryptographicHash>
#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QStorageInfo>
#include <QThread>
#include <QVBoxLayout>

#include "AppPaths.h"
#include "GameData.h"
#include "Rows.h"
#include "GameProcess.h"
#include "ServerClient.h"
#include "Upnp.h"
#include "WinUtil.h"

namespace {
QString native(const QString& p) { return QDir::toNativeSeparators(p); }

QString humanBytes(qint64 b) {
    if (b >= (qint64(1) << 30)) return QStringLiteral("%1 GB").arg(double(b) / double(qint64(1) << 30), 0, 'f', 2);
    if (b >= (1 << 20)) return QStringLiteral("%1 MB").arg(double(b) / double(1 << 20), 0, 'f', 1);
    return QStringLiteral("%1 KB").arg(b / 1024);
}

QWidget* pathRow(QLineEdit* edit, QPushButton* browse) {
    auto* w = new QWidget;
    auto* h = new QHBoxLayout(w);
    h->setContentsMargins(0, 0, 0, 0);
    h->addWidget(edit, 1);
    h->addWidget(browse);
    return w;
}
}  // namespace

// --- BuildPage -------------------------------------------------------------------------------------

BuildPage::BuildPage(QWidget* parent) : Page(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(28, 20, 28, 16);
    root->setSpacing(14);
    root->addWidget(ui::pageHeader(tr("Build game"),
                                   tr("The game is built on your PC from your own disc: the disc image is "
                                      "extracted into the game's assets folder, then the first launch compiles "
                                      "the game's code library. Nothing from the game is downloaded.")));
    // the owner (2026-12-08): the build screen says a player needs their own legally owned copy of the game
    auto* ownCopy = ui::label(tr("You need your own legally owned copy of the game: everything of the game is built "
                                 "from your own disc."), "OwnCopy");
    ownCopy->setWordWrap(true);
    root->addWidget(ownCopy);
    auto* columns = new QHBoxLayout;
    columns->setSpacing(16);
    root->addLayout(columns);

    QVBoxLayout* info = nullptr;
    columns->addWidget(ui::card(tr("Game"), &info), 1);
    gameTitle_ = ui::label(QString(), "Big");
    folderInfo_ = ui::label(QString(), "Muted");
    assetsInfo_ = ui::label(QString(), "Muted");
    exeInfo_ = ui::label(QString(), "Muted");
    for (QLabel* l : {folderInfo_, assetsInfo_, exeInfo_}) {
        l->setWordWrap(true);
        l->setTextInteractionFlags(Qt::TextSelectableByMouse);
    }
    info->addWidget(gameTitle_);
    info->addWidget(folderInfo_);
    info->addWidget(assetsInfo_);
    info->addWidget(exeInfo_);
    info->addStretch();

    QVBoxLayout* steps = nullptr;
    columns->addWidget(ui::card(tr("Steps"), &steps), 1);
    steps->addWidget(ui::label(tr("1. The disc image of your own copy (.iso or .xiso.iso)"), "Muted"));
    image_ = new QLineEdit;
    image_->setPlaceholderText(tr("path to your disc image"));
    browse_ = new QPushButton(tr("Browse..."));
    steps->addWidget(pathRow(image_, browse_));
    extract_ = new QPushButton(tr("EXTRACT AND BUILD"));
    extract_->setObjectName(QStringLiteral("Primary"));
    steps->addWidget(extract_);
    auto* compileNote = ui::label(tr("2. The game then starts once and prepares its code for this PC (a few "
                                     "minutes). When it says the game is ready, choose Exit. Again, by hand:"), "Muted");
    compileNote->setWordWrap(true);
    steps->addWidget(compileNote);
    compile_ = new QPushButton(tr("Launch once to compile"));
    steps->addWidget(compile_);
    cancel_ = new QPushButton(tr("Cancel"));
    cancel_->setEnabled(false);
    steps->addWidget(cancel_, 0, Qt::AlignRight);
    steps->addStretch();

    progress_ = new QProgressBar;
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    progress_->setFormat(QStringLiteral("%p%"));
    root->addWidget(progress_);
    log_ = new LogView;
    root->addWidget(log_, 1);

    connect(browse_, &QPushButton::clicked, this, [this] {
        const QString f = QFileDialog::getOpenFileName(this, tr("Disc image"), image_->text(),
                                                       tr("Xbox disc images (*.iso *.xiso);;All files (*)"));
        if (!f.isEmpty()) {
            image_->setText(native(f));
            cfg::set(QStringLiteral("games/%1/image").arg(gameId_), f);
        }
    });
    connect(extract_, &QPushButton::clicked, this, &BuildPage::startExtract);
    connect(compile_, &QPushButton::clicked, this, &BuildPage::compileFirstLaunch);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        stop_ = true;
        if (firstRun_) firstRun_->kill();
    });
    progressTimer_.setInterval(500);
    connect(&progressTimer_, &QTimer::timeout, this, &BuildPage::updateProgress);
}

BuildPage::~BuildPage() {
    stop_ = true;
    if (worker_) worker_->wait();
}

void BuildPage::extractImage(const QString& path) {
    image_->setText(native(path));
    startExtract();
}

void BuildPage::setGame(const QString& gameId) {
    if (step_ != Step::Idle) return;  // keep the running build's game
    Page::setGame(gameId);
    image_->setText(native(cfg::get(QStringLiteral("games/%1/image").arg(gameId)).toString()));
    refreshInfo();
}

void BuildPage::refreshInfo() {
    const Game* g = GameData::instance().game(gameId_);
    if (!g) return;
    gameTitle_->setText(g->title);
    const QString folder = cfg::gameFolder(gameId_);
    const QString assets = QDir(folder).filePath(QStringLiteral("assets"));
    folderInfo_->setText(tr("%1 (%2), title ID %3\nGame folder: %4").arg(g->title, g->edition, g->titleId, native(folder)));
    if (QFileInfo::exists(QDir(assets).filePath(QStringLiteral("default.xbe"))))
        assetsInfo_->setText(tr("Assets: %1 (default.xbe present)").arg(native(assets)));
    else
        assetsInfo_->setText(tr("Assets: %1 (not extracted yet)").arg(native(assets)));
    const QFileInfo exe(cfg::gameExe(gameId_));
    const bool built = QFileInfo::exists(exe.dir().filePath(exe.completeBaseName() + QStringLiteral(".dll")));
    if (!exe.exists())
        exeInfo_->setText(tr("Executable: %1 (missing)").arg(native(exe.filePath())));
    else
        exeInfo_->setText(tr("Executable: %1\nGame code: %2").arg(native(exe.filePath()),
                                                                built ? tr("built") : tr("not built yet (the first start builds it)")));
}

void BuildPage::setBusy(bool busy) {
    extract_->setEnabled(!busy);
    compile_->setEnabled(!busy);
    browse_->setEnabled(!busy);
    image_->setEnabled(!busy);
    cancel_->setEnabled(busy);
    emit busyChanged(busy);
}

void BuildPage::runWorker(std::function<void()> work, std::function<void()> done) {
    worker_ = QThread::create(std::move(work));
    worker_->setParent(this);
    connect(worker_, &QThread::finished, this, [this, done] {
        worker_->deleteLater();
        worker_ = nullptr;
        done();
    });
    worker_->start();
}

void BuildPage::finishStep() {
    step_ = Step::Idle;
    setBusy(false);
}

void BuildPage::startExtract() {
    if (step_ != Step::Idle) return;
    imagePath_ = QDir::fromNativeSeparators(image_->text().trimmed());
    if (!QFileInfo(imagePath_).isFile()) {
        log_->line(tr("Choose your disc image first."));
        return;
    }
    cfg::set(QStringLiteral("games/%1/image").arg(gameId_), imagePath_);
    outDir_ = QDir(cfg::gameFolder(gameId_)).filePath(QStringLiteral("assets"));
    progress_->setValue(0);
    progress_->setFormat(QStringLiteral("%p%"));
    log_->line(tr("Reading the disc's file table: %1").arg(native(imagePath_)));
    applog::write(QStringLiteral("build %1: reading %2").arg(gameId_, native(imagePath_)));
    step_ = Step::Reading;
    stop_ = false;
    setBusy(true);
    auto disc = std::make_shared<xiso::Image>();
    auto result = std::make_shared<WorkResult>();
    runWorker(
        [disc, result, path = imagePath_] {
            if (!disc->open(path, &result->error)) return;
            const xiso::Entry* xbe = disc->find(QStringLiteral("default.xbe"));
            if (!xbe) {
                result->error = tr("The disc has no default.xbe: this is not a game disc.");
                return;
            }
            QByteArray data;
            if (!disc->read(*xbe, &data, &result->error)) return;
            result->sha1 = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex());
            result->xbe = data;
            result->ok = true;
        },
        [this, disc, result] { onDiscRead(disc, *result); });
}

void BuildPage::onDiscRead(const std::shared_ptr<xiso::Image>& disc, const WorkResult& r) {
    if (!r.ok) {
        log_->line(r.error);
        applog::write(QStringLiteral("build %1: %2").arg(gameId_, r.error));
        finishStep();
        return;
    }
    totalBytes_ = disc->totalBytes();
    totalFiles_ = disc->fileCount();
    log_->line(tr("%1 files, %2; default.xbe SHA-1 %3.").arg(totalFiles_).arg(humanBytes(totalBytes_), r.sha1));
    const Game* g = GameData::instance().game(gameId_);
    bool modified = false;
    if (const QString other = g ? g->otherRelease(r.xbe, &modified) : QString(); !other.isEmpty()) {
        log_->line(other);
        applog::write(QStringLiteral("build %1: another release, default.xbe SHA-1 %2: %3").arg(gameId_, r.sha1, other));
        // another game, region or print never runs: it is not extracted; a patched copy of the right one may
        const auto answer =
            modified ? QMessageBox::warning(this, tr("Modified disc"), other + tr("\n\nExtract it anyway?"),
                                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No)
                     : QMessageBox::warning(this, tr("Different release"), other);
        if (answer != QMessageBox::Yes) {
            finishStep();
            return;
        }
    }
    QDir().mkpath(outDir_);
    const qint64 freeBytes = QStorageInfo(outDir_).bytesAvailable();
    const qint64 needed = totalBytes_ + (qint64(1) << 30);  // the files, and the game code the first start builds
    if (freeBytes >= 0 && freeBytes < needed) {
        log_->line(tr("Not enough free space on that drive: %1 needed, %2 free.").arg(humanBytes(needed), humanBytes(freeBytes)));
        finishStep();
        return;
    }
    log_->line(tr("Extracting into %1 ...").arg(native(outDir_)));
    step_ = Step::Extracting;
    bytesDone_ = 0;
    filesDone_ = 0;
    progressTimer_.start();
    auto result = std::make_shared<WorkResult>();
    runWorker([this, disc, result, out = outDir_] {
        result->ok = disc->extractAll(out, stop_, bytesDone_, filesDone_, &result->error);
    }, [this, result] { onExtracted(*result); });
}

void BuildPage::onExtracted(const WorkResult& r) {
    progressTimer_.stop();
    finishStep();
    if (!r.ok) {
        log_->line(tr("Extraction stopped: %1").arg(r.error));
        applog::write(QStringLiteral("build %1: extraction stopped: %2").arg(gameId_, r.error));
        refreshInfo();
        return;
    }
    progress_->setValue(1000);
    progress_->setFormat(tr("Done  -  %1 files, %2").arg(totalFiles_).arg(humanBytes(totalBytes_)));
    log_->line(tr("Extraction finished."));
    applog::write(QStringLiteral("build %1: extracted %2 files into %3").arg(gameId_).arg(totalFiles_).arg(native(outDir_)));
    refreshInfo();
    compileFirstLaunch();
}

void BuildPage::updateProgress() {
    if (step_ != Step::Extracting || totalBytes_ <= 0) return;
    const qint64 done = bytesDone_;
    progress_->setValue(static_cast<int>(qMin<qint64>(999, done * 1000 / totalBytes_)));
    progress_->setFormat(tr("%p%  -  %1 of %2 files, %3 of %4").arg(filesDone_.load()).arg(totalFiles_)
                             .arg(humanBytes(done), humanBytes(totalBytes_)));
}

void BuildPage::compileFirstLaunch() {
    if (firstRun_ || step_ != Step::Idle) return;
    const QString exe = cfg::gameExe(gameId_);
    if (!QFileInfo::exists(QDir(cfg::gameFolder(gameId_)).filePath(QStringLiteral("assets/default.xbe"))))
        log_->line(tr("Warning: assets/default.xbe is missing; extract the disc first."));
    firstRun_ = new GameProcess(gameId_, 1, this);
    connect(firstRun_, &GameProcess::outputLine, log_, &LogView::line);
    connect(firstRun_, &GameProcess::exited, this, [this](int code, bool crashed) {
        log_->line(crashed ? tr("The game crashed (code %1).").arg(code) : tr("The game exited (code %1).").arg(code));
        applog::write(QStringLiteral("build %1: first launch exited with code %2%3").arg(gameId_).arg(code).arg(crashed ? " (crash)" : ""));
        firstRun_->deleteLater();
        firstRun_ = nullptr;
        finishStep();
        refreshInfo();
    });
    QString err;
    if (!firstRun_->start(exe, &err, false)) {
        log_->line(err);
        delete firstRun_;
        firstRun_ = nullptr;
        return;
    }
    step_ = Step::Compiling;
    setBusy(true);
    log_->line(tr("Started %1. The first start prepares the game's code for this PC, a few minutes; when it says "
                  "the game is ready, choose Exit (or Start to try it).").arg(native(exe)));
}

// --- SettingsPage ----------------------------------------------------------------------------------

SettingsPage::SettingsPage(ServerClient* server, QWidget* parent) : Page(parent), server_(server) {
    // The settings' own controls, none of them shown: the rows stand for them (Rows.h). A first screen names the
    // groups; each opens its own panel of rows (B goes back).
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(40, 0, 40, 0);
    stack_ = new QStackedWidget;
    outer->addWidget(stack_);
    const auto section = [this](const QString& title) {
        auto* page = new QWidget;
        auto* v = new QVBoxLayout(page);
        v->setContentsMargins(0, 0, 0, 0);
        v->addStretch(1);
        auto* h = new QHBoxLayout;
        h->addStretch(1);
        auto* rows = new RowPanel(nullptr, 1280);
        h->addWidget(rows);
        h->addStretch(1);
        v->addLayout(h);
        v->addStretch(1);
        stack_->addWidget(page);
        titles_ << title;
        panels_ << rows;
        return rows;
    };
    RowPanel* hub = section(QString());
    RowPanel* displayRows = section(tr("Display"));
    RowPanel* soundRows = section(tr("Sound"));
    RowPanel* onlineRows = section(tr("Online"));
    RowPanel* serverRows = section(tr("Server"));
    RowPanel* folderRows = section(tr("Game folders"));
    RowPanel* toolRows = section(tr("Development"));
    const auto go = [this](int index) { return [this, index] { showSection(index); }; };
    const auto ask = [this](const char* what) { return [this, what] { emit open(QString::fromLatin1(what)); }; };
    hub->action(tr("Display"), go(1), tr("The games' window, resolution, v-sync, brightness, and frame data in practice."));
    hub->action(tr("Sound"), go(2),
                tr("The games' music, effects, voices and announcer, each its own level; the launcher's music."));
    hub->action(tr("Online"), go(3), tr("Region, max ping, input delay, the game port, hiding your IP address."));
    hub->action(tr("Account"), ask("account"), tr("Sign in, create an account, or sign out."))->value = [this] {
        return server_->isLoggedIn() ? server_->accountName().toUpper() : tr("NOT SIGNED IN");
    };
    hub->action(tr("Set up games"), ask("build"), tr("Build a game from the disc image of your own legally owned copy, or build one again."));
    hub->action(tr("Game folders"), go(5), tr("Where each game is on this PC."));
    hub->action(tr("Server"), go(4), tr("The server's address and certificate; connect and disconnect."))->value = [this] {
        return serverState_->text().toUpper();
    };
    hub->action(tr("Update"), ask("update"), tr("The launcher updates itself when the server names a newer release."))->value = [this] {
        return updateText_.isEmpty() ? tr("VERSION %1").arg(QStringLiteral(MK3D_LAUNCHER_VERSION)) : updateText_;
    };
    hub->action(tr("Socials"), ask("support"), tr("Where to follow ImTheBlindGuy: YouTube and Twitch."));
    if (!paths::isPackage()) hub->action(tr("Development"), go(6), tr("Python, the repository, the local test's ports."));
    hub->setHelp(tr("Saved to %1").arg(native(paths::configFile())));

    // server
    address_ = new QLineEdit;
    address_->setPlaceholderText(QStringLiteral("host:7777"));
    fingerprint_ = new QLineEdit;
    fingerprint_->setMaxLength(128);
    fingerprint_->setPlaceholderText(tr("the server's host gives it out"));
    autoConnect_ = new QCheckBox(tr("Connect when the launcher starts"));
    autoConnect_->setChecked(cfg::get(QStringLiteral("server/auto_connect"), true).toBool());
    auto* connectBtn = new QPushButton(tr("Connect"));
    auto* disconnectBtn = new QPushButton(tr("Disconnect"));
    auto* pinBtn = new QPushButton(tr("Pin the presented certificate"));
    serverState_ = ui::label(QString());
    presented_ = ui::label(QString());
    serverRows->text(tr("Address"), address_, tr("The server's address and port. CONNECT saves it."));
    serverRows->text(tr("Fingerprint"), fingerprint_, tr("SHA-256 of the server's certificate, as its host gives it out. CONNECT saves it."));
    serverRows->toggle(autoConnect_);
    serverRows->button(connectBtn)->primary = true;
    serverRows->button(disconnectBtn);
    serverRows->button(pinBtn, tr("Takes the fingerprint of the certificate the server presented just now."));
    serverRows->info(tr("State"), serverState_);
    serverRows->info(tr("Presented"), presented_);

    // online
    auto* region = new QComboBox;
    ui::fillRegions(region, cfg::region());
    auto* maxPing = new QComboBox;
    ui::fillMaxPing(maxPing, cfg::maxPing());
    auto* delay = new QSpinBox;
    delay->setRange(0, 4);
    delay->setValue(cfg::inputDelay());
    delay->setSuffix(tr(" frames"));
    auto* autoDelay = new QCheckBox(tr("More delay when the ping is high"));
    autoDelay->setChecked(cfg::autoDelay());
    autoDelay->setToolTip(tr("A match with a high ping gets more input delay, about its ping's frames each way but "
                             "one (4 frames at 180 ms, 6 at most), so the game rolls back less and fighters jump "
                             "less. Both games play the larger delay of the two."));
    auto* port = new QSpinBox;
    port->setRange(1024, 65535);
    port->setValue(cfg::gamePort());
    auto* strict = new QCheckBox(tr("Strict ranked queue by default (only opponents within 600 Elo)"));
    strict->setChecked(cfg::strict());
    auto* upnp = new QCheckBox(tr("Open the game port on the router (UPnP)"));
    upnp->setChecked(cfg::upnp());
    auto* hideIp = new QCheckBox(tr("Hide my IP address from opponents"));
    hideIp->setChecked(cfg::hideIp());
    hideIp->setToolTip(tr("Your matches go through the server, so nobody you play can see your address. They get "
                          "more ping the farther you and your opponent are from the server (in Virginia, USA): two "
                          "players in Europe get about 180 ms this way instead of about 25 ms directly. A match whose "
                          "ping that way is too high tries a direct connection instead, unless the row below is on."));
    auto* hideAlways = new QCheckBox(tr("Even when the ping through the server is high"));
    hideAlways->setChecked(cfg::hideIpAlways());
    hideAlways->setEnabled(hideIp->isChecked());
    hideAlways->setToolTip(tr("Every match goes through the server however much ping that costs: no opponent ever "
                              "sees your address."));
    // what hiding costs from here: a match goes to the server and back, at least twice the ping to it; past the
    // server's limit (welcome: direct_above_ms) it tries a direct connection unless hidden always
    hideIpCost_ = ui::label(QString());
    auto updateHideIpCost = [this, hideIp, hideAlways] {
        const int rtt = server_->rttMs();
        const int directAbove = server_->welcome().value(QStringLiteral("direct_above_ms")).toInt(0);
        hideIpCost_->setVisible(hideIp->isChecked() && rtt > 0);
        if (hideAlways->isChecked() || directAbove <= 0)
            hideIpCost_->setText(tr("With this on, every match goes through the server in Virginia: at least %1 ms of "
                                    "ping from here (your ping to it is %2 ms), even against a player next door.")
                                     .arg(2 * rtt).arg(rtt));
        else
            hideIpCost_->setText(tr("With this on, a match goes through the server in Virginia: at least %1 ms of "
                                    "ping from here (your ping to it is %2 ms). When that is over %3 ms, the match "
                                    "tries your opponent directly and plays that way if it is faster: they can then "
                                    "see your address.")
                                     .arg(2 * rtt).arg(rtt).arg(directAbove));
    };
    updateHideIpCost();
    connect(hideIp, &QCheckBox::toggled, this, updateHideIpCost);
    connect(hideIp, &QCheckBox::toggled, hideAlways, &QWidget::setEnabled);
    connect(hideAlways, &QCheckBox::toggled, this, updateHideIpCost);
    connect(server_, &ServerClient::loggedIn, this, updateHideIpCost);
    auto* matchSound = new QCheckBox(tr("Play a sound when a match is found"));
    matchSound->setChecked(cfg::matchSound());
    matchSound->setToolTip(
        tr("A short chime with MATCH FOUND; with the game open, Scorpion's GET OVER HERE! from the game itself."));
    routerState_ = ui::label(tr("Router: not asked"));
    onlineRows->choice(tr("Region"), region, tr("Where you play from."));
    onlineRows->choice(tr("Max ping"), maxPing, tr("The highest ping a match may have."));
    onlineRows->number(tr("Input delay"), delay, tr("Ranked uses at least 1 frame. Rollback covers the rest of a match's ping."));
    onlineRows->toggle(autoDelay);
    onlineRows->number(tr("Game UDP port"), port, tr("The port your game plays its matches on."));
    onlineRows->toggle(strict);
    onlineRows->toggle(matchSound);
    onlineRows->toggle(upnp, QString(), tr("The launcher asks your router to let matches in on the game port."));
    onlineRows->info(tr("Router"), routerState_);
    onlineRows->toggle(hideIp);
    onlineRows->toggle(hideAlways);
    onlineRows->note(hideIpCost_);
    onlineRows->note(tr("Players who cannot reach each other directly, or who hide their IP address, play through the "
                        "server: more ping the farther both are from it."));

    // display
    auto* mode = new QComboBox;
    mode->addItem(tr("Windowed"), QStringLiteral("windowed"));
    mode->addItem(tr("Borderless"), QStringLiteral("borderless"));
    mode->addItem(tr("Fullscreen"), QStringLiteral("fullscreen"));
    mode->setCurrentIndex(qMax(0, mode->findData(cfg::displayMode())));
    // the main monitor's own resolution first, the default ("desktop": it follows the monitor), then every other size
    // its modes offer, largest first; a size typed in with an older launcher stays on the list
    auto* res = new QComboBox;
    const QSize desk = winutil::desktopSize();
    const QString deskText = QStringLiteral("%1x%2").arg(desk.width()).arg(desk.height());
    res->addItem(desk.isValid() ? tr("%1 (your monitor)").arg(deskText) : tr("Your monitor's"), QStringLiteral("desktop"));
    for (const QSize& size : winutil::displaySizes()) {
        const QString text = QStringLiteral("%1x%2").arg(size.width()).arg(size.height());
        if (size != desk) res->addItem(text, text);
    }
    const QString savedRes = cfg::resolution();
    int resAt = savedRes == deskText ? 0 : res->findData(savedRes);
    if (resAt < 0) {
        res->addItem(savedRes, savedRes);
        resAt = res->count() - 1;
    }
    res->setCurrentIndex(resAt);
    auto* vsync = new QComboBox;
    vsync->addItem(tr("On"), QStringLiteral("on"));
    vsync->addItem(tr("On, G-SYNC or FreeSync monitor"), QStringLiteral("adaptive"));
    vsync->addItem(tr("Off"), QStringLiteral("off"));
    vsync->setCurrentIndex(!cfg::vsync() ? 2 : cfg::adaptiveSync() ? 1 : 0);
    vsync->setToolTip(tr("On: every frame waits for your monitor, so the picture never tears. On, G-SYNC or FreeSync "
                         "monitor: the monitor follows the game's 60 frames a second instead (turn G-SYNC or FreeSync "
                         "on in your graphics driver). Off: each frame is shown at once and may tear."));
    auto* stretch = new QCheckBox(tr("Stretch the picture to fill the screen"));
    stretch->setChecked(cfg::stretch4x3());
    stretch->setToolTip(tr("On, all three games fill your whole screen, whatever its shape. Off, each keeps its own "
                           "shape (Deadly Alliance 4:3, the others 16:9) with its border picture where it does not fill. "
                           "Online, Deception and Armageddon are always 16:9, so both players' games are drawn alike."));
    auto* brightness = new QSpinBox;
    brightness->setRange(70, 160);
    brightness->setSingleStep(5);
    brightness->setSuffix(QStringLiteral(" %"));
    brightness->setValue(cfg::brightness());
    brightness->setToolTip(tr("Lifts (or lowers) the games' mid-tones; blacks and whites stay as they are. 100 % is "
                              "the picture as the game draws it."));
    displayRows->choice(tr("Window"), mode, tr("How a game's window opens."));
    displayRows->choice(tr("Resolution"), res, tr("The games' picture size. Windowed at your monitor's resolution, the window is as large as fits."));
    displayRows->choice(tr("V-sync"), vsync);
    displayRows->number(tr("Brightness"), brightness);
    displayRows->toggle(stretch);
    displayRows->note(tr("A game that is running takes these too, its window the next time you switch to it."));

    // sound: each level a percent of the games' own, as the games play them at 100 %
    const struct {
        const char* key;
        const char* label;
        const char* tip;
    } levels[] = {
        {"master", QT_TR_NOOP("Master"), QT_TR_NOOP("Everything the games play, movies too. Above 100 % is louder "
                                                    "than the games themselves.")},
        {"music", QT_TR_NOOP("Music"), QT_TR_NOOP("The menus' and the arenas' music, the jukebox's songs too.")},
        {"effects", QT_TR_NOOP("Sound effects"), QT_TR_NOOP("Hits, blocks, specials, the menus' sounds.")},
        {"voices", QT_TR_NOOP("Fighter voices"), QT_TR_NOOP("The fighters' shouts and lines.")},
        {"announcer", QT_TR_NOOP("Announcer"), QT_TR_NOOP("\"Round one, fight!\", the fighters' names, the "
                                                          "finishes.")},
        {"environment", QT_TR_NOOP("Environment"), QT_TR_NOOP("The arenas' own sounds: wind, crowds, machines.")},
    };
    for (const auto& lv : levels) {
        const QString key = QString::fromLatin1(lv.key);
        auto* slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, 150);
        slider->setSingleStep(5);
        slider->setPageStep(10);
        slider->setValue(cfg::volume(key));
        soundRows->slider(tr(lv.label), slider, tr(lv.tip));
        connect(slider, &QSlider::valueChanged, this, [key](int v) {
            cfg::set(QStringLiteral("display/volume_") + key, v);  // a running game follows it (the display file)
        });
    }
    soundRows->note(tr("100 % is each game as it sounds on its own. A running game follows at once; a sound already "
                       "playing keeps its level until it starts again."));
    // the launcher's own sound: Deception's menu storm behind its screens (Storm.h), heard at once
    auto* launcherMusic = new QSlider(Qt::Horizontal);
    launcherMusic->setRange(0, 150);  // as the games' levels: 100 % is the game's own menu
    launcherMusic->setSingleStep(5);
    launcherMusic->setPageStep(10);
    launcherMusic->setValue(cfg::stormVolume());
    soundRows->slider(tr("Launcher music"), launcherMusic,
                      tr("Deception's menu music, rain and thunder behind the launcher's screens (from your own "
                         "Deception); never while a game is open. 0 turns it off."));
    connect(launcherMusic, &QSlider::valueChanged, this,
            [](int v) { cfg::set(QStringLiteral("launcher/storm_volume"), v); });

    // games
    for (const Game& g : GameData::instance().games()) {
        const QString id = g.id;
        auto* folder = new QLineEdit(native(cfg::gameFolder(id)));
        folder->setMaxLength(260);
        auto* folderBrowse = new QPushButton(tr("Choose the folder..."));
        auto* exe = new QLineEdit(native(cfg::gameExe(id)));
        exe->setMaxLength(260);
        auto* exeBrowse = new QPushButton(tr("Choose the executable..."));
        folderRows->header(g.title);
        folderRows->text(tr("Folder"), folder);
        folderRows->button(folderBrowse);
        folderRows->text(tr("Executable"), exe);
        folderRows->button(exeBrowse);
        connect(folder, &QLineEdit::editingFinished, this, [id, folder] {
            cfg::set(QStringLiteral("games/%1/folder").arg(id), QDir::fromNativeSeparators(folder->text().trimmed()));
        });
        connect(exe, &QLineEdit::editingFinished, this, [id, exe] {
            cfg::set(QStringLiteral("games/%1/exe").arg(id), QDir::fromNativeSeparators(exe->text().trimmed()));
        });
        connect(folderBrowse, &QPushButton::clicked, this, [this, id, folder] {
            const QString d = QFileDialog::getExistingDirectory(this, tr("Game folder"), folder->text());
            if (d.isEmpty()) return;
            folder->setText(native(d));
            cfg::set(QStringLiteral("games/%1/folder").arg(id), d);
        });
        connect(exeBrowse, &QPushButton::clicked, this, [this, id, exe] {
            const QString f = QFileDialog::getOpenFileName(this, tr("Game executable"), exe->text(),
                                                           tr("Programs (*.exe *.py);;All files (*)"));
            if (f.isEmpty()) return;
            exe->setText(native(f));
            cfg::set(QStringLiteral("games/%1/exe").arg(id), f);
        });
    }

    // tools and development
    auto* python = new QLineEdit(cfg::python());
    python->setMaxLength(260);
    auto* repo = new QLineEdit(native(cfg::repoRoot()));
    repo->setMaxLength(260);
    auto* lp1 = new QSpinBox;
    lp1->setRange(1024, 65535);
    lp1->setValue(cfg::localTestPort(1));
    auto* lp2 = new QSpinBox;
    lp2->setRange(1024, 65535);
    lp2->setValue(cfg::localTestPort(2));
    toolRows->text(tr("Python"), python);
    toolRows->text(tr("Repository"), repo);
    toolRows->number(tr("Local test port 1"), lp1);
    toolRows->number(tr("Local test port 2"), lp2);

    connect(region, &QComboBox::currentIndexChanged, this, [region] { cfg::set(QStringLiteral("online/region"), region->currentData()); });
    connect(maxPing, &QComboBox::currentIndexChanged, this, [maxPing] { cfg::set(QStringLiteral("online/max_ping"), maxPing->currentData()); });
    connect(delay, &QSpinBox::valueChanged, this, [](int v) { cfg::set(QStringLiteral("online/delay"), v); });
    connect(autoDelay, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("online/auto_delay"), on); });
    connect(port, &QSpinBox::valueChanged, this, [this](int v) {
        cfg::set(QStringLiteral("online/game_port"), v);
        if (upnp_ && cfg::upnp()) upnp_->map(static_cast<quint16>(v));
    });
    connect(upnp, &QCheckBox::toggled, this, [this](bool on) {
        cfg::set(QStringLiteral("online/upnp"), on);
        if (on && upnp_) upnp_->map(static_cast<quint16>(cfg::gamePort()));
    });
    connect(strict, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("online/strict"), on); });
    connect(matchSound, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("online/match_sound"), on); });
    connect(hideIp, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("online/hide_ip"), on); });
    connect(hideAlways, &QCheckBox::toggled, this,
            [](bool on) { cfg::set(QStringLiteral("online/hide_ip_always"), on); });
    connect(mode, &QComboBox::currentIndexChanged, this, [mode] { cfg::set(QStringLiteral("display/mode"), mode->currentData()); });
    connect(res, &QComboBox::currentIndexChanged, this, [res] {
        cfg::set(QStringLiteral("display/resolution"), res->currentData());
    });
    connect(vsync, &QComboBox::currentIndexChanged, this, [vsync] {
        const QString v = vsync->currentData().toString();
        cfg::set(QStringLiteral("display/adaptive_sync"), v == QLatin1String("adaptive"));
        cfg::set(QStringLiteral("display/vsync"), v != QLatin1String("off"));
    });
    connect(stretch, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("display/stretch_4x3"), on); });
    connect(brightness, &QSpinBox::valueChanged, this, [](int v) { cfg::set(QStringLiteral("display/brightness"), v); });
    connect(python, &QLineEdit::editingFinished, this, [python] { cfg::set(QStringLiteral("tools/python"), python->text().trimmed()); });
    connect(repo, &QLineEdit::editingFinished, this, [repo] {
        cfg::set(QStringLiteral("tools/repo_root"), QDir::fromNativeSeparators(repo->text().trimmed()));
    });
    connect(lp1, &QSpinBox::valueChanged, this, [](int v) { cfg::set(QStringLiteral("dev/local_port1"), v); });
    connect(lp2, &QSpinBox::valueChanged, this, [](int v) { cfg::set(QStringLiteral("dev/local_port2"), v); });
    connect(autoConnect_, &QCheckBox::toggled, this, [](bool on) { cfg::set(QStringLiteral("server/auto_connect"), on); });
    connect(connectBtn, &QPushButton::clicked, this, [this] {
        cfg::set(QStringLiteral("server/address"), address_->text().trimmed());
        cfg::set(QStringLiteral("server/fingerprint"), ServerClient::normalizeFingerprint(fingerprint_->text()));
        emit reconnectRequested();
    });
    connect(disconnectBtn, &QPushButton::clicked, server_, &ServerClient::disconnectFromServer);
    connect(pinBtn, &QPushButton::clicked, this, [this] {
        if (server_->peerFingerprint().isEmpty()) return;
        fingerprint_->setText(ServerClient::prettyFingerprint(server_->peerFingerprint()));
    });
    connect(server_, &ServerClient::stateChanged, this, [this] { reloadServer(); });
    reloadServer();
}

void SettingsPage::setGame(const QString& gameId) { Page::setGame(gameId); }

QString SettingsPage::screenTitle() const { return titles_.value(stack_->currentIndex()); }

void SettingsPage::showSection(int index) {
    if (index < 0 || index >= stack_->count()) return;
    if (index != 0) cameFrom_ = window() ? window()->focusWidget() : nullptr;
    stack_->setCurrentIndex(index);
    emit screenChanged();
    if (index == 0 && cameFrom_ && cameFrom_->isVisible()) cameFrom_->setFocus(Qt::OtherFocusReason);
    else panels_[index]->focusFirst();
}

bool SettingsPage::back() {
    if (stack_->currentIndex() == 0) return false;
    showSection(0);
    return true;
}

void SettingsPage::focusFirst() { panels_[stack_->currentIndex()]->focusFirst(); }

void SettingsPage::setUpdateText(const QString& text) { updateText_ = text; }


void SettingsPage::setUpnp(UpnpMapper* upnp) {
    upnp_ = upnp;
    const auto show = [this](const QString& text) {
        routerState_->setText(text.isEmpty() ? tr("not asked (UPnP is off)") : text);
    };
    connect(upnp_, &UpnpMapper::statusChanged, this, show);
    show(upnp_->status());
}

void SettingsPage::reloadServer() {
    if (!address_->hasFocus()) address_->setText(cfg::serverAddress());
    if (!fingerprint_->hasFocus()) fingerprint_->setText(ServerClient::prettyFingerprint(cfg::fingerprint()));
    static const char* names[] = {"offline", "connecting", "connected", "signed in"};
    serverState_->setText(QString::fromLatin1(names[static_cast<int>(server_->state())]));
    presented_->setText(server_->peerFingerprint().isEmpty() ? tr("(none yet)")
                                                             : ServerClient::prettyFingerprint(server_->peerFingerprint()));
}
