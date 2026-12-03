#include "Storm.h"

#include "AppPaths.h"
#include "Jukebox.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLinearGradient>
#include <QPainter>
#include <QPointer>
#include <QRandomGenerator>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include <windows.h>
#include <xaudio2.h>

namespace storm {

std::function<bool()> Storm::silent;

namespace {

constexpr double kPi = 3.14159265358979323846;

double rnd(double from, double to) { return from + QRandomGenerator::global()->generateDouble() * (to - from); }
bool chance(double p) { return QRandomGenerator::global()->generateDouble() < p; }
int pick(int n) { return int(QRandomGenerator::global()->bounded(n)); }

// --- the game's files --------------------------------------------------------------------------------------------

// the main menu's textures the storm draws (the section of screen_engine.ssf that has them: the first, English, of the
// menu's five language copies)
const char* const kSkyNames[] = {"LAYER_10_8BIT",  "LONGCLOUDBANK",   "CLOUDLAYER2",   "TOPCLOUDS",
                                 "ROTATORCLOUDS",  "LIGHTNING1",      "LIGHTNING2",    "LIGHTNING3_8BIT",
                                 "LIGHTNING4_8BIT", "HORZLIGHTNING",  "VERTLIGHTNING", "VERTLIGHTNING2",
                                 "VERTLIGHTNING3", "VERTLIGHTNING4"};

// the menu's sounds: shell_music.msx's intro and loop, shell.msx's thunderclap, rain and big thunder (the ids the
// menu plays, from the game's sound trace)
constexpr int kIntro = 9, kLoop = 10, kCrack = 22, kRain = 23, kThunder = 25;

uint32_t le32(const QByteArray& d, qsizetype at) {
    if (at < 0 || at + 4 > d.size()) return 0;
    uint32_t v;
    std::memcpy(&v, d.constData() + at, 4);
    return v;
}
uint16_t le16(const QByteArray& d, qsizetype at) {
    if (at < 0 || at + 2 > d.size()) return 0;
    uint16_t v;
    std::memcpy(&v, d.constData() + at, 2);
    return v;
}
void put32(QByteArray& d, qsizetype at, uint32_t v) { std::memcpy(d.data() + at, &v, 4); }
void put16(QByteArray& d, qsizetype at, uint16_t v) { std::memcpy(d.data() + at, &v, 2); }

// A texture of the archive: width and height (16 bits) at 0x65 and 0x67, a 256-colour palette (B, G, R, A) at 0x80,
// one byte a pixel from 0x500 in the Xbox's swizzled order (the bits of x and y interleaved, x first, over the smaller
// side; the larger side's other bits above them)
QImage texture(const QByteArray& e) {
    const int w = le16(e, 0x65), h = le16(e, 0x67);
    if (w <= 0 || h <= 0 || w > 2048 || h > 2048 || (w & (w - 1)) || (h & (h - 1)) ||
        e.size() < 0x500 + qsizetype(w) * h)
        return {};
    QRgb pal[256];
    const auto* p = reinterpret_cast<const uchar*>(e.constData()) + 0x80;
    for (int i = 0; i < 256; ++i) pal[i] = qRgba(p[4 * i + 2], p[4 * i + 1], p[4 * i], p[4 * i + 3]);
    int xbits = 0, ybits = 0;
    while ((1 << xbits) < w) ++xbits;
    while ((1 << ybits) < h) ++ybits;
    QVector<uint32_t> xoff(w), yoff(h);
    QVector<uint32_t> xmask, ymask;
    for (int bit = 0, xi = 0, yi = 0; xi < xbits || yi < ybits;) {
        if (xi < xbits) xmask << (1u << bit++), ++xi;
        if (yi < ybits) ymask << (1u << bit++), ++yi;
    }
    for (int x = 0; x < w; ++x)
        for (int k = 0; k < xmask.size(); ++k)
            if (x >> k & 1) xoff[x] |= xmask[k];
    for (int y = 0; y < h; ++y)
        for (int k = 0; k < ymask.size(); ++k)
            if (y >> k & 1) yoff[y] |= ymask[k];
    const auto* px = reinterpret_cast<const uchar*>(e.constData()) + 0x500;
    QImage img(w, h, QImage::Format_ARGB32);
    for (int y = 0; y < h; ++y) {
        auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) row[x] = pal[px[yoff[y] | xoff[x]]];
    }
    return img;
}

// screen_engine.ssf: " CES", [16] the number of its parts, a table of (offset, size, -, type) from 0x20. A part that
// is a section is " CES" again: [16] its number of entries, a table of (type, offset, size, name) from 0x1C, the
// names (offsets into what follows the table) after it; type 2 is a texture
bool readSky(const QString& path, QHash<QString, QImage>& out, QString* error) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("%1 cannot be read").arg(QDir::toNativeSeparators(path));
        return false;
    }
    const QByteArray top = f.read(0x20);
    const uint32_t parts = le32(top, 16);
    if (!top.startsWith(" CES") || parts == 0 || parts > 4096) {
        if (error) *error = QStringLiteral("%1 is not the game's screen archive").arg(QDir::toNativeSeparators(path));
        return false;
    }
    const QByteArray table = f.read(16 * qint64(parts));
    for (uint32_t i = 0; i < parts; ++i) {
        const qint64 base = le32(table, 16 * i);
        if (!f.seek(base)) continue;
        const QByteArray head = f.read(0x1C);
        const uint32_t n = le32(head, 16);
        if (!head.startsWith(" CES") || n == 0 || n > 4096) continue;
        const QByteArray ents = f.read(16 * qint64(n) + 0x4000);  // the table and the names after it
        QHash<QString, QPair<uint32_t, uint32_t>> textures;
        for (uint32_t k = 0; k < n; ++k) {
            const qsizetype at = 16 * qsizetype(n) + le32(ents, 16 * k + 12);
            if (le32(ents, 16 * k) != 2 || at >= ents.size()) continue;
            const qsizetype nul = ents.indexOf('\0', at);
            const QString name = QString::fromLatin1(ents.mid(at, (nul < 0 ? ents.size() : nul) - at));
            textures.insert(name, qMakePair(le32(ents, 16 * k + 4), le32(ents, 16 * k + 8)));
        }
        if (!textures.contains(QStringLiteral("LAYER_10_8BIT")) || !textures.contains(QStringLiteral("ROTATORCLOUDS")))
            continue;
        for (const char* name : kSkyNames) {
            const auto it = textures.constFind(QLatin1String(name));
            QImage img;
            if (it != textures.cend() && it->second < (64u << 20) && f.seek(base + it->first))
                img = texture(f.read(it->second));
            if (img.isNull()) {
                if (error)
                    *error = QStringLiteral("the main menu's %1 is not in %2")
                                 .arg(QLatin1String(name), QDir::toNativeSeparators(path));
                return false;
            }
            out.insert(QLatin1String(name), img);
        }
        return true;
    }
    if (error) *error = QStringLiteral("no main menu sky in %1").arg(QDir::toNativeSeparators(path));
    return false;
}

