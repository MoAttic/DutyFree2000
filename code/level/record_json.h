// SPDX-License-Identifier: GPL-3.0-or-later
// Records of the disc as JSON, and back. A record is a row of numbers, and a table of cells names
// them once for both ways. Bytes that no record explains stay in the text under "rest".
#pragma once
#include <cstdint>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace df::level {
/** JSON whose members keep their order. */
using Record = nlohmann::ordered_json;

/** What a number of a record is on the disc. */
enum class Cell { Unsigned8, Unsigned16, Unsigned32, Signed16, Signed32, Float };

/** One member of a record. More than one number becomes a list. */
struct Member {
    const char *name;
    Cell cell;
    size_t count = 1;
};

/** Takes a record off the front of a file, as an object. Throws std::runtime_error when the file
 *  ends early, as every call here does for a file or a text that does not fit. */
Record take_record(std::span<const uint8_t> &rest, std::span<const Member> members);
/** Appends the record of such an object. It must have every member and no other. */
void put_record(std::vector<uint8_t> &out, const Record &record, std::span<const Member> members);

/** Takes a record off the front of a file, as the list of its numbers. */
Record take_row(std::span<const uint8_t> &rest, std::span<const Member> members);
/** Appends the record of such a list. */
void put_row(std::vector<uint8_t> &out, const Record &row, std::span<const Member> members);
/** The name of each number of a row. */
Record names_of(std::span<const Member> members);

/** The bytes of a record. */
size_t record_bytes(std::span<const Member> members);
/** Takes a count of records off the front of a file. */
Record take_records(std::span<const uint8_t> &rest, size_t count, std::span<const Member> members);
/** Appends the records of a list. */
void put_records(std::vector<uint8_t> &out, const Record &list, std::span<const Member> members);
/** Appends a member that is a number of four bytes. */
void put_word(std::vector<uint8_t> &out, const Record &file, const char *name);

/** Reads a text whose whole is an object. */
Record parse_record(std::span<const uint8_t> text);
/** A member that must be there. */
const Record &part_of(const Record &record, const char *name);
/** A member that must be there and be a list. */
const Record &list_of(const Record &record, const char *name);
/** The text of a file: each member starts a line, and so does each entry of a list. */
std::vector<uint8_t> text_of(const Record &file);

/** Keeps the bytes that are left, when there are any. */
void keep_rest(Record &file, std::span<const uint8_t> rest);
/** Appends the bytes that were kept. */
void put_rest(std::vector<uint8_t> &out, const Record &file);

/** Takes a field of letters. What lies behind the end of its text is kept under the name with
 *  _field behind it, when it is not zero. */
void take_letters(Record &file, const std::string &name, std::span<const uint8_t> field);
/** Appends a field of letters of this size. */
void put_letters(std::vector<uint8_t> &out, const Record &file, const std::string &name,
                 size_t size);

} // namespace df::level
