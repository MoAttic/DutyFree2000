// SPDX-License-Identifier: GPL-3.0-or-later
#include "record_json.h"
#include "bytes.h"
#include "glb.h"
#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace df::level {
namespace {
constexpr const char *kRest = "rest", *kField = "_field";
/** The first letter that UTF-8 writes as two bytes, and the marks and the bits of those bytes. */
constexpr uint32_t kFirstWide = 0x80, kWideHead = 0xc0, kWideTail = 0x80, kTailBits = 6,
                   kTailMask = 0x3f;
/** The only heads of two bytes that stand for a letter of one byte of the disc. */
constexpr uint32_t kLowHead = 0xc2, kHighHead = 0xc3;
/** Enough room for every float as text. */
constexpr size_t kFloatText = 32;

/** What a call throws for a member that does not fit. */
std::runtime_error bad_member(const std::string &name, const std::string &why) {
    return std::runtime_error("The member " + name + " " + why);
}

/** The bytes of a number. */
size_t size_of(Cell cell) {
    switch (cell) {
    case Cell::Unsigned8:
        return sizeof(uint8_t);
    case Cell::Unsigned16:
    case Cell::Signed16:
        return sizeof(uint16_t);
    case Cell::Unsigned32:
    case Cell::Signed32:
    case Cell::Float:
        break;
    }
    return sizeof(uint32_t);
}

/** A float as the shortest number that reads back as the same one. One that is no number is kept
 *  as the text of its bits. */
Record number_of(float value) {
    if (!std::isfinite(value)) {
        return std::to_string(std::bit_cast<uint32_t>(value));
    }
    if (value == 0) {
        return static_cast<double>(value); // A whole number would lose the sign of a zero.
    }
    std::array<char, kFloatText> text{};
    const auto wrote = std::to_chars(text.data(), text.data() + text.size(), value);
    Record number = Record::parse(text.data(), wrote.ptr);
    // The short text of the largest float lies above it, so that one is written in full.
    const auto near = number.get<double>();
    const bool inside = std::abs(near) <= static_cast<double>(std::numeric_limits<float>::max());
    const bool same = inside && static_cast<float>(near) == value;
    return same ? number : Record(static_cast<double>(value));
}

/** The bits of such a number. */
uint32_t float_bits(const Record &number) {
    if (number.is_string()) {
        const auto text = number.get<std::string>();
        uint32_t bits = 0;
        const char *const end = text.data() + text.size();
        const auto read = std::from_chars(text.data(), end, bits);
        if (read.ec != std::errc{} || read.ptr != end) {
            throw std::runtime_error("The text " + text + " stands where a number belongs");
        }
        return bits;
    }
    if (!number.is_number()) {
        throw std::runtime_error("A number is missing");
    }
    const auto value = number.get<double>();
    if (std::abs(value) > static_cast<double>(std::numeric_limits<float>::max())) {
        throw std::runtime_error("A number is too large");
    }
    return std::bit_cast<uint32_t>(static_cast<float>(value));
}

/** The bits of a whole number that must lie in the range of a type. */
template <typename T> uint32_t whole_bits(const Record &number) {
    const bool whole = number.is_number_integer();
    // A number above the range of the signed type is unsigned in JSON.
    const bool huge = number.is_number_unsigned() &&
                      number.get<uint64_t>() > std::numeric_limits<uint32_t>::max();
    const int64_t value = whole && !huge ? number.get<int64_t>() : 0;
    if (!whole || huge || !std::in_range<T>(value)) {
        throw std::runtime_error("The number " + number.dump() + " does not fit its place");
    }
    return static_cast<uint32_t>(value);
}

/** Takes one number off the front. */
Record take_cell(std::span<const uint8_t> &rest, Cell cell) {
    const uint32_t bits = take_number(rest, size_of(cell));
    switch (cell) {
    case Cell::Float:
        return number_of(std::bit_cast<float>(bits));
    case Cell::Signed16:
        return static_cast<int16_t>(bits);
    case Cell::Signed32:
        return static_cast<int32_t>(bits);
    case Cell::Unsigned8:
    case Cell::Unsigned16:
    case Cell::Unsigned32:
        break;
    }
    return bits;
}

/** The bits of one number. */
uint32_t cell_bits(const Record &number, Cell cell) {
    switch (cell) {
    case Cell::Unsigned8:
        return whole_bits<uint8_t>(number);
    case Cell::Unsigned16:
        return whole_bits<uint16_t>(number);
    case Cell::Signed16:
        return whole_bits<int16_t>(number);
    case Cell::Signed32:
        return whole_bits<int32_t>(number);
    case Cell::Float:
        return float_bits(number);
    case Cell::Unsigned32:
        break;
    }
    return whole_bits<uint32_t>(number);
}

/** Appends one number. */
void put_cell(std::vector<uint8_t> &out, const Record &number, Cell cell) {
    append(out, cell_bits(number, cell), size_of(cell));
}

/** The number of a list, which must have this many. */
const Record &entry_of(const Record &list, size_t index, size_t count) {
    if (!list.is_array() || list.size() != count) {
        throw std::runtime_error("A list does not hold " + std::to_string(count) + " numbers");
    }
    return list[index];
}

/** A text of the disc, which has one byte for each letter, as UTF-8. */
std::string wide_text(std::span<const uint8_t> letters) {
    std::string out;
    for (const uint32_t letter : letters) {
        if (letter < kFirstWide) {
            out.push_back(static_cast<char>(letter));
            continue;
        }
        out.push_back(static_cast<char>(kWideHead | (letter >> kTailBits)));
        out.push_back(static_cast<char>(kWideTail | (letter & kTailMask)));
    }
    return out;
}

/** The letters of such a text. */
std::vector<uint8_t> disc_letters(const std::string &text) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i < text.size(); ++i) {
        const uint32_t head = static_cast<uint8_t>(text[i]);
        if (head < kFirstWide && head != 0) {
            out.push_back(static_cast<uint8_t>(head));
            continue;
        }
        const bool known = head == kLowHead || head == kHighHead;
        const bool cut = i + 1 == text.size();
        if (!known || cut) {
            throw std::runtime_error("The text " + text + " has a letter that the game lacks");
        }
        const uint32_t tail = static_cast<uint8_t>(text[++i]);
        out.push_back(static_cast<uint8_t>((head << kTailBits) | (tail & kTailMask)));
    }
    return out;
}
} // namespace

