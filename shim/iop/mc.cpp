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
std::filesystem::path directory;
ps2_mc::Card cards[2];
bool inserted[2]{};
unsigned next_fd = 0;
constexpr int no_card = -10, missing = -4;

std::string packet_string(uint32_t a, size_t cap = 1024) {
    const char *p = reinterpret_cast<const char *>(ram_ptr(a));
    size_t n = 0;
    while (n < cap && p[n])
        ++n;
    return std::string(p, n);
}

} // namespace

std::filesystem::path mc_resolve_dir(const char *explicit_dir, const char *local_app_data,
                                     bool is_windows, const std::filesystem::path &portable_dir,
                                     const char *xdg_data_home, const char *home) {
    if (explicit_dir && *explicit_dir)
        return explicit_dir;
    if (!portable_dir.empty())
        return portable_dir / "user" / "memcards";
    if (is_windows) {
        if (local_app_data && *local_app_data)
            return std::filesystem::path(local_app_data) / "DutyFree2000" / "memcards";
        return "memcards";
    }
    if (xdg_data_home && *xdg_data_home)
        return std::filesystem::path(xdg_data_home) / "dutyfree2000" / "memcards";
    if (home && *home)
        return std::filesystem::path(home) / ".local" / "share" / "dutyfree2000" / "memcards";
    return "memcards";
}

bool mc_set_dir(const char *d) {
    mc_reset_state();
    auto portable = dfs::sys::resolve_portable_dir(dfs::sys::executable_dir());
#ifdef _WIN32
    if (d && *d) {
        directory = d;
    } else if (!portable.empty()) {
        directory = portable / "user" / "memcards";
    } else if (const wchar_t *lad = dfs::sys::host_env_wide(L"LOCALAPPDATA"); lad && *lad) {
        directory = std::filesystem::path(lad) / L"DutyFree2000" / L"memcards";
    } else {
        PWSTR known = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &known)) && known &&
            *known) {
            directory = std::filesystem::path(known) / L"DutyFree2000" / L"memcards";
            CoTaskMemFree(known);
        } else {
            if (known)
                CoTaskMemFree(known);
            directory = "memcards";
        }
    }
#elif defined(__ANDROID__)
    directory = mc_resolve_dir(d, nullptr, false, portable);
#else
    directory = mc_resolve_dir(d, nullptr, false, portable, dfs::sys::host_env("XDG_DATA_HOME"),
                               dfs::sys::host_env("HOME"));
#endif
    for (unsigned i = 0; i < 2; ++i) {
        cards[i] = {};
        inserted[i] = false;
    }
    return mc_set_slots(true, false);
}

bool mc_set_slots(bool first, bool second) {
    bool wanted[] = {first, second};
    bool mounted[2]{};
    for (unsigned i = 0; i < 2; ++i) {
        if (wanted[i] && !inserted[i]) {
            if (!cards[i].mount(directory / (i ? "mc1.ps2" : "mc0.ps2"))) {
                for (unsigned j = 0; j < i; ++j)
                    if (mounted[j])
                        cards[j] = {};
                return false;
            }
            mounted[i] = true;
        }
        if (!wanted[i] && inserted[i] && cards[i].flush() < 0) {
            for (unsigned j = 0; j < i; ++j)
                if (mounted[j])
                    cards[j] = {};
            return false;
        }
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (!wanted[i])
            cards[i] = {};
        inserted[i] = wanted[i];
    }
    return true;
}

void mc_reset_state() {
    for (auto &card : cards) {
        if (card.flush() < 0)
            shim_missing("Memory card write failed");
        card.reset();
    }
    next_fd = 0;
}

bool mc_serve(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv,
              uint32_t rsize, uint32_t endfn, uint32_t endarg) {
    if (id != 0x80000400)
        return false;
    auto arg = [&](unsigned offset) { return guest::rd32(send + offset); };
    auto finish = [&](int value) {
        if (recv && rsize >= 4)
            guest::wr32(recv, value);
        guest::complete_rpc(endfn, endarg);
        return true;
    };
    if (fn == 0xfe) {
        if (recv && rsize >= 12) {
            guest::wr32(recv + 4, 0x020a);
            guest::wr32(recv + 8, 0x020a);
        }
        return finish(0);
    }
    if (fn == 0x14)
        return finish(0);
    if ((fn >= 3 && fn <= 6) || fn == 0xa) {
        int fd = arg(0);
        if (fd < 0)
            return finish(missing);
        auto &card = cards[fd & 1];
        switch (fn) {
        case 3:
            return finish(card.close(fd));
        case 4:
            return finish(card.seek(fd, arg(16), arg(20)));
        case 5: {
            auto block = arg(28);
            int got = card.read(fd, {ram_ptr(arg(24)), arg(12)});
            if (block && got >= 0) {
                guest::wr32(block, 0);
                guest::wr32(block + 4, 0);
            }
            return finish(got);
        }
        case 6: {
            auto head = arg(20);
            if (head && (ssize < 32 || head > ssize - 32))
                return finish(missing);
            return finish(card.write(fd, {ram_ptr(send + 32), head}, {ram_ptr(arg(24)), arg(12)}));
        }
        case 0xa:
            return finish(card.flush(fd));
        }
    }
    if (fn != 1 && fn != 2 && (fn < 0xc || fn > 0x13))
        shim_missing("Unsupported memory card function " + std::to_string(fn));
    unsigned offset = fn == 1 ? 4 : 0, port = arg(offset);
    if (port >= 2 || arg(offset + 4) != 0 || !inserted[port])
        return finish(no_card);
    auto &card = cards[port];
    auto path = [&] {
        return packet_string(send + 20, ssize > 20 ? std::min(1024u, ssize - 20) : 0);
    };
    switch (fn) {
    case 1: {
        auto out = arg(28);
        if (out) {
            std::memset(ram_ptr(out), 0, 0xc0);
            guest::wr32(out, 2);
            guest::wr32(out + 4, card.free_clusters());
            guest::wr32(out + 0x90, card.formatted());
        }
        return finish(0);
    }
    case 2: {
        // Keep the port in the descriptor so stale handles cannot switch slots.
        int fd = next_fd * 2 + port;
        int result = card.open(path(), arg(8), fd);
        if (result >= 0 && !(arg(8) & 0x40))
            ++next_fd;
        return finish(result);
    }
    case 0xc: {
        int result = card.chdir(path());
        if (!result && arg(16)) {
            auto out = ram_ptr(arg(16));
            std::memset(out, 0, 1024);
            std::memcpy(out, card.cwd().data(), std::min<size_t>(card.cwd().size(), 1023));
        }
        return finish(result);
    }
    case 0xd: {
        std::vector<ps2_mc::TableEntry> entries;
        int count = card.getdir(path(), arg(8) != 0, entries, arg(12));
        if (count > 0 && arg(16))
            std::memcpy(ram_ptr(arg(16)), entries.data(), entries.size() * 64);
        return finish(count);
    }
    case 0xe:
        return finish(card.setinfo(path(), arg(8), arg(16) ? ram_ptr(arg(16)) : nullptr));
    case 0xf:
        return finish(card.remove(path()));
    case 0x10:
    case 0x11:
        return finish(card.format(fn == 0x10));
    case 0x12: {
        int count = card.free_entries(path());
        if (recv && rsize >= 8)
            guest::wr32(recv + 4, count);
        return finish(count);
    }
    case 0x13:
        return finish(arg(16) ? card.move(path(), packet_string(arg(16))) : missing);
    }
    return false;
}
