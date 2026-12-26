// SPDX-License-Identifier: GPL-3.0-or-later
#include "iop/mc.h"
#include "ee/guest.h"
#include "iop/ps2_mc_fs.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>

#include <knownfolders.h>
#include <shlobj.h>
#endif

namespace {
/** Memory card slots the server mounts. */
constexpr unsigned kSlotCount = 2;
/** Path of the card folder when no better place is known. */
constexpr const char *kFallbackDir = "memcards";
/** Folder names that hold the user data of the shim. */
constexpr const char *kPortableUserDir = "user";
constexpr const char *kWindowsAppDir = "DutyFree2000";
constexpr const char *kUnixAppDir = "dutyfree2000";
constexpr const char *kUnixLocalDir = ".local";
constexpr const char *kUnixShareDir = "share";
/** Image file names of the two slots. */
constexpr const char *kSlotImages[kSlotCount] = {"mc0.ps2", "mc1.ps2"};

/** Server id of the memory card RPC server. */
constexpr uint32_t kMcServerId = 0x80000400u;
/** Function numbers of the memory card RPC server. */
constexpr uint32_t kFnInfo = 1;
constexpr uint32_t kFnOpen = 2;
constexpr uint32_t kFnClose = 3;
constexpr uint32_t kFnSeek = 4;
constexpr uint32_t kFnRead = 5;
constexpr uint32_t kFnWrite = 6;
constexpr uint32_t kFnFlush = 0xa;
constexpr uint32_t kFnChdir = 0xc;
constexpr uint32_t kFnGetdir = 0xd;
constexpr uint32_t kFnSetinfo = 0xe;
constexpr uint32_t kFnRemove = 0xf;
constexpr uint32_t kFnFormat = 0x10;
constexpr uint32_t kFnUnformat = 0x11;
constexpr uint32_t kFnFreeEntries = 0x12;
constexpr uint32_t kFnMove = 0x13;
constexpr uint32_t kFnSync = 0x14;
constexpr uint32_t kFnProbe = 0xfe;
/** Result codes of a call, as the guest library reads them. */
constexpr int kNoCard = -10;
constexpr int kMissing = -4;
/** Sizes and offsets in bytes of the request and reply packets. */
constexpr uint32_t kWordBytes = 4;
constexpr uint32_t kProbeReplyBytes = 12;
constexpr uint32_t kProbeReplyOffsetB = 8;
constexpr uint32_t kProbeVersion = 0x020a;
constexpr uint32_t kFreeEntriesReplyBytes = 8;
constexpr uint32_t kArgFlagsOffsetBytes = 8;
constexpr uint32_t kArgLengthOffsetBytes = 12;
constexpr uint32_t kArgSeekDeltaOffsetBytes = 16;
constexpr uint32_t kArgSeekOriginOffsetBytes = 20;
constexpr uint32_t kArgHeadSizeOffsetBytes = 20;
constexpr uint32_t kArgBufferOffsetBytes = 24;
constexpr uint32_t kArgBlockOffsetBytes = 28;
constexpr uint32_t kArgOutputOffsetBytes = 16;
constexpr uint32_t kArgInfoOutOffsetBytes = 28;
constexpr uint32_t kInfoPortShiftBytes = 4;
constexpr uint32_t kWriteHeaderBytes = 32;
constexpr uint32_t kPathOffsetBytes = 20;
constexpr size_t kPathCapBytes = 1024;
constexpr size_t kInfoBytes = 0xc0;
constexpr uint32_t kInfoFormattedOffsetBytes = 0x90;
constexpr uint32_t kOpenNoAdvanceFlag = 0x40;

std::filesystem::path directory;
ps2_mc::Card cards[kSlotCount];
bool inserted[kSlotCount]{};
unsigned next_fd = 0;

/** One RPC call of the memory card server with the guest addresses it carries. */
struct McCall {
    uint32_t send, ssize, recv, rsize, endfn, endarg;

    /** Reads the word at a byte offset of the request packet. */
    uint32_t arg(uint32_t offset) const {
        return guest::rd32(send + offset);
    }

