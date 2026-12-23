// SPDX-License-Identifier: GPL-3.0-or-later
#include "iop/mc.h"
#include "iop/pad.h"
#include "iop/sound.h"
#include "shim.h"
#include <cstdio>

namespace {
/** Most calls of unserved servers that get a log line before the log goes quiet. */
constexpr int kMaxZeroAnswerLogs = 60;
} // namespace

/** Routes one SIF RPC call to the IOP server that owns the id and completes it. */
bool iop_rpc(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv, uint32_t rsize,
             uint32_t endfn, uint32_t endarg) {
    const IopCall call{id, fn, send, ssize, recv, rsize, endfn, endarg};
    if (sound_serve(call))
        return true;
    if (cd_serve(call))
        return true;
    if (mc_serve(call))
        return true;
    if (!pad_serve(call) && recv && rsize) {
        std::memset(ram_ptr(recv), 0, rsize); // an answer of zeros to every call not served yet
        static int logged = 0;
        if (logged++ < kMaxZeroAnswerLogs)
            std::fprintf(stderr, "rpc: id 0x%08x fn %u answered with zeros\n", id, fn);
    }
    guest::complete_rpc(endfn, endarg);
    return true;
}
