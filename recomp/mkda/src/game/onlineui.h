#pragma once
// Deadly Alliance's ONLINE entry (a ninth main menu row) and the online menu's drawing in the game's own text font;
// see onlineui.cpp and mk3d/online.h.

struct X86Context;

namespace mkda::onlineui {

// the main menu's confirmation hook (events.cpp sub_000E3CC0): the confirmed item was the ONLINE row and opened the
// online menu, so the game's own confirmation does not run
bool TakeConfirm(X86Context& ctx, int item);

}  // namespace mkda::onlineui
