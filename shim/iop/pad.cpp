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
#include "ee/guest_parts.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>

namespace {

/** Fields between two pad debug lines. */
constexpr uint64_t kPadDebugFields = 120;

/** Count of pad ports the guest library can open. */
constexpr uint32_t kPortCount = 2;
/** Count of multitap slots of one port. */
constexpr uint32_t kSlotCount = 4;
/** Slots held in the port table, one per port and slot pair. */
constexpr uint32_t kPortTableSize = 8;
/** Player index that stands for no player. */
constexpr unsigned kNoPlayer = 4;

/** Byte size of one half of the guest pad buffer. */
constexpr uint32_t kHalfBytes = 0x80;
/** Byte size of the whole guest pad buffer cleared at open. */
constexpr uint32_t kBufferBytes = 0x100;
/** Offset of the frame counter inside a half. */
constexpr uint32_t kFrameOffset = 0x58;
/** Offset of the data length inside a half. */
constexpr uint32_t kLengthOffset = 0x60;
/** Offset of the second half frame counter from the buffer start. */
constexpr uint32_t kSecondFrameOffset = kHalfBytes + kFrameOffset;
/** Data length reported in bytes. */
constexpr uint32_t kDataLength = 32;
/** Offset of the mode table inside a half. */
constexpr uint32_t kModeTableOffset = 0x50;
/** Offset of the mode count inside a half. */
constexpr uint32_t kModeCountOffset = 0x64;
/** Offset of the extended id inside a half. */
constexpr uint32_t kExtendedIdOffset = 0x65;
/** Offset of the mode table length inside a half. */
constexpr uint32_t kTableLengthOffset = 0x68;
/** Offset of the current mode offset inside a half. */
constexpr uint32_t kModeOffsetOffset = 0x69;
/** Offset of the actuator count inside a half. */
constexpr uint32_t kActuatorOffset = 0x6a;
/** Offset of the pad state inside a half. */
constexpr uint32_t kStateOffset = 0x70;
/** Offset of the request state inside a half. */
constexpr uint32_t kRequestOffset = 0x71;
/** Offset of the ready flag inside a half. */
constexpr uint32_t kReadyOffset = 0x72;

/** Mode id byte of a DualShock 2 pad in analog and pressure mode. */
constexpr uint8_t kDualShockModeId = 0x79;
/** Mode table entry of the digital mode. */
constexpr uint8_t kDigitalModeEntry = 4;
/** Mode table entry of the DualShock mode. */
constexpr uint8_t kDualShockModeEntry = 7;
/** Count of modes the pad offers. */
constexpr uint8_t kModeCount = 2;
/** Length of the mode table in entries. */
constexpr uint8_t kTableLength = 2;
/** Index of the current mode in the table. */
constexpr uint8_t kCurrentMode = 1;
/** State byte of a stable pad. */
constexpr uint8_t kStableState = 6;
/** Index of the second mode table byte pair. */
constexpr uint32_t kModeEntrySpacing = 2;
/** Offset of the button bytes in the pad data. */
constexpr uint32_t kButtonOffset = 2;
/** Offset of the analog axes in the pad data. */
constexpr uint32_t kAxisOffset = 4;
/** Count of analog axes. */
constexpr uint32_t kAxisCount = 4;
/** Offset of the pressure bytes in the pad data. */
constexpr uint32_t kPressureOffset = 8;
/** Count of pressure bytes. */
constexpr uint32_t kPressureCount = 12;
/** Bit shift from a pressure byte index to its button bit. */
constexpr uint32_t kPressureButtonShift = 4;
/** Pressure value of a held button. */
constexpr uint8_t kPressureFull = 0xff;
/** Bit count of one byte. */
constexpr unsigned kByteBits = 8;
/** Offset of the digital flag byte. */
constexpr uint32_t kIdByteOffset = 1;

/** Server id of the first pad server of the port library. */
constexpr uint32_t kPadServerA = 0x80000100;
/** Server id of the second pad server of the port library. */
constexpr uint32_t kPadServerB = 0x80000101;
/** Server id of the multitap port open function. */
constexpr uint32_t kMtapPortOpen = 0x80000901;
/** Server id of the multitap port close function. */
constexpr uint32_t kMtapPortClose = 0x80000902;
/** Server id of the multitap connection query. */
constexpr uint32_t kMtapGetConnection = 0x80000903;
/** Server id of the multitap slot number query. */
constexpr uint32_t kMtapGetSlotNumber = 0x800009fe;
/** Server id of the multitap slot change. */
constexpr uint32_t kMtapChangeSlot = 0x800009ff;
/** The only multitap function number the shim answers. */
constexpr uint32_t kMtapFunction = 1;
/** Smallest send size of a multitap call in bytes. */
constexpr uint32_t kMtapSendMin = 4;
/** Smallest receive size of a multitap call in bytes. */
constexpr uint32_t kMtapReceiveMin = 8;
/** Offset of the multitap reply value in the receive buffer. */
constexpr uint32_t kMtapReplyOffset = 4;
/** Slot count reported for a connected multitap. */
constexpr uint32_t kMtapSlots = 4;

/** Command number of port open. */
constexpr uint32_t kCmdPortOpen = 0x01;
/** Command number of set main mode. */
constexpr uint32_t kCmdSetMainMode = 0x06;
/** Command number of set actuator direct. */
constexpr uint32_t kCmdSetActDirect = 0x07;
/** Command number of set actuator align. */
constexpr uint32_t kCmdSetActAlign = 0x08;
/** Command number of get button mask. */
constexpr uint32_t kCmdGetButtonMask = 0x09;
/** Command number of set button info. */
constexpr uint32_t kCmdSetButtonInfo = 0x0a;
/** Command number of set vref parameter. */
constexpr uint32_t kCmdSetVrefParam = 0x0b;
/** Command number of get port max. */
constexpr uint32_t kCmdGetPortMax = 0x0c;
/** Command number of the multitap slot count query. */
constexpr uint32_t kCmdGetSlotMax = 0x0d;
/** Command number of port close. */
constexpr uint32_t kCmdPortClose = 0x0e;
/** Command number of pad end. */
constexpr uint32_t kCmdPadEnd = 0x0f;
/** Command number of init. */
constexpr uint32_t kCmdInit = 0x10;
/** Command number of get connection. */
constexpr uint32_t kCmdGetConnection = 0x11;
/** Command number of module version. */
constexpr uint32_t kCmdModuleVersion = 0x12;

/** Command value used when the send buffer is too small to hold one. */
constexpr uint32_t kNoCommand = 0xffffffffu;
/** Smallest send size that holds a command word in bytes. */
constexpr uint32_t kCommandBytes = 4;
/** Receive size that holds the word at +0xc in bytes. */
constexpr uint32_t kHeadReplyBytes = 0x10;
/** Receive size that holds the word at +0x14 in bytes. */
constexpr uint32_t kTailReplyBytes = 0x18;
/** Offset of the head result word. */
constexpr uint32_t kHeadResultOffset = 0xc;
/** Offset of the tail result word. */
constexpr uint32_t kTailResultOffset = 0x14;
/** Offset of the button info result word. */
constexpr uint32_t kButtonInfoResultOffset = 0x10;
/** Offset of the vref result word. */
constexpr uint32_t kVrefResultOffset = 0x1c;
/** Button mask answered to every query, all buttons allowed. */
constexpr uint32_t kAllButtons = 0xffff;
/** Module version answered to the version query. */
constexpr uint32_t kModuleVersion = 0x0300;
/** Port count answered to the port max query. */
constexpr uint32_t kPortMax = 2;
/** Byte offset of the port argument in the send buffer. */
constexpr uint32_t kPortArg = 4;
/** Byte offset of the slot argument in the send buffer. */
constexpr uint32_t kSlotArg = 8;
/** Byte offset of the buffer address argument of port open. */
constexpr uint32_t kBufferArg = 0x10;
/** Smallest send size of a port open call in bytes. */
constexpr uint32_t kOpenSendMin = 0x14;
/** Smallest send size of a port close call in bytes. */
constexpr uint32_t kCloseSendMin = 12;
/** Smallest send size of a connection query in bytes. */
constexpr uint32_t kConnectionPortMin = 8;
/** Smallest send size of an actuator call in bytes. */
constexpr uint32_t kActuatorSendMin = 14;
/** Offset of the small motor byte in an actuator call. */
constexpr uint32_t kSmallMotorOffset = 12;
/** Offset of the large motor byte in an actuator call. */
constexpr uint32_t kLargeMotorOffset = 13;
/** Base of the pad data address answered at open. */
constexpr uint32_t kPadDataBase = 0x1000;
/** Stride of the pad data address answered at open. */
constexpr uint32_t kPadDataStride = 0x100;
/** Bit shift that turns a port number into the first table index of its four slots. */
constexpr uint32_t kSlotStrideShift = 2;

/** Players that a multitap on port zero adds. */
constexpr unsigned kMultitapPlayerA = 2;
constexpr unsigned kMultitapPlayerB = 3;

/** One open pad port with the guest buffer it fills every field. */
struct Port {
    bool open = false;
    uint32_t buf = 0, port = 0, slot = 0;
};
Port g_ports[kPortTableSize];
GuestPad g_pads[kGuestPlayers];

/** The fields a turn of the view waits for a player tick. A late frame of the guest spans a few. */
constexpr uint32_t kMostWaitingFields = 8;
/** What the view of a player still has to turn, and the fields since a player tick took it. */
struct WaitingLook {
    LookTurn turn;
    uint32_t fields = 0;
};
WaitingLook g_looks[kGuestPlayers];

/** Adds two angles, which wrap at a full turn. */
int32_t add_angles(int32_t a, int32_t b) {
    return static_cast<int32_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b));
}

