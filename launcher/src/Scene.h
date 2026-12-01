#pragma once
// The new layout's popups: every dialog opened while it is on (scene::setActive) is an overlay in it: no window
// frame, a dark gold-edged panel with room around its contents, the launcher dimmed under it. Dialogs are dressed from
// outside (an application event filter), so their own code stays as it is; one that lays out its own heading (the
// account window, MATCH FOUND) says so with the property "ownHeading", the others get their window title drawn in
// gold above their contents.

class QWidget;

namespace scene {
void install(QWidget* mainWindow);  // once; dialogs are dressed while the scene is on
void setActive(bool on);
bool active();
}  // namespace scene
