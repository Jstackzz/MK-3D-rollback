#pragma once
// The new layout's background and sound once the player has Deception built: its main menu's storm (the sky, its
// clouds and lightning; not the temple, the fighter, the menu or the DECEPTION banner) and the menu's music, rain and
// thunder, on every screen. All of it comes from the player's own Deception (assets\art\screen_engine.ssf's main-menu
// section, assets\sndsxbox\shell_music.msx and shell.msx), copied out once into the launcher's folder
// (paths::dataDir()\storm); none of it ships with the launcher. Without Deception the backdrop stays the embers and the
// launcher is silent.
//
// The sky's layers move as the game's own do (their places and speeds read from the game's frames); its lightning is
// the game's: the sky flashing from one side in two to four flickers, a glow in the clouds, now and then a bolt, the
// thunder after it. The sound is the game's own mix (its levels measured from the game's output): the music's intro
// once, then its loop for good; the rain, four copies of one loop a third of a second apart as the menu plays them; a
// thunderclap after most flashes.
//
// While a game is open (GameProcess::anyOpen: the player's own game, single player, practice, versus, a match's game,
// a first start building its code) or a jukebox song is previewed, the launcher is silent; when the last one closes
// the sound comes back where it was (none in the classic launcher either, nothing set up yet). Its
// level is Options, Sound, Launcher music (launcher/storm_volume, 0 to 150 percent, 100 as the game's own menu; 0 is
// no sound), taken at once. No sound at all on the offscreen platform or with the developer switch dev/background
// (tests on a PC in use); MK3D_STORM_VOLUME (0 to 1.5) stands in for the setting (tests: 0).

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPointF>
#include <QTimer>
#include <QVector>

#include <cstdint>
#include <functional>
#include <memory>

namespace storm {

struct Sound {
    QVector<int16_t> pcm;  // interleaved 16-bit samples
    int rate = 0, channels = 0;
    bool ok() const { return rate > 0 && channels > 0 && !pcm.isEmpty(); }
};

struct Assets {
    QHash<QString, QImage> tex;  // the menu's textures by their names in the game (LAYER_10_8BIT ...), ARGB32
    Sound intro, loop, rain, crack, thunder;
    bool ok() const;  // the sky is all there (any of the sounds may be missing)
};

// Deception's folder -> the storm: the cache when it was made from these very files (or they are gone), else from
// them, then cached. Reads a few MB: call it on a worker thread.
bool load(const QString& gameFolder, Assets& out, QString* error);

class Player;

class Storm : public QObject {
    Q_OBJECT
public:
    explicit Storm(QObject* parent = nullptr);
    ~Storm() override;
    bool ready() const { return assets_ != nullptr; }
    // the storm now, drawn at about the game's own resolution (its sky 300 units high, 1.2 pixels each) in the shape of
    // `window`: opaque, for the backdrop to draw over the whole window at once
    const QImage& frame(const QSize& window);
    double time() const { return t_; }  // the storm's own clock: a frame changes only with it (and the window's shape)
    qreal opacity() const;  // how far it has faded in, 0 to 1, over its first second
    // true: the launcher keeps quiet (a game is open, a song is previewed): MainWindow says what counts
    static std::function<bool()> silent;

signals:
    void readyChanged();

private:
    struct Strike {
        double t0 = 0;
        QVector<double> start, on, level;  // each flicker: from `start` (after t0), on for `on` at `level`; the last
                                           // fades
        double fade = 0.4;
        int glow = 0;  // LIGHTNING1..4
        QPointF glowAt;  // its middle, in the game's units
        int bolt = -1;  // -1: none, else one of kBolts
        QPointF boltAt;
        bool boltFlip = false;
        bool fromLeft = true;  // the side the sky lights from
        double at(double t) const;  // how bright, 0 to 1
        double end() const;
    };
    void tryLoad();
    void tick();
    double strike(bool big);  // a flash now, its thunder to come; the seconds to the next one
    void prepare();  // the textures tinted and faded as the game draws them
    void buildFog(const QSize& size);

    std::shared_ptr<const Assets> assets_;
    std::unique_ptr<Player> player_;
    bool loading_ = false, paused_ = false;
    bool soundAllowed_ = true;  // not offscreen, not dev/background
    bool everPlayed_ = false;  // the music's intro has played: after a lost sound device it comes back at its loop
    QString lastError_;
    QElapsedTimer sinceTry_, sinceReady_, clock_, sinceBroken_;
    qint64 last_ = 0;
    QTimer timer_;
    double t_ = 0;  // the storm's own time
    double nextStrike_ = 1.2, lastBig_ = -100;
    double level_ = 0;  // the sound's fade, 0 to 1
    double envVolume_ = -1;  // MK3D_STORM_VOLUME, 0 to 1.5 (-1: none; the setting counts)
    double span_ = 533;  // the window's width in the game's units (the sky is 300 high)
    QList<Strike> strikes_;
    struct Thunder {
        double at;
        bool big;
    };
    QList<Thunder> thunder_;  // claps waiting for their moment
    // drawing: a canvas at about the game's own resolution (frame), scaled over the window by the backdrop
    QImage canvas_, fogLow_, fogHigh_;
    QHash<QString, QImage> pre_;
};

}  // namespace storm