    /** Writes the result word, completes the RPC and reports the call as served. */
    bool finish(int value) const {
        if (recv && rsize >= kWordBytes) {
            guest::wr32(recv, static_cast<uint32_t>(value));
        }
        guest::complete_rpc(endfn, endarg);
        return true;
    }
};

/** Copies a zero terminated string out of guest memory, cut at a cap. */
std::string packet_string(uint32_t a, size_t cap = kPathCapBytes) {
    const char *p = reinterpret_cast<const char *>(ram_ptr(a));
    size_t n = 0;
    while (n < cap && p[n]) {
        ++n;
    }
    return std::string(p, n);
}

/** Reads the path argument that starts inside the request packet. */
std::string call_path(const McCall &c) {
    size_t room = c.ssize > kPathOffsetBytes ? c.ssize - kPathOffsetBytes : 0;
    size_t cap = std::min<size_t>(kPathCapBytes, room);
    return packet_string(c.send + kPathOffsetBytes, cap);
}

/** Serves the read call of an open file and clears the optional block counters. */
int read_file(const McCall &c, ps2_mc::Card &card, int fd) {
    uint32_t block = c.arg(kArgBlockOffsetBytes);
    int got = card.read(fd, {ram_ptr(c.arg(kArgBufferOffsetBytes)), c.arg(kArgLengthOffsetBytes)});
    if (block && got >= 0) {
        guest::wr32(block, 0);
        guest::wr32(block + kWordBytes, 0);
    }
    return got;
}

/** Serves the write call of an open file with its header taken from the request packet. */
int write_file(const McCall &c, ps2_mc::Card &card, int fd) {
    uint32_t head = c.arg(kArgHeadSizeOffsetBytes);
    const bool overrun = c.ssize < kWriteHeaderBytes || head > c.ssize - kWriteHeaderBytes;
    if (head && overrun) {
        return kMissing;
    }
    return card.write(fd, {ram_ptr(c.send + kWriteHeaderBytes), head},
                      {ram_ptr(c.arg(kArgBufferOffsetBytes)), c.arg(kArgLengthOffsetBytes)});
}

/** Serves the calls that act on an open file handle. */
bool serve_handle_call(const McCall &c, uint32_t fn) {
    int fd = static_cast<int>(c.arg(0));
    if (fd < 0) {
        return c.finish(kMissing);
    }
    auto &card = cards[fd & 1];
    switch (fn) {
    case kFnClose:
        return c.finish(card.close(fd));
    case kFnSeek:
        return c.finish(card.seek(fd, static_cast<int32_t>(c.arg(kArgSeekDeltaOffsetBytes)),
                                  c.arg(kArgSeekOriginOffsetBytes)));
    case kFnRead:
        return c.finish(read_file(c, card, fd));
    case kFnWrite:
        return c.finish(write_file(c, card, fd));
    default:
        return c.finish(card.flush(fd));
    }
}

/** Serves the probe call that reports the version of the card server. */
bool serve_probe(const McCall &c) {
    if (c.recv && c.rsize >= kProbeReplyBytes) {
        guest::wr32(c.recv + kWordBytes, kProbeVersion);
        guest::wr32(c.recv + kProbeReplyOffsetB, kProbeVersion);
    }
    return c.finish(0);
}

/** Fills the card information block of the guest and reports success. */
bool serve_info(const McCall &c, ps2_mc::Card &card) {
    uint32_t out = c.arg(kArgInfoOutOffsetBytes);
    if (out) {
        std::memset(ram_ptr(out), 0, kInfoBytes);
        guest::wr32(out, 2);
        guest::wr32(out + kWordBytes, static_cast<uint32_t>(card.free_clusters()));
        guest::wr32(out + kInfoFormattedOffsetBytes, card.formatted());
    }
    return c.finish(0);
}

/** Opens a file with a descriptor that keeps the port, so stale handles cannot switch slots. */
bool serve_open(const McCall &c, ps2_mc::Card &card, unsigned port) {
    int fd = static_cast<int>(next_fd * 2 + port);
    uint32_t flags = c.arg(kArgFlagsOffsetBytes);
    int result = card.open(call_path(c), flags, fd);
    if (result >= 0 && !(flags & kOpenNoAdvanceFlag)) {
        ++next_fd;
    }
    return c.finish(result);
}

/** Changes the directory of the card and copies the new working path out when asked. */
bool serve_chdir(const McCall &c, ps2_mc::Card &card) {
    int result = card.chdir(call_path(c));
    uint32_t out_addr = c.arg(kArgOutputOffsetBytes);
    if (!result && out_addr) {
        uint8_t *out = ram_ptr(out_addr);
        std::memset(out, 0, kPathCapBytes);
        std::memcpy(out, card.cwd().data(), std::min<size_t>(card.cwd().size(), kPathCapBytes - 1));
    }
    return c.finish(result);
}

/** Lists a directory of the card into the guest table. */
bool serve_getdir(const McCall &c, ps2_mc::Card &card) {
    std::vector<ps2_mc::TableEntry> entries;
    int count = card.getdir(call_path(c), c.arg(kArgFlagsOffsetBytes) != 0, entries,
                            c.arg(kArgLengthOffsetBytes));
    uint32_t out = c.arg(kArgOutputOffsetBytes);
    if (count > 0 && out) {
        std::memcpy(ram_ptr(out), entries.data(), entries.size() * sizeof(ps2_mc::TableEntry));
    }
    return c.finish(count);
}

/** Counts the free entries of a directory and returns the count in the reply as well. */
bool serve_free_entries(const McCall &c, ps2_mc::Card &card) {
    int count = card.free_entries(call_path(c));
    if (c.recv && c.rsize >= kFreeEntriesReplyBytes) {
        guest::wr32(c.recv + kWordBytes, static_cast<uint32_t>(count));
    }
    return c.finish(count);
}

/** Serves the calls that address a card by port and path. */
bool serve_port_call(const McCall &c, uint32_t fn, ps2_mc::Card &card, unsigned port) {
    switch (fn) {
    case kFnInfo:
        return serve_info(c, card);
    case kFnOpen:
        return serve_open(c, card, port);
    case kFnChdir:
        return serve_chdir(c, card);
    case kFnGetdir:
        return serve_getdir(c, card);
    case kFnSetinfo: {
        uint32_t info = c.arg(kArgOutputOffsetBytes);
        return c.finish(card.setinfo(call_path(c), c.arg(kArgFlagsOffsetBytes),
                                     info ? ram_ptr(info) : nullptr));
    }
    case kFnRemove:
        return c.finish(card.remove(call_path(c)));
    case kFnFormat:
    case kFnUnformat:
        return c.finish(card.format(fn == kFnFormat));
    case kFnFreeEntries:
        return serve_free_entries(c, card);
    case kFnMove: {
        uint32_t to = c.arg(kArgOutputOffsetBytes);
        return c.finish(to ? card.move(call_path(c), packet_string(to)) : kMissing);
    }
    default:
        return false;
    }
}

/** Tells whether a function number is a call that names a port and a path. */
bool is_port_call(uint32_t fn) {
    const bool path_call = fn >= kFnChdir && fn <= kFnMove;
    return fn == kFnInfo || fn == kFnOpen || path_call;
}

/** Tells whether a function number is a call on an open handle. */
bool is_handle_call(uint32_t fn) {
    const bool transfer = fn >= kFnClose && fn <= kFnWrite;
    return transfer || fn == kFnFlush;
}

/** Mounts or flushes one slot toward the wanted state and tells whether that worked. */
bool apply_slot(unsigned slot, bool wanted, bool &mounted) {
    if (wanted && !inserted[slot]) {
        if (!cards[slot].mount(directory / kSlotImages[slot])) {
            return false;
        }
        mounted = true;
    }
    return !(!wanted && inserted[slot] && cards[slot].flush() < 0);
}

/** Drops the cards that this call mounted below a slot after a later slot failed. */
void unmount_new(const bool (&mounted)[kSlotCount], unsigned upto) {
    for (unsigned j = 0; j < upto; ++j) {
        if (mounted[j]) {
            cards[j] = {};
        }
    }
}

#ifdef _WIN32
/** Finds the card folder on Windows from the override, the portable folder or the known folder. */
std::filesystem::path windows_card_dir(const char *d, const std::filesystem::path &portable) {
    if (d && *d)
        return d;
    if (!portable.empty())
        return portable / kPortableUserDir / kFallbackDir;
    if (const wchar_t *lad = dfs::sys::host_env_wide(L"LOCALAPPDATA"); lad && *lad)
        return std::filesystem::path(lad) / kWindowsAppDir / kFallbackDir;
    PWSTR known = nullptr;
    std::filesystem::path result = kFallbackDir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &known)) && known &&
        *known)
        result = std::filesystem::path(known) / kWindowsAppDir / kFallbackDir;
    if (known)
        CoTaskMemFree(known);
    return result;
}
#endif
} // namespace

