// SPDX-License-Identifier: GPL-3.0-or-later
// The space of a memory card: its super block, its allocation table and the clusters that chains of
// that table hand out. It knows nothing of names or directories.
#pragma once
#include "sys_mc_image.h"
#include <array>
#include <bitset>
#include <vector>

namespace dfs::sys::mc {
/** Clusters that the allocation area of a card can hold. */
inline constexpr unsigned kClusterCapacity = 8135;
/** Cluster where the allocation area starts. */
inline constexpr unsigned kAllocStart = 41;
/** Pages and bytes of a cluster. */
inline constexpr unsigned kClusterPages = 2;
inline constexpr unsigned kClusterBytes = kClusterPages * kPageDataBytes;
/** The table value that ends a chain, which is also the first cluster of an empty chain. */
inline constexpr unsigned kChainEnd = 0xffffffffu;

/** Clusters of one chain in order, relative to the allocation area. */
using Chain = std::vector<unsigned>;
/** Marks of the clusters that a walk over all chains reached. */
using ClusterSet = std::bitset<kClusterCapacity>;

/** The image of a card with its allocation table. */
class Volume {
  public:
    /** Starts without an image. */
    Volume() noexcept = default;
    /** The pages under the volume. */
    Image &image() {
        return pages;
    }
    /** The pages under the volume, read only. */
    const Image &image() const {
        return pages;
    }
    /** The page of a cluster of the allocation area. */
    static constexpr unsigned page_of(unsigned cluster, unsigned half) {
        return (kAllocStart + cluster) * kClusterPages + half;
    }
    /** Reads the super block and the allocation table of a loaded image. */
    bool load();
    /** Erases the image and writes a super block and an empty table when formatted is true. */
    void erase(bool formatted);
    /** Counts the clusters that no chain uses. */
    int free_clusters() const;
    /** Grows or shrinks a chain to a cluster count. The caller has checked that there is room. */
    void resize(Chain &chain, unsigned count);
    /** Follows a chain of count clusters, which must end there and share no cluster with another.
     */
    bool follow(unsigned first, unsigned count, ClusterSet &seen, Chain &chain) const;
    /** Tells whether the table marks a cluster as used that no chain reached. */
    bool orphaned(const ClusterSet &seen) const;

  private:
    /** Indirect FAT tables a card keeps. */
    static constexpr size_t kTableCount = 32;

    Image pages;
    std::array<unsigned, kTableCount> tables{};

    /** Reads the allocation table entry of a cluster. */
    unsigned fat(unsigned cluster) const;
    /** Writes the allocation table entry of a cluster. */
    void link(unsigned cluster, unsigned value);
    /** Reads the indirect table and the FAT table pages named by the super block. */
    bool load_tables(const uint8_t *super);
    /** Writes the super block of a freshly formatted card. */
    void write_super_block();
    /** Writes the allocation tables of a freshly formatted card. */
    void write_tables();
};
} // namespace dfs::sys::mc