/** The pad of a player, unplugged for a player that does not exist. */
GuestPad guest_pad(unsigned player) {
    return player < kGuestPlayers ? g_pads[player] : GuestPad{};
}

/** Tells whether a multitap is plugged into the port. */
bool multitap(unsigned port) {
    if (port != 0) {
        return false;
    }
    return guest_pad(kMultitapPlayerA).connected || guest_pad(kMultitapPlayerB).connected;
}

/** Maps a port and slot pair to the player index that drives it. */
unsigned port_player(unsigned port, unsigned slot) {
    if (multitap(0)) {
        return port == 0 ? slot : kNoPlayer;
    }
    return slot == 0 ? port : kNoPlayer;
}

/** Finds the table index of a port and slot pair. */
uint32_t port_index(uint32_t port, uint32_t slot) {
    return (port << kSlotStrideShift) + slot;
}

/** Writes the mode table and layout bytes of one connected half. */
void fill_layout(uint8_t *h) {
    h[kModeTableOffset] = kDigitalModeEntry;
    h[kModeTableOffset + 1] = 0;
    h[kModeTableOffset + kModeEntrySpacing] = kDualShockModeEntry;
    h[kModeTableOffset + kModeEntrySpacing + 1] = 0;
    h[kModeCountOffset] = kModeCount;
    h[kExtendedIdOffset] = kDualShockModeId;
    h[kTableLengthOffset] = kTableLength;
    h[kModeOffsetOffset] = kCurrentMode;
    h[kActuatorOffset] = 0;
    h[kStateOffset] = kStableState;
    h[kRequestOffset] = 0;
    h[kReadyOffset] = 1;
}

