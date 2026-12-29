// SPDX-License-Identifier: GPL-3.0-or-later
// One thread against many. A whole guest runs the same fields from one saved state, first with the
// guest thread doing the work of the raster, the presenter and the physics, then with a thread for
// each. The guest, every picture and the sound must be the same at every field.
#include "client/snd_public.h"
#include "fakes/thread_rig.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ranges>
#include <set>
#include <string_view>

using namespace dfs::test;

namespace {
/** The fields until the program waits at its vertical blank, which a saved guest needs. */
constexpr uint64_t kStartFields = 4;
/** The frames of sound compared sample by sample after the last field. */
constexpr size_t kSoundFrames = 4800;

/** Everything one run gave. */
struct Outcome {
    std::vector<FieldDigest> fields;
    std::vector<uint64_t> pictures;
    std::vector<int16_t> sound;
};

/** Ends the test with a message. */
[[noreturn]] void fail(const char *what, size_t at) {
    std::fprintf(stderr, "thread parity: %s at %zu\n", what, at);
    std::exit(1);
}

/** Runs the fields from the saved state with one or many threads. */
Outcome outcome(ThreadRig &rig, std::vector<uint8_t> &state, Threads threads, uint64_t fields) {
    rig.use(threads);
    rig.load(state);
    Outcome out;
    out.fields = rig.run_digested(fields);
    out.sound.resize(kSoundFrames * 2);
    audio_render_frames(out.sound.data(), kSoundFrames);
    rig.finish_pictures();
    // A load leaves the GPU as it is, so the first picture is what the run before drew.
    for (const ShownPicture &picture : rig.display().pictures() | std::views::drop(1)) {
        out.pictures.push_back(picture.digest);
    }
    rig.display().forget();
    return out;
}

/** Ends the test at the first field that differs. */
void compare(const Outcome &one, const Outcome &many) {
    for (size_t i = 0; i < one.fields.size(); ++i) {
        if (one.fields[i].guest != many.fields[i].guest) {
            fail("the guest differs", i);
        }
        if (one.fields[i].sound != many.fields[i].sound) {
            fail("the sound differs", i);
        }
    }
    if (one.pictures.size() != many.pictures.size()) {
        fail("the number of pictures differs", many.pictures.size());
    }
    const auto picture = std::ranges::mismatch(one.pictures, many.pictures);
    if (picture.in1 != one.pictures.end()) {
        fail("the picture differs", static_cast<size_t>(picture.in1 - one.pictures.begin()));
    }
    if (one.sound != many.sound) {
        fail("the last sound differs", 0);
    }
}

/** Ends the test when a run had nothing to compare: still pictures, silence or an idle guest. */
void has_content(const Outcome &run, uint64_t fields) {
    // The first field shows nothing, and the second what the run before drew.
    if (run.pictures.size() != fields - 2) {
        fail("a field was not shown", run.pictures.size());
    }
    const std::set<uint64_t> kinds(run.pictures.begin(), run.pictures.end());
    if (kinds.size() < std::min<size_t>(run.pictures.size(), kSceneCount)) {
        fail("too few pictures are different", kinds.size());
    }
    if (std::ranges::all_of(run.sound, [](int16_t sample) { return sample == 0; })) {
        fail("the run is silent", 0);
    }
    if (get(kFieldCount) < fields) {
        fail("the guest missed fields", get(kFieldCount));
    }
}
} // namespace

int main(int argc, char **argv) {
    const uint64_t fields = argc > 1 ? std::strtoull(argv[1], nullptr, 10) : 60;
    const uint64_t rounds = argc > 2 ? std::strtoull(argv[2], nullptr, 10) : 2;
    RigSetup setup;
    setup.threads = Threads::One;
    ThreadRig::play(setup, [&](ThreadRig &rig) {
        rig.run(kStartFields);
        rig.finish_pictures();
        rig.display().forget();
        rig.use(Threads::One);
        std::vector<uint8_t> state = rig.save();
        const Outcome one = outcome(rig, state, Threads::One, fields);
        has_content(one, fields);
        for (uint64_t round = 0; round < rounds; ++round) {
            compare(one, outcome(rig, state, Threads::Many, fields));
        }
        // One thread again, so the many threads left nothing behind.
        compare(one, outcome(rig, state, Threads::One, fields));
        std::printf("thread parity: %llu fields, %zu pictures, %llu runs with many threads\n",
                    static_cast<unsigned long long>(fields), one.pictures.size(),
                    static_cast<unsigned long long>(rounds));
    });
    return 0;
}