Record take_record(std::span<const uint8_t> &rest, std::span<const Member> members) {
    Record record = Record::object();
    for (const Member &member : members) {
        if (member.count == 1) {
            record[member.name] = take_cell(rest, member.cell);
            continue;
        }
        Record list = Record::array();
        for (size_t i = 0; i < member.count; ++i) {
            list.push_back(take_cell(rest, member.cell));
        }
        record[member.name] = std::move(list);
    }
    return record;
}

void put_record(std::vector<uint8_t> &out, const Record &record, std::span<const Member> members) {
    for (const Member &member : members) {
        const Record &value = part_of(record, member.name);
        if (member.count == 1) {
            put_cell(out, value, member.cell);
            continue;
        }
        for (size_t i = 0; i < member.count; ++i) {
            put_cell(out, entry_of(value, i, member.count), member.cell);
        }
    }
    if (record.size() != members.size()) {
        throw std::runtime_error("A record has a member that the game does not know");
    }
}

Record take_row(std::span<const uint8_t> &rest, std::span<const Member> members) {
    Record row = Record::array();
    for (const Member &member : members) {
        row.push_back(take_cell(rest, member.cell));
    }
    return row;
}

void put_row(std::vector<uint8_t> &out, const Record &row, std::span<const Member> members) {
    for (size_t i = 0; i < members.size(); ++i) {
        put_cell(out, entry_of(row, i, members.size()), members[i].cell);
    }
}

Record names_of(std::span<const Member> members) {
    Record names = Record::array();
    for (const Member &member : members) {
        names.push_back(member.name);
    }
    return names;
}

