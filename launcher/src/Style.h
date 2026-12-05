#pragma once
// The launcher's look: dark palette, deep red accent, QSS sheet, and the MK3D logo and icon.

#include <QFont>
#include <QIcon>
#include <QPalette>
#include <QPixmap>
#include <QString>

namespace style {
QPalette palette();
QString sheet();
// the classic launcher's sheet is sheet(), as it always was (the first run's set-up screen); the new layout's is
// layoutSheet(), for the controls the launcher does not paint itself (Rows.h, Shell.h), at the scale the window has
// now (theme::scale)
QString layoutSheet();
QPixmap logo(int height);  // the MK3D logo (launcher/data/logo), height pixels tall before display scaling
// a player's connection as an icon: "wifi" the Wi-Fi fan (a dot under three arcs, orange: wireless drops and delays
// packets now and then), "ethernet" (wired) four rising bars in green; a null pixmap for anything else
QPixmap linkIcon(const QString& link, int size);
QString linkName(const QString& link);  // its tooltip: "Wi-Fi", "Wired (Ethernet)", ...
QIcon appIcon();
// a ranked title's badge (launcher/data/ranks, as the server names the title: "Chosen One"), height pixels tall before
// display scaling, as wide as the badges' box (2.4 times its height; each badge centred in it, so they line up; the
// MK ranks' (MK King, MK Emperor, MK God, MK God Prime) -big ones are wider, 1.5 x 0.85 times Eldest God's badge and
// 0.85 of its height, their regular ones Eldest God's area in their own wider shape (MK God Prime's, Deadly Alliance's
// only rank, for the top bar's name)); a null pixmap for a title without one
// big: the title's larger picture (<key>-big.png) where it has one, as rankScale above 1 draws it
// longer: the title's longer picture (<key>-long.png, 2.0.8's) where it has one, as rankLonger asks for
QPixmap rankBadge(const QString& title, int height, bool big = false, bool longer = false);
// the title as the badges' files and the games name it: lower case, dashes for spaces ("chosen-one"); "" for none
QString rankKey(const QString& title);
// how many times the others' size a title's badge is drawn in a game's pages: 1.3 for Eldest God and the four ranks
// above it in Deadly Alliance (as in its fights), 1 for the rest; where a badge goes asks rankBadge for
// this many times its height (big) and makes room for it
qreal rankScale(const QString& title, const QString& gameId);
// whether a title's badge is drawn longer in a game's pages (rankBadge's longer), as tall: Warrior to Commander 1.2
// times as wide, Grandmaster to Demi God 1.4, God, Elder God and Titan 1.45 in Deadly Alliance (as in its fights), as
// 2.0.8 drew them in every game; the regular width in the rest (the owner, 2026-12-05: "make it so that the rank badges
// are only big for mk da")
bool rankLonger(const QString& title, const QString& gameId);
// a picture without its see-through margins (a badge without the room its box leaves at its sides)
QPixmap trimmed(const QPixmap& pm);
}  // namespace style