/** Writes one half of the pad buffer from the current input. */
void fill_half(uint32_t half, bool connected, uint32_t frame, const PadInput &input) {
    uint8_t *h = ram_ptr(half);
    std::memset(h, 0, kHalfBytes);
    if (!connected) {
        guest::wr32(half + kFrameOffset, frame);
        return;
    }
    h[0] = 0;
    h[kIdByteOffset] = kDualShockModeId; // DualShock 2 digital, analog and pressure-capable mode.
    uint16_t buttons = (uint16_t)~input.buttons;
    h[kButtonOffset] = (uint8_t)buttons;
    h[kButtonOffset + 1] = (uint8_t)(buttons >> kByteBits);
    for (uint32_t i = 0; i < kAxisCount; ++i) {
        h[kAxisOffset + i] = input.axes[i];
    }
    // Pressure bytes follow the eight-byte digital/analog prefix in DualShock mode.
    for (uint32_t i = 0; i < kPressureCount; ++i) {
        h[kPressureOffset + i] =
            (input.buttons & (1u << (i + kPressureButtonShift))) ? kPressureFull : 0;
    }
    fill_layout(h);
    guest::wr32(half + kFrameOffset, frame);
    guest::wr32(half + kLengthOffset, kDataLength);
}

/** Refreshes the guest buffer of one open port with the older half. */
void refresh_port(const Port &p) {
    const GuestPad pad = guest_pad(port_player(p.port, p.slot));
    uint32_t f0 = guest::rd32(p.buf + kFrameOffset);
    uint32_t f1 = guest::rd32(p.buf + kSecondFrameOffset);
    uint32_t next = std::max(f0, f1) + 1;
    fill_half(f0 <= f1 ? p.buf : p.buf + kHalfBytes, pad.connected, next, pad.input);
}

