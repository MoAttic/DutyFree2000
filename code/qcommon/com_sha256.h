/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef COM_SHA256_H
#define COM_SHA256_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
/** The bytes of a lowercase hex SHA-256 digest including its terminator. */
enum { COM_SHA256_HEX_BYTES = 65 };
/** Hashes size bytes with SHA-256 and writes lowercase hex including the terminator. */
void Com_SHA256(const void *data, size_t size, char output[COM_SHA256_HEX_BYTES]);
#ifdef __cplusplus
}
#endif
#endif
