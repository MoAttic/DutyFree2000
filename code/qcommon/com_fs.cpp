// SPDX-License-Identifier: GPL-3.0-or-later
// The small settings file store of the engine. Asset reads live in code/sys.
#include "com_public.h"

namespace dfs {
namespace {
/** True for a file name with no directory part, no dot component and no zero byte. */
bool leaf(const std::filesystem::path &name) {
    return !name.empty() && !name.has_parent_path() && name != "." && name != ".." &&
           name.native().find(std::filesystem::path::value_type{}) == std::string::npos;
}
} // namespace

sys::Read Files::load(const std::filesystem::path &name, std::string &out) const {
    if (!leaf(name)) {
        return sys::Read::error;
    }
    return sys::read_file(root / name, out);
}

bool Files::save(const std::filesystem::path &name, std::string_view bytes) const {
    return leaf(name) && sys::write_atomic(root / name, bytes);
}
} // namespace dfs
