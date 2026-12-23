// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_actors.h"
#include "g_native.h"
#include "g_system.h"

namespace {
GameMemory &arenas(Call &c) {
    return *c.memory<GameMemory>(c.sys().mem_eternal_at);
}
void mark(Call &c, uint32_t from, uint32_t to) {
    if (from < to) {
        auto bytes = (to - from + 7) & ~7u;
        auto p = c.memory<uint8_t>(from, bytes);
        // Each taken back edge advances the EE scheduler.
        for (uint32_t i = 0; i < bytes; i += 8) {
            dfs_mark(p + i, c.sys().earlyUS);
            if (i + 8 < bytes && c.runtime->eeCheckpointDue())
                return;
        }
    }
}
void allocate(Call &c, bool align) {
    auto &m = arenas(c);
    auto size = c.arg(0), type = c.arg(1);
    if (type > 2)
        return c.result(0);
    auto &a = type == 2 ? m.eternal : m.level;
    if (align && type) {
        auto delta = (-a.at) & 63;
        a.at += delta;
        a.free -= delta;
    }
    auto total = size + (type ? 0 : 16);
    if (int32_t(a.free) < int32_t(total)) {
        c.guestCall(c.sys().exit, 1);
        return;
    }
    uint32_t p = a.at;
    if (type)
        a.at += size;
    else {
        auto base = m.local - total;
        auto h = c.memory<uint32_t>(base, 4);
        h[0] = 0x41434f4c;
        h[1] = 0x4d454d4c;
        h[2] = size;
        h[3] = base;
        m.local = base;
        p = base + 16;
    }
    a.free -= total;
    c.result(p);
}
GameWindow &windowState(Call &c) {
    return *c.memory<GameWindow>(c.sys().window);
}
uint32_t editButtons(Call &c) {
    auto pad = c.controllerFor(0, false);
    auto buttons = joy_buttons(pad);
    return pad->pressed || (buttons & 8) ? buttons : 0;
}
uint32_t freeLink(Call &c) {
    auto &count = c.slot(c.globals.numlinks);
    auto base = c.word(c.globals.levellinks);
    for (int i = 0; i < int32_t(count); i++) {
        uint32_t p = base + i * sizeof(NavLink);
        if (!c.word(p))
            return p;
    }
    return base + count++ * sizeof(NavLink);
}
void countLink(Call &c, NavLink &link, int delta) {
    auto base = c.word(c.globals.levelpads);
    auto hall = [&](int n) { return c.memory<NavPad>(base + n * sizeof(NavPad))->hall; };
    auto p =
        hall(link.from) == hall(link.to) ? c.sys().numactiveintlinks : c.globals.numactivehalllinks;
    c.slot(p) += delta;
}
void removeLink(Call &c, NavLink &link) {
    link.flags &= ~1u;
    countLink(c, link, -1);
}
} // namespace
void Call::memGetFreeLevel() {
    auto &a = arenas(*this).level;
    result(a.end - a.at);
}
void Call::memGetFreeEter() {
    auto &a = arenas(*this).eternal;
    result(a.end - a.at);
}
void Call::memMark() {
    mark(*this, arg(0), arg(1));
}
void Call::memCheck() {
    result(dfs_check(memory<uint8_t>(arg(0), 8), sys().earlyUS));
}
void Call::memLocalFree() {
    auto &m = arenas(*this);
    m.level.free += m.level.end - m.local;
    m.local = m.level.end;
}
void Call::memEnd() {
    if (!word(sys().restart)) {
        auto &m = arenas(*this);
        m.level = {};
        m.local = 0;
    }
}
void Call::memMake() {
    slot(sys().memBuffer) = arg(0);
    slot(sys().memBuffer + 4) = arg(1);
    auto &m = arenas(*this);
    m.eternal = {arg(0), arg(0) + 0x72b000, 0x72b000};
    m.level = {m.eternal.end, arg(0) + arg(1), arg(1) - 0x72b000};
    m.local = m.level.end;
    nestedCall(sys().memMark, 16, {m.eternal.at, m.eternal.end});
    mark(*this, m.level.at, m.level.end);
}
void Call::memReset() {
    auto &m = arenas(*this);
    auto base = word(sys().memBuffer), size = word(sys().memBuffer + 4);
    m.level = {base + 0x72b000, base + size, size - 0x72b000};
    m.local = m.level.end;
    mark(*this, m.level.at, m.level.end);
}
void Call::memAlloc() {
    allocate(*this, false);
}
void Call::memAllocAlign64() {
    allocate(*this, true);
}
void Call::memFree() {
    auto h = memory<uint32_t>(arg(0) - 16, 4);
    auto &m = arenas(*this);
    if (h[0] != 0x41434f4c || h[1] != 0x4d454d4c || h[3] != m.local) {
        guestCall(sys().exit, 1);
        return;
    }
    auto size = h[2] + 16;
    m.local += size;
    m.level.free += size;
    mark(*this, arg(0) - 16, arg(0) - 16 + size);
}
void Call::windowMake() {
    auto &w = windowState(*this);
    int h = sys().screenHeight;
    w.sx = {0, 639, 320, 640, 320};
    w.sy = {0, h - 1, h / 2, h, h / 2};
}
void Call::windowRestart() {
    dfs_windowReset(&windowState(*this));
}
void Call::windowReset() {
    windowRestart();
}
void Call::windowSet() {
    dfs_windowSet(&windowState(*this), arg(0), arg(1), arg(2), arg(3), word(globals.local_count));
}
void Call::windowSave() {
    *memory<GameWindow>(sys().windowsave) = windowState(*this);
}
void Call::windowSwitch() {
    std::swap(*memory<GameWindow>(sys().windowsave), windowState(*this));
}

