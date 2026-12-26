// SPDX-License-Identifier: GPL-3.0-or-later
// Frame capture against a faked device and presenter: which fields are saved, how many, what each
// PNG holds and what is refused.
#include "dfs_check.h"
#include "fakes/fake_diagnostics.h"
#include "fakes/fake_gpu.h"
#include "fakes/scratch_folder.h"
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
    int presents = 0;
    sys::NativeInput present(const sys::GpuDisplay &, sys::Presentation,
                             const sys::OverlayFrame *) override {
        ++presents;
        return {};
    }
    sys::Size output() const override {
        return {kWidth, kHeight};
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
    const std::string data = test::read_file(path);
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

size_t files_in(const fs::path &folder) {
    size_t count = 0;
    for (const auto &entry : fs::directory_iterator(folder))
        count += entry.is_regular_file() ? 1 : 0;
    return count;
}

int test_main() {
    test::FakeGpu gpu;
    std::vector<uint32_t> pixels;
    for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x)
            pixels.push_back(pixel(x, y));
    gpu.answer(std::move(pixels));
    g_gpu = &gpu;
    sys::set_gpu_wait_hook(serve);
    CountingPresenter screen;
    sys::install_presenter(&screen);
    const test::ScratchFolder scratch("df-capture");

    // Every second field is saved until two were, and every field is still shown.
    auto &diag = sys::fake_diagnostics();
    diag.headless = true;
    diag.capture_dir = scratch.path().string();
    diag.capture_every = 2;
    diag.capture_max = 2;
    for (uint64_t vsync : {1, 2, 3, 4, 6})
        renderer::submit(vsync, frame());
    assert(screen.presents == 5 && renderer::captured() == 2 && files_in(scratch.path()) == 2);
    assert(fs::is_regular_file(scratch.path() / "frame_000004.png"));
    check_png(scratch.path() / "frame_000002.png");

    // A frame that names nothing is neither shown nor saved, and a path that cannot open is refused.
    renderer::submit(8, renderer::Frame{});
    assert(screen.presents == 5);
    const std::string nowhere = (scratch.path() / "missing" / "a.png").string();
    assert(!renderer::capture(nowhere.c_str(), frame()));
    assert(!renderer::capture(nullptr, frame()));
    assert(!renderer::capture(nowhere.c_str(), renderer::Frame{}));
    assert(renderer::captured() == 2);

    sys::install_presenter(nullptr);
    sys::set_gpu_wait_hook(nullptr);
    return 0;
}
} // namespace

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
