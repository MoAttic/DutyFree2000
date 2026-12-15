// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>

namespace installer {
struct ShortcutOptions {
    bool start_menu = true;
    bool desktop = true;

    template <typename Save> void each(Save save) const {
        if (start_menu) save(true, std::filesystem::path("DutyFree2000") / "DutyFree2000.lnk");
        if (desktop) save(false, std::filesystem::path("DutyFree2000.lnk"));
    }
};
} // namespace installer
