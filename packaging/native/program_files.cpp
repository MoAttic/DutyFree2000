// SPDX-License-Identifier: GPL-3.0-or-later
// The program files the setup writes: the game, its uninstaller and the package texts.
#include "assets.inc"
#include "install.h"
#include <cstdint>
extern "C" {
#include <shimmy/paths.h>
}
#include <stdexcept>

namespace installer {

void write_runtime(const fs::path &binary, const char *first, const char *last) {
    auto game = output(binary);
    game->write(first, static_cast<std::streamsize>(reinterpret_cast<std::uintptr_t>(last) -
                                                    reinterpret_cast<std::uintptr_t>(first)));
    game->flush();
    *output(binary.parent_path() / "version.txt") << DF_INSTALLER_VERSION << '\n';
}

void write_bundled_files(const fs::path &root) {
#ifdef _WIN32
    auto path = root / "Uninstall.exe";
#else
    auto path = root / "uninstall-dutyfree2000";
#endif
    char self[SHIMMY_PATHS_MAX]{};
    if (!shimmy_paths_binary_path(self, sizeof self)) {
        throw std::runtime_error("Cannot locate setup.");
    }
    df::host::copy_file(self, path);
    *output(root / "version.txt") << DF_INSTALLER_VERSION << '\n';
    auto r = output(root / "README.txt");
    r->write(reinterpret_cast<const char *>(kReadmeBytes), sizeof kReadmeBytes);
    r->flush();
    auto l = output(root / "LICENSE");
    l->write(reinterpret_cast<const char *>(kLicenseBytes), sizeof kLicenseBytes);
    l->flush();
    auto n = output(root / "THIRD_PARTY.txt");
    n->write(reinterpret_cast<const char *>(kNoticeBytes), sizeof kNoticeBytes);
    n->flush();
}

} // namespace installer
