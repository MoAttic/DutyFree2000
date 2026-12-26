// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
extern "C" {
#include "g_actors.h"
}
#include "g_native.h"
extern "C" {
#include "g_system.h"
}

/** Named numbers of the system routines: arena sizes, header magic words and screen sizes. */
namespace {
constexpr uint32_t kNavLinkBytes = sizeof(NavLink);
constexpr uint32_t kNavPadStride = sizeof(NavPad);
constexpr int kAlign64Mask = 63;
constexpr int kEditHeldButtonMask = 8;
constexpr int kEditStepCount = 6;
constexpr uint32_t kEightByteMask = 7u;
constexpr int kEightByteRoundUp = 7;
constexpr int kEternalArenaBytes = 0x72b000;
constexpr int kLinkFlagsModeOne = 3;
constexpr int kLinkFlagsModeTwo = 5;
constexpr int kLocalHeaderBaseIndex = 3;
constexpr int kLocalHeaderBytes = 16;
constexpr int kLocalHeaderWordCount = 4;
constexpr int kLocalMagicFirst = 0x41434f4c;
constexpr int kLocalMagicSecond = 0x4d454d4c;
constexpr int kMarkFrameBytes = 16;
constexpr int kMarkStrideBytes = 8;
constexpr int kNavPadBytes = 28;
constexpr int kPadFormatOutOffset = 72;
constexpr uint32_t kPadFormatReducedOffset = 40u;
constexpr int kPrintFrameBytes = 32;
constexpr int kReducedModeFive = 5;
constexpr int kReducedModeLast = 3;
constexpr int kReducedModeSix = 6;
constexpr int kReducedPadLevel = 27;
constexpr int kScreenHalfWidth = 320;
constexpr int kScreenLastX = 639;
constexpr int kScreenWidth = 640;
} // namespace

