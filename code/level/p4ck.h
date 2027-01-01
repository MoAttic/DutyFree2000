// SPDX-License-Identifier: GPL-3.0-or-later
// The P4CK pack format of the disc: a 12 byte header, the stored files and a directory of 60 byte
// entries at the end. A compressed entry is a gzip stream.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::p4ck {

/** One entry of a pack directory. stored is the bytes of the entry inside the pack. */
struct Entry {
    std::string name;
    uint32_t offset = 0;
    uint32_t unpacked = 0;
    uint32_t stored = 0;
    bool compressed = false;
};

/** Reads a byte range of a pack at an offset and length. */
using Reader = std::function<std::vector<uint8_t>(size_t offset, size_t size)>;

/** True when the first bytes of a file are the magic of a pack. */
bool is_pack(std::span<const uint8_t> head);

/** Reads the directory of a pack of this size. Throws std::runtime_error on a broken directory. */
std::vector<Entry> directory(const Reader &read, size_t size);

/**
 * The bytes of an entry from its stored bytes. Inflates a compressed entry and checks its length
 * and checksum. Throws std::runtime_error when the stored bytes are no such stream.
 */
std::vector<uint8_t> unpack(std::vector<uint8_t> stored, const Entry &entry);

/** The bytes of a deflate stream that must unpack to exactly this size. Throws std::runtime_error
 *  when it does not. */
std::vector<uint8_t> inflate(std::span<const uint8_t> deflated, size_t unpacked);

/** The bytes of the named entry. Throws std::runtime_error when the pack lacks it, when it is
 *  larger than most bytes or when it does not unpack. */
std::vector<uint8_t> file(const Reader &read, const std::vector<Entry> &entries,
                          std::string_view name, size_t most);

/** A file that goes into a new pack. */
struct Planned {
    std::string name;
    uint32_t size = 0;
};

/** The bytes and places of a new pack without the bytes of its files. */
struct Plan {
    std::vector<uint8_t> header;    /**< The start of the pack. */
    std::vector<uint32_t> offsets;  /**< Where each file starts, in the order given. */
    std::vector<uint8_t> directory; /**< The end of the pack. */
    uint32_t directory_at = 0;      /**< Where the directory starts. */
    uint32_t size = 0;              /**< The bytes of the whole pack. */
};

/** How the game reads a pack, which says where a file in it may start. */
enum class Held {
    OnDisc,  /**< Each file and the directory by their sectors. */
    InMemory /**< Once as a whole, and then each file by its quadword. */
};

/**
 * Plans a pack that stores these files as they are, at the places that the disc gives them. Two
 * files may have one name, as on the disc, and the game finds the first. Throws std::runtime_error
 * when a name is empty or longer than 47 bytes, when the directory is above the 245760 bytes the
 * game takes, and when the pack passes 4 GiB.
 */
Plan plan(std::span<const Planned> files, Held held);

/** The CRC-32 of gzip. */
uint32_t crc32(std::span<const uint8_t> bytes);

} // namespace df::p4ck
