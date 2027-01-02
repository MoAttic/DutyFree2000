// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_signon_native.h"
extern "C" {
#include "g_environment.h"
#include "g_session.h"
}
#include "g_guest_loop.h"
#include "sys/sys_controls.h"
#include <cstddef>

namespace {
/** Record offsets, sizes and limits of game/signon.c. */
constexpr int kMemcardFileBytes = 0xb790;
constexpr uint32_t kSignonBytes = sizeof(Signon);
constexpr uint32_t kSignonSettingsOffset = offsetof(Signon, settings);

/** The control option flags of a profile, and the two bits the host decides. */
constexpr uint32_t kSignonControlsOffset = offsetof(Signon, preferences) + sizeof(uint16_t);
constexpr uint16_t kControlInvertLook = 1;
constexpr uint16_t kControlLookAhead = 8;
constexpr int kSignonFileSlots = 16;
constexpr int kSignonInfoWords = 288;
constexpr int kSignonSlots = 144;
constexpr int kSmallFrameBytes = 16;
} // namespace

/** Returns the current game status word. */
void SignonUnit::statsGet() {
    result(word(globals.curgamestatus));
}

/** Returns the settings record of the current signon. */
void SignonUnit::settingsGet() {
    result(word(globals.signonarray) +
           nestedCall(globals.signonGet, kSmallFrameBytes, {0}) * kSignonBytes +
           kSignonSettingsOffset);
}

/** Clears a new settings pointer. */
void SignonUnit::settingsNew() {
    slot(arg(0)) = 0;
}

/** Counts the free signon slots of a file. */
void SignonUnit::signonFileGetFree() {
    result(dfs_signonCount(guest_loop(*this), memory<Signon>(arg(0), kSignonFileSlots),
                           kSignonFileSlots, 1));
}

/** Counts the free signon slots of the live table. */
void SignonUnit::signonGetFree() {
    result(dfs_signonCount(guest_loop(*this),
                           memory<Signon>(word(globals.signonarray), kSignonSlots), kSignonSlots,
                           1));
}

/** Counts the used signon slots of a file. */
void SignonUnit::signonFileCount() {
    result(dfs_signonCount(guest_loop(*this), memory<Signon>(arg(0), kSignonFileSlots),
                           kSignonFileSlots, 0));
}

/** Returns the size of a signon file on the memory card. */
void SignonUnit::signonFileSize() {
    result(nestedCall(globals.memcardFileSize, kSmallFrameBytes, {kMemcardFileBytes}));
}

/** Counts the used signon slots of the live table. */
void SignonUnit::signonCount() {
    result(dfs_signonCount(guest_loop(*this),
                           memory<Signon>(word(globals.signonarray), kSignonSlots), kSignonSlots,
                           0));
}

/** Counts the memory profiles of the live signon table. */
void SignonUnit::signonMemCount() {
    result(dfs_memoryProfiles(guest_loop(*this),
                              memory<Signon>(word(globals.signonarray), kSignonSlots),
                              memory<uint32_t>(globals.signoninfo, kSignonInfoWords)));
}

/** Stores the signon slot of a player. A sign on also takes the host control choices: the host
 *  alone inverts the look, so the guest bit is cleared, and Auto Lookahead follows its setting. */
void SignonUnit::signonSet() {
    slot(globals.playersignon + arg(0) * kWordBytes) = arg(1);
    const auto profile = static_cast<int32_t>(arg(1));
    if (profile < 0 || profile >= kSignonSlots) {
        return;
    }
    auto *flags =
        memory<uint16_t>(word(globals.signonarray) + static_cast<uint32_t>(profile) * kSignonBytes +
                         kSignonControlsOffset);
    dfs_controlFlag(flags, kControlInvertLook, 0);
    dfs_controlFlag(flags, kControlLookAhead, g_auto_lookahead ? 1 : 0);
}

/** Returns the signon slot of a player. */
void SignonUnit::signonGet() {
    result(word(globals.playersignon + arg(0) * kWordBytes));
}
