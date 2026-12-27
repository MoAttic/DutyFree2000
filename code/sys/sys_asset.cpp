// SPDX-License-Identifier: GPL-3.0-or-later
// The check of an asset path. The opens that follow it are in sys_disk.cpp.
#include "sys_asset.h"

namespace dfs::sys {
bool valid_asset_path(std::string_view path) {
    // A backslash, a colon and a zero byte, which the array holds before its own terminator.
    static constexpr char forbidden[] = "\\:\0";
    if (path.find_first_of(forbidden, 0, sizeof forbidden - 1) != path.npos) {
        return false;
    }
    for (;;) {
        const auto slash = path.find('/');
        const auto part = path.substr(0, slash);
        if (part.empty() || part == "." || part == "..") {
            return false;
        }
        if (slash == path.npos) {
            return true;
        }
        path.remove_prefix(slash + 1);
    }
}

} // namespace dfs::sys