void readSound(const QByteArray& bank, int id, Sound& s) {
    if (!jukebox::bankSound(bank, id, s.pcm, s.rate, s.channels)) s = Sound();
}

QByteArray wav(const Sound& s) {
    const auto bytes = uint32_t(s.pcm.size() * 2);
    QByteArray d(44 + qsizetype(bytes), '\0');
    std::memcpy(d.data(), "RIFF", 4);
    put32(d, 4, 36 + bytes);
    std::memcpy(d.data() + 8, "WAVEfmt ", 8);
    put32(d, 16, 16);
    put16(d, 20, 1);
    put16(d, 22, uint16_t(s.channels));
    put32(d, 24, uint32_t(s.rate));
    put32(d, 28, uint32_t(s.rate * s.channels * 2));
    put16(d, 32, uint16_t(s.channels * 2));
    put16(d, 34, 16);
    std::memcpy(d.data() + 36, "data", 4);
    put32(d, 40, bytes);
    std::memcpy(d.data() + 44, s.pcm.constData(), bytes);
    return d;
}

bool unwav(const QByteArray& d, Sound& s) {  // the cache's own files (wav above)
    if (d.size() < 44 || !d.startsWith("RIFF") || d.mid(8, 8) != "WAVEfmt " || le16(d, 20) != 1 || le16(d, 34) != 16 ||
        d.mid(36, 4) != "data")
        return false;
    const qsizetype bytes = qMin<qsizetype>(le32(d, 40), d.size() - 44);
    s.channels = le16(d, 22);
    s.rate = int(le32(d, 24));
    s.pcm.resize(bytes / 2);
    std::memcpy(s.pcm.data(), d.constData() + 44, size_t(s.pcm.size()) * 2);
    return s.ok();
}

