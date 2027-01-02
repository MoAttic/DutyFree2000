// SPDX-License-Identifier: GPL-3.0-or-later
#include "fakes/thread_rig.h"
#include "boot/game_bodies.h"
#include "boot/game_sim.h"
#include "client/snd_public.h"
#include "ee/guest_state.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/ragdoll_person.h"
#include "g_r5900_interp.h"
#include "gs/gs_queue.h"
#include "gs/gs_queue_host.h"
#include "iop/pad.h"
#include "sys/sys_threads.h"
#include "sys/sys_time.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <sched.h>
#include <stdexcept>
#include <string>

/** True while the raster queue runs on the guest thread. */
static bool g_one_thread = false;

// The host seam of the raster queue and the processor count, wrapped by the linker. With many
// threads each call goes to the real one.
extern "C" {
void real_start_raster(void (*body)()) asm("__real__ZN3dfs2gs4host12start_rasterEPFvvE");
void wrap_start_raster(void (*body)()) asm("__wrap__ZN3dfs2gs4host12start_rasterEPFvvE");
void real_join_raster() asm("__real__ZN3dfs2gs4host11join_rasterEv");
void wrap_join_raster() asm("__wrap__ZN3dfs2gs4host11join_rasterEv");
bool real_wait_producer(std::condition_variable &, std::unique_lock<std::mutex> &,
                        const std::function<bool()> &) //
    asm("__real__ZN3dfs2gs4host13wait_producerERSt18condition_variableRSt11unique_"
        "lockISt5mutexERKSt8functionIFbvEE");
bool wrap_wait_producer(std::condition_variable &, std::unique_lock<std::mutex> &,
                        const std::function<bool()> &) //
    asm("__wrap__ZN3dfs2gs4host13wait_producerERSt18condition_variableRSt11unique_"
        "lockISt5mutexERKSt8functionIFbvEE");
unsigned real_processors() asm("__real__ZNSt6thread20hardware_concurrencyEv");
unsigned wrap_processors() asm("__wrap__ZNSt6thread20hardware_concurrencyEv");

void wrap_start_raster(void (*body)()) {
    if (!g_one_thread) {
        real_start_raster(body);
    }
}
void wrap_join_raster() {
    if (!g_one_thread) {
        real_join_raster();
    }
}
// The waiting guest thread does the work it waits for.
bool wrap_wait_producer(std::condition_variable &wake, std::unique_lock<std::mutex> &guard,
                        const std::function<bool()> &done) {
    if (!g_one_thread) {
        return real_wait_producer(wake, guard, done);
    }
    guard.unlock();
    (void)dfs::gs::run_pending();
    guard.lock();
    return done();
}
// The C++ library counts every processor of the machine. A run held to some of them stands for a
// machine with that many.
unsigned wrap_processors() {
    cpu_set_t allowed;
    if (g_one_thread || sched_getaffinity(0, sizeof allowed, &allowed) != 0) {
        return g_one_thread ? 1 : real_processors();
    }
    return static_cast<unsigned>(CPU_COUNT(&allowed));
}
}

