// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "g_guest.h"
#include <algorithm>
#include <string_view>

/** Writes a text with its end into a guest buffer of some bytes. A longer text is cut. */
inline void put_text(const GuestCall &call, uint32_t address, std::string_view text,
                     uint32_t bytes) {
    char *const out = call.memory<char>(address, bytes);
    const auto letters = std::min(text.size(), size_t{bytes} - 1);
    std::copy_n(text.data(), letters, out);
    out[letters] = 0;
}
