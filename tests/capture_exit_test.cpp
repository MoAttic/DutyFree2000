// SPDX-License-Identifier: GPL-3.0-or-later
// A capture run ends on the field of its last capture. The real scheduler and GS bridge run with a
// faked GPU, presenter, disk and process exit, so the test sees which field ended the run.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_disk.h"
#include "fakes/fake_gpu.h"
#include "gs/gs_queue.h"
#include "shim.h"
#include "sys/sys_presenter.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace sys = dfs::sys;

namespace {
constexpr uint32_t kCaptures = 3;
/** The first field only queues its picture, so the last capture falls one field later. */
constexpr uint64_t kLastField = kCaptures + 1;
/** A run that is still alive here missed its end. */
constexpr int kMostFields = 12;
// The GS registers that turn on the first display circuit.
constexpr uint32_t kPmode = 0x0000, kDispfb1 = 0x0070, kDisplay1 = 0x0080;
// A small display keeps the PNG files of the run cheap. The registers hold each size less one.
constexpr int kWidth = 64, kHeight = 32;
constexpr uint64_t kDisplay = uint64_t{kWidth - 1} << 32 | uint64_t{kHeight - 1} << 44;
constexpr uint64_t kDispfb = 0x11460;

dfs::test::FakeGpu g_gpu;
uint64_t g_fields_past_the_picture; // the fields that went on after their picture was taken

void serve_device() {
    sys::gpu_service(g_gpu.api());
}

void count_field() {
    ++g_fields_past_the_picture;
}

/** A display that only counts what it was shown. */
class CountingPresenter final : public sys::Presenter {
  public:
    uint64_t presents = 0;
    sys::NativeInput present(const sys::GpuDisplay &, sys::Presentation,
                             const sys::OverlayFrame *) override {
        ++presents;
        return {};
    }
    uint64_t await_turn(uint64_t) override {
        return sys::monotonic_ns();
    }
    sys::Size output() const override {
        return {};
    }
    uint64_t presented() const override {
        return presents;
    }
    uint64_t last_present_ns() const override {
        return 0;
    }
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
} g_screen;

/** A guest that only waits, as one that never ends by itself. */
void wait_forever(uint8_t *, R5900Context *ctx, PS2Runtime *) {
    (void)k_syscall("SleepThread", ctx);
}
} // namespace

/** Stands in for the process exit and checks the state the run ended in. */
extern "C" [[noreturn]] void __wrap__Exit(int status) {
    CHECK(status == 0);
    CHECK(k_vblank_count() == kLastField);
    // The last field ran nothing past its capture, neither the tick hook nor a present.
    CHECK(g_fields_past_the_picture == kLastField - 1);
    CHECK(g_screen.presents == kCaptures - 1);
    CHECK(dfs::test::fake_disk().files.size() == kCaptures);
    CHECK(dfs::test::fake_disk().has("/captures/frame_000004.png"));
    const int failed = test_finish();
    const bool flushed = std::fflush(nullptr) == 0;
    // quick_exit does not come back through this wrapper.
    std::quick_exit(failed == 0 && flushed ? 0 : 1);
}

int main() {
    test_begin();
    auto &diag = sys::fake_diagnostics();
    diag.realtime = false;
    diag.headless = true;
    diag.capture_dir = "/captures";
    diag.capture_every = 1;
    diag.capture_max = kCaptures;
    dfs::test::fake_disk().make_folders("/captures");
    g_gpu.answer(std::vector<uint32_t>(size_t{kWidth} * kHeight, 0xFF000000u));
    sys::install_presenter(&g_screen);
    sys::set_gpu_wait_hook(serve_device);
    // With the guest named as the core the kernel stands flat, so each field goes back to the host.
    k_set_core({wait_forever, wait_forever});
    k_init();
    gs_init();
    gs_priv_write(kPmode, 1);
    gs_priv_write(kDispfb1, kDispfb);
    gs_priv_write(kDisplay1, kDisplay);
    k_tick_hook = count_field;
    R5900Context entry{};
    k_start(&entry, wait_forever);
    for (int field = 0; field < kMostFields; ++field) {
        k_run_field();
        dfs::gs::drain();
    }
    std::printf("the run did not end after its last capture\n");
    return 1;
}