void Call::padFileInName() {
    auto level = word(globals.level), mode = word(globals.game_params + 72);
    bool reduced = level == 27 && ((mode >= 1 && mode <= 3) || mode == 5 || mode == 6);
    nestedCall(globals.printString, 32,
               {sys().padfileinname, sys().padFormat + (reduced ? 0u : 40u), level});
    result(sys().padfileinname);
}
void Call::padFileOutName() {
    nestedCall(globals.printString, 32,
               {sys().padfileoutname, sys().padFormat + 72, word(globals.level)});
    result(sys().padfileoutname);
}
void Call::editTranslate() {
    dfs_translate(memory<float>(arg(0), 3), editButtons(*this), memory<float>(sys().editSteps, 6));
}
void Call::editRotate() {
    dfs_rotate(memory<float>(arg(0)), editButtons(*this));
}
void Call::deletelink() {
    removeLink(*this, *memory<NavLink>(arg(0)));
}
void Call::deletepad() {
    auto idx = int32_t(arg(0) - word(globals.levelpads)) / int(sizeof(NavPad));
    int count = word(globals.numlinks);
    for (int i = 0; i < count; ++i) {
        auto &link = *memory<NavLink>(word(globals.levellinks) + i * sizeof(NavLink));
        if ((link.flags & 1) && (link.from == idx || link.to == idx))
            removeLink(*this, link);
    }
    memory<NavPad>(arg(0))->flags &= ~1u;
    --slot(sys().numactivepads);
}
void Call::newlink() {
    result(freeLink(*this));
}
void Call::createlink() {
    auto valid = [&](uint32_t p) { return p && (word(p + 4) & 1) && word(p) != UINT32_MAX; };
    if (!valid(arg(0)) || !valid(arg(1)) || arg(0) == arg(1))
        return;
    auto base = word(globals.levelpads);
    int n = word(globals.numlinks);
    if (n > 0 && dfs_linkIndex(memory<NavLink>(word(globals.levellinks), n), n,
                               int32_t(arg(0) - base) / 28, int32_t(arg(1) - base) / 28, 1) >= 0)
        return;
    auto &l = *memory<NavLink>(freeLink(*this));
    auto mode = word(sys().linkmode);
    l.flags = mode == 1 ? 3 : mode == 2 ? 5 : 1;
    l.from = word(sys().lastpadnum);
    l.to = word(sys().curpadnum);
    countLink(*this, l, 1);
}
