// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
#include <optional>
#include <span>

/** The native functions of file/file.c. */
struct FileUnit : GuestCall {
    void fileSize();
    void fileLoadTo();
    void fileGetMem();
};

/** The file of the host for a name in guest memory, or nothing when the host brings none. */
std::optional<std::span<const uint8_t>> host_file(const GuestCall &call, uint32_t name);
