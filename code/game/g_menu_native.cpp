// SPDX-License-Identifier: GPL-3.0-or-later
extern "C" {
#include "g_actors.h"
#include "g_menu.h"
}
#include "g_native.h"
#include "g_public.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

/** Named numbers of the menu routines: view modes, record sizes, masks and sector sizes. */
constexpr int kAmmoCountsOffset = 620;
constexpr int kAmmoGunLimit = 30;
constexpr int kAmmoInfoBytes = 8;
constexpr int kCameraMoveMode = 3;
constexpr int kComboFieldCount = 4;
constexpr int kFrontStateCount = 4;
constexpr int kGunAmmoTypeOffset = 16;
constexpr int kGunRecordBytes = 400;
constexpr int kGvEntryBytes = 8;
constexpr int kLightColorMask = 15;
constexpr uint32_t kFrontStateBytes = sizeof(FrontState);
constexpr uint32_t kHallRouteBytes = sizeof(HallRoute);
constexpr uint32_t kNavPadStride = sizeof(NavPad);
constexpr int kSectorBase = 16;
constexpr int kSectorBytes = 2048;
constexpr int kSectorCount = 12;
constexpr int kSplitMessageBytes = 260;

namespace {
/** The clock and the two scroll pairs of the front end lie one after the other from frontbgtime. */
constexpr uint32_t kWaveFloats = 5;
constexpr uint32_t kWaveClockIndex = 0, kLowerScrollXIndex = 1, kLowerScrollYIndex = 2,
                   kUpperScrollXIndex = 3, kUpperScrollYIndex = 4;
/** The wave phase of the last wallpaper drawn, until the host takes it. */
std::mutex g_wallpaper_lock;
std::optional<dfs::sys::CloudPhase> g_wallpaper;
} // namespace

std::optional<dfs::sys::CloudPhase> game_take_menu_wallpaper() {
    const std::lock_guard guard(g_wallpaper_lock);
    return std::exchange(g_wallpaper, std::nullopt);
}

/** Notes where the waves stand, so the host can draw the same two cloud layers past the edges of
 *  the console picture, and lets the game draw its own. */
void Call::frontfxBgGfx() {
    const float *wave = memory<float>(sys().frontbgtime, kWaveFloats);
    {
        const std::lock_guard guard(g_wallpaper_lock);
        g_wallpaper = dfs::sys::CloudPhase{wave[kWaveClockIndex],
                                           wave[kLowerScrollXIndex],
                                           wave[kLowerScrollYIndex],
                                           wave[kUpperScrollXIndex],
                                           wave[kUpperScrollYIndex],
                                           static_cast<int>(sys().screenHeight)};
    }
    runBody();
}

namespace {
/** The longest texture path read from the guest. */
constexpr uint32_t kPathBytes = 64;
/** The fields of the image record that imageLoad fills. */
constexpr uint32_t kImageHeightOffset = 2, kImagePixelsOffset = 20, kImageColorsOffset = 28,
                   kImageFlagsOffset = 36;
constexpr uint8_t kPalettedImage = 1;
constexpr uint32_t kPaletteColors = 256, kColorBytes = 4, kAlphaByte = 3;

/** The bits of a color index that keep their place in the console palette, and the two that swap. */
constexpr uint32_t kKeptIndexBits = 0xE7u, kLowSwapIndexBit = 0x08u, kHighSwapIndexBit = 0x10u;

/** The place in the console palette of a color index: the console swaps index bits 3 and 4. */
constexpr uint32_t palette_slot(uint32_t index) {
    return (index & kKeptIndexBits) | ((index & kLowSwapIndexBit) << 1u) |
           ((index & kHighSwapIndexBit) >> 1u);
}
} // namespace

/** Loads an image as the game does, and takes the edge step out of the two wallpaper clouds
 *  before they go to the GS, so their repeats show no seam. */