size_t record_bytes(std::span<const Member> members) {
    size_t bytes = 0;
    for (const Member &member : members) {
        bytes += member.count * size_of(member.cell);
    }
    return bytes;
}

Record take_records(std::span<const uint8_t> &rest, size_t count, std::span<const Member> members) {
    const size_t bytes = record_bytes(members);
    if (bytes == 0) {
        throw std::logic_error("A record has no bytes");
    }
    if (count > rest.size() / bytes) {
        throw std::runtime_error("The file ends early");
    }
    Record list = Record::array();
    for (size_t i = 0; i < count; ++i) {
        list.push_back(take_record(rest, members));
    }
    return list;
}

void put_records(std::vector<uint8_t> &out, const Record &list, std::span<const Member> members) {
    for (const Record &record : list) {
        put_record(out, record, members);
    }
}

void put_word(std::vector<uint8_t> &out, const Record &file, const char *name) {
    put_cell(out, part_of(file, name), Cell::Unsigned32);
}

Record parse_record(std::span<const uint8_t> text) {
    Record file = Record::parse(text.begin(), text.end(), nullptr, false);
    if (!file.is_object()) {
        throw std::runtime_error("The file is no JSON object");
    }
    return file;
}

const Record &part_of(const Record &record, const char *name) {
    if (!record.is_object() || !record.contains(name)) {
        throw bad_member(name, "is missing");
    }
    return record.at(name);
}

const Record &list_of(const Record &record, const char *name) {
    const Record &list = part_of(record, name);
    if (!list.is_array()) {
        throw bad_member(name, "is no list");
    }
    return list;
}

std::vector<uint8_t> text_of(const Record &file) {
    std::string text = "{";
    for (const auto &[name, value] : file.items()) {
        text += text.size() == 1 ? "\n" : ",\n";
        text += Record(name).dump() + ": ";
        const bool rows = value.is_array() && !value.empty() && value.front().is_structured();
        if (!rows) {
            text += value.dump();
            continue;
        }
        const char *before = "[\n";
        for (const Record &row : value) {
            text += before + row.dump();
            before = ",\n";
        }
        text += "\n]";
    }
    text += "\n}\n";
    return {text.begin(), text.end()};
}

void keep_rest(Record &file, std::span<const uint8_t> rest) {
    if (!rest.empty()) {
        file[kRest] = glb::base64(rest);
    }
}

void put_rest(std::vector<uint8_t> &out, const Record &file) {
    if (!file.contains(kRest)) {
        return;
    }
    if (!file.at(kRest).is_string()) {
        throw bad_member(kRest, "is no text");
    }
    append(out, std::span<const uint8_t>(glb::from_base64(file.at(kRest).get<std::string>())));
}

void take_letters(Record &file, const std::string &name, std::span<const uint8_t> field) {
    const auto end = std::ranges::find(field, uint8_t{0});
    const auto length = static_cast<size_t>(end - field.begin());
    file[name] = wide_text(field.first(length));
    if (std::any_of(end, field.end(), [](uint8_t byte) { return byte != 0; })) {
        file[name + kField] = glb::base64(field);
    }
}

void put_letters(std::vector<uint8_t> &out, const Record &file, const std::string &name,
                 size_t size) {
    const Record &text = part_of(file, name.c_str());
    if (!text.is_string()) {
        throw bad_member(name, "is no text");
    }
    std::vector<uint8_t> field(size);
    if (file.contains(name + kField)) {
        const Record &kept = file.at(name + kField);
        field = glb::from_base64(kept.is_string() ? kept.get<std::string>() : std::string());
    }
    const std::vector<uint8_t> letters = disc_letters(text.get<std::string>());
    if (letters.size() > size || field.size() != size) {
        throw bad_member(name, "does not fit its " + std::to_string(size) + " letters");
    }
    std::ranges::copy(letters, field.begin());
    if (letters.size() < size) {
        field[letters.size()] = 0;
    }
    append(out, std::span<const uint8_t>(field));
}

} // namespace df::level
