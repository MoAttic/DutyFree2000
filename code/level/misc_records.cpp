// SPDX-License-Identifier: GPL-3.0-or-later
#include "misc_records.h"
#include "bytes.h"
#include "record_json.h"
#include <array>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace df::level {
namespace {
/** The members that hold lists. */
constexpr const char *kPads = "pads", *kLinks = "links", *kProps = "props", *kFrames = "frames",
                     *kFrameNames = "frame_names", *kTiles = "tiles", *kItems = "items";
/** Other members. */
constexpr const char *kRevision = "revision", *kMatch = "match", *kName = "name",
                     *kDescription = "description", *kModes = "modes", *kEnd = "end",
                     *kFlags = "flags", *kSpare = "spare";
/** The links that a pad file counts behind its last byte. Only a file that has some names them. */
constexpr const char *kPastEnd = "links_past_end";
/** The numbers of a place, the team numbers and bot skills of a match, its teams, and the bytes
 * that fill up its settings. */
constexpr size_t kAxes = 3, kTeamSlots = 33, kSkillSlots = 15, kTeams = 5, kFillBytes = 3;
/** The bytes that name the corner of a tile: x, level, z and turns. */
constexpr size_t kCornerBytes = 4;

/** A pad. Links and the setup of a level name it by its id. */
constexpr std::array kPad{Member{"id", Cell::Signed32},           Member{kFlags, Cell::Unsigned32},
                          Member{"hall", Cell::Signed16},         Member{"room", Cell::Signed16},
                          Member{"position", Cell::Float, kAxes}, Member{"heading", Cell::Float}};
/** A link of two pads, by their ids. */
constexpr std::array kLink{Member{kFlags, Cell::Unsigned32}, Member{"from", Cell::Signed32},
                           Member{"to", Cell::Signed32}, Member{"cost", Cell::Float},
                           Member{kSpare, Cell::Unsigned32}};
/** The most pads and links of a level. The game stops when a level has more. */
constexpr size_t kMostPads = 2400, kMostLinks = 4400;

/** A prop that stands in a level. */
constexpr std::array kProp{Member{"id", Cell::Signed32}, Member{"prop", Cell::Signed32},
                           Member{"position", Cell::Float, kAxes}, Member{"heading", Cell::Float}};

/** The settings of the match that a demo shows. */
constexpr std::array kMatchSettings{Member{"players", Cell::Signed32},
                                    Member{"local_players", Cell::Signed32},
                                    Member{"bots", Cell::Signed32},
                                    Member{"team_count", Cell::Signed32},
                                    Member{"teams", Cell::Unsigned8, kTeamSlots},
                                    Member{"bot_skills", Cell::Unsigned8, kSkillSlots},
                                    Member{"level", Cell::Signed32},
                                    Member{"challenge", Cell::Signed32},
                                    Member{"game_type", Cell::Signed32},
                                    Member{"difficulty", Cell::Signed32},
                                    Member{kFlags, Cell::Unsigned32},
                                    Member{"time_warned", Cell::Unsigned32},
                                    Member{"time_limit", Cell::Signed32},
                                    Member{"kill_limit", Cell::Signed32},
                                    Member{"score_limit", Cell::Signed32},
                                    Member{"active_teams", Cell::Unsigned8, kTeams},
                                    Member{kSpare, Cell::Unsigned8, kFillBytes},
                                    Member{"skill_total", Cell::Signed32}};
/** What one player holds in one frame of a demo. The game ends the demo when its random numbers
 *  are not at the seed. */
constexpr std::array kFrame{
    Member{"ticks", Cell::Unsigned8},     Member{"updates", Cell::Unsigned8},
    Member{"frame", Cell::Unsigned32},    Member{"held_before", Cell::Unsigned16},
    Member{"held", Cell::Unsigned16},     Member{"pressed", Cell::Unsigned16},
    Member{"released", Cell::Unsigned16}, Member{"stick_0", Cell::Unsigned8},
    Member{"stick_1", Cell::Unsigned8},   Member{"stick_2", Cell::Unsigned8},
    Member{"stick_3", Cell::Unsigned8},   Member{"seed", Cell::Unsigned32},
    Member{kSpare, Cell::Unsigned32}};

/** A map of the map maker: a chunk that opens it, one with its settings, one with its tiles when it
 *  has any, and one that ends it. Each starts with its tag and its size. */
constexpr uint32_t kMapTag = 0x1324626, kMapVersion = 114, kSettingsTag = 0x1324627,
                   kTilesTag = 0x1324628, kEndTag = 0x1324629;
constexpr size_t kMapName = 32, kMapDescription = 128, kSettingsBytes = 172;
/** The most bytes of a map that the game has room for. */
constexpr size_t kMostMapBytes = 8188;
constexpr std::array kMapLook{Member{"tile_set", Cell::Unsigned16},
                              Member{"tune", Cell::Unsigned16}};
/** A tile, in two parts around the count of the items on it. */
constexpr std::array kTileHead{Member{"type", Cell::Signed32},
                               Member{"corner", Cell::Unsigned8, kCornerBytes},
                               Member{"seals", Cell::Unsigned16}};
constexpr std::array kTileTail{Member{"light", Cell::Unsigned32},
                               Member{"light_type", Cell::Unsigned8},
                               Member{"light_phase", Cell::Unsigned8},
                               Member{kSpare, Cell::Unsigned16},
                               Member{"x", Cell::Signed32},
                               Member{"level", Cell::Signed32},
                               Member{"z", Cell::Signed32},
                               Member{"turns", Cell::Signed32}};
constexpr std::array kItem{Member{"item", Cell::Signed16}, Member{"pad", Cell::Unsigned16}};

/** The list of a member, which may hold at most this many. */
const Record &short_list(const Record &file, const char *name, size_t most) {
    const Record &list = list_of(file, name);
    if (list.size() > most) {
        throw std::runtime_error("The game has room for " + std::to_string(most) + " " + name);
    }
    return list;
}

/** The links that the count of a pad file says beyond those of its list. */
uint32_t links_past_end(const Record &file, size_t held) {
    if (!file.contains(kPastEnd)) {
        return 0;
    }
    const Record &past = file.at(kPastEnd);
    const bool whole = past.is_number_unsigned();
    const uint64_t count = whole ? past.get<uint64_t>() : 0;
    if (count == 0 || count > kMostLinks - held) {
        throw std::runtime_error("The number " + past.dump() + " does not fit " + kPastEnd);
    }
    return static_cast<uint32_t>(count);
}

/** Appends the count of a list. */
void put_count(std::vector<uint8_t> &out, const Record &list) {
    append(out, static_cast<uint32_t>(list.size()));
}

/** The members of an object that a part names. */
Record split_off(const Record &record, std::span<const Member> members) {
    Record part = Record::object();
    for (const Member &member : members) {
        part[member.name] = part_of(record, member.name);
    }
    return part;
}

/** Takes the start of a chunk and returns its size. */
uint32_t take_chunk(std::span<const uint8_t> &rest, uint32_t tag) {
    if (take_number(rest) != tag) {
        throw std::runtime_error("The file is no map of the map maker");
    }
    return take_number(rest);
}

/** Takes one tile with its items. */
Record take_tile(std::span<const uint8_t> &rest) {
    Record tile = take_record(rest, kTileHead);
    const uint32_t items = take_number(rest, sizeof(uint16_t));
    tile.update(take_record(rest, kTileTail));
    tile[kItems] = take_records(rest, items, kItem);
    return tile;
}

/** Appends one tile with its items. */
void put_tile(std::vector<uint8_t> &out, const Record &tile) {
    const Record &items = short_list(tile, kItems, UINT16_MAX);
    put_record(out, split_off(tile, kTileHead), kTileHead);
    append(out, static_cast<uint32_t>(items.size()), sizeof(uint16_t));
    put_record(out, split_off(tile, kTileTail), kTileTail);
    put_records(out, items, kItem);
    if (tile.size() != kTileHead.size() + kTileTail.size() + 1) {
        throw std::runtime_error("A tile has a member that the game does not know");
    }
}
} // namespace