void Call::imageLoad() {
    const uint32_t record = arg(1);
    const char *path = memory<char>(arg(0), kPathBytes);
    const std::string_view name(path, strnlen(path, kPathBytes));
    const bool cloud = name.ends_with("misc/clouds.qpm") || name.ends_with("misc/back1.qpm");
    runBody();
    if (!cloud || (*memory<uint8_t>(record + kImageFlagsOffset) & kPalettedImage) == 0) {
        return;
    }
    const int width = *memory<uint16_t>(record);
    const int height = *memory<uint16_t>(record + kImageHeightOffset);
    const uint32_t count = static_cast<uint32_t>(width) * static_cast<uint32_t>(height);
    uint8_t *pixels = memory<uint8_t>(word(record + kImagePixelsOffset), count);
    const uint8_t *colors =
        memory<uint8_t>(word(record + kImageColorsOffset), kPaletteColors * kColorBytes);
    std::array<uint8_t, kPaletteColors> alpha_of{};
    for (uint32_t i = 0; i < kPaletteColors; ++i) {
        alpha_of[i] = colors[palette_slot(i) * kColorBytes + kAlphaByte];
    }
    std::vector<uint8_t> alpha(count);
    for (uint32_t i = 0; i < count; ++i) {
        alpha[i] = alpha_of[pixels[i]];
    }
    dfs::sys::tile_alpha(alpha, width, height);
    // The clouds are white, so the color of the nearest alpha stands for a changed one.
    for (uint32_t i = 0; i < count; ++i) {
        if (alpha[i] == alpha_of[pixels[i]]) {
            continue;
        }
        const auto nearest = std::min_element(
            alpha_of.begin(), alpha_of.end(), [&](uint8_t a, uint8_t b) {
                return std::abs(a - alpha[i]) < std::abs(b - alpha[i]);
            });
        pixels[i] = static_cast<uint8_t>(nearest - alpha_of.begin());
    }
}

/** Returns the menu text word that shows a setting as on or off. */
void Call::menuText(bool enabled) {
    result(word(enabled ? globals.ontext : globals.offtext));
}

