// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/install.h"
#include <cstdint>
#include <memory>
#include <shimmy/payload.h>
#include <stdexcept>

// The assembler names are spelled out because 32 bit Windows adds an underscore to a C name, and
// the linker defines these two without it.
extern "C" {
extern const uint8_t
    _binary_dutyfree2000_exe_gz_start[] __asm__("_binary_dutyfree2000_exe_gz_start");
extern const uint8_t _binary_dutyfree2000_exe_gz_end[] __asm__("_binary_dutyfree2000_exe_gz_end");
}

namespace {
// The unpacked game is never larger than this, and a damaged stream cannot ask for more.
constexpr size_t kMaxRuntimeBytes = size_t{1} << 30;
} // namespace

void installer::install_runtime(const fs::path &stage, const fs::path &) {
    uint8_t *raw = nullptr;
    size_t size = 0;
    const auto status = shimmy_payload_decompress(
        _binary_dutyfree2000_exe_gz_start,
        static_cast<size_t>(_binary_dutyfree2000_exe_gz_end - _binary_dutyfree2000_exe_gz_start),
        kMaxRuntimeBytes, &raw, &size);
    if (status != SHIMMY_PAYLOAD_OK) {
        throw std::runtime_error(std::string("The installer is damaged (") +
                                 shimmy_payload_status_string(status) +
                                 "). Re-download the installer.");
    }
    std::unique_ptr<uint8_t, decltype(&shimmy_payload_free)> game(raw, &shimmy_payload_free);
    const char *first = reinterpret_cast<const char *>(game.get());
    write_runtime(stage / "dutyfree2000.exe", first, first + size);
}
