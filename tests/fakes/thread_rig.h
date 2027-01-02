// SPDX-License-Identifier: GPL-3.0-or-later
// Runs the made up game of thread_scene.h through the real kernel, raster queue, renderer bridge,
// presenter thread, mixer, music loader and physics, with all of their threads or with one. Only
// the disc, the speaker and the GPU are made up, and the GPU is the software device of MoTech.
#pragma once
#include "fakes/soft_gpu.h"
#include "fakes/thread_scene.h"
#include "sys/sys_presenter.h"
#include "sys/sys_watch.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <vector>

extern "C" {
#include <motech/cvar.h>
}

namespace dfs::test {
/** One has the guest thread do the work of the raster, the presenter and the physics, and the mixer
 *  runs only while the guest waits for it. Many gives each its own threads as the game does. */
enum class Threads { One, Many };

/** What a run is made of. */
struct RigSetup {
    Threads threads = Threads::Many;
    /** The guest follows the clock of the wall. Without it the clock counts the guest work, and a
     *  run gives the same result each time. */
    bool realtime = false;
    /** The presenter shows every field. Without it a newer one may replace a waiting one. */
    bool every_picture = true;
    /** The people that die one after the other and turn into ragdolls. */
    uint32_t people = 16;
    SceneLoad load{};
};

/** One picture as it was shown. */
struct ShownPicture {
    uint64_t at_ns = 0, work_ns = 0, digest = 0;
};

/** What a field left behind. */
struct FieldDigest {
    uint64_t guest = 0, sound = 0;
    bool operator==(const FieldDigest &) const = default;
};

/** The digest of a run of bytes. */
uint64_t digest_of(std::span<const uint8_t> bytes, uint64_t seed = 0);

/** The display: the software device, driven by the presenter thread or by the guest thread. */
class RigDisplay final : public sys::Presenter {
  public:
    RigDisplay() = default;
    RigDisplay(const RigDisplay &) = delete;
    RigDisplay &operator=(const RigDisplay &) = delete;
    ~RigDisplay() override {
        close();
    }
    /** Installs itself as the presenter of the process. */
    void open(Threads threads, bool every_picture);
    /** Shows what waits and ends the presenter thread. The device and its pictures stay. */
    void close();
    /** Forgets the pictures so far. The display must be closed. */
    void forget() {
        pictures_.clear();
        waited_ns_ = 0;
    }
    /** Every picture shown since the last forget. The display must be closed. */
    const std::vector<ShownPicture> &pictures() const {
        return pictures_;
    }
    /** The time the guest waited for the presenter to take a picture. */
    uint64_t waited_ns() const {
        return waited_ns_;
    }
    /** The time from the hand over of a frame until the presenter thread took it, newest last. */
    std::vector<uint64_t> queue_ns() const;

    /** Shows a display, and times and digests the picture. Device thread only. */
    void show(const sys::GpuDisplay &display, sys::Size output, sys::Presentation placement,
              const sys::OverlayFrame *overlay);
    /** The table of the device. */
    const MoTechGpuApi &api() const {
        return soft_.api();
    }

    sys::NativeInput present(const sys::GpuDisplay &display, sys::Presentation placement,
                             const sys::OverlayFrame *overlay) override;
    uint64_t await_turn(uint64_t until_ns) override {
        return thread_ ? thread_->await_turn(until_ns) : sys::monotonic_ns();
    }
    sys::Size output() const override {
        return output_;
    }
    uint64_t presented() const override {
        return thread_ ? thread_->shown() : pictures_.size();
    }
    uint64_t last_present_ns() const override {
        return 0;
    }
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }

  private:
    SoftGpu soft_;
    std::unique_ptr<sys::PresenterThread> thread_;
    std::vector<uint64_t> queue_ns_;
    std::vector<ShownPicture> pictures_;
    sys::Size output_{};
    uint64_t waited_ns_ = 0;
    bool every_picture_ = true, open_ = false;
};

/** A speaker that pulls sound on a thread of its own, as the driver of a real one does. */
class RigSpeaker {
  public:
    /** Opens the host sound and starts to pull. */
    RigSpeaker();
    RigSpeaker(const RigSpeaker &) = delete;
    RigSpeaker &operator=(const RigSpeaker &) = delete;
    /** Ends the thread and closes the host sound. */
    ~RigSpeaker();
    /** The frames that held any sound. */
    uint64_t heard() const {
        return heard_;
    }

  private:
    std::atomic<bool> stop_{false};
    std::atomic<uint64_t> heard_{0};
    std::thread thread_;
};

/** The running game. One lives at a time, and only inside play. */
class ThreadRig {
  public:
    explicit ThreadRig(const RigSetup &setup);
    ThreadRig(const ThreadRig &) = delete;
    ThreadRig &operator=(const ThreadRig &) = delete;
    ~ThreadRig();

    /** Runs the guest thread, the way the program does, and hands the rig to the play. */
    static void play(const RigSetup &setup, const std::function<void(ThreadRig &)> &body);

    /** Gives the raster, the presenter and the physics one or many threads from here on. The
     *  physics starts over without a body. */
    void use(Threads threads);
    /** Runs fields: players press, sounds start, people die, and the guest does its field. */
    void run(uint64_t fields);
    /** Runs fields and digests the guest and the sound after each. */
    std::vector<FieldDigest> run_digested(uint64_t fields);
    /** Ends the display, so that its pictures can be read. A use opens it again. */
    void finish_pictures();
    /** Keeps the whole guest. */
    std::vector<uint8_t> save() const;
    /** Puts a kept guest back and lets the script of the players start over. */
    void load(std::vector<uint8_t> &state);

    RigDisplay &display() {
        return display_;
    }
    /** The volumes of the options menu. */
    MoTechCvarRegistry *cvars() const {
        return cvars_;
    }
    const RigSetup &setup() const {
        return setup_;
    }

  private:
    /** What the players, the people and the sounds do in a field of the script. */
    void act(uint64_t at);
    /** Starts notes, uploads samples and changes songs. */
    void make_sound(uint64_t at);

    RigSetup setup_;
    RigDisplay display_;
    MoTechCvarRegistry *cvars_;
    uint64_t tick_ = 0;   /**< The ticks the game ran, which only grow. */
    uint64_t script_ = 0; /**< Where the script stands. */
};
} // namespace dfs::test
