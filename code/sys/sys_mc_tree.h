// SPDX-License-Identifier: GPL-3.0-or-later
// The directories of a memory card: where each entry is, which clusters it has, and the changes of
// the tree. An entry is named by the page that holds it.
#pragma once
#include "sys_mc_volume.h"
#include <map>
#include <string>
#include <vector>

namespace dfs::sys::mc {
/** Result codes of a call, as the guest library reads them. */
inline constexpr int kResultFull = -3, kResultMissing = -4, kResultInvalid = -5,
                     kResultNotEmpty = -6;

/** The directory tree of a volume with the chain of every entry. */
class Tree {
  public:
    /** The page of the root directory entry. */
    static constexpr unsigned kRoot = Volume::page_of(0, 0);

    /** Starts without entries. */
    Tree() noexcept = default;
    /** The volume under the tree. */
    Volume &volume() {
        return space;
    }
    /** The volume under the tree, read only. */
    const Volume &volume() const {
        return space;
    }
    /** Returns a read only view of an entry. */
    const uint8_t *entry(unsigned n) const {
        return space.image().page(n);
    }
    /** Returns a writable view of an entry or of a page of a file. */
    uint8_t *edit(unsigned n) {
        return space.image().edit(n);
    }
    /** Checks the whole file system of a freshly loaded image and fills the chains. */
    bool load();
    /** Erases the card and writes an empty root directory when formatted is true. */
    void erase(bool formatted);
    /** Returns the page at a position of the data of an entry, which its chain must reach. */
    unsigned slot(unsigned n, unsigned index) const;
    /** Counts the clusters of an entry. */
    size_t clusters(unsigned n) const;
    /** Finds the page of the entry at an absolute path, or zero. */
    unsigned lookup(const std::string &path) const;
    /** Tells whether a directory holds nothing but its dot entries. */
    bool empty(unsigned dir) const;
    /** Counts the entries that a directory could still take. */
    int free_entries(unsigned dir) const;
    /** Grows or shrinks the cluster chain of an entry to a cluster count. */
    void resize(unsigned n, unsigned count);
    /** Adds an entry to a directory and returns its page or an error. */
    int insert(unsigned parent, const std::string &name, bool directory);
    /** Removes an entry from a directory and shrinks the directory. */
    void detach(unsigned parent, unsigned n);
    /** Moves an entry to another directory and returns its new page or an error. */
    int relocate(unsigned n, unsigned parent, unsigned dest, const std::string &leaf);

  private:
    /** One directory entry that the validation still has to visit. */
    struct Item {
        unsigned entry, parent, index;
    };

    Volume space;
    // Directory entry page -> validated, allocation-relative cluster numbers.
    std::map<unsigned, Chain> chains;

    /** Checks one entry, follows its clusters and queues the children of a directory. */
    bool validate_entry(const Item &item, ClusterSet &seen, std::vector<Item> &pending);
    /** Checks the dot and dot dot entries of a directory against its parent. */
    bool check_dots(const Item &item) const;
    /** Checks the children of a directory and queues them for the walk. */
    bool queue_children(unsigned dir, unsigned length, std::vector<Item> &pending) const;
    /** Writes the dot and dot dot entries of a directory. */
    void dots(unsigned dir, unsigned parent, unsigned index);
    /** Points the dot dot entries of a moved directory and of its subdirectories anew. */
    void repair_dots(unsigned dir, unsigned dest);
};
} // namespace dfs::sys::mc