/** Reports whether an id belongs to the multitap functions. */
bool is_multitap_id(uint32_t id) {
    const bool port_call = id == kMtapPortOpen || id == kMtapPortClose;
    const bool query =
        id == kMtapGetConnection || id == kMtapGetSlotNumber || id == kMtapChangeSlot;
    return port_call || query;
}

/** Computes the reply value of one multitap function. */
uint32_t multitap_value(uint32_t id, uint32_t send) {
    switch (id) {
    case kMtapGetConnection:
        return multitap(guest::rd32(send));
    case kMtapGetSlotNumber:
        return multitap(guest::rd32(send)) ? kMtapSlots : 0;
    default:
        return 1; // Port open, port close and slot change all answer yes.
    }
}

/** Answers a multitap call and always reports it served. */
bool serve_multitap(const IopCall &rpc) {
    if (rpc.fn != kMtapFunction) {
        shim_missing("multitap function " + std::to_string(rpc.fn) + " is unsupported");
    }
    const bool unbuffered = !rpc.send || !rpc.recv;
    if (unbuffered || rpc.ssize < kMtapSendMin || rpc.rsize < kMtapReceiveMin) {
        return true;
    }
    guest::wr32(rpc.recv + kMtapReplyOffset, multitap_value(rpc.id, rpc.send));
    return true;
}

/** The request context of one pad server call. */
struct PadCall {
    uint32_t id, send, ssize, recv, rsize;
};

/** Writes a result word at an offset when the receive buffer can hold it. */
void reply_at(const PadCall &c, uint32_t offset, uint32_t value) {
    if (c.recv && c.rsize >= offset + kCommandBytes) {
        guest::wr32(c.recv + offset, value);
    }
}

/** Writes the head result word. */
void reply_head(const PadCall &c, uint32_t value) {
    if (c.recv && c.rsize >= kHeadReplyBytes) {
        guest::wr32(c.recv + kHeadResultOffset, value);
    }
}

/** Writes the tail result word. */
void reply_tail(const PadCall &c, uint32_t value) {
    if (c.recv && c.rsize >= kTailReplyBytes) {
        guest::wr32(c.recv + kTailResultOffset, value);
    }
}