const char* const kSoundFiles[] = {"intro", "loop", "rain", "crack", "thunder"};
Sound& soundOf(Assets& a, int i) {
    Sound* all[] = {&a.intro, &a.loop, &a.rain, &a.crack, &a.thunder};
    return *all[i];
}

QString stampOf(const QStringList& files) {
    QString s = QStringLiteral("storm 1\n");
    for (const QString& file : files) {
        const QFileInfo fi(file);
        s += QStringLiteral("%1 %2 %3\n").arg(fi.fileName()).arg(fi.size()).arg(fi.lastModified().toMSecsSinceEpoch());
    }
    return s;
}

bool readCache(const QString& dir, Assets& out) {
    Assets a;
    for (const char* name : kSkyNames) {
        QImage img(QDir(dir).filePath(QLatin1String(name) + QStringLiteral(".png")));
        if (img.isNull()) return false;
        a.tex.insert(QLatin1String(name), img.convertToFormat(QImage::Format_ARGB32));
    }
    for (int i = 0; i < 5; ++i) {
        QFile f(QDir(dir).filePath(QLatin1String(kSoundFiles[i]) + QStringLiteral(".wav")));
        if (f.open(QIODevice::ReadOnly) && !unwav(f.readAll(), soundOf(a, i))) soundOf(a, i) = Sound();
    }
    out = a;
    return true;
}

void writeCache(const QString& dir, const QString& stamp, Assets& a) {
    QDir().mkpath(dir);
    QFile::remove(QDir(dir).filePath(QStringLiteral("source.txt")));  // a cache half written never counts
    for (const char* name : kSkyNames) {
        const QString path = QDir(dir).filePath(QLatin1String(name) + QStringLiteral(".png"));
        if (!a.tex.value(QLatin1String(name)).save(path, "PNG")) return;
    }
    for (int i = 0; i < 5; ++i) {
        const QString path = QDir(dir).filePath(QLatin1String(kSoundFiles[i]) + QStringLiteral(".wav"));
        if (!soundOf(a, i).ok()) {
            QFile::remove(path);
            continue;
        }
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(wav(soundOf(a, i))) < 0) return;
    }
    QFile f(QDir(dir).filePath(QStringLiteral("source.txt")));
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(stamp.toUtf8());
}

// --- what the storm draws (the game's units: its 720 x 480 screen; the sky is its top 300) ------------------------

constexpr double kMiddle = 403;  // the game's sky's middle (x), the window's middle

struct Glow {  // a glow in the clouds, LIGHTNING1..4: its size, and the part of its texture the game shows
    const char* name;
    double w, h, u, v;
};
const Glow kGlows[] = {{"LIGHTNING1", 152.3, 60.9, 1, 1},
                       {"LIGHTNING2", 169.9, 70.1, 1, 1},
                       {"LIGHTNING3_8BIT", 149.9, 128.8, 0.992, 0.875},
                       {"LIGHTNING4_8BIT", 264.3, 151.8, 1, 1}};

struct Bolt {  // a bolt: hangs from its place, or (the horizontal one) stands around it
    const char* name;
    double w, h;
    bool across;
};
const Bolt kBolts[] = {{"HORZLIGHTNING", 300, 75, true},
                       {"VERTLIGHTNING", 175, 175, false},
                       {"VERTLIGHTNING2", 110, 110, false},
                       {"VERTLIGHTNING3", 55, 110, false},
                       {"VERTLIGHTNING4", 60, 60, false}};

// --- the sound ---------------------------------------------------------------------------------------------------

// The game's own mix: each sound's level in the menu's output (the game's audio measured against these sounds placed
// at the times its sound trace has them), the music's on its own, the rain's for each of its four voices
constexpr float kMusicLevel = 0.173f, kRainLevel = 0.308f, kCrackLevel = 0.159f, kThunderLevel = 0.119f;
constexpr double kRainVoices[] = {0, 0.342, 0.667, 0.990};  // when the menu starts each rain voice (seconds)

}  // namespace

bool Assets::ok() const {
    for (const char* name : kSkyNames)
        if (tex.value(QLatin1String(name)).isNull()) return false;
    return true;
}