/** Writes the pads and links of a level as JSON. */
std::vector<uint8_t> open_pads(std::span<const uint8_t> disc) {
    Record file;
    file[kRevision] = take_number(disc);
    const uint32_t pads = take_number(disc), links = take_number(disc);
    file[kPads] = take_records(disc, pads, kPad);
    // A file of the disc can count more links than it holds and end behind a whole one. The game
    // takes the count as it stands, so the open file keeps it.
    const size_t size = record_bytes(kLink), whole = disc.size() / size;
    const bool past = links > whole && links <= kMostLinks && disc.size() % size == 0;
    file[kLinks] = take_records(disc, past ? whole : links, kLink);
    if (past) {
        file[kPastEnd] = links - whole;
    }
    keep_rest(file, disc);
    return text_of(file);
}

/** Builds the pad file of a level from its JSON. */
std::vector<uint8_t> close_pads(std::span<const uint8_t> open) {
    const Record file = parse_record(open);
    const Record &pads = short_list(file, kPads, kMostPads);
    const Record &links = short_list(file, kLinks, kMostLinks);
    std::vector<uint8_t> out;
    put_word(out, file, kRevision);
    put_count(out, pads);
    append(out, static_cast<uint32_t>(links.size()) + links_past_end(file, links.size()));
    put_records(out, pads, kPad);
    put_records(out, links, kLink);
    put_rest(out, file);
    return out;
}

