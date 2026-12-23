// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string_view>

namespace dfs::sys {
/** An open asset file that closes itself. Null means the asset is absent. */
using Asset = std::unique_ptr<std::FILE, int (*)(std::FILE *)>;
/** True for a relative path of plain components with no dot, no dot dot and no separator tricks. */
bool valid_asset_path(std::string_view path);
/** Opens a file under a root without following links. Missing files return null. Unsafe paths and
 * I/O errors throw. */
Asset open_asset(const std::filesystem::path &root, std::string_view path);
} // namespace dfs::sys
