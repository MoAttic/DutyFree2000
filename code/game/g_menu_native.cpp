// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_actors.h"
#include "g_menu.h"
#include "g_native.h"

void Call::menuText(bool enabled) {
    result(word(enabled ? globals.ontext : globals.offtext));
}

void Call::getmoveview() {
    menuText(word(globals.camera) == 3);
}
void Call::getgameview() {
    menuText(word(globals.camera) == 0);
}
void Call::getthirdpersonview() {
    menuText(word(globals.camera) == 2);
}
void Call::getdisplaypos() {
    menuText(word(globals.displaypos));
}
void Call::toggledisplaypos() {
    dfs_toggle(memory<uint32_t>(globals.displaypos), nullptr);
}
void Call::getinvincible() {
    menuText(word(globals.invincible));
}
void Call::getinvisible() {
    menuText(word(globals.invisible));
}
void Call::toggleinvisible() {
    dfs_toggle(memory<uint32_t>(globals.invisible), nullptr);
}
void Call::getcollisions() {
    menuText(word(globals.collisions));
}
void Call::togglecollisions() {
    dfs_toggle(memory<uint32_t>(globals.collisions), nullptr);
}
void Call::getdisplayspeed() {
    menuText(word(globals.displayspeed));
}
void Call::toggledisplayspeed() {
    dfs_toggle(memory<uint32_t>(globals.displayspeed), nullptr);
}
void Call::getdisplayperfstats() {
    menuText(word(globals.displayperfstats));
}
void Call::toggledisplayperfstats() {
    dfs_toggle(memory<uint32_t>(globals.displayperfstats), nullptr);
}
void Call::getdisplayrooms() {
    menuText(word(globals.displayrooms));
}
void Call::toggledisplayrooms() {
    dfs_toggle(memory<uint32_t>(globals.displayrooms), nullptr);
}
void Call::getviewportals() {
    menuText(word(globals.viewportals));
}
void Call::toggleviewportals() {
    dfs_toggle(memory<uint32_t>(globals.viewportals), nullptr);
}
void Call::getviewportalrects() {
    menuText(word(globals.viewportalrects));
}
void Call::toggleviewportalrects() {
    dfs_toggle(memory<uint32_t>(globals.viewportalrects), nullptr);
}
void Call::getviewfloors() {
    menuText(word(globals.viewfloors));
}
void Call::toggleviewfloors() {
    dfs_toggle(memory<uint32_t>(globals.viewfloors), nullptr);
}
void Call::getviewwalls() {
    menuText(word(globals.viewwalls));
}
void Call::toggleviewwalls() {
    dfs_toggle(memory<uint32_t>(globals.viewwalls), nullptr);
}
void Call::getviewvolumes() {
    menuText(word(globals.viewvolumes));
}
void Call::toggleviewvolumes() {
    dfs_toggle(memory<uint32_t>(globals.viewvolumes), nullptr);
}
void Call::getviewguns() {
    menuText(word(globals.viewguns));
}
void Call::toggleviewguns() {
    dfs_toggle(memory<uint32_t>(globals.viewguns), nullptr);
}
void Call::getviewbg() {
    menuText(word(globals.viewbg));
}
void Call::toggleviewbg() {
    dfs_toggle(memory<uint32_t>(globals.viewbg), nullptr);
}
void Call::getpadlinkedit() {
    menuText(word(globals.padlinkedit));
}
void Call::togglepadlinkedit() {
    dfs_toggle(memory<uint32_t>(globals.padlinkedit), memory<uint32_t>(globals.propedit));
}
void Call::getpropedit() {
    menuText(word(globals.propedit));
}
void Call::togglepropedit() {
    dfs_toggle(memory<uint32_t>(globals.propedit), memory<uint32_t>(globals.padlinkedit));
}
void Call::getturtlecpu() {
    menuText(word(globals.turtlecpu));
}
void Call::toggleturtlecpu() {
    dfs_toggle(memory<uint32_t>(globals.turtlecpu), nullptr);
}
void Call::getturtlegs() {
    menuText(word(globals.turtlegs));
}
void Call::toggleturtlegs() {
    dfs_toggle(memory<uint32_t>(globals.turtlegs), nullptr);
}

void Call::frontSet() {
    *memory<uint32_t>(globals.front) = globals.frontdefs + sizeof(FrontState) * arg(0);
}
void Call::frontGet() {
    result(globals.frontdefs + sizeof(FrontState) * arg(0));
}
void Call::frontRestart() {
    dfs_frontRestart(memory<FrontState>(globals.frontdefs, 4));
}
void Call::gvDispIndex() {
    for (uint32_t i = 0;; ++i) {
        auto entry = memory<uint32_t>(arg(0) + i * 8, 2);
        if (!entry[1])
            return result(-1);
        if (entry[0] == arg(1))
            return result(i);
    }
}
void Call::splitMessageClear() {
    *memory<uint32_t>(globals.splitmsgs + 260 * arg(0)) = 0;
}
void Call::mmDialogsSetCurLightCol() {
    *memory<uint32_t>(globals.custompalette + 4 * (word(globals.curlightcol) & 15)) = arg(0);
}
void Call::mmDialogsGetCurLightColRGB() {
    result(word(globals.custompalette + 4 * (word(globals.curlightcol) & 15)));
}
void Call::zoomtileZoomed() {
    result(word(globals.zoomdestframes) == 0);
}

void Call::hr_initroutes() {
    dfs_initRoutes(memory<HallRoute>(globals.hr_routes, RouteCount));
    *memory<int32_t>(globals.hr_openlist) = -1;
    *memory<int32_t>(globals.hr_closedlist) = -1;
    *memory<int32_t>(globals.hr_freelist) = 0;
}
void Call::routeSearch(bool byHall) {
    int32_t index = word(arg(0));
    int32_t target = arg(1);
    while (index >= 0) {
        auto route = memory<HallRoute>(globals.hr_routes + index * sizeof(HallRoute));
        if (byHall) {
            auto pad = memory<NavPad>(word(globals.levelpads) + route->pad * sizeof(NavPad));
            if (pad->hall == target)
                return result(route->dest);
        } else if (route->dest == target) {
            return result(index);
        }
        index = route->next;
    }
    result(-1);
}
void Call::hr_findroute() {
    routeSearch(false);
}
void Call::hr_findroutetohall() {
    routeSearch(true);
}

int32_t Call::comboField(uint32_t combo, unsigned field) const {
    auto address = globals.guncombos + (4 * combo + field) * globals.comboFieldBytes;
    return globals.comboFieldBytes == 2 ? *memory<int16_t>(address) : *memory<int32_t>(address);
}
void Call::gunSetAmmoToMax() {
    for (unsigned hand : {1u, 2u}) {
        uint32_t gun = comboField(arg(1), hand);
        if (gun < 30) {
            auto type = word(globals.guns + 400 * gun + 16);
            *memory<uint32_t>(arg(0) + 620 + 4 * type) = word(globals.ammoinfo + 8 * type);
        }
    }
}
void Call::makeInt() {
    auto sector = arg(0) - 16;
    if (sector >= 12)
        return result(-1);
    result(dfs_sectorWord(memory<uint8_t>(globals.loadbuf + 2048 * sector + arg(1), 4)));
}