/** Opens the port named by the call and primes both halves of its buffer. */
void cmd_port_open(const PadCall &c) {
    if (c.ssize < kOpenSendMin || c.rsize < kTailReplyBytes) {
        return;
    }
    uint32_t port = guest::rd32(c.send + kPortArg), slot = guest::rd32(c.send + kSlotArg),
             buf = guest::rd32(c.send + kBufferArg);
    if (c.id == kPadServerB) {
        port = 1;
    }
    if (port >= kPortCount || slot >= kSlotCount || !buf) {
        return;
    }
    Port &p = g_ports[port_index(port, slot)];
    p = {true, buf, port, slot};
    std::memset(ram_ptr(buf), 0, kBufferBytes);
    uint32_t v = (uint32_t)k_vblank_count();
    const GuestPad pad = guest_pad(port_player(port, slot));
    fill_half(buf, pad.connected, v + 1, pad.input);
    fill_half(buf + kHalfBytes, pad.connected, v, pad.input);
    guest::wr32(c.recv + kHeadResultOffset, 1);
    guest::wr32(c.recv + kTailResultOffset, kPadDataBase + port_index(port, slot) * kPadDataStride);
}

/** Starts the rumble motors named by a set actuator call. */
void cmd_set_act_direct(const PadCall &c) {
    if (c.ssize >= kActuatorSendMin) {
        const unsigned port = c.id == kPadServerB ? 1 : guest::rd32(c.send + kPortArg);
        const unsigned player = port_player(port, guest::rd32(c.send + kSlotArg));
        if (port < kPortCount && guest_pad(player).connected) {
            pad_rumble(player, ram_ptr(c.send)[kSmallMotorOffset],
                       ram_ptr(c.send)[kLargeMotorOffset]);
        }
    }
    reply_tail(c, 1);
}

/** Reads the port and slot of a call, forcing the second server to port one. */
void call_port_slot(const PadCall &c, uint32_t port_min, uint32_t slot_min, uint32_t *port,
                    uint32_t *slot) {
    *port = c.ssize >= port_min ? guest::rd32(c.send + kPortArg) : kPortCount;
    *slot = c.ssize >= slot_min ? guest::rd32(c.send + kSlotArg) : kSlotCount;
    if (c.id == kPadServerB) {
        *port = 1;
    }
}

/** Closes the port named by the call. */
void cmd_port_close(const PadCall &c) {
    uint32_t port, slot;
    call_port_slot(c, kCloseSendMin, kCloseSendMin, &port, &slot);
    if (port < kPortCount && slot < kSlotCount) {
        g_ports[port_index(port, slot)].open = false;
    }
    reply_head(c, 1);
}

/** Answers whether the pad named by the call is connected and open. */
void cmd_get_connection(const PadCall &c) {
    uint32_t port, slot;
    call_port_slot(c, kConnectionPortMin, kCloseSendMin, &port, &slot);
    const auto player = port_player(port, slot);
    const bool in_range = port < kPortCount && slot < kSlotCount;
    const bool up = in_range && guest_pad(player).connected && g_ports[port_index(port, slot)].open;
    reply_head(c, up ? 1 : 0);
}

/** Runs the commands that only write a fixed answer. Returns false for any other command. */
bool serve_fixed(const PadCall &c, uint32_t cmd) {
    switch (cmd) {
    case kCmdSetMainMode: // Analog mode is already selected.
    case kCmdSetActAlign: // No motors are attached.
        reply_tail(c, 0);
        return true;
    case kCmdGetButtonMask:
        reply_head(c, kAllButtons);
        return true;
    case kCmdSetButtonInfo:
        reply_at(c, kButtonInfoResultOffset, 1);
        return true;
    case kCmdSetVrefParam:
        reply_at(c, kVrefResultOffset, 1);
        return true;
    case kCmdGetPortMax:
        reply_head(c, kPortMax);
        return true;
    case kCmdGetSlotMax:
        reply_head(c, c.ssize >= kConnectionPortMin && multitap(guest::rd32(c.send + kPortArg))
                          ? kMtapSlots
                          : 1);
        return true;
    case kCmdPadEnd:
    case kCmdInit:
        reply_head(c, 1);
        return true;
    case kCmdModuleVersion:
        reply_head(c, kModuleVersion);
        return true;
    default:
        return false;
    }
}

