// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_mc_card.h"
#include "sys_mc_entry.h"
#include <algorithm>
#include <cstring>

namespace dfs::sys::mc {
namespace {
/** Mode bits that setinfo may change and keep. */
constexpr unsigned kModeKeepMask = 0x8030;
constexpr unsigned kModeSetMask = 0x7fcf;
/** Field mask bits of setinfo, as the PS2 sceMcSetFileInfo defines them. */
constexpr unsigned kSetCreated = 1, kSetModified = 2, kSetMode = 4;
/** Open flags of the guest library. */
constexpr unsigned kOpenReadWrite = 3;
constexpr unsigned kOpenDirectory = 0x40;
constexpr unsigned kOpenAppend = 0x100;
constexpr unsigned kOpenCreate = 0x200;
constexpr unsigned kOpenTruncate = 0x400;
/** Origins of a seek. */
constexpr unsigned kSeekCurrent = 1, kSeekEnd = 2;
/** Offsets in a directory table entry that the guest reads. */
constexpr unsigned kTableModifiedOffset = 8, kTableSizeOffset = 16, kTableModeOffset = 20;
constexpr unsigned kTableNameOffset = 32;
/** Offsets in the info block of setinfo. */
constexpr unsigned kInfoModeOffset = 20, kInfoModifiedOffset = 8;
/** Bytes that a file can hold at most. */
constexpr unsigned kFileLimitBytes = kClusterCapacity * kClusterBytes;

/** Tells whether an open call asks for access that the entry mode forbids. */
bool access_denied(const uint8_t *e, unsigned flags) {
    if (is_directory(e)) {
        return true;
    }
    const bool unwritable = (flags & kModeWritable) && !(half(e) & kModeWritable);
    const bool unreadable = (flags & kModeReadable) && !(half(e) & kModeReadable);
    return unwritable || unreadable;
}
} // namespace

bool Card::mount(std::filesystem::path path) {
    *this = Card{};
    switch (tree.volume().image().load(std::move(path))) {
    case Image::Loaded::missing:
        return format(true) == 0;
    case Image::Loaded::refused:
        return false;
    case Image::Loaded::blank:
        return true;
    case Image::Loaded::used:
        break;
    }
    ready = tree.load();
    return ready;
}

int Card::format(bool formatted) {
    reset();
    ready = formatted;
    tree.erase(formatted);
    return flush();
}

void Card::reset() {
    files.clear();
    current = "/";
    query.clear();
    cursor = 0;
}

int Card::flush(int fd) {
    return files.contains(fd) ? flush() : kResultMissing;
}
int Card::flush() {
    if (!tree.volume().image().store(ready)) {
        // A later close must never publish a change which already failed.
        ready = false;
        reset();
        return kResultInvalid;
    }
    return 0;
}

int Card::free_clusters() const {
    return ready ? tree.volume().free_clusters() : 0;
}

std::string Card::absolute(const std::string &path) const {
    return ready ? resolve_path(current, path) : std::string{};
}

int Card::free_entries(const std::string &path) {
    auto dir = tree.lookup(absolute(path));
    if (!dir || !is_directory(tree.entry(dir))) {
        return kResultMissing;
    }
    return tree.free_entries(dir);
}

bool Card::busy(unsigned n) const {
    return std::any_of(files.begin(), files.end(),
                       [n](const auto &item) { return item.second.entry == n; });
}

int Card::remove(const std::string &path) {
    auto s = absolute(path);
    auto n = tree.lookup(s);
    if (!n || n == Tree::kRoot || busy(n)) {
        return kResultMissing;
    }
    if (is_directory(tree.entry(n))) {
        if (!tree.empty(n)) {
            return kResultNotEmpty;
        }
        if (current == s) {
            current = "/";
        }
    }
    tree.resize(n, 0);
    tree.detach(tree.lookup(parent_path(s)), n);
    return flush();
}

int Card::move(const std::string &from, const std::string &to) {
    auto a = absolute(from), b = absolute(to);
    unsigned n = tree.lookup(a);
    bool refused = !n || n == Tree::kRoot || b.empty();
    refused = refused || tree.lookup(b) || busy(n);
    if (refused || b.starts_with(a + "/")) {
        return kResultMissing;
    }
    bool moving_cwd = current == a || current.starts_with(a + "/");
    if (moving_cwd && current.size() - a.size() + b.size() >= kPathLimitBytes) {
        return kResultMissing;
    }
    unsigned parent = tree.lookup(parent_path(a)), dest = tree.lookup(parent_path(b));
    auto leaf = leaf_name(b);
    if (leaf.find_first_of(kWildcards) != std::string::npos) {
        return kResultMissing;
    }
    if (parent != dest) {
        int target = tree.relocate(n, parent, dest, leaf);
        if (target < 0) {
            return target;
        }
        n = static_cast<unsigned>(target);
    }
    if (moving_cwd) {
        current.replace(0, a.size(), b);
    }
    std::memset(tree.edit(n) + kEntryNameOffset, 0, kNameBytes);
    std::memcpy(tree.edit(n) + kEntryNameOffset, leaf.data(), leaf.size());
    return flush();
}

int Card::create_for_open(const std::string &s, unsigned flags) {
    bool dir = flags & kOpenDirectory;
    if (!dir && !(flags & kOpenCreate)) {
        return kResultMissing;
    }
    return tree.insert(tree.lookup(parent_path(s)), leaf_name(s), dir);
}

int Card::open(const std::string &path, unsigned flags, int fd) {
    if (!ready) {
        return kResultInvalid;
    }
    bool dir = flags & kOpenDirectory;
    const bool unopenable = !(flags & kOpenReadWrite) || fd < 0 || files.contains(fd);
    if (!dir && unopenable) {
        return kResultMissing;
    }
    auto s = absolute(path);
    if (s.empty()) {
        return kResultMissing;
    }
    unsigned n = tree.lookup(s);
    if (!n) {
        int index = create_for_open(s, flags);
        if (index < 0) {
            return index;
        }
        n = static_cast<unsigned>(index);
    }
    if (dir) {
        return is_directory(tree.entry(n)) ? flush() : kResultMissing;
    }
    if (access_denied(tree.entry(n), flags)) {
        return kResultMissing;
    }
    if ((flags & kOpenTruncate) && (flags & kModeWritable)) {
        tree.resize(n, 0);
        put(tree.edit(n) + kEntryLengthOffset, 0);
        stamp(tree.edit(n) + kEntryModifiedOffset);
    }
    files[fd] = {n, (flags & kOpenAppend) ? length_of(tree.entry(n)) : 0, flags};
    return fd;
}

int Card::close(int fd) {
    if (!files.erase(fd)) {
        return kResultMissing;
    }
    return flush();
}

int Card::seek(int fd, int32_t delta, unsigned origin) {
    auto it = files.find(fd);
    if (it == files.end() || origin > kSeekEnd) {
        return kResultMissing;
    }
    auto &f = it->second;
    int64_t pos = delta;
    if (origin == kSeekCurrent) {
        pos += f.pos;
    } else if (origin == kSeekEnd) {
        pos += length_of(tree.entry(f.entry));
    }
    if (pos < 0 || pos > static_cast<int64_t>(kFileLimitBytes)) {
        return kResultMissing;
    }
    f.pos = static_cast<unsigned>(pos);
    return static_cast<int>(f.pos);
}

int Card::read(int fd, std::span<uint8_t> out) {
    auto it = files.find(fd);
    if (it == files.end() || !(it->second.flags & kModeReadable)) {
        return kResultMissing;
    }
    auto &f = it->second;
    unsigned length = length_of(tree.entry(f.entry));
    if (f.pos >= length) {
        return 0;
    }
    unsigned count = static_cast<unsigned>(std::min<size_t>(out.size(), length - f.pos));
    for (unsigned i = 0; i < count;) {
        unsigned bytes = std::min(count - i, kPageDataBytes - f.pos % kPageDataBytes);
        const auto *const page = tree.entry(tree.slot(f.entry, f.pos / kPageDataBytes));
        std::memcpy(out.data() + i, page + f.pos % kPageDataBytes, bytes);
        i += bytes;
        f.pos += bytes;
    }
    return static_cast<int>(count);
}

int Card::grow_for_write(const File &f, unsigned length, unsigned next) {
    unsigned count = (next + kClusterBytes - 1) / kClusterBytes;
    if (count > tree.clusters(f.entry) + static_cast<size_t>(free_clusters())) {
        return kResultFull;
    }
    tree.resize(f.entry, count);
    // Imported files can have nonzero padding in their last cluster.
    for (unsigned i = length; i < f.pos;) {
        unsigned bytes = std::min(f.pos - i, kPageDataBytes - i % kPageDataBytes);
        auto *const page = tree.edit(tree.slot(f.entry, i / kPageDataBytes));
        std::memset(page + i % kPageDataBytes, 0, bytes);
        i += bytes;
    }
    put(tree.edit(f.entry) + kEntryLengthOffset, next);
    return 0;
}

int Card::write(int fd, std::span<const uint8_t> head, std::span<const uint8_t> data) {
    auto it = files.find(fd);
    if (it == files.end() || !(it->second.flags & kModeWritable)) {
        return kResultMissing;
    }
    auto &f = it->second;
    if (head.empty() && data.empty()) {
        return 0;
    }
    if (head.size() > kFileLimitBytes - f.pos ||
        data.size() > kFileLimitBytes - f.pos - head.size()) {
        return kResultFull;
    }
    unsigned length = length_of(tree.entry(f.entry));
    unsigned next = static_cast<unsigned>(f.pos + head.size() + data.size());
    if (next > length) {
        int grown = grow_for_write(f, length, next);
        if (grown) {
            return grown;
        }
    }
    for (auto part : {head, data}) {
        while (!part.empty()) {
            size_t room = kPageDataBytes - f.pos % kPageDataBytes;
            unsigned bytes = static_cast<unsigned>(std::min(part.size(), room));
            auto *const page = tree.edit(tree.slot(f.entry, f.pos / kPageDataBytes));
            std::memcpy(page + f.pos % kPageDataBytes, part.data(), bytes);
            part = part.subspan(bytes);
            f.pos += bytes;
        }
    }
    stamp(tree.edit(f.entry) + kEntryModifiedOffset);
    return static_cast<int>(head.size() + data.size());
}

int Card::chdir(const std::string &path) {
    auto s = absolute(path);
    auto n = tree.lookup(s);
    if (!n || !is_directory(tree.entry(n))) {
        return kResultMissing;
    }
    current = s;
    return 0;
}

int Card::getdir(const std::string &path, bool more, std::vector<TableEntry> &out, unsigned limit) {
    auto s = absolute(path);
    if (s.empty()) {
        return kResultMissing;
    }
    auto dir = tree.lookup(parent_path(s));
    if (!dir || !is_directory(tree.entry(dir))) {
        return kResultMissing;
    }
    if (!more || s != query) {
        cursor = 2;
        query = s;
    }
    auto pattern = leaf_name(s);
    out.clear();
    while (cursor < length_of(tree.entry(dir)) && out.size() < limit) {
        auto e = tree.entry(tree.slot(dir, cursor++));
        if (!is_used(e) || !matches(pattern, name_of(e))) {
            continue;
        }
        auto &item = out.emplace_back();
        std::memcpy(item.data(), e + kEntryCreatedOffset, kStampBytes);
        std::memcpy(item.data() + kTableModifiedOffset, e + kEntryModifiedOffset, kStampBytes);
        if (!is_directory(e)) {
            put(item.data() + kTableSizeOffset, length_of(e));
        }
        put16(item.data() + kTableModeOffset, half(e));
        std::memcpy(item.data() + kTableNameOffset, e + kEntryNameOffset, kNameBytes);
    }
    return static_cast<int>(out.size());
}

int Card::setinfo(const std::string &path, unsigned fields, const uint8_t *info) {
    auto n = tree.lookup(absolute(path));
    if (!n || !info) {
        return kResultMissing;
    }
    if (fields & kSetMode) {
        put16(tree.edit(n), (half(tree.entry(n)) & kModeKeepMask) |
                                (half(info + kInfoModeOffset) & kModeSetMask));
    }
    if (fields & kSetCreated) {
        std::memcpy(tree.edit(n) + kEntryCreatedOffset, info, kStampBytes);
    }
    if (fields & kSetModified) {
        std::memcpy(tree.edit(n) + kEntryModifiedOffset, info + kInfoModifiedOffset, kStampBytes);
    }
    return flush();
}
} // namespace dfs::sys::mc