namespace dfs::test {
namespace {
/** The display that the enqueue hook reaches. */
RigDisplay *g_display = nullptr;
/** Its thread, null when the guest thread drives the device. */
sys::PresenterThread *g_thread = nullptr;

/** Runs a list at once, on the thread that queued it. */
void replay_here() {
    (void)sys::gpu_service(g_display->api());
}
/** Tells the presenter thread about a list. */
void wake_thread() {
    g_thread->wake();
}

/** The device as the presenter thread drives it. */
class RigDevice final : public sys::PresentDevice {
  public:
    const MoTechGpuApi &api() override {
        return g_display->api();
    }
    uint64_t show(const sys::GpuDisplay &display, sys::Size output, sys::Presentation placement,
                  const sys::OverlayFrame *overlay) override {
        g_display->show(display, output, placement, overlay);
        return sys::monotonic_ns();
    }
    void finish() override {}
};

/** Fails with a message when a call of MoTech did. */
void require(int status, const char *what) {
    if (status < 0) {
        throw std::runtime_error(what);
    }
}

/** The bytes of a value. */
template <class T> std::span<const uint8_t> bytes_of(const T &value) {
    return {reinterpret_cast<const uint8_t *>(&value), sizeof value};
}
} // namespace

uint64_t digest_of(std::span<const uint8_t> bytes, uint64_t seed) {
    constexpr uint64_t kPrime = 1099511628211u, kStart = 14695981039346656037u;
    uint64_t value = kStart ^ seed;
    for (const uint8_t byte : bytes) {
        value = (value ^ byte) * kPrime;
    }
    return value;
}

void RigDisplay::open(Threads threads, bool every_picture) {
    every_picture_ = every_picture;
    open_ = true;
    g_display = this;
    sys::install_presenter(this);
    if (threads == Threads::Many) {
        thread_ =
            std::make_unique<sys::PresenterThread>([] { return std::make_unique<RigDevice>(); });
        g_thread = thread_.get();
        sys::set_gpu_enqueue_hook(wake_thread);
        wake_thread(); // for what the renderer queued before there was a display
    } else {
        sys::set_gpu_enqueue_hook(replay_here);
        replay_here();
    }
}

void RigDisplay::close() {
    if (!open_) {
        return;
    }
    open_ = false;
    if (thread_) {
        // The first call may run in the round that takes the last frame, the second runs after it.
        thread_->call([] {});
        thread_->call([] {});
        const sys::FrameRing ring = thread_->frames();
        for (size_t i = 0; i < ring.size(); ++i) {
            queue_ns_.push_back(ring.at(i).queue_ns);
        }
    }
    sys::set_gpu_enqueue_hook(nullptr);
    g_thread = nullptr;
    thread_.reset();
    sys::install_presenter(nullptr);
}

std::vector<uint64_t> RigDisplay::queue_ns() const {
    return queue_ns_;
}

void RigDisplay::show(const sys::GpuDisplay &display, sys::Size output, sys::Presentation placement,
                      const sys::OverlayFrame *overlay) {
    const uint64_t began = sys::monotonic_ns();
    const std::vector<uint32_t> pixels = soft_.show(display, output, placement, overlay);
    ShownPicture picture;
    picture.at_ns = sys::monotonic_ns();
    picture.work_ns = picture.at_ns - began;
    picture.digest = digest_of(
        {reinterpret_cast<const uint8_t *>(pixels.data()), pixels.size() * sizeof(uint32_t)});
    pictures_.push_back(picture);
}

sys::NativeInput RigDisplay::present(const sys::GpuDisplay &display, sys::Presentation placement,
                                     const sys::OverlayFrame *overlay) {
    output_ = {display.source.w, display.source.h};
    if (!thread_) {
        show(display, output_, placement, overlay);
    } else {
        if (every_picture_) {
            // The thread has taken the frame before once a call ran, so this one replaces none.
            const uint64_t from = sys::monotonic_ns();
            thread_->call([] {});
            waited_ns_ += sys::monotonic_ns() - from;
        }
        thread_->submit(display, output_, placement, overlay);
    }
    sys::NativeInput input;
    input.output = output_;
    return input;
}

namespace {
/** The frames the speaker takes at once, and how long they play. */
constexpr size_t kSpeakerFrames = 512;
constexpr uint64_t kSpeakerNs = kSpeakerFrames * sys::kNsPerSecond / kAudioRateHz;
/** What the host sound gave the speaker to pull with. */
void (*g_pull)(int16_t *, size_t) = nullptr;

/** Counts the frames of a block that hold any sound. */
uint64_t loud_frames(const std::vector<int16_t> &block) {
    uint64_t loud = 0;
    for (size_t i = 0; i < block.size(); i += 2) {
        loud += block[i] != 0 || block[i + 1] != 0 ? 1 : 0;
    }
    return loud;
}
} // namespace

RigSpeaker::RigSpeaker() {
    static constexpr AudioHostDevice kDevice{[](int, void (*pull)(int16_t *, size_t)) {
                                                 g_pull = pull;
                                                 return true;
                                             },
                                             [] { return true; }};
    auto &diag = sys::fake_diagnostics();
    diag.headless = false; // a headless run opens no sound
    const bool open = audio_host_open(&kDevice);
    diag.headless = true;
    if (!open) {
        throw std::runtime_error("The speaker did not open");
    }
    thread_ = std::thread([this] {
        const sys::ThreadRole role("speaker");
        std::vector<int16_t> block(kSpeakerFrames * 2);
        while (!stop_) {
            g_pull(block.data(), kSpeakerFrames);
            heard_ += loud_frames(block);
            sys::sleep_for(kSpeakerNs);
        }
    });
}

RigSpeaker::~RigSpeaker() {
    stop_ = true;
    thread_.join();
    audio_shutdown();
}

namespace {
/** The songs on the made up disc, by their sector, and their size: five blocks a side. */
constexpr std::array<const char *, 2> kSongs = {"ONE.MSC", "TWO.MSC"};
constexpr uint32_t kSongBlocks = 5, kBlockBytes = 16, kSongBytes = kSongBlocks * 2 * kBlockBytes;

/** The disc: two short loops of a steady level that is not the same. */
constexpr AudioDisc kDisc{[](const char *path, uint32_t *size, uint32_t *sector) {
                              const auto song = std::ranges::find(kSongs, std::string_view(path));
                              *size = kSongBytes;
                              *sector = static_cast<uint32_t>(song - kSongs.begin());
                              return song != kSongs.end();
                          },
                          [](uint32_t sector, uint32_t count, uint8_t *to) -> uint32_t {
                              std::memset(to, 0, kSongBytes);
                              for (uint32_t block = 0; block < kSongBlocks * 2; ++block) {
                                  to[block * kBlockBytes] = 4;
                                  std::memset(to + block * kBlockBytes + 2,
                                              sector == 0 ? 0x33 : 0x55, kBlockBytes - 2);
                              }
                              return count;
                          }};

/** The registers of a voice and of the two volumes of its core. */
constexpr uint16_t kVolumeLeft = 0x0000, kVolumeRight = 0x0100, kPitch = 0x0200, kAttack = 0x0300,
                   kRelease = 0x0400, kMasterLeft = 0x0980, kMasterRight = 0x0a80, kKeyOn = 0x1500;
constexpr uint32_t kFull = 0x3fff;

/** Writes a sample that loops into the memory of the sound chip. */
void upload_sample(uint8_t level) {
    std::array<uint8_t, 2 * kBlockBytes> sample{};
    sample[0] = sample[kBlockBytes] = 4;
    sample[1] = 4;               // the loop starts here
    sample[kBlockBytes + 1] = 3; // and goes back from here
    std::memset(sample.data() + 2, level, kBlockBytes - 2);
    std::memset(sample.data() + kBlockBytes + 2, level, kBlockBytes - 2);
    sound_spu_write(0, sample.data(), static_cast<uint32_t>(sample.size()));
}

/** Starts a note on a voice of the first core. */
void start_note(uint16_t voice, uint32_t pitch) {
    const auto at = [voice](uint16_t reg) { return static_cast<uint16_t>(reg | voice << 1); };
    sound_command(1, kMasterLeft, kFull);
    sound_command(1, kMasterRight, kFull);
    sound_command(1, at(kVolumeLeft), kFull / 4);
    sound_command(1, at(kVolumeRight), kFull / 5);
    sound_command(1, at(kPitch), pitch);
    sound_command(1, at(kAttack), 0x80ff);
    sound_command(1, at(kRelease), 0xdfe0);
    sound_command(2, kKeyOn, 1u << voice);
}

/** How far apart the people lie in guest memory from the first, past the globals and the level. */
constexpr uint32_t kPeople = 0x900000;
constexpr uint32_t place_of(uint32_t person) {
    return kPeople + person * person::kPersonBytes;
}

/** Lays the people out in rows on a wide floor. */
void lay_people(uint32_t count) {
    constexpr uint32_t kRow = 16;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t at = place_of(i);
        person::lay_out(at);
        person::put(person::kProp + at + 48,
                    std::array<float, 3>{-35.0f + 4.0f * static_cast<float>(i % kRow),
                                         person::kFloor,
                                         -40.0f + 4.0f * static_cast<float>(i / kRow)});
    }
}

/** Shows the picture buffer of the scenes. */
void show_buffer(const SceneLoad &load) {
    constexpr uint32_t kMode = 0x0000, kBuffer = 0x0090, kPlace = 0x00a0;
    gs_priv_write(kMode, 2);
    gs_priv_write(kBuffer, static_cast<uint64_t>(load.width / 64) << 9);
    gs_priv_write(kPlace, static_cast<uint64_t>(load.width - 1) << 32 |
                              static_cast<uint64_t>(load.height - 1) << 44);
}

/** The totals the mixer published, as bytes that say whether two runs sound alike. */
uint64_t sound_digest() {
    const AudioStats &stats = audio_stats();
    uint64_t digest = digest_of(bytes_of(stats.frames));
    for (const double power : {stats.spu2_sum_sq, stats.stream_sum_sq, stats.mixed_sum_sq}) {
        digest = digest_of(bytes_of(power), digest);
    }
    for (const int32_t peak : {stats.spu2_peak, stats.stream_peak, stats.mixed_peak}) {
        digest = digest_of(bytes_of(peak), digest);
    }
    return digest;
}
} // namespace

