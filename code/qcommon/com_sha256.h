/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef COM_SHA256_H
#define COM_SHA256_H
#include <stddef.h>
/* SHA-256, lowercase hex including the terminator (65 bytes). */
#ifdef __cplusplus
extern "C"
#endif
    void
    Com_SHA256(const void *data, size_t size, char output[65]);
#endif