bool load(const QString& gameFolder, Assets& out, QString* error) {
    const QDir game(gameFolder);
    const QString ssf = game.filePath(QStringLiteral("assets/art/screen_engine.ssf"));
    const QString music = game.filePath(QStringLiteral("assets/sndsxbox/shell_music.msx"));
    const QString shell = game.filePath(QStringLiteral("assets/sndsxbox/shell.msx"));
    const QString dir = QDir(paths::dataDir()).filePath(QStringLiteral("storm"));
    const bool there = !gameFolder.isEmpty() && QFileInfo::exists(ssf);
    const QString stamp = stampOf({ssf, music, shell});
    QFile was(QDir(dir).filePath(QStringLiteral("source.txt")));
    if (was.open(QIODevice::ReadOnly) && (!there || QString::fromUtf8(was.readAll()) == stamp) && readCache(dir, out))
        return true;
    if (!there) {
        if (error) *error = QStringLiteral("Deception is not set up (no %1)").arg(QDir::toNativeSeparators(ssf));
        return false;
    }
    Assets a;
    if (!readSky(ssf, a.tex, error)) return false;
    QFile m(music);
    if (m.open(QIODevice::ReadOnly)) {
        const QByteArray d = m.readAll();
        readSound(d, kIntro, a.intro);
        readSound(d, kLoop, a.loop);
    }
    QFile s(shell);
    if (s.open(QIODevice::ReadOnly)) {
        const QByteArray d = s.readAll();
        readSound(d, kCrack, a.crack);
        readSound(d, kRain, a.rain);
        readSound(d, kThunder, a.thunder);
    }
    writeCache(dir, stamp, a);
    out = a;
    return true;
}

// XAudio2: the music (its intro, then its loop for good), the rain (its four voices mixed into one loop), thunderclaps
// on a few voices of their own; one fade for all of it on the mastering voice
class Player : public IXAudio2EngineCallback {
public:
    Player(std::shared_ptr<const Assets> assets, bool fromLoop) : a_(std::move(assets)), fromLoop_(fromLoop) {
        const Sound& r = a_->rain;
        if (r.ok()) {
            const qsizetype frames = r.pcm.size() / r.channels;
            rain_.resize(frames * r.channels);
            for (qsizetype i = 0; i < frames; ++i)
                for (int c = 0; c < r.channels; ++c) {
                    int sum = 0;
                    for (double at : kRainVoices) {
                        const qsizetype from = ((i - qsizetype(std::lround(at * r.rate))) % frames + frames) % frames;
                        sum += r.pcm[from * r.channels + c];
                    }
                    rain_[i * r.channels + c] = int16_t(sum / 4);
                }
        }
    }
    ~Player() { close(); }

    bool open() {
        if (FAILED(XAudio2Create(&xa_, 0, XAUDIO2_DEFAULT_PROCESSOR))) {
            xa_ = nullptr;
            return false;
        }
        xa_->RegisterForCallbacks(this);
        if (FAILED(xa_->CreateMasteringVoice(&master_))) {
            close();
            return false;
        }
        master_->SetVolume(0.0f);
        const Sound& loop = a_->loop;
        if (loop.ok() && (music_ = voice(loop))) {
            const Sound& intro = a_->intro;
            if (!fromLoop_ && intro.ok() && intro.rate == loop.rate && intro.channels == loop.channels)
                submit(music_, intro, false);
            submit(music_, loop, true);
            music_->SetVolume(kMusicLevel);
            music_->Start();
        }
        if (!rain_.isEmpty() && (rainVoice_ = voice(a_->rain))) {
            XAUDIO2_BUFFER b{};
            b.AudioBytes = UINT32(rain_.size() * 2);
            b.pAudioData = reinterpret_cast<const BYTE*>(rain_.constData());
            b.LoopCount = XAUDIO2_LOOP_INFINITE;
            rainVoice_->SubmitSourceBuffer(&b);
            rainVoice_->SetVolume(kRainLevel * 4);  // four voices, mixed at a quarter each
            rainVoice_->Start();
        }
        return true;
    }
    void close() {
        for (Fx& f : fx_)
            if (f.v) {
                f.v->DestroyVoice();
                f.v = nullptr;
            }
        if (music_) music_->DestroyVoice();
        if (rainVoice_) rainVoice_->DestroyVoice();
        music_ = rainVoice_ = nullptr;
        if (master_) master_->DestroyVoice();
        master_ = nullptr;
        if (xa_) {
            xa_->UnregisterForCallbacks(this);
            xa_->Release();
        }
        xa_ = nullptr;
    }
    void setLevel(float v) {
        if (master_) master_->SetVolume(v);
    }
    void pause() {
        if (xa_) xa_->StopEngine();
    }
    void resume() {
        if (xa_) xa_->StartEngine();
    }
    void clap(bool big) {
        const Sound* s = big && a_->thunder.ok() ? &a_->thunder : a_->crack.ok() ? &a_->crack : nullptr;
        if (!s && a_->thunder.ok()) s = &a_->thunder;
        if (!s) return;
        IXAudio2SourceVoice* v = fxVoice(*s);
        if (!v) return;  // every voice busy: this one goes without
        v->SetVolume(s == &a_->thunder ? kThunderLevel : kCrackLevel);
        submit(v, *s, false);
    }
    bool broken() const { return broken_; }

