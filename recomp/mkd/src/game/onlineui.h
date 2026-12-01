#pragma once
// Deception's ONLINE entry (the main menu's XBOX LIVE entry, renamed) and the online menu's drawing in the game's own
// menu font; see onlineui.cpp and mk3d/online.h.
#include <cstdint>

namespace mkd::onlineui {

// the menu action hook (events.cpp sub_0014EF20): this confirmation was the ONLINE entry's and opened the online
// menu, so the action is not set
bool TakeConfirm(uint32_t action);

}  // namespace mkd::onlineui
