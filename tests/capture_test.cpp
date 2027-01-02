// SPDX-License-Identifier: GPL-3.0-or-later
// Frame capture against a faked device and presenter: which fields are saved, how many, what each
// PNG holds and what is refused.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_disk.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_public.h"
#include "sys/sys_presenter.h"
#include <cassert>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>
#include <zlib.h>

namespace fs = std::filesystem;
using namespace dfs;

namespace {
// Wide and tall enough that the scanlines need two stored deflate blocks.
constexpr int kWidth = 256, kHeight = 100;

test::FakeGpu *g_gpu = nullptr;

void serve() {
    (void)sys::gpu_service(g_gpu->api());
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
        return {kWidth, kHeight};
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
};

uint32_t pixel(int x, int y) {
    return uint32_t(x & 255) | uint32_t(y) << 8 | uint32_t((x + y) & 255) << 16 | 0xFF000000u;
}

renderer::Frame frame() {
    renderer::Frame out;
    out.display.target = 5;
    out.display.source = {0, 0, kWidth, kHeight};
    out.size = {kWidth, kHeight};
    return out;
}

uint32_t be32(const std::string &data, size_t at) {
    uint32_t value = 0;
    for (size_t i = 0; i < 4; ++i)
        value = value << 8 | uint8_t(data[at + i]);
    return value;
}

/** Checks the chunks, their CRCs and every pixel of a saved frame. */
void check_png(const fs::path &path) {
    const std::string data = test::fake_disk().text(path);
    assert(data.size() > 8 && std::memcmp(data.data(), "\x89PNG\r\n\x1a\n", 8) == 0);
    size_t offset = 8;
    std::string kind, packed;
    while (offset < data.size()) {
        const uint32_t length = be32(data, offset);
        kind = data.substr(offset + 4, 4);
        const size_t end = offset + 8 + length;
        assert(end + 4 <= data.size());
        const auto *body = reinterpret_cast<const Bytef *>(data.data() + offset + 4);
        assert(uint32_t(crc32(0L, body, 4 + length)) == be32(data, end));
        if (kind == "IHDR") {
            assert(length == 13 && be32(data, offset + 8) == kWidth);
            assert(be32(data, offset + 12) == kHeight);
            assert(data.compare(offset + 16, 5, std::string("\x08\x02\x00\x00\x00", 5)) == 0);
        } else if (kind == "IDAT") {
            packed.append(data, offset + 8, length);
        }
        offset = end + 4;
    }
    assert(kind == "IEND" && offset == data.size());
    constexpr size_t stride = 1 + kWidth * 3;
    std::vector<uint8_t> raw(kHeight * stride);
    uLongf size = uLongf(raw.size());
    assert(uncompress(raw.data(), &size, reinterpret_cast<const Bytef *>(packed.data()),
                      uLong(packed.size())) == Z_OK);
    assert(size == raw.size());
    for (int y = 0; y < kHeight; ++y) {
        assert(raw[y * stride] == 0);
        for (int x = 0; x < kWidth; ++x) {
            const uint8_t *rgb = &raw[y * stride + 1 + size_t(x) * 3];
            const uint32_t want = pixel(x, y);
            assert(rgb[0] == uint8_t(want) && rgb[1] == uint8_t(want >> 8) &&
                   rgb[2] == uint8_t(want >> 16));
        }
    }
}

/** The folder the captures of a test go to. */
const fs::path kCaptures = "/captures";

/** A device that answers every readback with the pattern, a presenter that counts, and an empty
 * folder. */
struct Rig {
    test::FakeGpu gpu;
    CountingPresenter screen;

    Rig() {
        test::fake_disk().clear();
        test::fake_disk().make_folders(kCaptures);
        std::vector<uint32_t> pixels;
        for (int y = 0; y < kHeight; ++y)
            for (int x = 0; x < kWidth; ++x)
                pixels.push_back(pixel(x, y));
        gpu.answer(std::move(pixels));
        g_gpu = &gpu;
        sys::set_gpu_wait_hook(serve);
        sys::install_presenter(&screen);
    }
    ~Rig() {
        sys::install_presenter(nullptr);
        sys::set_gpu_wait_hook(nullptr);
    }
    std::string file(const char *name) const {
        return (kCaptures / name).string();
    }
};

void a_capture_holds_every_pixel_of_the_display() {
    const Rig rig;
    assert(renderer::capture(rig.file("a.png").c_str(), frame()));
    check_png(rig.file("a.png"));
}

void a_capture_is_counted() {
    const Rig rig;
    const uint64_t before = renderer::captured();
    assert(renderer::capture(rig.file("a.png").c_str(), frame()));
    assert(renderer::captured() == before + 1);
}

void a_path_that_cannot_open_is_refused() {
    const Rig rig;
    const uint64_t before = renderer::captured();
    assert(!renderer::capture(rig.file("missing/a.png").c_str(), frame()));
    assert(renderer::captured() == before);
}

void no_path_and_no_picture_are_refused() {
    const Rig rig;
    assert(!renderer::capture(nullptr, frame()));
    assert(!renderer::capture(rig.file("a.png").c_str(), renderer::Frame{}));
    assert(test::fake_disk().files.empty());
}

void a_frame_that_names_nothing_is_not_shown() {
    const Rig rig;
    renderer::submit(2, renderer::Frame{});
    assert(rig.screen.presents == 0);
}

/** The count of saved frames lasts as long as the process, so one method alone submits. The field
 *  of the last capture reports the end of the run and is not shown. */
void every_second_field_is_saved_until_the_maximum() {
    const Rig rig;
    auto &diag = sys::fake_diagnostics();
    diag.headless = true;
    diag.capture_dir = kCaptures.string();
    diag.capture_every = 2;
    diag.capture_max = 2;
    std::vector<bool> ended;
    for (uint64_t vsync : {1, 2, 3, 4, 6})
        ended.push_back(renderer::submit(vsync, frame()));
    assert((ended == std::vector<bool>{false, false, false, true, false}));
    assert(rig.screen.presents == 4 && test::fake_disk().files.size() == 2);
    assert(test::fake_disk().has(rig.file("frame_000002.png")));
    assert(test::fake_disk().has(rig.file("frame_000004.png")));
}
} // namespace

int main() {
    test_begin();
    a_capture_holds_every_pixel_of_the_display();
    a_capture_is_counted();
    a_path_that_cannot_open_is_refused();
    no_path_and_no_picture_are_refused();
    a_frame_that_names_nothing_is_not_shown();
    every_second_field_is_saved_until_the_maximum();
    return test_finish();
}
