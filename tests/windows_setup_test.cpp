// SPDX-License-Identifier: GPL-3.0-or-later
// The Windows install step: the packed game is unpacked beside the edition. The host files are held
// in memory and Shimmy's unpacker is faked. The editions are synthetic.
#include "dfs_check.h"
#include "fakes/fake_host.h"
#include "install.h"
#include <cstdlib>
#include <cstring>
extern "C" {
#include <shimmy/paths.h>
#include <shimmy/payload.h>
}
#include <string>

using df::host::fake_disk;

// The linker defines these from the embedded game. The pair brackets one short text.
asm(".section .rodata\n"
    ".globl _binary_dutyfree2000_exe_gz_start\n_binary_dutyfree2000_exe_gz_start:\n"
    ".ascii \"PACKED\"\n"
    ".globl _binary_dutyfree2000_exe_gz_end\n_binary_dutyfree2000_exe_gz_end:\n"
    ".previous\n");

namespace {

ShimmyPayloadStatus g_payload = SHIMMY_PAYLOAD_OK;

/** The message of a refused install step, or an empty text. */
std::string step() {
    try {
        installer::install_runtime("/stage");
    } catch (const std::exception &e) {
        return e.what();
    }
    return {};
}

void the_packed_game_is_unpacked_into_the_stage() {
    fake_disk().make_folder("/stage");
    CHECK(step().empty());
    CHECK(fake_disk().text("/stage/dutyfree2000.exe") == "unpacked PACKED");
    CHECK(fake_disk().text("/stage/version.txt") == "0.1.0-beta.2\n");
}

void a_damaged_installer_writes_no_game() {
    fake_disk().clear();
    fake_disk().make_folder("/stage");
    g_payload = SHIMMY_PAYLOAD_ERR_CHECKSUM;
    CHECK(step() == "The installer is damaged (checksum). Re-download the installer.");
    CHECK(fake_disk().files.empty());
}

} // namespace

extern "C" {
bool shimmy_paths_binary_path(char *, size_t) {
    return false;
}
ShimmyPayloadStatus shimmy_payload_decompress(const uint8_t *packed, size_t size, size_t,
                                              uint8_t **out, size_t *out_size) {
    if (g_payload != SHIMMY_PAYLOAD_OK)
        return g_payload;
    const std::string bytes = "unpacked " + std::string(packed, packed + size);
    *out = static_cast<uint8_t *>(std::malloc(bytes.size()));
    if (!*out)
        return SHIMMY_PAYLOAD_ERR_NOMEM;
    std::memcpy(*out, bytes.data(), bytes.size());
    *out_size = bytes.size();
    return SHIMMY_PAYLOAD_OK;
}
void shimmy_payload_free(void *p) {
    std::free(p);
}
const char *shimmy_payload_status_string(ShimmyPayloadStatus) {
    return "checksum";
}
}

int main() {
    test_begin();
    the_packed_game_is_unpacked_into_the_stage();
    a_damaged_installer_writes_no_game();
    return test_finish();
}
