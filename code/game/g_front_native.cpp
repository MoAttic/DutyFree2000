// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_front_native.h"
extern "C" {
#include "g_menu.h"
#include "g_system.h"
}

namespace {
/** Record offsets, sizes and limits of front/front.c. */
constexpr int kBoundsFloatCount = 4;
constexpr int kFrontPageBoxesOffset = 8;
constexpr int kFrontPageCountOffset = 12;
constexpr int kFrontPageSelectOffset = 28;
constexpr int kFrontPageValueOffset = 24;
constexpr int kFrontStateCount = 4;
constexpr int kGvEntryBytes = 8;
constexpr uint32_t kFrontStateBytes = sizeof(FrontState);
} // namespace

/** Sets a game variable and runs its change handler. */
void FrontUnit::gvSetValue() {
    auto v = memory<GameVariable>(arg(0));
    auto old = v->value;
    dfs_setVariable(v, sarg(1));
    if (v->change) {
        guestCall(v->change, arg(0), static_cast<uint32_t>(old));
    }
}

/** Computes the bounds of every box of a front end page. */
void FrontUnit::frontGetPageSize() {
    const int count = sword(arg(0) + kFrontPageCountOffset);
    dfs_bounds(count > 0 ? memory<PageBox>(word(arg(0) + kFrontPageBoxesOffset),
                                           static_cast<uint32_t>(count))
                         : nullptr,
               count, memory<int>(arg(1), kBoundsFloatCount));
}

/** Finds the box with a given id on a front end page. */
void FrontUnit::frontGetBox() {
    auto p = word(arg(0) + kFrontPageBoxesOffset);
    const uint32_t n = word(arg(0) + kFrontPageCountOffset);
    for (uint32_t i = 0; i < n; i++, p += sizeof(PageBox)) {
        if (memory<PageBox>(p)->id == uint16_t(arg(1))) {
            return result(p);
        }
    }
    result(0);
}

/** Selects the page and value of the front end. */
void FrontUnit::frontPageSet() {
    auto front = word(globals.front);
    slot(front + kFrontPageValueOffset) = arg(1);
    slot(front + kFrontPageSelectOffset) = arg(0);
}

/** Selects the front end state the call names. */
void FrontUnit::frontSet() {
    *memory<uint32_t>(globals.front) = globals.frontdefs + kFrontStateBytes * arg(0);
}

/** Returns the guest address of one front end state. */
void FrontUnit::frontGet() {
    result(globals.frontdefs + kFrontStateBytes * arg(0));
}

/** Restarts every front end state. */
void FrontUnit::frontRestart() {
    dfs_frontRestart(memory<FrontState>(globals.frontdefs, kFrontStateCount));
}

/** Finds the index of a value in a display table, or minus one when it is missing. */
void FrontUnit::gvDispIndex() {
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
