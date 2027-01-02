// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_pad_native.h"
extern "C" {
#include "g_actors.h"
#include "g_menu.h"
}

namespace {
/** Record offsets, sizes and limits of pad/pad.c. */
constexpr uint32_t kNavLinkBytes = sizeof(NavLink);
constexpr uint32_t kNavPadStride = sizeof(NavPad);
constexpr int kLinkFlagsModeOne = 3;
constexpr int kLinkFlagsModeTwo = 5;
constexpr int kNavPadBytes = 28;
constexpr int kPadFormatOutOffset = 72;
constexpr uint32_t kPadFormatReducedOffset = 40u;
constexpr int kPrintFrameBytes = 32;
constexpr int kReducedModeFive = 5;
constexpr int kReducedModeLast = 3;
constexpr int kReducedModeSix = 6;
constexpr int kReducedPadLevel = 27;
constexpr uint32_t kHallRouteBytes = sizeof(HallRoute);
constexpr int kBitIndexMask = 31;
constexpr uint32_t kPadOneNoTextOffset = 8u;
constexpr int kPadOneRadiusOffset = 12;
constexpr int kPadPrintFrameBytes = 112;

/** Returns the first unused navigation link record, growing the table when none is free. */
uint32_t freeLink(GuestCall &c) {
    auto &count = c.slot(c.globals.numlinks);
    auto base = c.word(c.globals.levellinks);
    for (int32_t i = 0; i < static_cast<int32_t>(count); i++) {
        uint32_t p = base + static_cast<uint32_t>(i) * kNavLinkBytes;
        if (!c.word(p)) {
            return p;
        }
    }
    return base + count++ * kNavLinkBytes;
}

/** Adjusts the active link count of the hall or the interior a link joins. */
void countLink(GuestCall &c, NavLink &link, int delta) {
    auto base = c.word(c.globals.levelpads);
    auto hall = [&](int n) {
        return c.memory<NavPad>(base + static_cast<uint32_t>(n) * kNavPadStride)->hall;
    };
    auto p = hall(link.from) == hall(link.to) ? c.globals.numactiveintlinks
                                              : c.globals.numactivehalllinks;
    c.slot(p) += static_cast<uint32_t>(delta);
}

/** Disables a navigation link and drops it from the active counts. */
void removeLink(GuestCall &c, NavLink &link) {
    link.flags &= ~1u;
    countLink(c, link, -1);
}

/** A view of the level pad table with lookups by external reference and by twin search. */
struct Navigation {
    GuestCall &c;
    int count = static_cast<int>(c.word(c.globals.numpads));
    NavPad *pads = count > 0
                       ? c.memory<NavPad>(c.word(c.globals.levelpads), static_cast<uint32_t>(count))
                       : nullptr;
    int lookup(int ref) const {
        return dfs_padIndex(pads, count, ref);
    }
    int twin(const float *pos, unsigned flags, int hall) const {
        const NavTwinQuery query{pos, flags, hall,
                                 *c.memory<float>(c.globals.padOne + kPadOneRadiusOffset)};
        return dfs_twin(pads, count, &query);
    }
};

/** Returns the navigation link record at an index of the level link table. */
NavLink *linkAt(GuestCall &c, uint32_t i) {
    return c.memory<NavLink>(c.word(c.globals.levellinks) + i * kNavLinkBytes);
}

/** Finds the link joining two pads, or minus one when no such link exists. */
int linkIndex(GuestCall &c, int a, int b, bool enabled) {
    const auto n = static_cast<int>(c.word(c.globals.numlinks));
    return n > 0 ? dfs_linkIndex(
                       c.memory<NavLink>(c.word(c.globals.levellinks), static_cast<uint32_t>(n)), n,
                       a, b, enabled)
                 : -1;
}
} // namespace

/** Clears the level pad and link pointers unless the level restarts. */
void PadUnit::padEnd() {
    if (!word(globals.restart)) {
        slot(globals.levelpads) = 0;
        slot(globals.levellinks) = 0;
    }
}

/** Builds the name of the pad file to read for the current level. */
void PadUnit::padFileInName() {
    auto level = word(globals.level), mode = word(globals.game_params + kGameParamsModeOffset);
    const bool low_mode = mode >= 1 && mode <= kReducedModeLast;
    const bool listed = low_mode || mode == kReducedModeFive || mode == kReducedModeSix;
    bool reduced = level == kReducedPadLevel && listed;
    nestedCall(globals.printString, kPrintFrameBytes,
               {globals.padfileinname, globals.padFormat + (reduced ? 0u : kPadFormatReducedOffset),
                level});
    result(globals.padfileinname);
}

/** Builds the name of the pad file to write for the current level. */
void PadUnit::padFileOutName() {
    nestedCall(
        globals.printString, kPrintFrameBytes,
        {globals.padfileoutname, globals.padFormat + kPadFormatOutOffset, word(globals.level)});
    result(globals.padfileoutname);
}

/** Deletes a navigation link. */
void PadUnit::deletelink() {
    removeLink(*this, *memory<NavLink>(arg(0)));
}

/** Deletes a pad and every link that uses it. */
void PadUnit::deletepad() {
    auto idx = int32_t(arg(0) - word(globals.levelpads)) / int(sizeof(NavPad));
    const uint32_t count = word(globals.numlinks);
    for (uint32_t i = 0; i < count; ++i) {
        auto &link = *memory<NavLink>(word(globals.levellinks) + i * kNavLinkBytes);
        const bool touches = link.from == idx || link.to == idx;
        if ((link.flags & 1) && touches) {
            removeLink(*this, link);
        }
    }
    memory<NavPad>(arg(0))->flags &= ~1u;
    --slot(globals.numactivepads);
}