    void STDMETHODCALLTYPE OnProcessingPassStart() override {}
    void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
    void STDMETHODCALLTYPE OnCriticalError(HRESULT) override { broken_ = true; }  // the device went away

private:
    struct Fx {
        IXAudio2SourceVoice* v = nullptr;
        int rate = 0, channels = 0;
    };
    IXAudio2SourceVoice* voice(const Sound& s) {
        WAVEFORMATEX wf{};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = WORD(s.channels);
        wf.nSamplesPerSec = DWORD(s.rate);
        wf.wBitsPerSample = 16;
        wf.nBlockAlign = WORD(s.channels * 2);
        wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
        IXAudio2SourceVoice* v = nullptr;
        return SUCCEEDED(xa_->CreateSourceVoice(&v, &wf)) ? v : nullptr;
    }
    static void submit(IXAudio2SourceVoice* v, const Sound& s, bool loop) {
        XAUDIO2_BUFFER b{};
        b.AudioBytes = UINT32(s.pcm.size() * 2);
        b.pAudioData = reinterpret_cast<const BYTE*>(s.pcm.constData());
        if (loop) b.LoopCount = XAUDIO2_LOOP_INFINITE;
        v->SubmitSourceBuffer(&b);
    }
    IXAudio2SourceVoice* fxVoice(const Sound& s) {
        for (Fx& f : fx_)
            if (f.v && f.rate == s.rate && f.channels == s.channels) {
                XAUDIO2_VOICE_STATE st{};
                f.v->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
                if (st.BuffersQueued == 0) return f.v;
            }
        for (Fx& f : fx_)
            if (!f.v) {
                if (!(f.v = voice(s))) return nullptr;
                f.rate = s.rate;
                f.channels = s.channels;
                f.v->Start();
                return f.v;
            }
        return nullptr;
    }

    std::shared_ptr<const Assets> a_;
    bool fromLoop_;
    QVector<int16_t> rain_;
    IXAudio2* xa_ = nullptr;
    IXAudio2MasteringVoice* master_ = nullptr;
    IXAudio2SourceVoice* music_ = nullptr;
    IXAudio2SourceVoice* rainVoice_ = nullptr;
    Fx fx_[6];
    std::atomic<bool> broken_{false};
};

// --- the storm ---------------------------------------------------------------------------------------------------

Storm::Storm(QObject* parent) : QObject(parent) {
    const QByteArray v = qgetenv("MK3D_STORM_VOLUME");
    if (!v.isEmpty()) envVolume_ = qBound(0.0, v.toDouble(), 1.5);
    soundAllowed_ = QGuiApplication::platformName() != QLatin1String("offscreen") && !cfg::devBackground();
    timer_.setInterval(40);
    connect(&timer_, &QTimer::timeout, this, &Storm::tick);
    timer_.start();
    clock_.start();
    tryLoad();
}

Storm::~Storm() { player_.reset(); }

void Storm::tryLoad() {
    sinceTry_.start();
    const QString folder = cfg::gameFolder(QStringLiteral("mkd"));
    loading_ = true;
    QPointer<Storm> self(this);
    QThread* worker = QThread::create([self, folder] {
        auto a = std::make_shared<Assets>();
        QString error;
        const bool ok = load(folder, *a, &error) && a->ok();
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, a, ok, error] {
            if (!self) return;
            self->loading_ = false;
            if (!ok) {
                if (error != self->lastError_) applog::write(QStringLiteral("storm: none yet: %1").arg(error));
                self->lastError_ = error;
                return;
            }
            self->assets_ = a;
            self->sinceReady_.start();
            applog::write(QStringLiteral("storm: Deception's menu storm is the background (music %1, rain %2, "
                                         "thunder %3)%4")
                              .arg(a->loop.ok() ? QStringLiteral("yes") : QStringLiteral("no"),
                                   a->rain.ok() ? QStringLiteral("yes") : QStringLiteral("no"),
                                   a->crack.ok() || a->thunder.ok() ? QStringLiteral("yes") : QStringLiteral("no"),
                                   self->soundAllowed_ ? QString() : QStringLiteral(", no sound here")));
            emit self->readyChanged();
        });
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
}

