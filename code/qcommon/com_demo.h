// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "com_mod.h"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs {
/**
 * The demo files a launch adds to the disc: game/demos/ of the selected mod and the demos folder of
 * the user. A file is named by the edition and a number of two digits, such as demo08.raw. A mod
 * file wins over a user file, and both win over the disc.
 */
class DemoLibrary {
  public:
    /** The last demo number of the disc and the last number a file can name. */
    static constexpr uint32_t kDiscDemos = 7, kLastNumber = 99;
    /** The stem is demo, or paldemo for the European edition. Scans both places once. */
    DemoLibrary(std::string stem, std::filesystem::path user_dir, std::optional<ModPack> mod);
    /** The file name of a demo number. */
    std::string file_name(uint32_t number) const;
    /** The sorted numbers that have a mod or user file. */
    const std::vector<uint32_t> &found() const {
        return found_;
    }
    /** The attract list: the disc numbers and every found number, sorted. */
    std::vector<uint32_t> cycle() const;
    /** The bytes of the winning file of a found number, or nothing for the disc. Throws when the
     *  file is larger than a demo can be or cannot be read. */
    std::optional<std::string> read(uint32_t number) const;

  private:
    /** The number a file name stands for, or zero. */
    uint32_t number_of(std::string_view name) const;
    std::string stem_;
    std::filesystem::path user_dir_;
    std::optional<ModPack> mod_;
    std::vector<uint32_t> found_;
};
} // namespace dfs
