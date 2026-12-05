#pragma once
// Each player's rank badge in an online fight, and in one watched: beside the timer, standing on their health bar
// (P1's on the timer's left, P2's on its right). The launcher's start line names each side's ranked title (p1_rank,
// p2_rank: lower case, dashes for spaces, "chosen-one"; "-" none), which the link hands over for an online or a
// watched match. In the launcher's practice (alone, or while a search waits) MK3D_PLAYER_RANK names the player's own,
// shown on P1's side, the player's fighter (the dummy has none). Its picture (recomp/common/data/ranks/<title>.png, built
// into the executable: ranks.cmake) goes into the game's own frame just before the HUD draws its bars, so the bars,
// the timer and the rest of the HUD go over it where they meet, and it slides off and fades with the HUD (runtime
// patch 0043, d3d::DrawPicture; the picture from memory: patch 0052). Each
// game says where its bars and timer are; the players' names above the bars (names.h) keep clear of the badges.
// In Deadly Alliance Eldest God's badge is larger than the others' (1.3 times, from its own wider picture
// eldest-god-big.png): taller than the room above the bars (which every badge's box fills), it reaches up to near
// the top of the screen and its foot goes further behind the bars, which the HUD draws over it. A game whose Place gives
// no room for it (Deception, Armageddon) shows the regular one. The MK ranks above it (MK King, MK Emperor, MK God,
// and MK God Prime in Deadly Alliance only) are, in Deadly Alliance, 0.85 as tall as Eldest God's badge shows above the
// bars and 1.5 x 0.85 times as wide, standing on the bars against the timer with nothing behind them (their names are
// at their foot); in Deception and Armageddon they show as much area as Eldest God's, in their own wider shape (the
// owner: "bigger only in DA"). Deadly Alliance also draws the badges from Warrior to Titan longer (Adapter::longer).
// Beginner to Eldest God are squared-off plates since 2026-12-05 (make_ranks.py SQUARE): Eldest God's larger one
// stands on the bars like the MK ranks'.
// <prefix>_TEST_RANKS=god|beginner shows badges in any fight (screenshots of an offline one);
// <prefix>_TEST_RANK_SIZE=<lines> tries another height; <prefix>_TEST_RANK_BIG=0 draws Eldest God at the others' size.
#include <cstdint>
#include <string>

namespace mk3d::ranks {

// where the badges go this frame, in the HUD's own units across (the frame is hud_width of them wide: 640, or 720 in
// Deception's and Armageddon's 16:9 frame) and its 480 lines down: P1's ends at inner[0] (its right edge, on the
// timer's side), P2's starts at inner[1] (its left edge); both stand on the line `bottom` (the bars' top edge) and fit
// in a box `height` lines tall and 2.4 times as wide as it looks on screen (a badge wider than that is shorter)
struct Place {
    float hud_width = 640;
    float inner[2] = {};
    float bottom = 0;
    float height = 0;
    // for a badge drawn larger than the box (Eldest God's): the lines above `bottom` it may reach once the HUD is in
    // (to just under the top of the screen), and the lines under `bottom` the bars still cover beside the timer, where
    // its foot may go; 0: none drawn larger
    float room = 0;
    float behind = 0;
    // the textures (D3D texture headers, as a draw's textures[0]) before whose first draw this frame the badges go:
    // the HUD's first draws at the bars; 0 unused
    uint32_t anchor[4] = {};
};

struct Adapter {
    // where the badges go this frame; false while the fight's HUD is not up. Main thread, at the top of a frame.
    bool (*place)(Place& out);
    // the ranks from Warrior to Titan drawn longer by bracket (1.2 / 1.4 / 1.45 times as wide, as tall), in the fights
    // and through Badge in the online menu: Deadly Alliance's only (the owner, 2026-12-05: "make it so that the rank
    // badges are only big for mk da")
    bool longer = false;
};

// the game's adapter, once at start
void Install(const Adapter& adapter);

// a match's two ranks, as the start line names them; empty or "-": none (an offline match, the match over)
void SetPlayers(const std::string& p1, const std::string& p2);

// the room the players' names have above the bars (names.cpp), in frame pixels: P1's ends before P1's badge, P2's
// starts after P2's; unchanged for a side without one. Any thread.
void KeepClear(float& p1_end, float& p2_start);

// a rank's regular badge for another screen (the online menu's OPPONENT FOUND: online.cpp), by its key as the
// launcher names it (lower case, dashes for spaces): the renderer's picture id and its width over its height; false
// when there is no picture of it. A rank the game has only the larger picture of (MK God Prime, Deadly Alliance's
// only) gives that one. Any thread.
bool Badge(const std::string& rank, uint32_t& picture, float& aspect);

}  // namespace mk3d::ranks