/** Returns a free navigation link record. */
void PadUnit::newlink() {
    result(freeLink(*this));
}

/** Links two valid pads unless the link already exists. */
void PadUnit::createlink() {
    auto valid = [&](uint32_t p) {
        return p && (word(p + kWordBytes) & 1) && word(p) != UINT32_MAX;
    };
    if (!valid(arg(0)) || !valid(arg(1)) || arg(0) == arg(1)) {
        return;
    }
    auto base = word(globals.levelpads);
    const auto n = static_cast<int>(word(globals.numlinks));
    if (n > 0 && dfs_linkIndex(memory<NavLink>(word(globals.levellinks), static_cast<uint32_t>(n)),
                               n, int32_t(arg(0) - base) / kNavPadBytes,
                               int32_t(arg(1) - base) / kNavPadBytes, 1) >= 0) {
        return;
    }
    auto &l = *memory<NavLink>(freeLink(*this));
    auto mode = word(globals.linkmode);
    const uint32_t other_flags = mode == 2 ? kLinkFlagsModeTwo : 1;
    l.flags = mode == 1 ? kLinkFlagsModeOne : other_flags;
    l.from = sword(globals.lastpadnum);
    l.to = sword(globals.curpadnum);
    countLink(*this, l, 1);
}

/** Resets the hall route table and its open, closed and free lists. */
void PadUnit::hr_initroutes() {
    dfs_initRoutes(memory<HallRoute>(globals.hr_routes, RouteCount));
    *memory<int32_t>(globals.hr_openlist) = -1;
    *memory<int32_t>(globals.hr_closedlist) = -1;
    *memory<int32_t>(globals.hr_freelist) = 0;
}

/** Walks the hall route list for a destination or a hall number. */
void PadUnit::routeSearch(bool byHall) {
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
void PadUnit::hr_findroute() {
    routeSearch(false);
}

/** Finds the route that reaches a hall. */
void PadUnit::hr_findroutetohall() {
    routeSearch(true);
}

/** Finds the link joining two pads and returns its guest address. */
void PadUnit::findlink() {
    auto base = word(globals.levelpads);
    int i = linkIndex(*this, int32_t(arg(0) - base) / kNavPadBytes,
                      int32_t(arg(1) - base) / kNavPadBytes, true);
    result(i < 0 ? 0u : word(globals.levellinks) + static_cast<uint32_t>(i) * kNavLinkBytes);
}

/** Returns the pad index for an external pad reference. */
void PadUnit::padNumFromExtref() {
    result(Navigation{*this}.lookup(sarg(0)));
}

/** Returns the index of the link joining two pads. */
void PadUnit::padGetLinkNum() {
    Navigation nav{*this};
    int i = linkIndex(*this, nav.lookup(sarg(0)), nav.lookup(sarg(1)), false);
    result(i < 0 ? 0 : i);
}

/** Lists every pad linked to one pad into a guest output array up to a limit. */
void PadUnit::findpadslinked2pad() {
    uint32_t count = 0;
    const uint32_t n = word(globals.numlinks);
    auto append = [&](int pad) { *memory<int32_t>(arg(1) + kWordBytes * count++) = pad; };
    for (uint32_t i = 0; i < n; ++i) {
        auto l = linkAt(*this, i);
        if (l->flags & 1) {
            if (l->from == int32_t(arg(0))) {
                append(l->to);
            }
            if (l->to == int32_t(arg(0)) && !(l->flags & 2)) {
                append(l->from);
            }
        }
        // A bidirectional self link appends both ends before testing the limit.
        if (static_cast<int32_t>(count) >= sarg(2)) {
            break;
        }
    }
    result(count);
}

/** Tells whether a pad pointer refers to a live pad record. */
void PadUnit::padvalid() {
    result(arg(0) && (word(arg(0) + kWordBytes) & 1) && word(arg(0)) != UINT32_MAX);
}

/** Counts the pads that belong to one hall. */
void PadUnit::counthallpads() {
    Navigation nav{*this};
    result(dfs_hallCount(nav.pads, nav.count, sarg(0)));
}

/** Prints the pad flag bits as text through the guest print routine. */
void PadUnit::padFlagsToString() {
    auto p = arg(2);
    for (int32_t n = sarg(1); n > 0; --n) {
        bool bit = (arg(0) >> ((n - 1) & kBitIndexMask)) & 1;
        nestedCall(globals.printString, kPadPrintFrameBytes,
                   {p++, globals.padOne + (bit ? 0u : kPadOneNoTextOffset)});
    }
    result(arg(2));
}

/** Toggles one flag of a pad. */
void PadUnit::padTogglePadFlag() {
    auto &flags = *memory<uint32_t>(arg(0) + kWordBytes);
    flags = flags & arg(1) ? flags & ~arg(1) : flags | arg(1);
}

/** Sets the enabled flag of a navigation link. */
void PadUnit::linkEnable() {
    linkAt(*this, arg(0))->flags |= 1;
}

/** Clears the enabled flag of a navigation link. */
void PadUnit::linkDisable() {
    linkAt(*this, arg(0))->flags &= ~1u;
}
