#pragma once
// The games' pictures for the home's cards and the backdrop, none of them shipped: stills of the player's own game,
// taken from its window while it runs (the first time a game is played its card and the backdrop fill up), and until
// there are any, the game's own logo from the player's extracted disc (TitleImage.h). The stills are kept beside the
// launcher's settings, in art\<game>.

#include <QHash>
#include <QImage>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QTimer>

#include <functional>

class GameProcess;

namespace gameart {
QString folder(const QString& gameId);       // MK3D_ART_DIR\<game> when that is set (development), else the data folder's
QStringList stills(const QString& gameId);   // the pictures kept, newest first
QImage logo(const QString& gameId);          // the disc's title image; null before the game is extracted
int revision();                              // goes up whenever a still is kept or a logo may have changed
void bump();
bool looksLikeGame(const QImage& picture);   // not a black, blank or flat window
void keep(const QString& gameId, const QImage& picture);
// large and soft: `source` filling `size`, blurred
QImage soft(const QImage& source, const QSize& size);
constexpr int kStills = 8;
}  // namespace gameart

// while a game the launcher started runs, a picture of its window now and then: quickly until the game has its
// stills, then one every few minutes in place of the oldest
class GameArtGrabber : public QObject {
    Q_OBJECT
public:
    GameArtGrabber(std::function<QList<GameProcess*>()> running, QObject* parent = nullptr);

private:
    void tick();
    std::function<QList<GameProcess*>()> running_;
    QTimer timer_;
    QHash<QString, qint64> lastKept_;   // game -> when its last still was kept
    QHash<qint64, qint64> seenSince_;   // pid -> when it was first seen running
};
