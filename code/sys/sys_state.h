// SPDX-License-Identifier: GPL-3.0-or-later
// The whole state of the guest as canonical bytes: little endian, without padding and without a
// host pointer. Each part of the shim names its fields once, and the same walk saves and loads
// them, so the two directions cannot drift apart.
#pragma once
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <span>
#include <type_traits>

namespace dfs::guest {
/** Shift that turns mebibytes into bytes. */
inline constexpr unsigned kMebibyteShift = 20;
/** The layout version. Any change to a part or to their order raises it. */
inline constexpr uint32_t kStateVersion = 5;

/** How a save or a load ended. NotFlat means that a thread stands above a host frame. */
enum class StateResult { Ok, WrongVersion, WrongSize, TooSmall, NotFlat };

/** Walks the fields of the state in one direction over a buffer of fixed size. A walk past the end
 *  touches neither side and marks the walk as failed. */
class StateIo {
  public:
    /** Which way the bytes move. */
    enum class Direction { Save, Load };

    /** Starts a walk at the first byte of the buffer. */
    StateIo(Direction direction, std::span<uint8_t> buffer)
        : direction_(direction), buffer_(buffer) {}

    /** Tells whether the walk fills the guest from the buffer. */
    bool loading() const {
        return direction_ == Direction::Load;
    }
    /** Tells whether every field so far was inside the buffer. */
    bool ok() const {
        return ok_;
    }
    /** The bytes walked so far. */
    size_t used() const {
        return at_;
    }

    /** The bytes behind the walk. */
    size_t left() const {
        return buffer_.size() - at_;
    }
    /** Marks the walk as failed, for a value that no save writes. */
    void fail() {
        ok_ = false;
    }

    /** Moves an array of vectors or words as it lies in memory, which has no padding. */
    template <class T> void raw(T &fields) {
        static_assert(std::is_trivially_copyable_v<T>);
        static_assert(std::endian::native == std::endian::little);
        block({reinterpret_cast<uint8_t *>(&fields), sizeof fields});
    }
    /** Moves a block of plain bytes, such as a guest memory. */
    void block(std::span<uint8_t> bytes);

    /** Moves an integer in little endian order. */
    template <std::integral T> void value(T &field) {
        uint64_t bits = static_cast<std::make_unsigned_t<T>>(field);
        word(bits, sizeof(T));
        if (loading() && ok_) {
            field = static_cast<T>(bits);
        }
    }
    /** Moves a flag as one byte. */
    void value(bool &field);
    /** Moves a float by its bits, so a NaN keeps its payload. */
    void value(float &field);
    /** Moves an enumeration by its number. */
    template <class T>
        requires std::is_enum_v<T>
    void value(T &field) {
        auto number = static_cast<std::underlying_type_t<T>>(field);
        value(number);
        if (loading() && ok_) {
            field = static_cast<T>(number);
        }
    }
    /** Moves every element of a fixed array in order. */
    template <class T, size_t N> void value(T (&fields)[N]) {
        for (T &field : fields) {
            value(field);
        }
    }

  private:
    /** Reserves the next bytes of the buffer. Empty when they do not fit. */
    std::span<uint8_t> take(size_t count);
    /** Moves the low bytes of a word, the lowest first. */
    void word(uint64_t &bits, size_t count);

    Direction direction_;
    std::span<uint8_t> buffer_;
    size_t at_ = 0;
    bool ok_ = true;
};

/** One part of the state: a walk over the fields that its owner keeps. */
using StatePart = void (*)(StateIo &);

/** The bytes the two calls below look at together, a page of most hosts. */
inline constexpr size_t kBlankUnit = 4096;
/** Copies as many bytes as the target has. A unit of zeros is not written where the target holds
 *  zeros already, so what the guest never used costs a buffer no memory and no page fault. */
void copy_used(std::span<uint8_t> to, std::span<const uint8_t> from);
/** Zeroes the bytes and, like the copy, writes no unit that is zero already. */
void clear_used(std::span<uint8_t> bytes);

/** Writes the header and every part, and zeroes the bytes behind the last one, so equal guests give
 *  equal buffers. The last argument gives how many bytes an older save used, behind which the
 * buffer is zero already, or zero when nothing is known. It takes the bytes this save used. */
[[nodiscard]] StateResult save_parts(std::span<const StatePart> parts, std::span<uint8_t> buffer,
                                     size_t *used);
/** Checks the header and then loads every part. A header of another version or size changes
 *  nothing. */
[[nodiscard]] StateResult load_parts(std::span<const StatePart> parts, std::span<uint8_t> buffer);

/** Moves several fields in order. */
template <class... T> void fields(StateIo &io, T &...field) {
    (io.value(field), ...);
}

/** Moves the length of a sequence. A length that the rest of the buffer cannot hold counts as zero
 *  and fails the walk, so a bad length never allocates. */
inline uint32_t walk_count(StateIo &io, size_t held) {
    auto count = static_cast<uint32_t>(held);
    io.value(count);
    if (count > io.left()) {
        io.fail();
        return 0;
    }
    return count;
}

/** Moves a vector or a deque, one element after the other. */
template <class List, class Walk> void walk_list(StateIo &io, List &list, Walk walk) {
    const uint32_t count = walk_count(io, list.size());
    if (io.loading()) {
        list.assign(count, {});
    }
    for (auto &item : list) {
        walk(io, item);
    }
}

/** Moves a map in the order of its keys. */
template <class Key, class Value, class Walk>
void walk_map(StateIo &io, std::map<Key, Value> &map, Walk walk) {
    const uint32_t count = walk_count(io, map.size());
    if (!io.loading()) {
        for (auto &[held, value] : map) {
            Key key = held;
            io.value(key);
            walk(io, value);
        }
        return;
    }
    map.clear();
    for (uint32_t i = 0; i < count && io.ok(); ++i) {
        Key key{};
        io.value(key);
        walk(io, map[key]);
    }
}

/** Moves a byte container with its length. */
template <class Bytes> void walk_bytes(StateIo &io, Bytes &bytes) {
    const uint32_t count = walk_count(io, bytes.size());
    if (io.loading()) {
        bytes.resize(count);
    }
    io.block({reinterpret_cast<uint8_t *>(bytes.data()), count});
}
} // namespace dfs::guest
