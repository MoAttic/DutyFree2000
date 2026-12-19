// SPDX-License-Identifier: GPL-3.0-or-later
#include "iop/mc.h"
#include "iop/pad.h"
#include "iop/sound.h"
#include "shim.h"
#include <cstdio>

bool iop_rpc(uint32_t id, uint32_t fn, uint32_t send, uint32_t ssize, uint32_t recv, uint32_t rsize,
             uint32_t endfn, uint32_t endarg) {
    if (sound_serve(id, fn, send, ssize, recv, rsize, endfn, endarg))
        return true;
    if (cd_serve(id, fn, send, ssize, recv, rsize, endfn, endarg))
        return true;
    if (mc_serve(id, fn, send, ssize, recv, rsize, endfn, endarg))
        return true;
    if (!pad_serve(id, fn, send, ssize, recv, rsize) && recv && rsize) {
        std::memset(ram_ptr(recv), 0, rsize); // an answer of zeros to every call not served yet
        static int logged = 0;
        if (logged++ < 60)
            std::fprintf(stderr, "rpc: id 0x%08x fn %u answered with zeros\n", id, fn);
    }
    guest::complete_rpc(endfn, endarg);
    return true;
}
