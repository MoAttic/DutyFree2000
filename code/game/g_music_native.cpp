// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_music_native.h"

namespace {
/** Record offsets, sizes and limits of sound/music.c. */
constexpr int kFrontEndLevel = 102;
constexpr int kHalfWordBits = 16;
constexpr int kMusicVolumeScale = 0x3fff;
constexpr int kMusicVolumeShiftBits = 4;
constexpr int kStreamVolumeFade = 176;
constexpr int kStreamVolumeImmediate = 192;

/** Sends a music volume change to the stream service, immediately or faded. */
void volume(GuestCall &c, uint32_t vol, bool immediate) {
    c.guestCall(c.globals.stream_RPC, immediate ? kStreamVolumeImmediate : kStreamVolumeFade,
                (vol << kHalfWordBits) | vol);
}
} // namespace

/** Returns the state of the music player. */
void MusicUnit::musicGetState() {
    result(word(globals.musicstate));
}

/** Sets the music volume. */
void MusicUnit::musicSetVol() {
    volume(*this, arg(0), arg(1));
}

/** Sets the music volume used on the front end. */
void MusicUnit::musicSetFrontEndVolume() {
    int vol =
        word(globals.gv_playmusic)
            ? int32_t(word(globals.gv_musicvolume) * kMusicVolumeScale) >> kMusicVolumeShiftBits
            : 0;
    if (word(globals.level) == kFrontEndLevel) {
        vol >>= 1;
    }
    volume(*this, static_cast<uint32_t>(vol), false);
}
