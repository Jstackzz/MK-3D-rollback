#pragma once
// The games' pictures for the home's cards and the backdrop: the owner's picture of each game with its logo, shipped
// with the launcher (data/art/<game>.jpg). A game without one shows the logo from its default.xbe once extracted
// (TitleImage.h), else its short name.
//
// The launcher no longer takes pictures of the games' windows. Those it kept before (art\<game>\still-*.jpg beside its
// settings) are deleted once (dropStills).

#include <QImage>
#include <QSize>
#include <QString>

namespace gameart {
QImage picture(const QString& gameId);  // the card's picture, 4:3 or wider; null when the game has none
QImage logo(const QString& gameId);     // the disc's title image; null before the game is extracted
int revision();                         // goes up whenever a game's logo may have changed (a game extracted)
void bump();
void dropStills();                      // deletes the pictures of the games' windows earlier versions kept
// large and soft: `source` filling `size`, blurred
QImage soft(const QImage& source, const QSize& size);
}  // namespace gameart
