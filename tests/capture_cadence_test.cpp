// SPDX-License-Identifier: GPL-3.0-or-later
// Which shown fields a capture run reads back, against a fake GPU and a fake presenter. The capture
// folder is not on the fake disk, so every due field costs one readback on the fake and no file.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_presenter.h"
#include <cstdint>
#include <initializer_list>
#include <vector>

namespace sys = dfs::sys;

static dfs::test::FakeGpu g_gpu;

static void serve_device() {
    sys::gpu_service(g_gpu.api());
}

/** A presenter that shows nothing. */
class NoPresenter final : public sys::Presenter {
  public:
    sys::NativeInput present(const sys::GpuDisplay &, sys::Presentation,
                             const sys::OverlayFrame *) override {
        return {};
    }
    uint64_t await_turn(uint64_t) override {
        return sys::monotonic_ns();
    }
    sys::Size output() const override {
        return {};
    }
    uint64_t presented() const override {
        return 0;
    }
    uint64_t last_present_ns() const override {
        return 0;
    }
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }
};

/** Submits the fields in order and returns those the capture read back. */
static std::vector<uint64_t> read_back(std::initializer_list<uint64_t> fields) {
    dfs::renderer::Frame frame;
    frame.display.target = 1;
    frame.display.source = {0, 0, 1, 1};
    frame.size = {1, 1};
    std::vector<uint64_t> read;
    for (const uint64_t field : fields) {
        const size_t before = g_gpu.of(MOTECH_GPU_READBACK).size();
        dfs::renderer::submit(field, frame);
        if (g_gpu.of(MOTECH_GPU_READBACK).size() != before) {
            read.push_back(field);
        }
    }
    return read;
}

/** A host on time shows every field, and the capture takes each multiple of the interval. */
static void takes_each_multiple_when_every_field_is_shown() {
    CHECK((read_back({1, 2, 14, 15, 16, 17, 29, 30, 31, 44}) == std::vector<uint64_t>{15, 30}));
}

/** A late host never shows some fields. The next one it shows is captured in their place, once. */
static void takes_the_next_shown_field_once_when_a_multiple_is_skipped() {
    CHECK((read_back({46, 48, 59, 61, 63}) == std::vector<uint64_t>{46, 61}));
}

int main() {
    test_begin();
    auto &diag = sys::fake_diagnostics();
    diag.capture_dir = "no-such-capture-folder";
    diag.capture_every = 15;
    diag.capture_max = 10;
    NoPresenter screen;
    sys::install_presenter(&screen);
    sys::set_gpu_wait_hook(serve_device);

    takes_each_multiple_when_every_field_is_shown();
    takes_the_next_shown_field_once_when_a_multiple_is_skipped();
    return test_finish() != 0 ? 1 : 0;
}
