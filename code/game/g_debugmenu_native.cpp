// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_debugmenu_native.h"
extern "C" {
#include "g_menu.h"
}

namespace {
/** Record offsets, sizes and limits of menu/debugmenu.c. */
constexpr int kAltLabelLength = 4;
constexpr int kCameraMatrixMode = 9;
constexpr int kCameraMoveMode = 3;
constexpr int kCameraPropMode = 4;
constexpr int kCameraPropModeAlt = 5;
constexpr int kMatrixLabelAltOffset = 8;
constexpr int kMatrixLabelLength = 7;
constexpr int kPlayerPropViewOffset = 904;
constexpr int kPlayerSavedViewOffset = 384;
constexpr int kPropLabelLength = 9;
constexpr int kSoundOff = 151;
constexpr int kSoundOn = 150;
} // namespace

/** Stores the debug menu joystick mode. */
void DebugMenuUnit::debugmenuSetJoyMode() {
    slot(globals.debugmenujoymode) = arg(0);
}

/** Returns the debug menu joystick mode. */
void DebugMenuUnit::debugmenuGetJoyMode() {
    result(word(globals.debugmenujoymode));
}

/** Switches the camera to the move view. */
void DebugMenuUnit::startmoveview() {
    slot(globals.camera) = kCameraMoveMode;
}

/** Switches the camera to the game view. */
void DebugMenuUnit::startgameview() {
    slot(globals.camera) = 0;
}

/** Switches the camera to the third person view. */
void DebugMenuUnit::startthirdpersonview() {
    slot(globals.camera) = 1;
}

/** Cycles the prop view of the current player. */
void DebugMenuUnit::cyclepropview() {
    auto player = word(globals.currentplayer);
    slot(player + kPlayerPropViewOffset) = word(player + kPlayerSavedViewOffset);
    auto &mode = slot(globals.camera);
    mode =
        mode == kCameraPropMode || mode == kCameraPropModeAlt ? kCameraMatrixMode : kCameraPropMode;
}

/** Returns the menu text that names the current prop view. */
void DebugMenuUnit::getpropview() {
    if (!word(word(globals.currentplayer) + kPlayerPropViewOffset)) {
        return menuText(false);
    }
    auto mode = word(globals.camera);
    bool prop = mode == kCameraPropMode || mode == kCameraPropModeAlt;
    const uint32_t matrix_offset = mode == kCameraMatrixMode ? 0 : kMatrixLabelAltOffset;
    auto label = prop ? globals.propLabel : globals.matrixLabel + matrix_offset;
    const uint32_t matrix_length = mode == kCameraMatrixMode ? kMatrixLabelLength : kAltLabelLength;
    unsigned n = prop ? kPropLabelLength : matrix_length;
    std::memcpy(memory<char>(globals.propText, n), memory<char>(label, n), n);
    result(globals.propText);
}

/** Flips the invincible setting and plays its sound. */
void DebugMenuUnit::toggleinvincible() {
    auto &flag = slot(globals.invincible);
    flag = 1 - flag;
    guestCall(globals.soundStart, flag ? kSoundOn : kSoundOff);
}

/** Stands in for a menu action the game never finished. */
void DebugMenuUnit::notdone() {}

/** Returns the menu text word that shows a setting as on or off. */
void DebugMenuUnit::menuText(bool enabled) {
    result(word(enabled ? globals.ontext : globals.offtext));
}

/** Returns the menu text that shows the moveview setting. */
void DebugMenuUnit::getmoveview() {
    menuText(word(globals.camera) == kCameraMoveMode);
}

/** Returns the menu text that shows the gameview setting. */
void DebugMenuUnit::getgameview() {
    menuText(word(globals.camera) == 0);
}

/** Returns the menu text that shows the thirdpersonview setting. */
void DebugMenuUnit::getthirdpersonview() {
    menuText(word(globals.camera) == 2);
}

/** Returns the menu text that shows the displaypos setting. */
void DebugMenuUnit::getdisplaypos() {
    menuText(word(globals.displaypos));
}

/** Flips the displaypos setting. */
void DebugMenuUnit::toggledisplaypos() {
    dfs_toggle(memory<uint32_t>(globals.displaypos), nullptr);
}

/** Returns the menu text that shows the invincible setting. */
void DebugMenuUnit::getinvincible() {
    menuText(word(globals.invincible));
}

/** Returns the menu text that shows the invisible setting. */
void DebugMenuUnit::getinvisible() {
    menuText(word(globals.invisible));
}

/** Flips the invisible setting. */
void DebugMenuUnit::toggleinvisible() {
    dfs_toggle(memory<uint32_t>(globals.invisible), nullptr);
}

/** Returns the menu text that shows the collisions setting. */
void DebugMenuUnit::getcollisions() {
    menuText(word(globals.collisions));
}

/** Flips the collisions setting. */
void DebugMenuUnit::togglecollisions() {
    dfs_toggle(memory<uint32_t>(globals.collisions), nullptr);
}