std::filesystem::path mc_resolve_dir(const McDirInputs &in) {
    const char *explicit_dir = in.explicit_dir, *local_app_data = in.local_app_data;
    const char *xdg_data_home = in.xdg_data_home, *home = in.home;
    const bool is_windows = in.is_windows;
    const std::filesystem::path &portable_dir = in.portable_dir;
    if (explicit_dir && *explicit_dir) {
        return explicit_dir;
    }
    if (!portable_dir.empty()) {
        return portable_dir / kPortableUserDir / kFallbackDir;
    }
    if (is_windows) {
        if (local_app_data && *local_app_data) {
            return std::filesystem::path(local_app_data) / kWindowsAppDir / kFallbackDir;
        }
        return kFallbackDir;
    }
    if (xdg_data_home && *xdg_data_home) {
        return std::filesystem::path(xdg_data_home) / kUnixAppDir / kFallbackDir;
    }
    if (home && *home) {
        return std::filesystem::path(home) / kUnixLocalDir / kUnixShareDir / kUnixAppDir /
               kFallbackDir;
    }
    return kFallbackDir;
}

bool mc_set_dir(const char *d) {
    mc_reset_state();
    auto portable = dfs::sys::resolve_portable_dir(dfs::sys::executable_dir());
#ifdef _WIN32
    directory = windows_card_dir(d, portable);
#elif defined(__ANDROID__)
    directory = mc_resolve_dir({d, nullptr, false, portable});
#else
    directory = mc_resolve_dir({d, nullptr, false, portable, dfs::sys::host_env("XDG_DATA_HOME"),
                                dfs::sys::host_env("HOME")});
#endif
    for (unsigned i = 0; i < kSlotCount; ++i) {
        cards[i] = {};
        inserted[i] = false;
    }
    return mc_set_slots(true, false);
}

