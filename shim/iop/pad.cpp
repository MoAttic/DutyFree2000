// SPDX-License-Identifier: GPL-3.0-or-later
// The pad server of the IOP. The layout of the pad buffer is read from the library code of the
// program (scePadRead, scePadGetState, scePadInfoMode, scePadInfoAct). The buffer is two halves of
// 0x80 bytes. The half with the higher frame counter at +0x58 is the newest. In a half: the 32
// bytes of pad data at +0, the uint16_t mode table at +0x50, the frame counter at +0x58, the data
// length at +0x60, mode count at +0x64, extended id at +0x65, mode table length at +0x68, current
// mode offset at +0x69, actuators at +0x6a, state at +0x70, request state at +0x71 and ready flag
// at +0x72.
#include "iop/pad.h"
#include "ee/guest.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

struct Port {
    bool open = false;
    uint32_t buf = 0, port = 0, slot = 0;
};
static Port g_ports[8];

int pad_init(const char *list, const char *window) {
    k_vblank_hook = pad_tick;
    return pad_script(list, window);
}

static bool multitap(unsigned port) {
    return port == 0 && (pad_connected(2) || pad_connected(3));
}
static unsigned port_player(unsigned port, unsigned slot) {
    if (multitap(0))
        return port == 0 ? slot : 4;
    return slot == 0 ? port : 4;
}

static void fill_half(uint32_t half, bool connected, uint32_t frame, const PadInput &input) {
    uint8_t *h = ram_ptr(half);
    std::memset(h, 0, 0x80);
    if (!connected) {
        guest::wr32(half + 0x58, frame);
        return;
    }
    h[0] = 0;
    h[1] = 0x79; // DualShock 2 digital, analog and pressure-capable mode.
    uint16_t buttons = (uint16_t)~input.buttons;
    h[2] = (uint8_t)buttons;
    h[3] = (uint8_t)(buttons >> 8);
    for (int i = 0; i < 4; ++i)
        h[4 + i] = input.axes[i];
    // Pressure bytes follow the eight-byte digital/analog prefix in DualShock mode.
    for (int i = 0; i < 12; ++i)
        h[8 + i] = (input.buttons & (1u << (i + 4))) ? 0xff : 0;
    // Mode ID table (+0x50, uint16_t entries): mode 0 = digital (4), mode 1 = DualShock (7).
    h[0x50] = 4;
    h[0x51] = 0;
    h[0x52] = 7;
    h[0x53] = 0;
    h[0x64] = 2;
    h[0x65] = 0x79;
    h[0x68] = 2;
    h[0x69] = 1;
    h[0x6a] = 0;
    guest::wr32(half + 0x58, frame);
    guest::wr32(half + 0x60, 32);
    h[0x70] = 6;
    h[0x71] = 0;
    h[0x72] = 1;
}
void pad_tick() {
    uint64_t v = k_vblank_count();
    PadInput input = pad_input(v);
    if (const char *dbg = std::getenv("TS_PADDEBUG")) {
        if (v % 120 == 0) {
            uint32_t c = (uint32_t)std::strtoul(dbg, nullptr, 16);
            if (c >= 0x100000u && c + 0x130u < 0x02000000u) {
                std::fprintf(
                    stderr,
                    "pad: debug vsync %llu padstate %u state %u id %u buttons 0x%x new 0x%x\n",
                    (unsigned long long)v, guest::rd32(c + 0x108), guest::rd32(c + 0x110),
                    guest::rd32(c + 0x114), guest::rd32(c + 0x120), guest::rd32(c + 0x124));
            } else {
                std::fprintf(stderr, "pad: debug vsync %llu buttons 0x%x\n", (unsigned long long)v,
                             input.buttons);
            }
        }
    }
    for (auto &p : g_ports)
        if (p.open) {
            const auto player = port_player(p.port, p.slot);
            const bool connected = pad_connected(player);
            uint32_t f0 = guest::rd32(p.buf + 0x58), f1 = guest::rd32(p.buf + 0xd8);
            uint32_t next = std::max(f0, f1) + 1;
            fill_half(f0 <= f1 ? p.buf : p.buf + 0x80, connected, next,
                      player == 0 ? input
                      : connected ? pad_input(v, player)
                                  : PadInput{});
        }
}