/** Returns the menu text that shows the displayspeed setting. */
void DebugMenuUnit::getdisplayspeed() {
    menuText(word(globals.displayspeed));
}

/** Flips the displayspeed setting. */
void DebugMenuUnit::toggledisplayspeed() {
    dfs_toggle(memory<uint32_t>(globals.displayspeed), nullptr);
}

/** Returns the menu text that shows the displayperfstats setting. */
void DebugMenuUnit::getdisplayperfstats() {
    menuText(word(globals.displayperfstats));
}

/** Flips the displayperfstats setting. */
void DebugMenuUnit::toggledisplayperfstats() {
    dfs_toggle(memory<uint32_t>(globals.displayperfstats), nullptr);
}

/** Returns the menu text that shows the displayrooms setting. */
void DebugMenuUnit::getdisplayrooms() {
    menuText(word(globals.displayrooms));
}

/** Flips the displayrooms setting. */
void DebugMenuUnit::toggledisplayrooms() {
    dfs_toggle(memory<uint32_t>(globals.displayrooms), nullptr);
}

/** Returns the menu text that shows the viewportals setting. */
void DebugMenuUnit::getviewportals() {
    menuText(word(globals.viewportals));
}

/** Flips the viewportals setting. */
void DebugMenuUnit::toggleviewportals() {
    dfs_toggle(memory<uint32_t>(globals.viewportals), nullptr);
}

/** Returns the menu text that shows the viewportalrects setting. */
void DebugMenuUnit::getviewportalrects() {
    menuText(word(globals.viewportalrects));
}

/** Flips the viewportalrects setting. */
void DebugMenuUnit::toggleviewportalrects() {
    dfs_toggle(memory<uint32_t>(globals.viewportalrects), nullptr);
}

/** Returns the menu text that shows the viewfloors setting. */
void DebugMenuUnit::getviewfloors() {
    menuText(word(globals.viewfloors));
}

/** Flips the viewfloors setting. */
void DebugMenuUnit::toggleviewfloors() {
    dfs_toggle(memory<uint32_t>(globals.viewfloors), nullptr);
}

/** Returns the menu text that shows the viewwalls setting. */
void DebugMenuUnit::getviewwalls() {
    menuText(word(globals.viewwalls));
}

/** Flips the viewwalls setting. */
void DebugMenuUnit::toggleviewwalls() {
    dfs_toggle(memory<uint32_t>(globals.viewwalls), nullptr);
}

/** Returns the menu text that shows the viewvolumes setting. */
void DebugMenuUnit::getviewvolumes() {
    menuText(word(globals.viewvolumes));
}

/** Flips the viewvolumes setting. */
void DebugMenuUnit::toggleviewvolumes() {
    dfs_toggle(memory<uint32_t>(globals.viewvolumes), nullptr);
}

/** Returns the menu text that shows the viewguns setting. */
void DebugMenuUnit::getviewguns() {
    menuText(word(globals.viewguns));
}

/** Flips the viewguns setting. */
void DebugMenuUnit::toggleviewguns() {
    dfs_toggle(memory<uint32_t>(globals.viewguns), nullptr);
}

/** Returns the menu text that shows the viewbg setting. */
void DebugMenuUnit::getviewbg() {
    menuText(word(globals.viewbg));
}

/** Flips the viewbg setting. */
void DebugMenuUnit::toggleviewbg() {
    dfs_toggle(memory<uint32_t>(globals.viewbg), nullptr);
}

/** Returns the menu text that shows the padlinkedit setting. */
void DebugMenuUnit::getpadlinkedit() {
    menuText(word(globals.padlinkedit));
}

/** Flips the padlinkedit setting. */
void DebugMenuUnit::togglepadlinkedit() {
    dfs_toggle(memory<uint32_t>(globals.padlinkedit), memory<uint32_t>(globals.propedit));
}

/** Returns the menu text that shows the propedit setting. */
void DebugMenuUnit::getpropedit() {
    menuText(word(globals.propedit));
}

/** Flips the propedit setting. */
void DebugMenuUnit::togglepropedit() {
    dfs_toggle(memory<uint32_t>(globals.propedit), memory<uint32_t>(globals.padlinkedit));
}

/** Returns the menu text that shows the turtlecpu setting. */
void DebugMenuUnit::getturtlecpu() {
    menuText(word(globals.turtlecpu));
}

/** Flips the turtlecpu setting. */
void DebugMenuUnit::toggleturtlecpu() {
    dfs_toggle(memory<uint32_t>(globals.turtlecpu), nullptr);
}

/** Returns the menu text that shows the turtlegs setting. */
void DebugMenuUnit::getturtlegs() {
    menuText(word(globals.turtlegs));
}

/** Flips the turtlegs setting. */
void DebugMenuUnit::toggleturtlegs() {
    dfs_toggle(memory<uint32_t>(globals.turtlegs), nullptr);
}
