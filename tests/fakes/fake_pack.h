// SPDX-License-Identifier: GPL-3.0-or-later
// Writes a pack onto the fake disk through the same calls as the setup does.
#pragma once
#include "fake_disk.h"
#include "qcommon/com_pack.h"
#include <memory>

namespace dfs::test {
/** Holds the manifest text until it is flushed to the fake disk. */
struct PackStream {
    std::filesystem::path file;
    std::string text;
    /** Takes more of the text. */
    PackStream &operator<<(const std::string &more) {
        text += more;
        return *this;
    }
    /** Replaces the file of the fake disk. */
    void flush() {
        fake_disk().put(file, text);
    }
};

/** Writes pack.json and the standard directories of a pack onto the fake disk. */
inline void put_pack(const std::filesystem::path &root, std::string_view edition,
                     std::string_view sha256) {
    dfs::write_pack(
        root, edition, sha256,
        [](const std::filesystem::path &dir) { fake_disk().make_folders(dir); },
        [](const std::filesystem::path &file) {
            return std::make_unique<PackStream>(PackStream{file, {}});
        });
}
} // namespace dfs::test