bool pad_serve(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
               uint32_t rsize) {
    if (id == 0x80000901 || id == 0x80000902 || id == 0x80000903 || id == 0x800009fe ||
        id == 0x800009ff) {
        if (fn != 1)
            shim_missing("multitap function " + std::to_string(fn) + " is unsupported");
        if (!send || !recv || ssize < 4 || rsize < 8)
            return true;
        uint32_t value = 0;
        switch (id) {
        case 0x80000901:
            value = 1;
            break; // MtapPortOpen.
        case 0x80000902:
            value = 1;
            break; // MtapPortClose.
        case 0x80000903:
            value = multitap(guest::rd32(send));
            break; // MtapGetConnection.
        case 0x800009fe:
            value = multitap(guest::rd32(send)) ? 4 : 0;
            break; // MtapGetSlotNumber.
        case 0x800009ff:
            value = 1;
            break; // MtapChangeSlot.
        }
        guest::wr32(recv + 4, value);
        return true;
    }
    if (id != 0x80000100 && id != 0x80000101)
        return false;
    uint32_t cmd = ssize >= 4 ? guest::rd32(send) : 0xffffffffu;
    auto result = [&](uint32_t v) {
        if (recv && rsize >= 0x10)
            guest::wr32(recv + 0xc, v);
    };
    auto result_tail = [&](uint32_t v) {
        if (recv && rsize >= 0x18)
            guest::wr32(recv + 0x14, v);
    };
    auto result_at = [&](uint32_t offset, uint32_t v) {
        if (recv && rsize >= offset + 4)
            guest::wr32(recv + offset, v);
    };
    switch (cmd) {
    case 0x01: { // PortOpen
        if (ssize < 0x14 || rsize < 0x18)
            return true;
        uint32_t port = guest::rd32(send + 4), slot = guest::rd32(send + 8),
                 buf = guest::rd32(send + 0x10);
        if (id == 0x80000101)
            port = 1;
        if (port < 2 && slot < 4 && buf) {
            Port &p = g_ports[port * 4 + slot];
            p = {true, buf, port, slot};
            std::memset(ram_ptr(buf), 0, 0x100);
            uint32_t v = (uint32_t)k_vblank_count();
            const auto player = port_player(port, slot);
            bool connected = pad_connected(player);
            PadInput input = connected ? pad_input(v, player) : PadInput{};
            fill_half(buf, connected, v + 1, input);
            fill_half(buf + 0x80, connected, v, input);
            guest::wr32(recv + 0xc, 1);
            guest::wr32(recv + 0x14, 0x1000 + (port * 4 + slot) * 0x100);
        }
        return true;
    }
    case 0x06:
        result_tail(0);
        return true; // SetMainMode: analog mode is already selected.
    case 0x07: {     // SetActDirect.
        if (ssize >= 14) {
            const unsigned port = id == 0x80000101 ? 1 : guest::rd32(send + 4);
            const unsigned player = port_player(port, guest::rd32(send + 8));
            if (port < 2 && pad_connected(player))
                pad_rumble(player, ram_ptr(send)[12], ram_ptr(send)[13]);
        }
        result_tail(1);
        return true;
    }
    case 0x08:
        result_tail(0);
        return true; // SetActAlign: no motors are attached.
    case 0x09:
        result(0xffff);
        return true; // GetButtonMask.
    case 0x0a:
        result_at(0x10, 1);
        return true; // SetButtonInfo.
    case 0x0b:
        result_at(0x1c, 1);
        return true; // SetVrefParam.
    case 0x0c:
        result(2);
        return true; // GetPortMax.
    case 0x0d:
        result(ssize >= 8 && multitap(guest::rd32(send + 4)) ? 4 : 1);
        return true;
    case 0x0e: { // PortClose.
        uint32_t port = ssize >= 12 ? guest::rd32(send + 4) : 2,
                 slot = ssize >= 12 ? guest::rd32(send + 8) : 4;
        if (id == 0x80000101)
            port = 1;
        if (port < 2 && slot < 4)
            g_ports[port * 4 + slot].open = false;
        result(1);
        return true;
    }
    case 0x0f:
        result(1);
        return true; // PadEnd.
    case 0x10:
        result(1);
        return true; // Init
    case 0x11: {     // GetConnection.
        uint32_t port = ssize >= 8 ? guest::rd32(send + 4) : 2,
                 slot = ssize >= 12 ? guest::rd32(send + 8) : 4;
        if (id == 0x80000101)
            port = 1;
        const auto player = port_player(port, slot);
        result(port < 2 && slot < 4 && pad_connected(player) && g_ports[port * 4 + slot].open ? 1
                                                                                              : 0);
        return true;
    }
    case 0x12:
        result(0x0300);
        return true; // Module version
    default:
        shim_missing("pad command " + std::to_string(cmd) + " is unsupported");
    }
}
