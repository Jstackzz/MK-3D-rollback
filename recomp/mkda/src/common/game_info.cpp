#include "app/app.h"
#include "game/diag.h"
#include "game/pads.h"
#include "mk3d/border.h"
#include "mk3d/framedata.h"
#include "mk3d/link.h"
#include "mk3d/names.h"
#include "mk3d/practice.h"
#include "mk3d/record.h"

namespace {

// window messages: F7 and F8 for the practice frame data, F9 to F12 for the practice record, then the close
// requests' log
bool Message(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    if (mk3d::record::Message(hwnd, msg, wp, lp, result)) return true;
    mk3d::framedata::Message(hwnd, msg, wp, lp, result);
    return mkda::WindowMessage(hwnd, msg, wp, lp, result);
}

// the overlays: the players' names over an online fight, the practice frame data and record
void OverlayWindow(void* hwnd) {
    mk3d::framedata::Window(hwnd);
    mk3d::names::Window(hwnd);
    mk3d::practice::OwnInputDisplay();  // Deadly Alliance's practice shows the player's inputs by itself
}

void OverlayUi(double fps) {
    mk3d::border::Ui();
    mk3d::names::Ui(fps);
    mk3d::framedata::Ui(fps);
    mk3d::record::Ui(fps);
    mk3d::practice::Ui(fps);
}

}  // namespace

// what the runtime asks of the game; strings must be set, hooks may stay null
const app::GameInfo app::kGame = {
    .title = L"Mortal Kombat: Deadly Alliance", // window and splash
    .short_title = L"MKDA",                     // message boxes
    .name = L"MKDA",                            // window classes, crash dumps, handover event
    .log = "game",                              // log file prefix
    .settings = "settings.toml",                // settings file beside the exe
    .splash = L"splash",                        // optional splash.png or splash.bmp beside the exe
    .missing = L"Put the game in the assets folder: its disc image (.iso), or default.xbe with its folders beside it.",
    .images = {{"default.xbe", "MKDA"}},        // each recompiled xbe and its exe, for title launches
    .options = {},                              // game settings kept in the settings file
    .load = nullptr,                            // reads more from the settings file's toml::table
    .save = nullptr,                            // writes more into it
    .init = mk3d::link::ApplyLauncherDisplay,   // after the settings load, before the window and boot
    .loaded = nullptr,                          // image in memory, before its entry point runs
    .window = OverlayWindow,                    // the game window is up
    .message = Message,                         // window messages first; true takes one (F7, logs close requests)
    .ui = OverlayUi,                            // ImGui drawing each frame
    .pad = mkda::PadHook,                       // scripted test input now, netplay input later
    .rumble = nullptr,                          // changes a rumble before it is set
    .widescreen = false,                        // no 16:9 layout: stretched to a wide screen, or 4:3 between bars
};