ThreadRig::ThreadRig(const RigSetup &setup) : setup_(setup), cvars_(motech_cvar_registry_create()) {
    (void)audio_plugin(cvars_);
    audio_init(kDisc);
    open_port(0, 0, kPadBuffer);
    open_port(1, 0, kSecondPad);
    show_buffer(setup.load);
    use(setup.threads);
}

ThreadRig::~ThreadRig() {
    if (gs::running()) {
        gs::drain();
    }
    display_.close();
    bodies::stop();
    audio_shutdown();
    (void)audio_plugin(nullptr);
    motech_cvar_registry_destroy(cvars_);
}

void ThreadRig::play(const RigSetup &setup, const std::function<void(ThreadRig &)> &body) {
    /** Ends the program, which never returns by itself. */
    struct Finished {};
    auto &diag = sys::fake_diagnostics();
    diag.native_promote = false;
    diag.realtime = setup.realtime;
    diag.headless = true;
    const auto game = GetGameAPI(shim_imports());
    if (!game) {
        throw std::runtime_error("The game has no table");
    }
    g_one_thread = setup.threads == Threads::One;
    const auto guest = [&] {
        const sys::ThreadRole role(sys::kGuestRole);
        const sys::WatchedMemory ram(PS2_RAM_SIZE);
        load_scene_program(ram.data(), setup.load);
        k_set_core({r5900_interpret, r5900_resume});
        shim_set_limit(UINT64_MAX);
        k_init();
        gs_init();
        pad_init("");
        try {
            (void)game->boot(ram.data(), kBase, [&] {
                ThreadRig rig(setup);
                body(rig);
                throw Finished{};
            });
        } catch (const Finished &) {
        }
        k_shutdown();
        return 0;
    };
    constexpr size_t kStackBytes = size_t{64} << 20;
    if (sys::run(kStackBytes, guest) != 0) {
        throw std::runtime_error("The guest thread failed");
    }
}

