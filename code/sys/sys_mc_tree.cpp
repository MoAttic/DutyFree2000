// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_mc_tree.h"
#include "sys_mc_entry.h"
#include <cstring>
#include <set>

namespace dfs::sys::mc {
unsigned Tree::slot(unsigned n, unsigned i) const {
    return Volume::page_of(chains.at(n)[i / kClusterPages], i % kClusterPages);
}

size_t Tree::clusters(unsigned n) const {
    return chains.at(n).size();
}

bool Tree::check_dots(const Item &item) const {
    auto dot = entry(slot(item.entry, 0)), up = entry(slot(item.entry, 1));
    bool dotted = is_used(dot) && is_directory(dot) && name_of(dot) == ".";
    dotted = dotted && is_used(up) && is_directory(up);
    dotted = dotted && name_of(up) == ".." &&
             word(dot + kEntryClusterOffset) == chains.at(item.parent).front();
    return dotted && word(dot + kEntryIndexOffset) == item.index &&
           std::memcmp(up + kEntryClusterOffset, entry(slot(item.parent, 0)) + kEntryClusterOffset,
                       kStampBytes) == 0;
}

bool Tree::queue_children(unsigned dir, unsigned length, std::vector<Item> &pending) const {
    std::set<std::string> names;
    for (unsigned i = 2; i < length; ++i) {
        unsigned child = slot(dir, i);
        if (!is_used(entry(child))) {
            continue;
        }
        auto leaf = name_of(entry(child));
        const bool reserved = leaf.empty() || leaf == "." || leaf == "..";
        if (reserved || leaf.find_first_of("/\\:") != std::string::npos ||
            !names.insert(leaf).second) {
            return false;
        }
        pending.push_back({child, dir, i});
    }
    return true;
}

bool Tree::validate_entry(const Item &item, ClusterSet &seen, std::vector<Item> &pending) {
    auto e = entry(item.entry);
    unsigned length = length_of(e);
    bool dir = is_directory(e);
    const bool stub = dir && length < 2;
    const bool mistyped = !is_used(e) || dir == bool(half(e) & kModeFile);
    if (mistyped || length > kClusterCapacity * kClusterBytes || stub) {
        return false;
    }
    // A directory counts its entries and a file its bytes.
    const unsigned per_cluster = dir ? kClusterPages : kClusterBytes;
    const unsigned count = (length + per_cluster - 1) / per_cluster;
    if (!space.follow(word(e + kEntryClusterOffset), count, seen, chains[item.entry])) {
        return false;
    }
    if (!dir) {
        return true;
    }
    return check_dots(item) && queue_children(item.entry, length, pending);
}

bool Tree::load() {
    if (!space.load()) {
        return false;
    }
    ClusterSet seen;
    std::vector<Item> pending{{kRoot, kRoot, 0}};
    while (!pending.empty()) {
        Item item = pending.back();
        pending.pop_back();
        if (!validate_entry(item, seen, pending)) {
            return false;
        }
    }
    return !space.orphaned(seen);
}

void Tree::erase(bool formatted) {
    chains.clear();
    space.erase(formatted);
    if (formatted) {
        chains[kRoot] = {0};
        dots(kRoot, kRoot, 0);
    }
}

void Tree::dots(unsigned dir, unsigned parent, unsigned index) {
    auto dot = edit(slot(dir, 0)), up = edit(slot(dir, 1));
    init_entry(dot, kModeDirEntry, ".", chains.at(parent).front(), dir == kRoot ? 2 : 0);
    put(dot + kEntryIndexOffset, index);
    auto p = entry(slot(parent, 0));
    init_entry(up, dir == kRoot ? kModeRootParentEntry : kModeDirEntry, "..",
               word(p + kEntryClusterOffset), 0);
    put(up + kEntryIndexOffset, word(p + kEntryIndexOffset));
    std::memcpy(up + kEntryCreatedOffset, p + kEntryCreatedOffset, kStampBytes);
    std::memcpy(up + kEntryModifiedOffset, p + kEntryCreatedOffset, kStampBytes);
}

unsigned Tree::lookup(const std::string &path) const {
    if (path.empty()) {
        return 0;
    }
    unsigned dir = kRoot;
    for (size_t pos = 1; pos < path.size();) {
        if (!is_directory(entry(dir))) {
            return 0;
        }
        auto slash = path.find('/', pos);
        auto part = path.substr(pos, slash - pos);
        unsigned found = 0;
        for (unsigned i = 2; i < length_of(entry(dir)); ++i) {
            auto n = slot(dir, i);
            if (is_used(entry(n)) && name_of(entry(n)) == part) {
                found = n;
                break;
            }
        }
        if (!found) {
            return 0;
        }
        dir = found;
        if (slash == std::string::npos) {
            break;
        }
        pos = slash + 1;
    }
    return dir;
}

bool Tree::empty(unsigned dir) const {
    for (unsigned i = 2; i < length_of(entry(dir)); ++i) {
        if (is_used(entry(slot(dir, i)))) {
            return false;
        }
    }
    return true;
}

int Tree::free_entries(unsigned dir) const {
    int count = space.free_clusters() * static_cast<int>(kClusterPages);
    for (unsigned i = 2; i < clusters(dir) * kClusterPages; ++i) {
        if (i >= length_of(entry(dir)) || !is_used(entry(slot(dir, i)))) {
            ++count;
        }
    }
    return count;
}

// Callers reserve space for the entire operation before modifying either chain.
void Tree::resize(unsigned n, unsigned count) {
    auto &chain = chains.at(n);
    space.resize(chain, count);
    put(edit(n) + kEntryClusterOffset, chain.empty() ? kChainEnd : chain.front());
}

int Tree::insert(unsigned parent, const std::string &leaf, bool dir) {
    if (!parent || !is_directory(entry(parent)) ||
        leaf.find_first_of(kWildcards) != std::string::npos) {
        return kResultMissing;
    }
    unsigned length = length_of(entry(parent)), i = 2;
    while (i < length && is_used(entry(slot(parent, i)))) {
        ++i;
    }
    bool grow = i == clusters(parent) * kClusterPages;
    if (space.free_clusters() < int(grow) + int(dir)) {
        return kResultFull;
    }
    if (grow) {
        resize(parent, i / kClusterPages + 1);
    }
    if (i == length) {
        put(edit(parent) + kEntryLengthOffset, length + 1);
    }
    stamp(edit(parent) + kEntryModifiedOffset);
    unsigned n = slot(parent, i);
    const auto entry_mode = dir ? kModeDirEntry : kModeFileEntry;
    init_entry(edit(n), entry_mode, leaf, kChainEnd, dir ? 2 : 0);
    chains.emplace(n, Chain{});
    if (dir) {
        resize(n, 1);
        dots(n, parent, i);
    }
    return static_cast<int>(n);
}

void Tree::detach(unsigned parent, unsigned n) {
    chains.erase(n);
    std::memset(edit(n), 0, kPageDataBytes);
    unsigned length = length_of(entry(parent));
    while (length > 2 && !is_used(entry(slot(parent, length - 1)))) {
        --length;
    }
    put(edit(parent) + kEntryLengthOffset, length);
    stamp(edit(parent) + kEntryModifiedOffset);
    resize(parent, (length + 1) / kClusterPages);
}

void Tree::repair_dots(unsigned dir, unsigned dest) {
    unsigned i = 2;
    while (slot(dest, i) != dir) {
        ++i;
    }
    dots(dir, dest, i);
    for (unsigned j = 2; j < length_of(entry(dir)); ++j) {
        auto child = slot(dir, j);
        if (is_used(entry(child)) && is_directory(entry(child))) {
            std::memcpy(edit(slot(child, 1)) + kEntryClusterOffset,
                        entry(slot(dir, 0)) + kEntryClusterOffset, kStampBytes);
        }
    }
}

int Tree::relocate(unsigned n, unsigned parent, unsigned dest, const std::string &leaf) {
    const int made = insert(dest, leaf, false);
    if (made < 0) {
        return made;
    }
    const auto target = static_cast<unsigned>(made);
    std::memcpy(edit(target), entry(n), kPageDataBytes);
    chains[target] = std::move(chains.at(n));
    detach(parent, n);
    if (is_directory(entry(target))) {
        repair_dots(target, dest);
    }
    return made;
}
} // namespace dfs::sys::mc
