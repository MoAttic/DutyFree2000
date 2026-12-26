// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "sys/sys_audio_lifecycle.h"
#include <cassert>

using namespace dfs::sys;

static int pulls;
static void pull(int16_t *, size_t) {
    ++pulls;
}

struct FakeAudio {
    struct Stream {
        AudioPull *callback;
    };
    static inline Stream live{};
    static inline int starts, stops;
    static inline bool fail;

    static Stream *start(int rate, AudioPull *callback) {
        assert(!live.callback && rate == 48000 && *callback == pull);
        ++starts;
        if (fail)
            return nullptr;
        live.callback = callback;
        return &live;
    }

    static void stop(Stream *stream) {
        assert(stream == &live && *stream->callback == pull);
        (*stream->callback)(nullptr, 0); // Last callback before close returns.
        live.callback = nullptr;
        ++stops;
    }
};

static int test_main() {
    AudioLifecycle<FakeAudio> audio;
    assert(audio.resume() && FakeAudio::starts == 0);
    assert(!audio.open(48000, nullptr));
    assert(audio.open(48000, pull));
    assert(!audio.open(44100, pull));
    assert(FakeAudio::starts == 1);
    audio.suspend(); // Pause.
    audio.suspend(); // Stop.
    assert(FakeAudio::stops == 1 && pulls == 1);
    assert(audio.resume() && audio.resume());
    assert(FakeAudio::starts == 2);
    audio.close();
    assert(FakeAudio::stops == 2 && pulls == 2);
    assert(audio.resume() && FakeAudio::starts == 2);

    audio.suspend();
    assert(audio.open(48000, pull));
    assert(FakeAudio::starts == 2);
    assert(audio.resume() && FakeAudio::starts == 3);
    audio.suspend();
    audio.close();
    assert(FakeAudio::stops == 3);
    // Close clears suspension even if the activity never resumed.
    assert(audio.open(48000, pull) && FakeAudio::starts == 4);
    audio.close();

    audio.suspend();
    assert(audio.open(48000, pull));
    audio.close();
    assert(audio.resume() && FakeAudio::starts == 4);

    FakeAudio::fail = true;
    assert(!audio.open(48000, pull));
    assert(audio.resume() && FakeAudio::starts == 5);
    audio.suspend();
    assert(audio.open(48000, pull));
    assert(!audio.resume());
    FakeAudio::fail = false;
    assert(audio.resume() && FakeAudio::starts == 7);
    audio.close();
    assert(FakeAudio::stops == 5 && pulls == 5);

    // A restart opens a running stream anew and leaves a stopped one stopped.
    assert(audio.restart() && FakeAudio::starts == 7);
    assert(audio.open(48000, pull) && audio.restart());
    assert(FakeAudio::starts == 9 && FakeAudio::stops == 6);
    audio.suspend();
    assert(audio.restart() && FakeAudio::starts == 9);
    assert(audio.resume() && FakeAudio::starts == 10);
    FakeAudio::fail = true;
    assert(!audio.restart());
    FakeAudio::fail = false;
    assert(audio.resume() && FakeAudio::starts == 12);
    audio.close();
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
