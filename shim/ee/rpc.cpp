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
bool iop_rpc(const IopCall &call) {
    if (sound_serve(call)) {
        return true;
    }
    if (cd_serve(call)) {
        return true;
    }
    if (mc_serve(call)) {
        return true;
    }
    if (!pad_serve(call) && call.recv && call.rsize) {
        // an answer of zeros to every call not served yet
        std::memset(ram_ptr(call.recv), 0, call.rsize);
        static int logged = 0;
        if (logged++ < kMaxZeroAnswerLogs) {
            (void)std::fprintf(stderr, "rpc: id 0x%08x fn %u answered with zeros\n", call.id,
                               call.fn);
        }
    }
    guest::complete_rpc(call.endfn, call.endarg);
    return true;
}
