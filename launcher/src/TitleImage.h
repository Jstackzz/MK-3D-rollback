#pragma once
// A game's own logo: the title image its xbe carries for the Xbox dashboard ($$XTIMAGE, an XPR0 DXT texture, 128x128
// in the three games), read from the player's extracted game, so the release ships none of it. The games show the
// same image as their window icon (runtime patch 0034, app/title_image.cpp).

#include <QByteArray>
#include <QImage>
#include <QString>

namespace titleimage {
QImage fromXbe(const QByteArray& xbe);  // null when it has none in a format read here (DXT1, DXT3, DXT5)
QImage forGame(const QString& gameId);  // from the game's extracted default.xbe; null before it is extracted

// The home's card picture from the game's own art, 4:3, read from the player's extracted game (none of it ships):
// Deception's title screen (art/attract.ssf, the picture behind PRESS START: the MK dragon, Havik, MORTAL KOMBAT
// DECEPTION); Armageddon's cast picture from its Krypt (art/krypt_art.ssf's first piece, every fighter under Blaze) with
// the game's MORTAL KOMBAT ARMAGEDDON logo from its title screen (art/attract.ssf) in the corner. Null for Deadly
// Alliance (its picture ships with the launcher, GameArt.h) and before the game is extracted.
QImage cardPicture(const QString& gameId);
}  // namespace titleimage
