// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "client/snd_public.h"
#include "iop/cd.h"

/** Builds the disc reader that the audio streamer uses to find and read tracks. */
inline AudioDisc cd_audio_source() {
    return {[](const char *path, uint32_t *size, uint32_t *sector) {
                return cd_find_file(path, size, sector, nullptr);
            },
            cd_read_sectors};
}