/** Returns the menu text that shows the moveview setting. */
void Call::getmoveview() {
    menuText(word(globals.camera) == kCameraMoveMode);
}
/** Returns the menu text that shows the gameview setting. */
void Call::getgameview() {
    menuText(word(globals.camera) == 0);
}
/** Returns the menu text that shows the thirdpersonview setting. */
void Call::getthirdpersonview() {
    menuText(word(globals.camera) == 2);
}
/** Returns the menu text that shows the displaypos setting. */
void Call::getdisplaypos() {
    menuText(word(globals.displaypos));
}
/** Flips the displaypos setting. */
void Call::toggledisplaypos() {
    dfs_toggle(memory<uint32_t>(globals.displaypos), nullptr);
}
/** Returns the menu text that shows the invincible setting. */
void Call::getinvincible() {
    menuText(word(globals.invincible));
}
/** Returns the menu text that shows the invisible setting. */
void Call::getinvisible() {
    menuText(word(globals.invisible));
}
/** Flips the invisible setting. */
void Call::toggleinvisible() {
    dfs_toggle(memory<uint32_t>(globals.invisible), nullptr);
}
/** Returns the menu text that shows the collisions setting. */
void Call::getcollisions() {
    menuText(word(globals.collisions));
}
/** Flips the collisions setting. */
void Call::togglecollisions() {
    dfs_toggle(memory<uint32_t>(globals.collisions), nullptr);
}
/** Returns the menu text that shows the displayspeed setting. */
void Call::getdisplayspeed() {
    menuText(word(globals.displayspeed));
}
/** Flips the displayspeed setting. */
void Call::toggledisplayspeed() {
    dfs_toggle(memory<uint32_t>(globals.displayspeed), nullptr);
}
/** Returns the menu text that shows the displayperfstats setting. */
void Call::getdisplayperfstats() {
    menuText(word(globals.displayperfstats));
}
/** Flips the displayperfstats setting. */
void Call::toggledisplayperfstats() {
    dfs_toggle(memory<uint32_t>(globals.displayperfstats), nullptr);
}
/** Returns the menu text that shows the displayrooms setting. */
void Call::getdisplayrooms() {
    menuText(word(globals.displayrooms));
}
/** Flips the displayrooms setting. */
void Call::toggledisplayrooms() {
    dfs_toggle(memory<uint32_t>(globals.displayrooms), nullptr);
}
/** Returns the menu text that shows the viewportals setting. */
void Call::getviewportals() {
    menuText(word(globals.viewportals));
}
/** Flips the viewportals setting. */
void Call::toggleviewportals() {
    dfs_toggle(memory<uint32_t>(globals.viewportals), nullptr);
}
/** Returns the menu text that shows the viewportalrects setting. */
void Call::getviewportalrects() {
    menuText(word(globals.viewportalrects));
}
/** Flips the viewportalrects setting. */
void Call::toggleviewportalrects() {
    dfs_toggle(memory<uint32_t>(globals.viewportalrects), nullptr);
}
/** Returns the menu text that shows the viewfloors setting. */
void Call::getviewfloors() {
    menuText(word(globals.viewfloors));
}
/** Flips the viewfloors setting. */
void Call::toggleviewfloors() {
    dfs_toggle(memory<uint32_t>(globals.viewfloors), nullptr);
}
/** Returns the menu text that shows the viewwalls setting. */
void Call::getviewwalls() {
    menuText(word(globals.viewwalls));
}
/** Flips the viewwalls setting. */
void Call::toggleviewwalls() {
    dfs_toggle(memory<uint32_t>(globals.viewwalls), nullptr);
}
/** Returns the menu text that shows the viewvolumes setting. */
void Call::getviewvolumes() {
    menuText(word(globals.viewvolumes));
}
/** Flips the viewvolumes setting. */
void Call::toggleviewvolumes() {
    dfs_toggle(memory<uint32_t>(globals.viewvolumes), nullptr);
}
/** Returns the menu text that shows the viewguns setting. */
void Call::getviewguns() {
    menuText(word(globals.viewguns));
}
/** Flips the viewguns setting. */
void Call::toggleviewguns() {
    dfs_toggle(memory<uint32_t>(globals.viewguns), nullptr);
}
/** Returns the menu text that shows the viewbg setting. */
void Call::getviewbg() {
    menuText(word(globals.viewbg));
}
/** Flips the viewbg setting. */
void Call::toggleviewbg() {
    dfs_toggle(memory<uint32_t>(globals.viewbg), nullptr);
}
/** Returns the menu text that shows the padlinkedit setting. */
void Call::getpadlinkedit() {
    menuText(word(globals.padlinkedit));
}
/** Flips the padlinkedit setting. */
void Call::togglepadlinkedit() {
    dfs_toggle(memory<uint32_t>(globals.padlinkedit), memory<uint32_t>(globals.propedit));
}
/** Returns the menu text that shows the propedit setting. */
void Call::getpropedit() {
    menuText(word(globals.propedit));
}
/** Flips the propedit setting. */
void Call::togglepropedit() {
    dfs_toggle(memory<uint32_t>(globals.propedit), memory<uint32_t>(globals.padlinkedit));
}
/** Returns the menu text that shows the turtlecpu setting. */
void Call::getturtlecpu() {
    menuText(word(globals.turtlecpu));
}
/** Flips the turtlecpu setting. */
void Call::toggleturtlecpu() {
    dfs_toggle(memory<uint32_t>(globals.turtlecpu), nullptr);
}
/** Returns the menu text that shows the turtlegs setting. */
void Call::getturtlegs() {
    menuText(word(globals.turtlegs));
}
/** Flips the turtlegs setting. */
void Call::toggleturtlegs() {
    dfs_toggle(memory<uint32_t>(globals.turtlegs), nullptr);
}

