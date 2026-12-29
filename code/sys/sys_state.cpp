// SPDX-License-Identifier: GPL-3.0-or-later
// The byte walk of the guest state and its header.
#include "sys_state.h"
#include <algorithm>
#include <array>
#include <cstring>

namespace dfs::guest {
namespace {
/** Bits in one byte of the canonical form. */
constexpr unsigned kByteBits = 8;
/** The low byte of a word. */
constexpr uint64_t kByteMask = 0xFF;

/** The unit that the used bytes of a save are rounded up to. */
constexpr size_t kUsedUnit = 64;

/** Tells whether a unit or a part of one holds only zeros. */
bool is_blank(std::span<const uint8_t> unit) {
    static constexpr std::array<uint8_t, kBlankUnit> kZeros{};
    return std::memcmp(unit.data(), kZeros.data(), unit.size()) == 0;
}

/** What stands in front of the parts. */
struct Header {
    uint32_t version = kStateVersion;
    uint64_t used = 0;
};

/** Walks the header fields. */
void walk_header(StateIo &io, Header &header) {
    io.value(header.version);
    io.value(header.used);
}

/** The bytes the header takes. */
constexpr size_t kHeaderBytes = sizeof(Header::version) + sizeof(Header::used);
} // namespace

void clear_used(std::span<uint8_t> bytes) {
    for (size_t at = 0; at < bytes.size(); at += kBlankUnit) {
        const auto unit = bytes.subspan(at, std::min(kBlankUnit, bytes.size() - at));
        if (!is_blank(unit)) {
            std::memset(unit.data(), 0, unit.size());
        }
    }
}

void copy_used(std::span<uint8_t> to, std::span<const uint8_t> from) {
    for (size_t at = 0; at < to.size(); at += kBlankUnit) {
        const auto unit = to.subspan(at, std::min(kBlankUnit, to.size() - at));
        const auto source = from.subspan(at, unit.size());
        if (is_blank(source)) {
            clear_used(unit);
        } else {
            std::memcpy(unit.data(), source.data(), unit.size());
        }
    }
}

std::span<uint8_t> StateIo::take(size_t count) {
    if (!ok_ || count > buffer_.size() - at_) {
        ok_ = false;
        return {};
    }
    const auto bytes = buffer_.subspan(at_, count);
    at_ += count;
    return bytes;
}

void StateIo::block(std::span<uint8_t> bytes) {
    const auto stored = take(bytes.size());
    if (stored.empty()) {
        return;
    }
    if (loading()) {
        std::memcpy(bytes.data(), stored.data(), stored.size());
    } else {
        std::memcpy(stored.data(), bytes.data(), stored.size());
    }
}

void StateIo::word(uint64_t &bits, size_t count) {
    const auto stored = take(count);
    uint64_t loaded = 0;
    for (size_t i = 0; i < stored.size(); ++i) {
        const auto shift = static_cast<unsigned>(i) * kByteBits;
        if (loading()) {
            loaded |= static_cast<uint64_t>(stored[i]) << shift;
        } else {
            stored[i] = static_cast<uint8_t>((bits >> shift) & kByteMask);
        }
    }
    if (loading() && ok_) {
        bits = loaded;
    }
}

void StateIo::value(bool &field) {
    uint8_t flag = field ? 1 : 0;
    value(flag);
    if (loading() && ok_) {
        field = flag != 0;
    }
}

void StateIo::value(float &field) {
    auto bits = std::bit_cast<uint32_t>(field);
    value(bits);
    if (loading() && ok_) {
        field = std::bit_cast<float>(bits);
    }
}

StateResult save_parts(std::span<const StatePart> parts, std::span<uint8_t> buffer, size_t *used) {
    if (buffer.size() < kHeaderBytes) {
        return StateResult::TooSmall;
    }
    const auto body = buffer.subspan(kHeaderBytes);
    StateIo io(StateIo::Direction::Save, body);
    for (const StatePart part : parts) {
        part(io);
    }
    if (!io.ok()) {
        return StateResult::TooSmall;
    }
    const size_t end = kHeaderBytes + io.used();
    const size_t zeroed = *used == 0 ? buffer.size() : std::min(*used, buffer.size());
    if (zeroed > end) {
        clear_used(buffer.subspan(end, zeroed - end));
    }
    // Whole units, so that a digest of the used bytes reads all of them.
    *used = std::min((end + kUsedUnit - 1) / kUsedUnit * kUsedUnit, buffer.size());
    Header header;
    header.used = io.used();
    StateIo front(StateIo::Direction::Save, buffer.first(kHeaderBytes));
    walk_header(front, header);
    return StateResult::Ok;
}

StateResult load_parts(std::span<const StatePart> parts, std::span<uint8_t> buffer) {
    if (buffer.size() < kHeaderBytes) {
        return StateResult::WrongSize;
    }
    Header header;
    StateIo front(StateIo::Direction::Load, buffer.first(kHeaderBytes));
    walk_header(front, header);
    if (header.version != kStateVersion) {
        return StateResult::WrongVersion;
    }
    const auto body = buffer.subspan(kHeaderBytes);
    if (header.used > body.size()) {
        return StateResult::WrongSize;
    }
    StateIo io(StateIo::Direction::Load, body.first(static_cast<size_t>(header.used)));
    for (const StatePart part : parts) {
        part(io);
    }
    return io.ok() && io.used() == header.used ? StateResult::Ok : StateResult::WrongSize;
}
} // namespace dfs::guest