namespace {
/** Returns the game memory arenas of the guest. */
GameMemory &arenas(Call &c) {
    return *c.memory<GameMemory>(c.sys().mem_eternal_at);
}
/** Fills a guest range with the debug mark pattern and yields to the scheduler between blocks. */
void mark(Call &c, uint32_t from, uint32_t to) {
    if (from < to) {
        auto bytes = (to - from + kEightByteRoundUp) & ~kEightByteMask;
        auto p = c.memory<uint8_t>(from, bytes);
        // Each taken back edge advances the EE scheduler.
        for (uint32_t i = 0; i < bytes; i += kMarkStrideBytes) {
            dfs_mark(p + i, c.sys().earlyUS);
            if (i + kMarkStrideBytes < bytes && c.runtime->eeCheckpointDue()) {
                return;
            }
        }
    }
}
/** Allocates guest memory from the eternal, level or local arena. */
void allocate(Call &c, bool align) {
    auto &m = arenas(c);
    auto size = c.arg(0), type = c.arg(1);
    if (type > 2) {
        return c.result(0);
    }
    auto &a = type == 2 ? m.eternal : m.level;
    if (align && type) {
        auto delta = (-a.at) & kAlign64Mask;
        a.at += delta;
        a.free -= delta;
    }
    auto total = size + (type ? 0 : kLocalHeaderBytes);
    if (int32_t(a.free) < int32_t(total)) {
        c.guestCall(c.sys().exit, 1);
        return;
    }
    uint32_t p = a.at;
    if (type) {
        a.at += size;
    } else {
        auto base = m.local - total;
        auto h = c.memory<uint32_t>(base, kLocalHeaderWordCount);
        h[0] = kLocalMagicFirst;
        h[1] = kLocalMagicSecond;
        h[2] = size;
        h[kLocalHeaderBaseIndex] = base;
        m.local = base;
        p = base + kLocalHeaderBytes;
    }
    a.free -= total;
    c.result(p);
}
/** Returns the window state record of the guest. */
GameWindow &windowState(Call &c) {
    return *c.memory<GameWindow>(c.sys().window);
}
/** Returns the pressed edit buttons of the first controller. */
uint32_t editButtons(Call &c) {
    auto pad = c.controllerFor(0, false);
    auto buttons = joy_buttons(pad);
    return pad->pressed || (buttons & kEditHeldButtonMask) ? buttons : 0;
}
/** Returns the first unused navigation link record, growing the table when none is free. */
uint32_t freeLink(Call &c) {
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
void countLink(Call &c, NavLink &link, int delta) {
    auto base = c.word(c.globals.levelpads);
    auto hall = [&](int n) {
        return c.memory<NavPad>(base + static_cast<uint32_t>(n) * kNavPadStride)->hall;
    };
    auto p =
        hall(link.from) == hall(link.to) ? c.sys().numactiveintlinks : c.globals.numactivehalllinks;
    c.slot(p) += static_cast<uint32_t>(delta);
}
/** Disables a navigation link and drops it from the active counts. */
void removeLink(Call &c, NavLink &link) {
    link.flags &= ~1u;
    countLink(c, link, -1);
}
} // namespace
/** Returns the bytes left in the level arena. */
void Call::memGetFreeLevel() {
    auto &a = arenas(*this).level;
    result(a.end - a.at);
}
/** Returns the bytes left in the eternal arena. */
void Call::memGetFreeEter() {
    auto &a = arenas(*this).eternal;
    result(a.end - a.at);
}
/** Marks a guest memory range with the debug pattern. */
void Call::memMark() {
    mark(*this, arg(0), arg(1));
}
/** Checks a guest block for the debug pattern. */
void Call::memCheck() {
    result(dfs_check(memory<uint8_t>(arg(0), kMarkStrideBytes), sys().earlyUS));
}
/** Releases the whole local arena back to the level arena. */
void Call::memLocalFree() {
    auto &m = arenas(*this);
    m.level.free += m.level.end - m.local;
    m.local = m.level.end;
}
/** Clears the level arena unless the level restarts. */
void Call::memEnd() {
    if (!word(sys().restart)) {
        auto &m = arenas(*this);
        m.level = {};
        m.local = 0;
    }
}
/** Lays out the eternal and level arenas inside the guest buffer. */
void Call::memMake() {
    slot(sys().memBuffer) = arg(0);
    slot(sys().memBuffer + kWordBytes) = arg(1);
    auto &m = arenas(*this);
    m.eternal = {arg(0), arg(0) + kEternalArenaBytes, kEternalArenaBytes};
    m.level = {m.eternal.end, arg(0) + arg(1), arg(1) - kEternalArenaBytes};
    m.local = m.level.end;
    nestedCall(sys().memMark, kMarkFrameBytes, {m.eternal.at, m.eternal.end});
    mark(*this, m.level.at, m.level.end);
}
/** Resets the level arena to the full buffer past the eternal arena. */
void Call::memReset() {
    auto &m = arenas(*this);
    auto base = word(sys().memBuffer), size = word(sys().memBuffer + kWordBytes);
    m.level = {base + kEternalArenaBytes, base + size, size - kEternalArenaBytes};
    m.local = m.level.end;
    mark(*this, m.level.at, m.level.end);
}
/** Allocates guest memory without extra alignment. */
void Call::memAlloc() {
    allocate(*this, false);
}
/** Allocates guest memory aligned to sixty four bytes. */
void Call::memAllocAlign64() {
    allocate(*this, true);
}
/** Frees the newest local allocation after checking its header. */
void Call::memFree() {
    auto h = memory<uint32_t>(arg(0) - kLocalHeaderBytes, kLocalHeaderWordCount);
    auto &m = arenas(*this);
    if (h[0] != kLocalMagicFirst || h[1] != kLocalMagicSecond ||
        h[kLocalHeaderBaseIndex] != m.local) {
        guestCall(sys().exit, 1);
        return;
    }
    auto size = h[2] + kLocalHeaderBytes;
    m.local += size;
    m.level.free += size;
    mark(*this, arg(0) - kLocalHeaderBytes, arg(0) - kLocalHeaderBytes + size);
}
/** Builds the window split table for the current screen height. */
void Call::windowMake() {
    auto &w = windowState(*this);
    const auto h = static_cast<int>(sys().screenHeight);
    w.sx = {0, kScreenLastX, kScreenHalfWidth, kScreenWidth, kScreenHalfWidth};
    w.sy = {0, h - 1, h / 2, h, h / 2};
}
/** Resets the window state. */
void Call::windowRestart() {
    dfs_windowReset(&windowState(*this));
}
/** Resets the window state through the restart routine. */
void Call::windowReset() {
    windowRestart();
}
/** Sets the window layout for the local players. */
void Call::windowSet() {
    const WindowEdges edges = {(int)arg(0), (int)arg(1), (int)arg(2), (int)arg(kArg3)};
    dfs_windowSet(&windowState(*this), &edges, sword(globals.local_count));
}
/** Saves the window state for a later switch. */
void Call::windowSave() {
    *memory<GameWindow>(sys().windowsave) = windowState(*this);
}
/** Swaps the current window state with the saved one. */
void Call::windowSwitch() {
    std::swap(*memory<GameWindow>(sys().windowsave), windowState(*this));
}

/** Builds the name of the pad file to read for the current level. */
void Call::padFileInName() {
    auto level = word(globals.level), mode = word(globals.game_params + kGameParamsModeOffset);
    const bool low_mode = mode >= 1 && mode <= kReducedModeLast;
    const bool listed = low_mode || mode == kReducedModeFive || mode == kReducedModeSix;
    bool reduced = level == kReducedPadLevel && listed;
    nestedCall(
        globals.printString, kPrintFrameBytes,
        {sys().padfileinname, sys().padFormat + (reduced ? 0u : kPadFormatReducedOffset), level});
    result(sys().padfileinname);
}
/** Builds the name of the pad file to write for the current level. */
void Call::padFileOutName() {
    nestedCall(globals.printString, kPrintFrameBytes,
               {sys().padfileoutname, sys().padFormat + kPadFormatOutOffset, word(globals.level)});
    result(sys().padfileoutname);
}
/** Moves a point by the edit buttons and step sizes. */
void Call::editTranslate() {
    dfs_translate(memory<float>(arg(0), kVec3Count), editButtons(*this),
                  memory<float>(sys().editSteps, kEditStepCount));
}
/** Rotates a value by the edit buttons. */
void Call::editRotate() {
    dfs_rotate(memory<float>(arg(0)), editButtons(*this));
}
/** Deletes a navigation link. */
void Call::deletelink() {
    removeLink(*this, *memory<NavLink>(arg(0)));
}
/** Deletes a pad and every link that uses it. */
void Call::deletepad() {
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
    --slot(sys().numactivepads);
}
/** Returns a free navigation link record. */
void Call::newlink() {
    result(freeLink(*this));
}
/** Links two valid pads unless the link already exists. */
void Call::createlink() {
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
    auto mode = word(sys().linkmode);
    const uint32_t other_flags = mode == 2 ? kLinkFlagsModeTwo : 1;
    l.flags = mode == 1 ? kLinkFlagsModeOne : other_flags;
    l.from = sword(sys().lastpadnum);
    l.to = sword(sys().curpadnum);
    countLink(*this, l, 1);
}
