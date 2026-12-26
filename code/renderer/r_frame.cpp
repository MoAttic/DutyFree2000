// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_public.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_headless.h"
#include "sys/sys_presenter.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <vector>
extern "C" {
#include <motech/text.h>
}

namespace dfs::renderer {
/** A frame names a target on the GPU and holds pixels in both its source and its size. */
bool Frame::valid() const {
    const bool shown =
        display.target != MOTECH_GPU_NO_NAME && display.source.w > 0 && display.source.h > 0;
    return shown && size.w > 0 && size.h > 0;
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

/** Writes every byte and answers false on a short write. */
[[nodiscard]] bool put_all(FILE *file, const void *data, size_t size) {
    return std::fwrite(data, 1, size, file) == size;
}

/** Writes one PNG chunk: its length, its type, its data and the CRC of type and data. False when
 *  the file refuses a part of it. */
[[nodiscard]] bool chunk(FILE *file, const char (&type)[kChunkTypeChars + 1],
                         const std::vector<uint8_t> &data) {
    std::vector<uint8_t> header;
    put32(header, uint32_t(data.size()));
    header.insert(header.end(), type, type + kChunkTypeChars);
    auto crc = crc32_update(0, std::span(header).subspan(sizeof(uint32_t)));
    if (!put_all(file, header.data(), header.size())) {
        return false;
    }
    if (!data.empty() && !put_all(file, data.data(), data.size())) {
        return false;
    }
    header.clear();
    put32(header, crc32_update(crc, data));
    return put_all(file, header.data(), header.size());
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

/** Writes the pixels as a PNG of RGB scanlines in stored deflate blocks. False on a failed
 *  write. */
[[nodiscard]] bool write_png(FILE *f, std::span<const uint32_t> pixels, int w, int h) {
    std::vector<uint8_t> ihdr;
    put32(ihdr, static_cast<uint32_t>(w));
    put32(ihdr, static_cast<uint32_t>(h));
    ihdr.insert(ihdr.end(), kIhdrTail.begin(), kIhdrTail.end());
    const bool opened =
        put_all(f, kPngSignature.data(), kPngSignature.size()) && chunk(f, "IHDR", ihdr);
    return opened && chunk(f, "IDAT", zlib_stored(rgb_scanlines(pixels, w, h))) &&
           chunk(f, "IEND", {});
}
} // namespace

static uint64_t count;
uint64_t captured() {
    return count;
}

namespace {
/** The display of a headless run of the real program. */
sys::HeadlessPresenter &headless_display() {
    static sys::HeadlessPresenter display;
    return display;
}

/** Replays the queued lists on the soft device when a reader waits on the device thread. */
void serve_headless() {
    (void)sys::gpu_service(headless_display().device());
}

/** The presenter of a headless run. A test that installed its own presenter keeps it, and the
 *  program gets the headless one with the wait hook that serves its device. */
sys::Presenter &headless_presenter() {
    if (auto *replacement = sys::replacement_presenter()) {
        return *replacement;
    }
    static const bool hooked = [] {
        sys::set_gpu_wait_hook(serve_headless);
        return true;
    }();
    (void)hooked;
    return headless_display();
}
} // namespace

bool capture(const char *path, Frame frame) {
    if (!path || !frame.valid()) {
        return false;
    }
    // This is the thread of the host, so the wait also serves the device.
    const std::vector<uint32_t> pixels =
        sys::gpu_readback(frame.display.target, frame.display.source, sys::GpuWait::Serve);
    FILE *f = std::fopen(path, "wb");
    if (!f) {
        return false;
    }
    const bool written = write_png(f, pixels, frame.display.source.w, frame.display.source.h);
    if (std::fclose(f) != 0 || !written) {
        return false;
    }
    ++count;
    return true;
}

/** Makes the headless presenter and its wait hook, so a read the raster thread waits on is served
 * from the first guest field on. */
void open_headless() {
    (void)headless_presenter();
}

void submit(uint64_t vsync, Frame frame) {
    if (!frame.valid()) {
        return;
    }
    const auto &diag = dfs::sys::diagnostics();
    static uint32_t saved;
    // A late host does not show every field, so the capture takes the first field shown in each
    // interval of capture_every fields. served is the last interval it took.
    static uint64_t served;
    const uint64_t interval = diag.capture_every > 0 ? vsync / diag.capture_every : 0;
    if (!diag.capture_dir.empty() && interval != served && saved < diag.capture_max) {
        served = interval;
        const char *dir = diag.capture_dir.c_str();
        char name[kCaptureNameChars];
        const bool named = motech_text_format(name, sizeof name, "frame_%06llu.png",
                                              (unsigned long long)vsync) == MOTECH_OK;
        const auto path = std::filesystem::path(dir) / (named ? name : "");
        if (named && capture(path.string().c_str(), frame)) {
            ++saved;
        } else {
            dfs_write_text(stderr, "Cannot capture %s\n", path.string().c_str());
        }
    }
    if (diag.headless) {
        (void)headless_presenter().present(frame.display, sys::Presentation{}, nullptr);
        return;
    }
#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
    present(frame);
#endif
}
} // namespace dfs::renderer