qreal Storm::opacity() const { return sinceReady_.isValid() ? qBound(0.0, sinceReady_.elapsed() / 1000.0, 1.0) : 0.0; }

double Storm::Strike::at(double t) const {
    const double u = t - t0;
    for (int i = 0; i < start.size(); ++i) {
        if (u < start[i]) return 0;
        if (u < start[i] + on[i]) return level[i];
        if (i == start.size() - 1) return level[i] * std::exp(-(u - start[i] - on[i]) / fade);
    }
    return 0;
}

double Storm::Strike::end() const { return start.isEmpty() ? t0 : t0 + start.last() + on.last() + 6 * fade; }

void Storm::tick() {
    const qint64 now = clock_.elapsed();
    const double dt = qMin(0.1, (now - last_) / 1000.0);
    last_ = now;
    if (!assets_) {
        if (!loading_ && sinceTry_.elapsed() > 10000) tryLoad();  // Deception set up meanwhile
        return;
    }
    const bool quiet = silent && silent();
    // the level as Options has it, read every time: a change there is heard at once
    const double volume = envVolume_ >= 0 ? envVolume_ : cfg::stormVolume() / 100.0;
    const bool mute = quiet || volume <= 0;
    if (soundAllowed_) {
        if (player_ && player_->broken()) {  // the sound device went away (headphones unplugged ...): again soon
            applog::write(QStringLiteral("storm: the sound device stopped; trying again"));
            player_.reset();
            paused_ = false;
            sinceBroken_.start();
        }
        if (!player_ && !mute && (!sinceBroken_.isValid() || sinceBroken_.elapsed() > 3000)) {
            auto p = std::make_unique<Player>(assets_, everPlayed_);
            if (p->open()) {
                player_ = std::move(p);
                everPlayed_ = true;
                level_ = 0;
            } else {
                sinceBroken_.start();
            }
        }
        // out in a third of a second when a game opens, back in over a second and a bit when it closes
        level_ = mute ? qMax(0.0, level_ - dt / 0.35) : qMin(1.0, level_ + dt / 1.2);
        if (player_) {
            if (mute && level_ <= 0 && !paused_) {
                player_->setLevel(0);
                player_->pause();
                paused_ = true;
                applog::write(quiet ? QStringLiteral("storm: sound paused (a game is open, a song is previewed or "
                                                     "nothing is set up)")
                                    : QStringLiteral("storm: sound paused (launcher music at 0)"));
            } else if (!mute && paused_) {
                player_->resume();
                paused_ = false;
                applog::write(QStringLiteral("storm: sound back"));
            }
            if (!paused_) player_->setLevel(float(volume * level_ * level_));
        }
    }
    t_ += dt;  // (drawn only where it is looked at: Backdrop::tick)
    if (t_ >= nextStrike_) nextStrike_ = t_ + strike(lastBig_ < -50);  // the first one is a big one
    for (int i = 0; i < thunder_.size();) {
        if (t_ >= thunder_[i].at) {
            if (player_ && !paused_) player_->clap(thunder_[i].big);
            thunder_.removeAt(i);
        } else {
            ++i;
        }
    }
    strikes_.removeIf([this](const Strike& s) { return t_ > s.end(); });
}

double Storm::strike(bool big) {
    Strike s;
    s.t0 = t_;
    // two to four flickers, the last fading (the game's: on for a few frames, off as long, on again)
    const int n = 2 + pick(3);
    double at = 0;
    for (int i = 0; i < n; ++i) {
        const double on = rnd(0.05, 0.13);
        s.start << at;
        s.on << on;
        s.level << rnd(0.5, 1.0);
        at += on + rnd(0.05, 0.1);
    }
    s.fade = rnd(0.25, 0.55);
    const double left = kMiddle - span_ / 2, right = kMiddle + span_ / 2;
    s.glow = pick(4);
    s.glowAt = QPointF(rnd(left + 70, right - 70), rnd(45, 175));
    s.fromLeft = s.glowAt.x() < kMiddle;
    if (big || chance(0.45)) {
        s.bolt = pick(5);
        s.boltFlip = chance(0.5);
        s.boltAt = kBolts[s.bolt].across ? s.glowAt : QPointF(s.glowAt.x() + rnd(-40, 40), rnd(-10, 35));
    }
    strikes_ << s;
    // the thunder: after most flashes, now and then the long one
    if (big) {
        thunder_ << Thunder{t_ + rnd(0.15, 0.3), true};
        lastBig_ = t_;
    } else if (chance(0.8)) {
        const bool b = t_ - lastBig_ > 20 && chance(0.25);
        if (b) lastBig_ = t_;
        thunder_ << Thunder{t_ + rnd(0.1, 0.5), b};
    }
    return chance(0.4) ? rnd(0.35, 0.8) : rnd(3.5, 9.0);  // now and then the sky flashes again at once
}

