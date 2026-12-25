// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
/** The one writer of report, trace and message text. It is C, so C and C++ callers share it. */
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__MINGW32__) && !defined(__clang__)
#define DFS_PRINTF_LIKE __attribute__((format(gnu_printf, 2, 3)))
#else
#define DFS_PRINTF_LIKE __attribute__((format(printf, 2, 3)))
#endif

/** Formats text onto a stream. A refused write is named on stderr with its system error, and a
 *  file keeps its error flag, which the owner of the file reads before closing it. */
void dfs_write_text(FILE *out, const char *format, ...) DFS_PRINTF_LIKE;

#ifdef __cplusplus
}
#endif
