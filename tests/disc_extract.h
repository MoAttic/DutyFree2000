// SPDX-License-Identifier: GPL-3.0-or-later
// The shared disc data of a real disc, made with the extractor the game itself uses.
#pragma once
#include "disc_run.h"
#include "install.h"
#include <cstdlib>
#include <filesystem>
#include <string>

namespace dfs::test {
/** The shared read only data folder of a disc image below the scratch folder. Only the first run
 *  of an edition extracts. */
inline std::filesystem::path disc_data(const std::filesystem::path &scratch,
                                       const std::filesystem::path &disc) {
    const std::string edition = installer::validate_disc(disc);
    return shared_disc_data(
        scratch / kDiscDataFolder, edition, DF_PACK_SCHEMA_VERSION,
        [&](const std::filesystem::path &pack) { installer::extract(disc, pack, {}, edition); });
}

/** The XDG_DATA_DIRS of this process, or the folders the XDG rules give when it is unset. */
inline std::string host_data_dirs() {
    const char *dirs = std::getenv("XDG_DATA_DIRS");
    return dirs && *dirs ? dirs : "/usr/local/share:/usr/share";
}
} // namespace dfs::test