void ThreadRig::use(Threads threads) {
    gs::stop();
    display_.close();
    g_one_thread = threads == Threads::One;
    display_.open(threads, setup_.every_picture);
    gs::start();
    bodies::start(sys::kNtscRate);
    lay_people(setup_.people);
    (void)gs::take_frame([](const sys::GpuDisplay &, int, int) {});
}

void ThreadRig::finish_pictures() {
    gs::drain();
    display_.close();
}

void ThreadRig::make_sound(uint64_t at) {
    constexpr uint64_t kNoteFields = 6, kUploadFields = 11, kSongFields = 40;
    if (at % kUploadFields == 0) {
        upload_sample(static_cast<uint8_t>(0x11 * (1 + at / kUploadFields % 3)));
    }
    if (at % kNoteFields == 0) {
        const auto note = static_cast<uint32_t>(at / kNoteFields);
        start_note(static_cast<uint16_t>(note % 8), 0x800 + 0x100 * (note % 12));
    }
    if (at % kSongFields == 0) {
        sound_track(kSongs.at(at / kSongFields % kSongs.size()));
        (void)sound_volume(kFull | kFull << 16);
        sound_play(true);
    }
}

void ThreadRig::act(uint64_t at) {
    constexpr uint64_t kFirstDeath = 3, kDeathFields = 2;
    make_sound(at);
    for (uint32_t i = 0; i < setup_.people; ++i) {
        // Everyone walks a little until the death, and the clip goes on after it.
        person::animate(0.01f * static_cast<float>(at), place_of(i));
        if (at == kFirstDeath + i * kDeathFields) {
            person::kill(place_of(i));
        }
    }
}

void ThreadRig::run(uint64_t fields) {
    const auto &ops = sim::ops();
    for (uint64_t i = 0; i < fields; ++i, ++script_, ++tick_) {
        act(script_);
        std::array<MoTechMoveCmd, MOTECH_PARTICIPANT_MAX> cmds{};
        for (unsigned player = 0; player < 2; ++player) {
            PadInput pad;
            pad.buttons = static_cast<uint16_t>((script_ * 37 + player * 5) & 0xFFFF);
            pad.axes[2] = static_cast<uint8_t>(script_ * 11 + player);
            cmds.at(player) = sim::command_of(pad, tick_);
        }
        const MoTechSimInput input{tick_, 3, cmds.data()};
        const int status = ops.step_world(ops.self, &input);
        sim::check();
        require(status, "The game did not step");
    }
}

std::vector<FieldDigest> ThreadRig::run_digested(uint64_t fields) {
    std::vector<FieldDigest> digests;
    for (uint64_t i = 0; i < fields; ++i) {
        run(1);
        digests.push_back({guest_hash(), sound_digest()});
    }
    return digests;
}

std::vector<uint8_t> ThreadRig::save() const {
    std::vector<uint8_t> state(kGuestStateBytes);
    if (guest_save(state) != guest::StateResult::Ok) {
        throw std::runtime_error("The guest was not saved");
    }
    return state;
}

void ThreadRig::load(std::vector<uint8_t> &state) {
    audio_reset();
    if (guest_load(state) != guest::StateResult::Ok) {
        throw std::runtime_error("The guest was not loaded");
    }
    (void)gs::take_frame([](const sys::GpuDisplay &, int, int) {});
    script_ = 0;
}
} // namespace dfs::test