bool mc_set_slots(bool first, bool second) {
    const bool wanted[kSlotCount] = {first, second};
    bool mounted[kSlotCount]{};
    for (unsigned i = 0; i < kSlotCount; ++i) {
        if (!apply_slot(i, wanted[i], mounted[i])) {
            unmount_new(mounted, i);
            return false;
        }
    }
    for (unsigned i = 0; i < kSlotCount; ++i) {
        if (!wanted[i]) {
            cards[i] = {};
        }
        inserted[i] = wanted[i];
    }
    return true;
}

void mc_reset_state() {
    for (auto &card : cards) {
        if (card.flush() < 0) {
            shim_missing("Memory card write failed");
        }
        card.reset();
    }
    next_fd = 0;
}

bool mc_serve(const IopCall &rpc) {
    const uint32_t fn = rpc.fn;
    if (rpc.id != kMcServerId) {
        return false;
    }
    const McCall call{rpc.send, rpc.ssize, rpc.recv, rpc.rsize, rpc.endfn, rpc.endarg};
    if (fn == kFnProbe) {
        return serve_probe(call);
    }
    if (fn == kFnSync) {
        return call.finish(0);
    }
    if (is_handle_call(fn)) {
        return serve_handle_call(call, fn);
    }
    if (!is_port_call(fn)) {
        shim_missing("Unsupported memory card function " + std::to_string(fn));
    }
    uint32_t offset = fn == kFnInfo ? kInfoPortShiftBytes : 0;
    unsigned port = call.arg(offset);
    if (port >= kSlotCount || call.arg(offset + kWordBytes) != 0 || !inserted[port]) {
        return call.finish(kNoCard);
    }
    return serve_port_call(call, fn, cards[port], port);
}
