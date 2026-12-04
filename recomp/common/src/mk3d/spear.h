#pragma once
// Scorpion's GET OVER HERE!, the sound of an opponent found in the game's own online menu (2026-12-04, the owner's
// word: "the game plays Scorpion's spear line, taken from that game's own sounds"). It is stream 4 of the game's
// sndsxbox\c_scorpion.msx in all three games (1 is COME HERE!): Deadly Alliance's bank of version 1, Deception's and
// Armageddon's of version 2 (tools/py/msxbank.py), Xbox ADPCM, 22050 Hz, mono, 1.8 s. It plays through the game's own
// DirectSound (the runtime's, xdk/dsound.cpp) as a sound buffer of ours, at the level of the game's fighter voices
// (volume.h, the launcher's VOICES slider). XBE_DSOUND_TRACE shows its buffer made and played in the log.
struct X86Context;

namespace mk3d::spear {

// main thread, outside a match (never under the netplay's frame clock): the line from its start (again: from the start)
void Play(X86Context& ctx);

}  // namespace mk3d::spear
