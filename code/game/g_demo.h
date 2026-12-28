// SPDX-License-Identifier: GPL-3.0-or-later
// The demo recording format of the game. A 112 byte match header, whose first word is the number
// of players, is followed by one 26 byte record per player per tick. All values are little endian.
// Playback seeds the random generator with 1 and ends at the first record whose seed word differs
// from the state of the generator.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace dfs::demo {
/** Bytes of the match header, which is the parameters of the recorded match. */
inline constexpr size_t kHeaderBytes = 112;
/** Bytes of the record of one player in one tick. */
inline constexpr size_t kRecordBytes = 26;
/** The players a match can record. */
inline constexpr uint32_t kMaxPlayers = 4;
/** The seed playback gives the random generator. */
inline constexpr uint32_t kSeed = 1;
/** Where the look word sits in a record. */
inline constexpr size_t kLookOffset = 22;
/** Stick axes of one record. */
inline constexpr size_t kAxes = 4;
/** The most bytes of a demo file. */
inline constexpr size_t kMaxFileBytes = size_t(4) << 20;

/** The input of one player in one tick, with the low word of the generator state after it. */
struct Record {
    uint8_t tickframes = 0, updateframes = 0;
    uint32_t gameframe = 0;
    uint16_t oldbuts = 0, buts = 0, newbuts = 0, relbuts = 0;
    std::array<uint8_t, kAxes> axes{};
    uint32_t seed = 0;
    uint32_t look = 0; /**< The turn of the view by the mouse. The guest skips this word. */
    bool operator==(const Record &) const = default;
};

/** A whole recording: the header and the records in file order. */
struct Demo {
    std::array<uint8_t, kHeaderBytes> header{};
    std::vector<Record> records;
    /** The player count, which is the first word of the header. */
    uint32_t players() const;
    bool operator==(const Demo &) const = default;
};

/** Writes a recording as the bytes of a demo file. */
std::string serialize(const Demo &demo);
/** Reads the bytes of a demo file. Throws std::invalid_argument when the size is above the limit,
 *  the header is short, the player count is not 1 to 4 or a tick is cut off. */
Demo parse(std::string_view bytes);
} // namespace dfs::demo