void Storm::prepare() {
    const auto& t = assets_->tex;
    auto plain = [](const QImage& img) { return img.convertToFormat(QImage::Format_ARGB32_Premultiplied); };
    // as the game's vertex colours draw them: a tint and a fade, and for the top clouds a fade toward one corner
    auto tinted = [](const QImage& src, double r, double g, double b, const std::function<double(double, double)>& a) {
        QImage img = src.convertToFormat(QImage::Format_ARGB32);
        const double w = qMax(1, img.width() - 1), h = qMax(1, img.height() - 1);
        for (int y = 0; y < img.height(); ++y) {
            auto* row = reinterpret_cast<QRgb*>(img.scanLine(y));
            for (int x = 0; x < img.width(); ++x) {
                const QRgb v = row[x];
                row[x] = qRgba(int(qRed(v) * r + 0.5), int(qGreen(v) * g + 0.5), int(qBlue(v) * b + 0.5),
                               int(qAlpha(v) * a(x / w, y / h) + 0.5));
            }
        }
        return img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    };
    pre_.insert(QStringLiteral("sky"), plain(t[QStringLiteral("LAYER_10_8BIT")]));
    pre_.insert(QStringLiteral("bank"), tinted(t[QStringLiteral("LONGCLOUDBANK")], 0.596, 0.675, 0.620,
                                               [](double, double) { return 0.412; }));
    pre_.insert(QStringLiteral("layer2"), tinted(t[QStringLiteral("CLOUDLAYER2")], 0.427, 0.502, 0.435,
                                                 [](double, double) { return 0.706; }));
    pre_.insert(QStringLiteral("top"), tinted(t[QStringLiteral("TOPCLOUDS")].copy(0, 0, 387, 193), 1, 1, 1,
                                              [](double u, double v) { return 0.784 - 0.321 * u * (1 - v); }));
    pre_.insert(QStringLiteral("rotator"), plain(t[QStringLiteral("ROTATORCLOUDS")]));
    for (const Glow& g : kGlows) {
        const QImage& img = t[QLatin1String(g.name)];
        const int w = int(std::lround(img.width() * g.u)), h = int(std::lround(img.height() * g.v));
        pre_.insert(QLatin1String(g.name), plain(img.copy(0, 0, w, h)));
    }
    for (const Bolt& b : kBolts) pre_.insert(QLatin1String(b.name), plain(t[QLatin1String(b.name)]));
}

// the game's two bands of dark green over the sky: one up from its horizon, one down from its top
void Storm::buildFog(const QSize& size) {
    const double c = size.height() / 300.0;
    fogLow_ = QImage(size, QImage::Format_ARGB32_Premultiplied);
    fogLow_.fill(Qt::transparent);
    {
        QPainter f(&fogLow_);
        QLinearGradient g(0, 65 * c, 0, 291 * c);
        g.setColorAt(0, QColor(10, 32, 16, 0));
        g.setColorAt(1, QColor(10, 21, 12, 250));
        f.fillRect(fogLow_.rect(), g);
    }
    fogHigh_ = QImage(size, QImage::Format_ARGB32_Premultiplied);
    fogHigh_.fill(Qt::transparent);
    {
        QPainter f(&fogHigh_);
        QLinearGradient g(0, -15 * c, 0, 163 * c);
        g.setColorAt(0, QColor(8, 24, 12, 250));
        g.setColorAt(1, QColor(10, 32, 16, 0));
        f.fillRect(fogHigh_.rect(), g);
    }
}

