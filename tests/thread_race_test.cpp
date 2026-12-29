// SPDX-License-Identifier: GPL-3.0-or-later
// Every thread of the game at once, for ThreadSanitizer to watch: the guest, the raster, the
// presenter, the mixer, the music loader, the physics and a speaker that pulls sound. The player
// moves the volumes meanwhile, the sound starts over under the open speaker, and the raster and the
// presenter end and start again. Without ThreadSanitizer it still finds a hang or a lost picture.
#include "client/snd_public.h"
#include "fakes/thread_rig.h"
#include "sys/sys_threads.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>

using namespace dfs::test;

namespace {
/** The fields of one round, the rounds, and the fields between two moves of a volume. */
constexpr uint64_t kRoundFields = 45, kRounds = 3, kVolumeFields = 3;

/** Ends the test with a message. */
[[noreturn]] void fail(const char *what) {
    std::fprintf(stderr, "thread race: %s\n", what);
    std::exit(1);
}

/** Starts a sound of the engine that loops, which the mixer thread plays under the volumes. */
int start_engine_sound(const MoTechAudioApi &engine) {
    constexpr size_t kPeriod = 480;
    static std::vector<int16_t> wave = [] {
        std::vector<int16_t> samples;
        for (size_t i = 0; i < kPeriod; ++i) {
            samples.push_back(i < kPeriod / 2 ? int16_t{2000} : int16_t{-2000});
        }
        return samples;
    }();
    static const MoTechPcm pcm{wave.data(), kPeriod, 1, kAudioRateHz};
    MoTechPlayDesc play{};
    play.pcm = &pcm;
    play.audio_class = MOTECH_AUDIO_SFX;
    play.gain = 0.5f;
    play.loop = true;
    return engine.play_pcm(engine.self, &play);
}

/** Moves one volume or switch the way the options menu does. */
void move_volume(MoTechCvarRegistry *cvars, uint64_t step) {
    const char *const name = kAudioCvars.at(step % kAudioCvars.size());
    const char *const value = step % 2 == 0 ? "0.5" : "1";
    if (motech_cvar_set(cvars, name, value) != MOTECH_OK) {
        fail("a volume was refused");
    }
}

/** Plays a round while the volumes move and starts the sound over in the middle of it. */
void play_round(ThreadRig &rig, const MoTechAudioApi &engine) {
    if (start_engine_sound(engine) <= 0) {
        fail("the sound of the engine did not start");
    }
    for (uint64_t field = 0; field < kRoundFields; field += kVolumeFields) {
        move_volume(rig.cvars(), field / kVolumeFields);
        rig.run(kVolumeFields);
        (void)audio_stats();
        if (field == kRoundFields / 3) {
            audio_reset();
        }
    }
}

/** Ends the test when a thread of the game did no work. */
void every_thread_worked() {
    const auto times = dfs::sys::thread_times();
    for (const char *const role :
         {dfs::sys::kGuestRole, dfs::sys::kRasterRole, dfs::sys::kPresenterRole,
          dfs::sys::kAudioRole, dfs::sys::kMusicRole}) {
        const auto found = std::ranges::find(times, std::string(role), &dfs::sys::ThreadTime::role);
        if (found == times.end() || found->cpu_ns == 0) {
            fail(role);
        }
    }
}

/** Plays every round and counts the pictures. */
void play_all(ThreadRig &rig) {
    for (uint64_t round = 0; round < kRounds; ++round) {
        const MoTechAudioApi &engine = audio_plugin(rig.cvars());
        const RigSpeaker speaker;
        play_round(rig, engine);
        rig.finish_pictures();
        const size_t shown = rig.display().pictures().size();
        const bool all = shown + 1 >= kRoundFields;
        if (shown == 0 || (rig.setup().every_picture && !all)) {
            fail("pictures were lost");
        }
        if (speaker.heard() == 0) {
            fail("the speaker heard nothing");
        }
        std::printf("thread race: round %llu, %zu pictures, %llu loud frames\n",
                    static_cast<unsigned long long>(round), shown,
                    static_cast<unsigned long long>(speaker.heard()));
        rig.display().forget();
        rig.use(Threads::Many);
    }
}
} // namespace

int main(int argc, char **argv) {
    RigSetup setup;
    // On the clock of the wall the guest never waits for the raster at a field, and the presenter
    // drops what it is too slow for, as in a real game.
    setup.realtime = argc > 1 && std::string_view(argv[1]) == "realtime";
    setup.every_picture = !setup.realtime;
    ThreadRig::play(setup, play_all);
    every_thread_worked();
    return 0;
}
