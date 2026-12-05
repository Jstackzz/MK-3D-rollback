#pragma once
// The games' pictures for the home's cards and the backdrop. Deadly Alliance's ships with the launcher (the owner's
// picture, data/art/mkda.jpg); Deception's and Armageddon's come from the player's own extracted game, so the release
// ships none of their art (TitleImage.h cardPicture); before a game is extracted, its card shows the logo from its
// default.xbe if it has one, else its short name.
//
// The launcher no longer takes pictures of the games' windows. Those it kept before (art\<game>\still-*.jpg beside its
// settings) are deleted once (dropStills).

#include <QImage>
#include <QSize>
#include <QString>

namespace gameart {
QImage picture(const QString& gameId);  // the card's picture, about 4:3; null when the game has none here yet
QImage logo(const QString& gameId);     // the disc's title image; null before the game is extracted
int revision();                         // goes up whenever a game's pictures may have changed (a game extracted)
void bump();
void dropStills();                      // deletes the pictures of the games' windows earlier versions kept
// large and soft: `source` filling `size`, blurred
QImage soft(const QImage& source, const QSize& size);
}  // namespace gameart
