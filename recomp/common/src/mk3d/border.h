#pragma once
// The game's border picture: behind the frame wherever the frame does not fill the window. That is the bars beside
// Deadly Alliance's 4:3 picture on a wide screen when the player has the stretch off, the bars beside Deception's and
// Armageddon's 16:9 picture on a wider screen, and the bars above and below a 16:9 picture on a narrower one. The
// picture (recomp/common/data/borders/<game>.jpg, built into the executable: borders.cmake) covers the whole window, its
// middle behind the frame, never stretched (runtime patch 0054, gpu::SetBarsPicture); a soft shadow falls on it along
// the frame's edges. A picture that fills the window (the stretch on, the default) shows none of it. Looks only:
// nothing the game is told changes. MK3D_BORDER=0 keeps the bars black.

namespace mk3d::border {

void Init();  // once, before the window: the picture named to the renderer
void Ui();    // each frame, with the runtime's UI lock held: the shadow along the frame's edges

}  // namespace mk3d::border
