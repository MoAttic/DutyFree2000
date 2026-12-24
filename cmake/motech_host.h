/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Fills the host calls that MoTech needs and that MinGW or an old Android lacks. The build includes
 * it ahead of every source of motech_core on those two platforms, and of the network plugin on
 * Android. The game reads and writes its files through its own MoTechFs table, so the disk table of
 * the core only has to build.
 */
#ifndef DFS_MOTECH_HOST_H
#define DFS_MOTECH_HOST_H

#include <time.h>

#ifndef TIME_UTC
#define TIME_UTC 1
#endif

/** Reads the wall clock as timespec_get does. Returns the base, or 0 when the clock fails. */
static inline int dfs_motech_timespec_get(struct timespec *out, int base) {
    return base == TIME_UTC && clock_gettime(CLOCK_REALTIME, out) == 0 ? base : 0;
}
#define timespec_get dfs_motech_timespec_get

#if defined(__ANDROID__) && __ANDROID_API__ < 28
#include <stdlib.h>
#include <sys/random.h>

/** Fills a buffer from the generator of the system, which the kernel seeds and which never fails.
 */
static inline int dfs_motech_getentropy(void *out, size_t size) {
    arc4random_buf(out, size);
    return 0;
}
#define getentropy dfs_motech_getentropy
#endif

#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>

/** Creates a folder. Windows folders have no mode. */
static inline int dfs_motech_mkdir(const char *path, unsigned mode) {
    (void)mode;
    return _mkdir(path);
}
/* The name also changes in the MoTechFs table inside these sources, which keeps its layout. */
#define mkdir dfs_motech_mkdir
/* MinGW has no symbolic link in its stat. */
#define O_NOFOLLOW 0
#define S_ISLNK(mode) ((void)(mode), 0)
#define lstat(path, info) stat((path), (info))
#endif

#endif
