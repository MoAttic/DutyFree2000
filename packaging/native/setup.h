// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "install.h"
#ifdef DF_GUI_INSTALLER
#include "installer_version.h"
#include "wizard.h"
#include "editions.h"
#include "uninstall.h"
#include <cstdint>

extern "C" {
extern const char _binary_dutyfree2000_title_png_start[], _binary_dutyfree2000_title_png_end[];
}

namespace installer {
const auto title_size = reinterpret_cast<std::uintptr_t>(_binary_dutyfree2000_title_png_end) -
                        reinterpret_cast<std::uintptr_t>(_binary_dutyfree2000_title_png_start);

struct Setup {
    installer::Wizard wizard;
    fs::path source, dest;
    installer::Notice notice;

    std::string edition_name() const {
        for (const auto &v : versions)
            if (wizard.edition == v.key) return v.name;
        return {};
    }

    void choose_target() {
        if (fs::exists(dest) && !fs::is_directory(dest))
            throw std::runtime_error("Install path is a file. Choose a folder.");
#ifdef _WIN32
        constexpr auto binary = "dutyfree2000.exe";
#else
        constexpr auto binary = "dutyfree2000";
#endif
        if (dest.is_absolute()) dest = dest.lexically_normal();
        auto detected = dest.is_absolute() ? installer::detect(dest, versions, binary, DF_INSTALLER_VERSION)
                                           : installer::Notice{};
        wizard.target(dest, !detected.text.empty());
        if (wizard.error.empty()) notice = detected;
    }
};

} // namespace installer
#endif