/** Runs the commands that touch the port table. Returns false for any other command. */
bool serve_ports(const PadCall &c, uint32_t cmd) {
    switch (cmd) {
    case kCmdPortOpen:
        cmd_port_open(c);
        return true;
    case kCmdSetActDirect:
        cmd_set_act_direct(c);
        return true;
    case kCmdPortClose:
        cmd_port_close(c);
        return true;
    case kCmdGetConnection:
        cmd_get_connection(c);
        return true;
    default:
        return false;
    }
}

} // namespace

int pad_init(const char *list, const char *window) {
    k_tick_hook = pad_tick;
    return pad_script(list, window);
}

void pad_feed(unsigned player, const GuestPad &pad) {
    if (player >= kGuestPlayers) {
        shim_missing("pad player " + std::to_string(player));
    }
    g_pads[player] = pad;
    WaitingLook &look = g_looks[player];
    if (++look.fields > kMostWaitingFields) {
        look = {{}, kMostWaitingFields};
    }
    look.turn = {add_angles(look.turn.yaw, pad.input.look.yaw),
                 add_angles(look.turn.pitch, pad.input.look.pitch)};
}

unsigned pad_player(uint32_t controller) {
    constexpr uint32_t kSlotMask = kSlotCount - 1;
    if (controller >= kPortTableSize) {
        return kGuestPlayers;
    }
    return port_player(controller >> kSlotStrideShift, controller & kSlotMask);
}

LookTurn pad_take_look(uint32_t controller) {
    const unsigned player = pad_player(controller);
    if (player >= kGuestPlayers) {
        return {};
    }
    return std::exchange(g_looks[player], {}).turn;
}

void pad_drop_looks() {
    for (WaitingLook &look : g_looks) {
        look.turn = {};
    }
}

void walk_pad(dfs::guest::StateIo &io) {
    for (Port &p : g_ports) {
        dfs::guest::fields(io, p.open, p.buf, p.port, p.slot);
    }
    for (GuestPad &p : g_pads) {
        dfs::guest::fields(io, p.connected, p.input.buttons, p.input.axes, p.input.look.yaw,
                           p.input.look.pitch);
    }
    for (WaitingLook &look : g_looks) {
        dfs::guest::fields(io, look.turn.yaw, look.turn.pitch, look.fields);
    }
}

void pad_tick() {
    const uint64_t v = k_vblank_count();
    if (dfs::sys::diagnostics().pad_debug && v % kPadDebugFields == 0) {
        dfs_write_text(stderr, "pad: debug vsync %llu buttons 0x%x\n", (unsigned long long)v,
                       guest_pad(0).input.buttons);
    }
    for (const auto &p : g_ports) {
        if (p.open) {
            refresh_port(p);
        }
    }
}

bool pad_serve(const IopCall &rpc) {
    if (is_multitap_id(rpc.id)) {
        return serve_multitap(rpc);
    }
    if (rpc.id != kPadServerA && rpc.id != kPadServerB) {
        return false;
    }
    const PadCall call{rpc.id, rpc.send, rpc.ssize, rpc.recv, rpc.rsize};
    const uint32_t cmd = rpc.ssize >= kCommandBytes ? guest::rd32(rpc.send) : kNoCommand;
    if (serve_ports(call, cmd) || serve_fixed(call, cmd)) {
        return true;
    }
    shim_missing("pad command " + std::to_string(cmd) + " is unsupported");
}
