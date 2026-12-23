// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_presenter.h"
#include "sys/sys_soft_canvas.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <vector>

namespace dfs::renderer {
/** A frame names a target on the GPU and holds pixels in both its source and its size. */
bool Frame::valid() const {
    return display.target != sys::kNoGpuName && display.source.w > 0 && display.source.h > 0 &&
           size.w > 0 && size.h > 0;
}

namespace {
constexpr auto crc_table = [] {
    std::array<uint32_t, 256> table{};
    for (uint32_t i = 0; i < table.size(); ++i) {
        uint32_t c = i;
        for (int bit = 0; bit < 8; ++bit) {
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
    }
    return table;
}();

uint32_t crc32_update(uint32_t crc, std::span<const uint8_t> data) {
    crc = ~crc;
    for (auto byte : data) {
        crc = crc_table[(crc ^ byte) & 255] ^ (crc >> 8);
    }
    return ~crc;
}

void put32(std::vector<uint8_t> &out, uint32_t value) {
    for (int shift = 24; shift >= 0; shift -= 8) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

void chunk(FILE *file, const char (&type)[5], const std::vector<uint8_t> &data) {
    std::vector<uint8_t> header;
    put32(header, uint32_t(data.size()));
    header.insert(header.end(), type, type + 4);
    auto crc = crc32_update(0, std::span(header).subspan(4));
    // A failed write sets the stream error, which capture reads before it closes the file.
    (void)std::fwrite(header.data(), 1, header.size(), file);
    if (!data.empty()) {
        (void)std::fwrite(data.data(), 1, data.size(), file);
    }
    header.clear();
    put32(header, crc32_update(crc, data));
    (void)std::fwrite(header.data(), 1, header.size(), file);
}
} // namespace

static uint64_t count;
uint64_t captured() {
    return count;
}

namespace {
/** How long the capture waits for the device thread before it runs the wait hook again. */
constexpr auto kReadbackPoll = std::chrono::milliseconds(2);

/** Reads the display source out of its target. The device thread serves the readback, and a wait
 *  on the device thread itself runs the host wait hook so the queue still drains. */
std::vector<uint32_t> read_display(const sys::GpuDisplay &display) {
    auto readback = std::make_shared<sys::GpuReadback>();
    readback->rect = display.source;
    sys::GpuCommand command;
    command.kind = sys::GpuCommand::Kind::Readback;
    command.target = display.target;
    command.rect = display.source;
    command.readback = readback;
    sys::GpuCommandList list;
    list.commands.push_back(std::move(command));
    sys::gpu_enqueue(std::move(list));
    std::unique_lock guard(readback->lock);
    while (!readback->ready.wait_for(guard, kReadbackPoll, [&] { return readback->done; })) {
        guard.unlock();
        sys::gpu_run_wait_hook();
        guard.lock();
    }
    return std::move(readback->pixels);
}

/** The soft presenter of a headless run of the real program. */
sys::SoftCanvasPresenter &headless_canvas() {
    static sys::SoftCanvasPresenter canvas;
    return canvas;
}

/** Replays the queued lists on the soft device when a reader waits on the device thread. */
void serve_headless() {
    (void)sys::gpu_service(headless_canvas().device());
}

/** The presenter of a headless run. A test that installed its own presenter keeps it, and the
 *  program gets the soft canvas with the wait hook that serves its device. */
sys::Presenter &headless_presenter() {
    if (auto *replacement = sys::replacement_presenter()) {
        return *replacement;
    }
    static const bool hooked = [] {
        sys::set_gpu_wait_hook(serve_headless);
        return true;
    }();
    (void)hooked;
    return headless_canvas();
}
} // namespace

bool capture(const char *path, Frame frame) {
    if (!path || !frame.valid()) {
        return false;
    }
    const std::vector<uint32_t> pixels = read_display(frame.display);
    const std::span<const uint32_t> px(pixels);
    const int w = frame.display.source.w, h = frame.display.source.h;
    FILE *f = std::fopen(path, "wb");
    if (!f) {
        return false;
    }
    static const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    (void)std::fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ihdr;
    put32(ihdr, static_cast<uint32_t>(w));
    put32(ihdr, static_cast<uint32_t>(h));
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk(f, "IHDR", ihdr);

    // RGB scanlines with filter zero, stored in deflate blocks of at most 65535 bytes.
    std::vector<uint8_t> raw;
    raw.reserve(size_t(w * 3 + 1) * size_t(h));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        for (uint32_t c : px.subspan(size_t(y) * size_t(w), size_t(w))) {
            raw.push_back(static_cast<uint8_t>(c));
            raw.push_back(static_cast<uint8_t>(c >> 8));
            raw.push_back(static_cast<uint8_t>(c >> 16));
        }
    }
    std::vector<uint8_t> z{0x78, 0x01};
    z.reserve(raw.size() + 6 + 5 * ((raw.size() + 65534) / 65535));
    size_t pos = 0;
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % 65521;
        b = (b + a) % 65521;
    }
    while (pos < raw.size()) {
        size_t n = std::min<size_t>(65535, raw.size() - pos);
        bool last = pos + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(static_cast<uint8_t>(n & 255));
        z.push_back(static_cast<uint8_t>(n >> 8));
        z.push_back(static_cast<uint8_t>(~n & 255));
        z.push_back(static_cast<uint8_t>((~n >> 8) & 255));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
                 raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
    }
    put32(z, (b << 16) | a);
    chunk(f, "IDAT", z);
    chunk(f, "IEND", {});
    bool failed = std::ferror(f);
    if (std::fclose(f) != 0 || failed) {
        return false;
    }
    ++count;
    return true;
}

/** Makes the soft presenter and its wait hook, so a read the raster thread waits on is served from
 *  the first guest field on. */
void open_headless() {
    (void)headless_presenter();
}

void submit(uint64_t vsync, Frame frame) {
    if (!frame.valid()) {
        return;
    }
    const auto &diag = dfs::sys::diagnostics();
    static uint32_t saved;
    if (!diag.capture_dir.empty() && diag.capture_every > 0 && vsync % diag.capture_every == 0 &&
        saved < diag.capture_max) {
        const char *dir = diag.capture_dir.c_str();
        char name[40];
        (void)std::snprintf(name, sizeof name, "frame_%06llu.png", (unsigned long long)vsync);
        const auto path = std::filesystem::path(dir) / name;
        if (capture(path.string().c_str(), frame)) {
            ++saved;
        } else {
            (void)std::fprintf(stderr, "Cannot capture %s\n", path.string().c_str());
        }
    }
    if (diag.headless) {
        // The headless presenter replays the queued lists on the soft device and keeps the picture.
        (void)headless_presenter().present(frame.display, sys::Presentation{}, nullptr);
        return;
    }
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    present(frame);
#endif
}
} // namespace dfs::renderer
