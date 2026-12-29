// SPDX-License-Identifier: GPL-3.0-or-later
#include "bytes.h"

namespace df::level {

void append(std::vector<uint8_t> &out, std::span<const uint8_t> bytes) {
    out.insert(out.end(), bytes.begin(), bytes.end());
}

void append(std::vector<uint8_t> &out, std::string_view letters) {
    out.insert(out.end(), letters.begin(), letters.end());
}

} // namespace df::level
