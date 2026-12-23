// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stddef.h>
#include <stdint.h>

// Byte block helpers for the C sources. The loops are plain byte walks that the compiler turns into
// the library routines, so the native code keeps its speed without the unchecked library calls.

/** Copies a block between two objects that do not overlap. */
static inline void bytes_copy(void *dst, const void *src, size_t count) {
    unsigned char *to = (unsigned char *)dst;
    const unsigned char *from = (const unsigned char *)src;
    for (size_t i = 0; i < count; i++) {
        to[i] = from[i];
    }
}

/** Copies a block between two objects that may overlap. */
static inline void bytes_move(void *dst, const void *src, size_t count) {
    unsigned char *to = (unsigned char *)dst;
    const unsigned char *from = (const unsigned char *)src;
    if ((uintptr_t)to <= (uintptr_t)from) {
        for (size_t i = 0; i < count; i++) {
            to[i] = from[i];
        }
        return;
    }
    for (size_t i = count; i > 0; i--) {
        to[i - 1] = from[i - 1];
    }
}

/** Clears a block to zero bytes. */
static inline void bytes_zero(void *dst, size_t count) {
    unsigned char *to = (unsigned char *)dst;
    for (size_t i = 0; i < count; i++) {
        to[i] = 0;
    }
}