const QImage& Storm::frame(const QSize& window) {
    if (!assets_ || window.width() < 2 || window.height() < 2) return canvas_;
    // a canvas at about the game's own resolution (its sky 300 of its units high, 1.2 pixels each), the window's shape
    constexpr int kHigh = 360;
    constexpr double c = kHigh / 300.0;
    const int w = qBound(64, int(std::lround(kHigh * double(window.width()) / window.height())), 4096);
    if (canvas_.size() != QSize(w, kHigh)) {
        canvas_ = QImage(w, kHigh, QImage::Format_RGB32);  // opaque: a plain copy, scaled, over the window
        buildFog(canvas_.size());
    }
    if (pre_.isEmpty()) prepare();
    span_ = w / c;
    auto X = [&](double gx) { return w / 2.0 + (gx - kMiddle) * c; };
    QPainter q(&canvas_);
    q.setCompositionMode(QPainter::CompositionMode_Source);
    q.fillRect(canvas_.rect(), QColor(10, 21, 12));
    q.setCompositionMode(QPainter::CompositionMode_SourceOver);
    q.setRenderHint(QPainter::SmoothPixmapTransform);
    // a layer that goes round: `img` drawn iw x ih every `period` from `left` (where the game had it), moving `speed`
    // units a second to the left as the game's does
    auto band = [&](const QImage& img, double left, double top, double period, double iw, double ih, double speed) {
        const double pw = period * c;
        double x = std::fmod(X(left) - speed * c * t_, pw);
        if (x > 0) x -= pw;
        for (; x < w; x += pw) q.drawImage(QRectF(x, top * c, iw * c, ih * c), img);
    };
    // the sky itself; the lightning in it, behind the clouds
    band(pre_[QStringLiteral("sky")], 101.3 - 0.038 * 604.16, -3.7, 604.16, 604.16, 294.4, 4.21);
    for (const Strike& s : std::as_const(strikes_)) {
        const double lv = s.at(t_);
        if (lv <= 0.003) continue;
        const Glow& g = kGlows[s.glow];
        q.setOpacity(qMin(1.0, lv));
        q.drawImage(QRectF(X(s.glowAt.x() - g.w / 2), (s.glowAt.y() - g.h / 2) * c, g.w * c, g.h * c),
                    pre_[QLatin1String(g.name)]);
        if (s.bolt >= 0 && t_ - s.t0 < 0.45) {
            const Bolt& b = kBolts[s.bolt];
            const QRectF r(X(s.boltAt.x() - b.w / 2), (s.boltAt.y() - (b.across ? b.h / 2 : 0)) * c, b.w * c, b.h * c);
            q.setOpacity(qMin(1.0, lv * 1.3));
            q.save();
            if (s.boltFlip) {
                q.translate(r.center());
                q.scale(-1, 1);
                q.translate(-r.center());
            }
            q.drawImage(r, pre_[QLatin1String(b.name)]);
            q.restore();
        }
    }
    q.setOpacity(1);
    band(pre_[QStringLiteral("bank")], 8.03 - 0.082 * 709.95, 6.95, 709.95, 709.95, 294.4, 10.65);
    {  // the cloud that turns: in at the right, drifting left and a little down, out at the left, round again
        const double path = span_ + 400, period = path / 7.4;
        const double tau = std::fmod(t_ + period * 0.3, period);
        q.save();
        q.translate(X(kMiddle + span_ / 2 + 200 - 7.4 * tau), (150 + 1.03 * tau) * c);
        q.rotate(-18.5 - 3.37 * t_);
        q.setOpacity(0.525 + 0.25 * std::sin(2 * kPi * t_ / 33.0 + 0.5));
        q.drawImage(QRectF(-145 * c, -128 * c, 290 * c, 256 * c), pre_[QStringLiteral("rotator")]);
        q.restore();
    }
    band(pre_[QStringLiteral("layer2")], 108 - 0.0866 * 607.36, -18, 607.36, 607.36, 256, 9.62);
    q.drawImage(0, 0, fogLow_);
    band(pre_[QStringLiteral("top")], 615.05, -7, 600, 386.95, 193, 13.0);
    q.drawImage(0, 0, fogHigh_);
    // the flash: the sky lit from the strike's side, fading across
    double flash = 0;
    bool fromLeft = true;
    for (const Strike& s : std::as_const(strikes_)) {
        const double lv = s.at(t_);
        if (lv > flash) {
            flash = lv;
            fromLeft = s.fromLeft;
        }
    }
    if (flash > 0.003) {
        QLinearGradient g(fromLeft ? 0 : w, 0, fromLeft ? w : 0, 0);
        g.setColorAt(0, QColor::fromRgbF(0.88f, 1.0f, 1.0f, float(0.62 * flash)));
        g.setColorAt(1, QColor::fromRgbF(1.0f, 1.0f, 1.0f, 0.0f));
        q.fillRect(canvas_.rect(), g);
    }
    q.end();
    return canvas_;
}

}  // namespace storm
