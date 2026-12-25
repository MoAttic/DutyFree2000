// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_report.h"

#include <stdarg.h>

/** Formats text onto a stream and names a refused write. */
void dfs_write_text(FILE *out, const char *format, ...) {
    va_list args;
    va_start(args, format);
    const int written = vfprintf(out, format, args);
    va_end(args);
    if (written < 0) {
        perror("cannot write report text");
    }
}
