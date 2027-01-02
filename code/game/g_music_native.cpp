// SPDX-License-Identifier: GPL-3.0-or-later
// The music of the game: one track of the disc, which the host plays, and its volume. What the game
// remembers about it stands at the guest addresses.
#include "g_music_native.h"
#include "client/snd_public.h"
#include "g_lv_native.h"
#include "g_sound_native.h"
#include <algorithm>

namespace {
/** The states of the music, as musicGetState gives them. */
enum MusicState : uint32_t { kMusicStopped, kMusicPaused, kMusicPlaying };

/** Limits and steps of sound/music.c. */
constexpr uint32_t kFrontEndLevel = 102;
constexpr int kHalfWordBits = 16;
constexpr int kMusicVolumeScale = 0x3fff;
constexpr int kMusicVolumeShiftBits = 4;
constexpr int32_t kVolumeStep = 256;
/** What the sound log calls a change of the music. */
constexpr const char *kChanged = "music";
/** The number in the name of the file of tune 0. */
constexpr uint32_t kFirstTuneFile = 1000;

/** Selects the file of a tune. Tune 0 is none and changes nothing. */
void open_tune(GuestCall &c, uint32_t tune) {
    if (!tune) {
        return;
    }
    const std::string name = "cdrom0:\\MUSIC\\" + std::to_string(tune + kFirstTuneFile) + ".MSC;1";
    sound_track(name.c_str());
    c.slot(c.globals.musicopened) = 1;
    sound_changed(kChanged);
}

/** Plays or pauses the track. */
void play_track(GuestCall &c, bool playing) {
    sound_play(playing);
    c.slot(c.globals.musicstate) = playing ? kMusicPlaying : kMusicPaused;
    sound_changed(kChanged);
}

/** Plays both sides of the music at one level. */
void level_track(uint32_t level) {
    if (sound_volume((level << kHalfWordBits) | level)) {
        sound_changed(kChanged);
    }
}

/** The tune of the level in play. */
uint32_t level_tune(const GuestCall &c) {
    R5900Context frame = *c.ctx;
    LvUnit level{{c.ram, &frame, c.runtime, c.globals}};
    level.lvGetTuneNum();
    return getRegU32(&frame, 2);
}
} // namespace

/** musicOpen(tune): selects the file of a tune. */
void MusicUnit::musicOpen() {
    open_tune(*this, arg(0));
}

/** Closes the file of the music and forgets the tune. */
void MusicUnit::musicClose() {
    uint32_t &opened = slot(globals.musicopened);
    if (opened) {
        opened = 0;
        sound_track("");
        sound_changed(kChanged);
    }
    slot(globals.tunenum) = 0;
}

/** Returns the state of the music player. */
void MusicUnit::musicGetState() {
    result(word(globals.musicstate));
}

/** Plays the music, from where it paused. */
void MusicUnit::musicStart() {
    play_track(*this, true);
}

/** Pauses the music when it plays. */
void MusicUnit::musicStop() {
    if (sound_stream_playing()) {
        play_track(*this, false);
    }
}

/** The game prints nothing here. */
void MusicUnit::musicPrintState() {}

/** Tells whether no music plays. */
void MusicUnit::musicDefinitelyStopped() {
    result(sound_stream_playing() ? 0u : 1u);
}

/** Ends the track when it plays, and forgets the tune either way. */
void MusicUnit::musicStopClose() {
    if (sound_stream_playing()) {
        sound_track("");
        slot(globals.musicstate) = kMusicStopped;
        sound_changed(kChanged);
    }
    slot(globals.musicopened) = 0;
    slot(globals.tunenum) = 0;
}

/** musicSetVol(level, immediate): sets the music volume. Both ways take it at once. */
void MusicUnit::musicSetVol() {
    level_track(arg(0));
}

/** Plays the music at the volume of the options, half as loud in the front end. */
void MusicUnit::musicSetFrontEndVolume() {
    int vol =
        word(globals.gv_playmusic)
            ? int32_t(word(globals.gv_musicvolume) * kMusicVolumeScale) >> kMusicVolumeShiftBits
            : 0;
    if (word(globals.level) == kFrontEndLevel) {
        vol >>= 1;
    }
    level_track(static_cast<uint32_t>(vol));
}

/** Stops the track at the boot. */
void MusicUnit::musicMake() {
    sound_track(nullptr);
    sound_changed(kChanged);
}

/** Starts the tune of the level from its beginning. */
void MusicUnit::musicRestart() {
    const uint32_t tune = level_tune(*this);
    const uint32_t wanted = word(globals.gv_playmusic) ? tune : 0;
    slot(globals.tunenum) = wanted;
    if (wanted) {
        open_tune(*this, wanted);
        musicSetFrontEndVolume();
        play_track(*this, true);
    }
}

/** A reset of the level starts its tune over. */
void MusicUnit::musicReset() {
    musicRestart();
}

/** Ends the music when a tune is selected. */
void MusicUnit::musicEnd() {
    if (word(globals.tunenum)) {
        musicStopClose();
    }
}

/** Moves the music volume one step to the wanted one. */
void MusicUnit::musicTick() {
    auto &now = *memory<int32_t>(globals.curvol);
    const int32_t wanted = sword(globals.destvol);
    if (!word(globals.tunenum) || now == wanted) {
        return;
    }
    now = now < wanted ? std::min(now + kVolumeStep, wanted) : std::max(now - kVolumeStep, wanted);
    level_track(static_cast<uint32_t>(now));
}
