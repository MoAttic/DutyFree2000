// SPDX-License-Identifier: GPL-3.0-or-later
// The files of records in MISC.PAK as JSON, and back: pads, which the computer players walk by, the
// props of a level, the demos of the title screen, the built in maps of the map maker and the icons
// of the memory card.
//
// Every number of a file is in its JSON, so an unchanged one gives the bytes of the disc again. The
// counts are no members, since the lists say them. A pad file that counts more links than it holds
// also has links_past_end, the number of those that lie behind its end. Every call throws std::runtime_error for bytes
// that are no such file and for an edit that the game cannot take.
#pragma once
#include <cstdint>
#include <span>
#include <vector>

namespace df::level {

std::vector<uint8_t> open_pads(std::span<const uint8_t> disc);
std::vector<uint8_t> close_pads(std::span<const uint8_t> open);

std::vector<uint8_t> open_props(std::span<const uint8_t> disc);
std::vector<uint8_t> close_props(std::span<const uint8_t> open);

std::vector<uint8_t> open_demo(std::span<const uint8_t> disc);
std::vector<uint8_t> close_demo(std::span<const uint8_t> open);

std::vector<uint8_t> open_map(std::span<const uint8_t> disc);
std::vector<uint8_t> close_map(std::span<const uint8_t> open);

std::vector<uint8_t> open_icon(std::span<const uint8_t> disc);
std::vector<uint8_t> close_icon(std::span<const uint8_t> open);

} // namespace df::level
