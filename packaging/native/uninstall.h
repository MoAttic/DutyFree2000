// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <filesystem>
#include <string>

namespace installer {
namespace fs = std::filesystem;
inline constexpr const char *saves[] = {"memcards", "options.cfg", "settings.json", "video.cfg",
                                        "mods",     "settings",    "user"};

} // namespace installer
