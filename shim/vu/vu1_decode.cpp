// SPDX-License-Identifier: GPL-3.0-or-later
// The decoded pair caches of the VU1 interpreter. The checked cache is filled one pair at a time
// and revalidated against the raw micro word on every fetch. The trusted cache is filled for the
// whole micro memory when the shim says the program changed.
#include "vu/vu1_exec.h"
#include <cstring>

namespace vu1x {

DecodedPair g_decode_cache[kPairCount]{};
uint64_t g_decode_raw[kPairCount]{};
uint8_t g_decode_valid[kPairCount]{};

#ifndef VU1_NO_SHIM
DecodedPair g_trusted_cache[kPairCount]{};

void decode_trusted(const uint8_t *micro) {
    for (uint32_t i = 0; i < kPairCount; ++i) {
        uint64_t raw;
        std::memcpy(&raw, micro + static_cast<size_t>(i) * kPairBytes, sizeof raw);
        g_trusted_cache[i] = decode_pair(raw);
    }
}
#endif

} // namespace vu1x
