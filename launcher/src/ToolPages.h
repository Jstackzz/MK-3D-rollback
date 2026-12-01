#pragma once
// "Build game" (disc image -> assets folder -> first launch) and Settings.

#include <QPointer>
#include <QStringList>
#include <QTimer>

#include <atomic>
#include <functional>
#include <memory>

#include "Widgets.h"
#include "Xiso.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QSpinBox;
class QStackedWidget;
class RowPanel;
class QThread;
class GameProcess;
class ServerClient;
class UpnpMapper;

class BuildPage : public Page {
    Q_OBJECT
public:
    explicit BuildPage(QWidget* parent = nullptr);
    ~BuildPage() override;
    void setGame(const QString& gameId) override;
    void extractImage(const QString& path);  // fill in the image and start, as if Extract was clicked
    bool busy() const { return step_ != Step::Idle; }  // extracting a disc or building a game

signals:
    void busyChanged(bool busy);

private:
    enum class Step { Idle, Reading, Extracting, Compiling };
    struct WorkResult {
        bool ok = false;
        QString error;
        QString sha1;    // of the disc's default.xbe
        QByteArray xbe;  // the disc's default.xbe
    };
    void refreshInfo();
    void startExtract();
    void onDiscRead(const std::shared_ptr<xiso::Image>& disc, const WorkResult& r);
    void onExtracted(const WorkResult& r);
    void runWorker(std::function<void()> work, std::function<void()> done);
    void finishStep();
    void updateProgress();
    void compileFirstLaunch();
    void setBusy(bool busy);

    QLabel* gameTitle_;
    QLabel* folderInfo_;
    QLabel* assetsInfo_;
    QLabel* exeInfo_;
    QLineEdit* image_;
    QPushButton* browse_;
    QPushButton* extract_;
    QPushButton* compile_;
    QPushButton* cancel_;
    QProgressBar* progress_;
    LogView* log_;
    QThread* worker_ = nullptr;
    GameProcess* firstRun_ = nullptr;
    Step step_ = Step::Idle;
    std::atomic<bool> stop_{false};
    std::atomic<qint64> bytesDone_{0};
    std::atomic<int> filesDone_{0};
    qint64 totalBytes_ = 0;
    int totalFiles_ = 0;
    QTimer progressTimer_;
    QString outDir_;
    QString imagePath_;
};

class SettingsPage : public Page {
    Q_OBJECT
public:
    explicit SettingsPage(ServerClient* server, QWidget* parent = nullptr);
    void setGame(const QString& gameId) override;
    void setUpnp(UpnpMapper* upnp);  // the router's state on the page; the game port's changes go to it
    QString screenTitle() const override;  // inside a group of settings: its name
    bool back() override;                  // ... and B goes back to the groups
    void focusFirst() override;
    void showSection(int index);           // 0 the groups, then Display, Sound, Online, Server, Game folders, Development
    void setUpdateText(const QString& text);  // the Update row's value: "UPDATE TO 1.0.23" ("": this version)

signals:
    void reconnectRequested();
    void open(const QString& what);  // a row that leads elsewhere: "controls", "build", "support", "update", "account"

private:
    void reloadServer();
    ServerClient* server_;
    QLineEdit* address_;
    QLineEdit* fingerprint_;
    QCheckBox* autoConnect_;
    QLabel* serverState_;
    QLabel* presented_;
    QLabel* routerState_;
    QLabel* hideIpCost_;  // the ping hiding the IP address costs from here (shown while it is on)
    UpnpMapper* upnp_ = nullptr;
    QStackedWidget* stack_ = nullptr;
    QList<RowPanel*> panels_;
    QStringList titles_;
    QString updateText_;
    QPointer<QWidget> cameFrom_;  // the row that opened a group: B puts the focus back on it
};
