// SPDX-License-Identifier: GPL-3.0-or-later
// The sound sink of the host: the calls the game makes into the sound chip and the music stream.
// code/client implements them.
#pragma once
#include <cstdint>

/** The sound chip has two cores of voices. */
inline constexpr unsigned kSoundCores = 2;
/** The voices of one core. */
inline constexpr unsigned kSoundVoices = 24;

/** What one voice plays: its volumes, its pitch, its two envelope registers and the start of its
 *  sample in sound memory. */
struct SoundVoiceTone {
    uint16_t voll = 0;
    uint16_t volr = 0;
    uint16_t pitch = 0;
    uint16_t adsr1 = 0;
    uint16_t adsr2 = 0;
    uint32_t ssa = 0;
};

/** The volume registers of the two sides of a core. */
struct SoundMaster {
    uint16_t left = 0;
    uint16_t right = 0;
};

/** Clears the voices, the core volumes and the sound memory but keeps the track and its volume. */
void sound_spu_reset();
/** What a voice plays, for the game to change. Fails fast on a voice that does not exist. */
SoundVoiceTone &sound_voice_tone(unsigned core, unsigned voice);
/** Starts the voices of a mask on what they play now. */
void sound_key_on(unsigned core, uint32_t mask);
/** Releases the voices of a mask. */
void sound_key_off(unsigned core, uint32_t mask);
/** Sets the volume of a core. */
void sound_set_master(unsigned core, SoundMaster master);
/** The volume of a core. */
SoundMaster sound_master(unsigned core);
/** Selects the stream track, rewinds it, stops it and bumps the epoch so the mixer restarts. */
void sound_track(const char *track);
/** Plays or pauses the selected stream track. */
void sound_play(bool playing);
/** Sets the stream volume. False when it already held that value. */
bool sound_volume(uint32_t value);
/** Copies bytes into SPU RAM, wrapping at its end. */
void sound_spu_write(uint32_t spu_addr, const void *src, uint32_t size);
/** Prints the sound state under a scene name for the sound log. */
void sound_log_state(const char *scene);
/** True while the stream track plays. */
bool sound_stream_playing();
