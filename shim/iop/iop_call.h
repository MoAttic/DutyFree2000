// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>

/**
 * One remote procedure call from the EE to a server of the IOP. The send and receive buffers are
 * guest addresses with their sizes in bytes. The end function and its argument name the guest
 * callback that runs when the call completes, and zero means none.
 */
struct IopCall {
    uint32_t id;
    uint32_t fn;
    uint32_t send;
    uint32_t ssize;
    uint32_t recv;
    uint32_t rsize;
    uint32_t endfn = 0;
    uint32_t endarg = 0;
};
