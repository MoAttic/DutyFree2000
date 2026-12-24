/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Fills the file calls that MoTech needs and that MinGW lacks. The Windows build includes it ahead
 * of every source of motech_core. The game reads and writes its files through its own MoTechFs
 * table, so the disk table of the core only has to build.
 */
#ifndef DFS_MOTECH_HOST_H
#define DFS_MOTECH_HOST_H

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
