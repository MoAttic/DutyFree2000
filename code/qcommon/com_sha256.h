/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef COM_SHA256_H
#define COM_SHA256_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/** Hashes size bytes with SHA-256 and writes lowercase hex including the terminator (65 bytes). */
void Com_SHA256(const void *data, size_t size, char output[65]);
#ifdef __cplusplus
}
#endif
#endif
