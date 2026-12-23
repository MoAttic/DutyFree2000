// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_presenter.h"
#include "sys/sys_soft_canvas.h"
#include <algorithm>
#include <array>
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
/** The reflected CRC-32 polynomial that PNG chunks use. */
constexpr uint32_t kCrcPolynomial = 0xEDB88320u;
/** How many entries the CRC lookup table holds, one for each byte value. */
constexpr uint32_t kCrcTableEntries = 256;
/** How many bits one byte holds. */
constexpr int kBitsPerByte = 8;
/** How many bits one 16 bit half word holds. */
constexpr int kHalfWordBits = 16;
/** How many bits one 32 bit word holds. */
constexpr int kWordBits = 32;
/** The mask that keeps the low byte of a value. */
constexpr uint32_t kByteMask = 255;
/** How many characters a chunk type has. */
constexpr size_t kChunkTypeChars = 4;
/** How many bytes one RGB pixel takes. */
constexpr size_t kBytesPerRgbPixel = 3;
/** The Adler-32 modulus, the largest prime under 65536. */
constexpr uint32_t kAdlerModulus = 65521;
/** The most bytes a stored deflate block holds. */
constexpr size_t kStoredBlockMax = 65535;
/** The bytes that lead a stored block: the final flag, the length and its complement. */
constexpr size_t kStoredBlockHeaderBytes = 5;
/** The bytes a zlib stream adds around its blocks: the two header bytes and the Adler-32. */
constexpr size_t kZlibWrapperBytes = 6;
/** How many characters the name of a capture file may take. */
constexpr size_t kCaptureNameChars = 40;
/** The bit depth of one PNG channel. */
constexpr uint8_t kPngBitDepth = 8;
/** The eight bytes that open every PNG file. */
constexpr std::array<uint8_t, 8> kPngSignature = {137, 80, 78, 71, 13, 10, 26, 10};
/** The IHDR fields after the size: bit depth, truecolor, deflate, no filter, no interlace. */
constexpr std::array<uint8_t, 5> kIhdrTail = {kPngBitDepth, 2, 0, 0, 0};
/** The zlib header of a deflate stream with the fastest setting. */
constexpr std::array<uint8_t, 2> kZlibHeader = {0x78, 0x01};

/** The CRC-32 lookup table, built once at compile time. */
constexpr auto crc_table = [] {
    std::array<uint32_t, kCrcTableEntries> table{};
    for (uint32_t i = 0; i < table.size(); ++i) {
        uint32_t c = i;
        for (int bit = 0; bit < kBitsPerByte; ++bit) {
            c = c & 1 ? kCrcPolynomial ^ (c >> 1) : c >> 1;
        }
        table[i] = c;
    }
    return table;
}();

/** Folds bytes into a running CRC-32. */
uint32_t crc32_update(uint32_t crc, std::span<const uint8_t> data) {
    crc = ~crc;
    for (auto byte : data) {
        crc = crc_table[(crc ^ byte) & kByteMask] ^ (crc >> kBitsPerByte);
    }
    return ~crc;
}

/** Appends a 32 bit value most significant byte first. */
void put32(std::vector<uint8_t> &out, uint32_t value) {
    for (int shift = kWordBits - kBitsPerByte; shift >= 0; shift -= kBitsPerByte) {
        out.push_back(static_cast<uint8_t>(value >> shift));
    }
}

/** Writes one PNG chunk: its length, its type, its data and the CRC of type and data. */
void chunk(FILE *file, const char (&type)[kChunkTypeChars + 1], const std::vector<uint8_t> &data) {
    std::vector<uint8_t> header;
    put32(header, uint32_t(data.size()));
    header.insert(header.end(), type, type + kChunkTypeChars);
    auto crc = crc32_update(0, std::span(header).subspan(sizeof(uint32_t)));
    // A failed write sets the stream error, which capture reads before it closes the file.
    (void)std::fwrite(header.data(), 1, header.size(), file);
    if (!data.empty()) {
        (void)std::fwrite(data.data(), 1, data.size(), file);
    }
    header.clear();
    put32(header, crc32_update(crc, data));
    (void)std::fwrite(header.data(), 1, header.size(), file);
}

/** Takes the byte of a value that sits shift bits up. */
uint8_t byte_of(size_t value, int shift) {
    return static_cast<uint8_t>((value >> shift) & kByteMask);
}

/** Packs the pixels as RGB scanlines, each led by the filter byte zero. */
std::vector<uint8_t> rgb_scanlines(std::span<const uint32_t> pixels, int w, int h) {
    std::vector<uint8_t> raw;
    raw.reserve((size_t(w) * kBytesPerRgbPixel + 1) * size_t(h));
    for (int y = 0; y < h; ++y) {
        raw.push_back(0);
        for (uint32_t c : pixels.subspan(size_t(y) * size_t(w), size_t(w))) {
            raw.push_back(static_cast<uint8_t>(c));
            raw.push_back(static_cast<uint8_t>(c >> kBitsPerByte));
            raw.push_back(static_cast<uint8_t>(c >> (2 * kBitsPerByte)));
        }
    }
    return raw;
}

/** Computes the Adler-32 checksum that ends a zlib stream. */
uint32_t adler32(std::span<const uint8_t> raw) {
    uint32_t a = 1, b = 0;
    for (uint8_t v : raw) {
        a = (a + v) % kAdlerModulus;
        b = (b + a) % kAdlerModulus;
    }
    return (b << kHalfWordBits) | a;
}

/** Wraps bytes in a zlib stream of stored deflate blocks, each at most 65535 bytes. */
std::vector<uint8_t> zlib_stored(std::span<const uint8_t> raw) {
    std::vector<uint8_t> z(kZlibHeader.begin(), kZlibHeader.end());
    z.reserve(raw.size() + kZlibWrapperBytes +
              kStoredBlockHeaderBytes * ((raw.size() + kStoredBlockMax - 1) / kStoredBlockMax));
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t n = std::min<size_t>(kStoredBlockMax, raw.size() - pos);
        const bool last = pos + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(byte_of(n, 0));
        z.push_back(byte_of(n, kBitsPerByte));
        z.push_back(byte_of(~n, 0));
        z.push_back(byte_of(~n, kBitsPerByte));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
                 raw.begin() + static_cast<std::ptrdiff_t>(pos + n));
        pos += n;
    }
    put32(z, adler32(raw));
    return z;
}

/** Writes the pixels as a PNG of RGB scanlines in stored deflate blocks. */
void write_png(FILE *f, std::span<const uint32_t> pixels, int w, int h) {
    (void)std::fwrite(kPngSignature.data(), 1, kPngSignature.size(), f);
    std::vector<uint8_t> ihdr;
    put32(ihdr, static_cast<uint32_t>(w));
    put32(ihdr, static_cast<uint32_t>(h));
    ihdr.insert(ihdr.end(), kIhdrTail.begin(), kIhdrTail.end());
    chunk(f, "IHDR", ihdr);
    chunk(f, "IDAT", zlib_stored(rgb_scanlines(pixels, w, h)));
    chunk(f, "IEND", {});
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
    FILE *f = std::fopen(path, "wb");
    if (!f) {
        return false;
    }
    write_png(f, pixels, frame.display.source.w, frame.display.source.h);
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
        char name[kCaptureNameChars];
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