/** Writes the props of a level as JSON. */
std::vector<uint8_t> open_props(std::span<const uint8_t> disc) {
    Record file;
    file[kRevision] = take_number(disc);
    const uint32_t props = take_number(disc);
    file[kProps] = take_records(disc, props, kProp);
    keep_rest(file, disc);
    return text_of(file);
}

/** Builds the prop file of a level from its JSON. */
std::vector<uint8_t> close_props(std::span<const uint8_t> open) {
    const Record file = parse_record(open);
    const Record &props = list_of(file, kProps);
    std::vector<uint8_t> out;
    put_word(out, file, kRevision);
    put_count(out, props);
    put_records(out, props, kProp);
    put_rest(out, file);
    return out;
}

/** Writes the match and the frames of a demo as JSON. */
std::vector<uint8_t> open_demo(std::span<const uint8_t> disc) {
    Record file;
    file[kMatch] = take_record(disc, kMatchSettings);
    file[kFrameNames] = names_of(kFrame);
    Record frames = Record::array();
    for (size_t left = disc.size() / record_bytes(kFrame); left > 0; --left) {
        frames.push_back(take_row(disc, kFrame));
    }
    file[kFrames] = std::move(frames);
    keep_rest(file, disc);
    return text_of(file);
}

/** Builds a demo from its JSON. */
std::vector<uint8_t> close_demo(std::span<const uint8_t> open) {
    const Record file = parse_record(open);
    if (part_of(file, kFrameNames) != names_of(kFrame)) {
        throw std::runtime_error("The numbers of a frame have other names");
    }
    std::vector<uint8_t> out;
    put_record(out, part_of(file, kMatch), kMatchSettings);
    for (const Record &frame : list_of(file, kFrames)) {
        put_row(out, frame, kFrame);
    }
    put_rest(out, file);
    return out;
}

/** Writes a map of the map maker as JSON. */
std::vector<uint8_t> open_map(std::span<const uint8_t> disc) {
    if (take_chunk(disc, kMapTag) != kMapVersion ||
        take_chunk(disc, kSettingsTag) != kSettingsBytes) {
        throw std::runtime_error("The map is of another version");
    }
    Record file;
    file[kModes] = take_number(disc);
    const uint32_t count = take_number(disc);
    file.update(take_record(disc, kMapLook));
    take_letters(file, kName, take_bytes(disc, kMapName));
    take_letters(file, kDescription, take_bytes(disc, kMapDescription));
    Record tiles = Record::array();
    if (count > 0) {
        const uint32_t size = take_chunk(disc, kTilesTag);
        std::span<const uint8_t> chunk = take_bytes(disc, size);
        for (uint32_t i = 0; i < count; ++i) {
            tiles.push_back(take_tile(chunk));
        }
        if (!chunk.empty()) {
            throw std::runtime_error("The map holds more than its tiles");
        }
    }
    file[kTiles] = std::move(tiles);
    // The game stops at this chunk and does not look at its size.
    file[kEnd] = take_chunk(disc, kEndTag);
    keep_rest(file, disc);
    return text_of(file);
}

/** Builds a map of the map maker from its JSON. */
std::vector<uint8_t> close_map(std::span<const uint8_t> open) {
    const Record file = parse_record(open);
    const Record &tiles = list_of(file, kTiles);
    std::vector<uint8_t> out;
    for (const uint32_t word : {kMapTag, kMapVersion, kSettingsTag, uint32_t{kSettingsBytes}}) {
        append(out, word);
    }
    put_word(out, file, kModes);
    put_count(out, tiles);
    put_record(out, split_off(file, kMapLook), kMapLook);
    put_letters(out, file, kName, kMapName);
    put_letters(out, file, kDescription, kMapDescription);
    if (!tiles.empty()) {
        std::vector<uint8_t> chunk;
        for (const Record &tile : tiles) {
            put_tile(chunk, tile);
        }
        append(out, kTilesTag);
        append(out, static_cast<uint32_t>(chunk.size()));
        append(out, std::span<const uint8_t>(chunk));
    }
    append(out, kEndTag);
    put_word(out, file, kEnd);
    put_rest(out, file);
    if (out.size() > kMostMapBytes) {
        throw std::runtime_error("The map is larger than the " + std::to_string(kMostMapBytes) +
                                 " bytes that the game has room for");
    }
    return out;
}

} // namespace df::level
