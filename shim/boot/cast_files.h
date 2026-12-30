// SPDX-License-Identifier: GPL-3.0-or-later
// Makes the files that the game asks for when a character of a pack stands in a blank row of its
// character table. A match reads the model of a row and its numbered textures. Character Select
// reads a model of its own with the pictures inside.
#pragma once
#include "level/body_fit.h"
#include "qcommon/com_cast.h"
#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace dfs::cast {

/** The rows of the character table that no character of the disc has, in all three editions. */
inline constexpr std::array<uint32_t, 13> kBlankRows = {25, 39, 59, 65, 66, 67, 68,
                                                        73, 74, 75, 76, 77, 78};
/** The first and the last number of a texture that no file of the disc has. */
inline constexpr uint32_t kFirstTexture = 2480, kLastTexture = 4999;

/** Files by the name that the packs of the disc would use. */
using Files = std::map<std::string, std::vector<uint8_t>, std::less<>>;

/** The name of the model of a row in a match. */
std::string match_model(uint32_t row);
/** The name of the model of a row on Character Select. */
std::string select_model(uint32_t row);

/** Makes files for one character after the other. */
class FileMaker {
  public:
    /** Takes the places where the bones of a body rest. */
    explicit FileMaker(const df::level::BodyRest &rest) : rest_(rest) {}
    /**
     * Adds the files of a character for a row. Throws std::runtime_error with the reason when the
     * character does not fit the game, and adds none of them then.
     */
    void add(const CastMember &member, uint32_t row);
    /** The files of every character so far. */
    const Files &files() const {
        return files_;
    }

  private:
    df::level::BodyRest rest_;
    uint32_t next_texture_ = kFirstTexture;
    Files files_;
};

} // namespace dfs::cast
