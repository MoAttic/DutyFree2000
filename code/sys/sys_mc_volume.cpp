// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_mc_volume.h"
#include "sys_mc_bytes.h"
#include <cstring>
#include <set>

namespace dfs::sys::mc {
namespace {
// One root cluster plus 8000 user clusters. The remaining clusters are spares.
constexpr unsigned kUsableClusters = 8001;
/** FAT markers: in use, vacant and reserved. */
constexpr unsigned kFatUsed = 0x80000000u, kFatVacant = 0x7fffffffu;
constexpr unsigned kFatReserved = 0xfffffffdU;
constexpr char kSignature[] = "Sony PS2 Memory Card Format 1.2.0.0";

/** Offsets and values of the super block, in bytes. */
constexpr unsigned kSbPageSize = 40, kSbPagesPerCluster = 42, kSbPagesPerBlock = 44;
constexpr unsigned kSbEndian = 46, kSbClusterCount = 48, kSbAllocStart = 52, kSbAllocEnd = 56;
constexpr unsigned kSbRootCluster = 60, kSbBackupBlock = 64, kSbSpareBlock = 68;
constexpr unsigned kSbIndirect = 80, kSbBadBlocks = 208, kSbCardType = 336, kSbFlags = 337;
constexpr unsigned kSbBytes = 340, kSbBadBlockBytes = 128;
constexpr unsigned kPagesPerBlock = 16, kTotalClusters = 8192;
constexpr unsigned kBackupBlock = 1023, kSpareBlock = 1022;
constexpr unsigned kEndianTag = 0xff00;
constexpr uint8_t kCardType = 2, kCardFlags = 0x2b;
/** Clusters and pages of the FAT bookkeeping. */
constexpr unsigned kIndirectCluster = 8, kIndirectPage = 16, kFirstTableCluster = 9;
constexpr unsigned kFatEntriesPerPage = 128, kFatEntriesPerTable = 256;

/** Tells whether the super block holds the geometry that this port supports. */
bool header_valid(const uint8_t *s) {
    bool valid = std::memcmp(s, kSignature, sizeof kSignature) == 0 &&
                 half(s + kSbPageSize) == kPageDataBytes &&
                 half(s + kSbPagesPerCluster) == kClusterPages;
    valid = valid && half(s + kSbPagesPerBlock) == kPagesPerBlock &&
            word(s + kSbClusterCount) == kTotalClusters;
    valid = valid && word(s + kSbAllocStart) == kAllocStart &&
            word(s + kSbAllocEnd) == kClusterCapacity;
    valid = valid && word(s + kSbRootCluster) == 0 && word(s + kSbBackupBlock) == kBackupBlock;
    return valid && word(s + kSbSpareBlock) == kSpareBlock && s[kSbCardType] == kCardType;
}
} // namespace

unsigned Volume::fat(unsigned c) const {
    auto table_page =
        tables[c / kFatEntriesPerTable] * kClusterPages + c / kFatEntriesPerPage % kClusterPages;
    return word(pages.page(table_page) +
                static_cast<size_t>(kWordBytes) * (c % kFatEntriesPerPage));
}
void Volume::link(unsigned c, unsigned v) {
    auto table_page =
        tables[c / kFatEntriesPerTable] * kClusterPages + c / kFatEntriesPerPage % kClusterPages;
    put(pages.edit(table_page) + static_cast<size_t>(kWordBytes) * (c % kFatEntriesPerPage), v);
}

bool Volume::load_tables(const uint8_t *s) {
    unsigned indirect = word(s + kSbIndirect);
    if (indirect < kIndirectCluster || indirect >= kAllocStart) {
        return false;
    }
    std::set<unsigned> metadata{indirect};
    for (unsigned i = 0; i < tables.size(); ++i) {
        unsigned n =
            word(pages.page(kClusterPages * indirect) + static_cast<size_t>(kWordBytes) * i);
        if (n < kIndirectCluster || n >= kAllocStart || !metadata.insert(n).second) {
            return false;
        }
        tables[i] = n;
    }
    return true;
}

bool Volume::load() {
    auto s = pages.page(0);
    return header_valid(s) && load_tables(s);
}

void Volume::write_super_block() {
    auto s = pages.edit(0);
    std::memset(s, 0, kSbBytes);
    std::memcpy(s, kSignature, sizeof kSignature);
    put16(s + kSbPageSize, kPageDataBytes);
    put16(s + kSbPagesPerCluster, kClusterPages);
    put16(s + kSbPagesPerBlock, kPagesPerBlock);
    put16(s + kSbEndian, kEndianTag);
    put(s + kSbClusterCount, kTotalClusters);
    put(s + kSbAllocStart, kAllocStart);
    put(s + kSbAllocEnd, kClusterCapacity);
    put(s + kSbBackupBlock, kBackupBlock);
    put(s + kSbSpareBlock, kSpareBlock);
    put(s + kSbIndirect, kIndirectCluster);
    std::memset(s + kSbBadBlocks, kErasedByte, kSbBadBlockBytes);
    s[kSbCardType] = kCardType;
    s[kSbFlags] = kCardFlags;
}

void Volume::write_tables() {
    for (unsigned i = 0; i < tables.size(); ++i) {
        tables[i] = kFirstTableCluster + i;
        put(pages.edit(kIndirectPage) + static_cast<size_t>(kWordBytes) * i, tables[i]);
    }
    // Cluster zero is the root directory, which ends its chain at once.
    for (unsigned c = 0; c < kClusterCapacity; ++c) {
        link(c, c ? kFatVacant : kChainEnd);
    }
}

void Volume::erase(bool formatted) {
    pages.erase();
    if (formatted) {
        write_super_block();
        write_tables();
    }
}

int Volume::free_clusters() const {
    int count = 0;
    for (unsigned i = 0; i < kUsableClusters; ++i) {
        if (!(fat(i) & kFatUsed)) {
            ++count;
        }
    }
    return count;
}

void Volume::resize(Chain &chain, unsigned count) {
    while (chain.size() > count) {
        link(chain.back(), kFatVacant);
        chain.pop_back();
    }
    for (unsigned i = 1; chain.size() < count; ++i) {
        if (fat(i) & kFatUsed) {
            continue;
        }
        if (!chain.empty()) {
            link(chain.back(), kFatUsed | i);
        }
        link(i, kChainEnd);
        chain.push_back(i);
        for (unsigned j = 0; j < kClusterPages; ++j) {
            std::memset(pages.edit(page_of(i, j)), 0, kPageDataBytes);
        }
    }
    if (!chain.empty()) {
        link(chain.back(), kChainEnd);
    }
}

bool Volume::follow(unsigned c, unsigned count, ClusterSet &seen, Chain &chain) const {
    for (unsigned i = 0; i < count; ++i) {
        if (c >= kClusterCapacity || seen[c]) {
            return false;
        }
        seen.set(c);
        chain.push_back(c);
        unsigned next = fat(c);
        if (!(next & kFatUsed)) {
            return false;
        }
        c = next == kChainEnd ? kChainEnd : next & kFatVacant;
    }
    return c == kChainEnd;
}

bool Volume::orphaned(const ClusterSet &seen) const {
    for (unsigned i = 0; i < kClusterCapacity; ++i) {
        if (!seen[i] && (fat(i) & kFatUsed) && fat(i) != kFatReserved) {
            return true;
        }
    }
    return false;
}
} // namespace dfs::sys::mc