/** Selects the front end state the call names. */
void Call::frontSet() {
    *memory<uint32_t>(globals.front) = globals.frontdefs + kFrontStateBytes * arg(0);
}
/** Returns the guest address of one front end state. */
void Call::frontGet() {
    result(globals.frontdefs + kFrontStateBytes * arg(0));
}
/** Restarts every front end state. */
void Call::frontRestart() {
    dfs_frontRestart(memory<FrontState>(globals.frontdefs, kFrontStateCount));
}
/** Finds the index of a value in a display table, or minus one when it is missing. */
void Call::gvDispIndex() {
    for (uint32_t i = 0;; ++i) {
        auto entry = memory<uint32_t>(arg(0) + i * kGvEntryBytes, 2);
        if (!entry[1]) {
            return result(-1);
        }
        if (entry[0] == arg(1)) {
            return result(i);
        }
    }
}
/** Clears one split screen message slot. */
void Call::splitMessageClear() {
    *memory<uint32_t>(globals.splitmsgs + kSplitMessageBytes * arg(0)) = 0;
}
/** Stores the colour of the current dialog light. */
void Call::mmDialogsSetCurLightCol() {
    *memory<uint32_t>(globals.custompalette +
                      kWordBytes * (word(globals.curlightcol) & kLightColorMask)) = arg(0);
}
/** Returns the colour of the current dialog light. */
void Call::mmDialogsGetCurLightColRGB() {
    result(
        word(globals.custompalette + kWordBytes * (word(globals.curlightcol) & kLightColorMask)));
}
/** Tells whether the tile zoom has finished. */
void Call::zoomtileZoomed() {
    result(word(globals.zoomdestframes) == 0);
}

/** Resets the hall route table and its open, closed and free lists. */
void Call::hr_initroutes() {
    dfs_initRoutes(memory<HallRoute>(globals.hr_routes, RouteCount));
    *memory<int32_t>(globals.hr_openlist) = -1;
    *memory<int32_t>(globals.hr_closedlist) = -1;
    *memory<int32_t>(globals.hr_freelist) = 0;
}
/** Walks the hall route list for a destination or a hall number. */
void Call::routeSearch(bool byHall) {
    int32_t index = sword(arg(0));
    int32_t target = sarg(1);
    while (index >= 0) {
        auto route =
            memory<HallRoute>(globals.hr_routes + static_cast<uint32_t>(index) * kHallRouteBytes);
        if (byHall) {
            auto pad = memory<NavPad>(word(globals.levelpads) +
                                      static_cast<uint32_t>(route->pad) * kNavPadStride);
            if (pad->hall == target) {
                return result(route->dest);
            }
        } else if (route->dest == target) {
            return result(index);
        }
        index = route->next;
    }
    result(-1);
}
/** Finds the route that reaches a destination pad. */
void Call::hr_findroute() {
    routeSearch(false);
}
/** Finds the route that reaches a hall. */
void Call::hr_findroutetohall() {
    routeSearch(true);
}

/** Reads one field of a gun combo, whose width depends on the game version. */
int32_t Call::comboField(uint32_t combo, unsigned field) const {
    auto address = globals.guncombos + (kComboFieldCount * combo + field) * globals.comboFieldBytes;
    return globals.comboFieldBytes == 2 ? *memory<int16_t>(address) : *memory<int32_t>(address);
}
/** Fills the ammunition of both hand guns of a combo to its maximum. */
void Call::gunSetAmmoToMax() {
    for (unsigned hand : {1u, 2u}) {
        const auto gun = static_cast<uint32_t>(comboField(arg(1), hand));
        if (gun < kAmmoGunLimit) {
            auto type = word(globals.guns + kGunRecordBytes * gun + kGunAmmoTypeOffset);
            *memory<uint32_t>(arg(0) + kAmmoCountsOffset + kWordBytes * type) =
                word(globals.ammoinfo + kAmmoInfoBytes * type);
        }
    }
}
/** Reads one big endian word from the load buffer sector. */
void Call::makeInt() {
    auto sector = arg(0) - kSectorBase;
    if (sector >= kSectorCount) {
        return result(-1);
    }
    result(dfs_sectorWord(
        memory<uint8_t>(globals.loadbuf + kSectorBytes * sector + arg(1), kWordBytes)));
}
