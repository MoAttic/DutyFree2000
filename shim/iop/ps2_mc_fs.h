// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <array>
#include <bitset>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace ps2_mc {
/** Bytes of one directory table entry as the guest library reads it. */
constexpr size_t kTableEntryBytes = 64;
/** Pages on a card image. */
constexpr unsigned kPageCount = 16384;
/** Bytes of a page that carries the error correction code and padding after the data. */
constexpr unsigned kRawPageBytes = 528;
/** Clusters that the allocation area of a card can hold. */
constexpr unsigned kClusterCapacity = 8135;
/** Indirect FAT tables a card keeps. */
constexpr size_t kTableCount = 32;

/** One directory table entry as the guest library reads it. */
using TableEntry = std::array<uint8_t, kTableEntryBytes>;

/** A PS2 memory card image held in memory with the file system calls the guest library makes. */
class Card {
  public:
    /** Starts an empty card. The one character working directory fits the string buffer, so the
     *  constructor never allocates. */
    Card() noexcept = default;
    /** Loads the image at a path, creating a formatted one when the file is missing. */
    bool mount(std::filesystem::path path);
    /** Erases the card and writes a new file system when formatted is true. */
    int format(bool formatted);
    /** Tells whether the card holds a valid file system. */
    bool formatted() const {
        return ready;
    }
    /** Counts the clusters that no file uses. */
    int free_clusters() const;
    /** Counts the entries that a directory could still take. */
    int free_entries(const std::string &path);
    /** Opens a file or directory under a handle and returns the handle or an error. */
    int open(const std::string &path, unsigned flags, int fd);
    /** Closes a handle and writes the card back. */
    int close(int fd);
    /** Writes the card image back to its file when anything changed. */
    int flush();
    /** Writes the card back when the handle is open. */
    int flush(int fd);
    /** Moves the position of an open file and returns the new position. */
    int seek(int fd, int32_t delta, unsigned origin);
    /** Reads from the position of an open file into a buffer. */
    int read(int fd, std::span<uint8_t> out);
    /** Writes a header and then data at the position of an open file. */
    int write(int fd, std::span<const uint8_t> head, std::span<const uint8_t> data);
    /** Changes the working directory. */
    int chdir(const std::string &path);
    /** Returns the working directory. */
    const std::string &cwd() const {
        return current;
    }
    /** Lists the entries that match a pattern, continuing the previous listing when more is set. */
    int getdir(const std::string &path, bool more, std::vector<TableEntry> &out, unsigned limit);
    /** Sets the mode, creation time or modification time of an entry from a guest block. */
    int setinfo(const std::string &path, unsigned fields, const uint8_t *info);
    /** Removes an empty directory or a file that nobody has open. */
    int remove(const std::string &path);
    /** Renames or moves an entry that nobody has open. */
    int move(const std::string &from, const std::string &to);
    /** Forgets every open handle and the working directory without touching the image. */
    void reset();

  private:
    /** Clusters of one entry in chain order. */
    using Chain = std::vector<unsigned>;
    /** One open handle with its entry page, position and open flags. */
    struct File {
        unsigned entry, pos, flags;
    };
    /** One directory entry that the validation still has to visit. */
    struct Item {
        unsigned entry, parent, index;
    };
    /** Marks of the clusters that the validation reached. */
    using ClusterSet = std::bitset<kClusterCapacity>;

    std::filesystem::path location;
    std::string image;
    unsigned stride = kRawPageBytes;
    bool ready = false;
    std::bitset<kPageCount> dirty;
    std::string current = "/", query;
    unsigned cursor = 0;
    std::map<int, File> files;
    // Directory entry page -> validated, allocation-relative cluster numbers.
    std::map<unsigned, Chain> chains;
    std::array<unsigned, kTableCount> tables{};
    /** Returns a read only view of a page. */
    const uint8_t *page(unsigned n) const;
    /** Returns a writable view of a page and marks it dirty. */
    uint8_t *edit(unsigned n);
    /** Reads the allocation table entry of a cluster. */
    unsigned fat(unsigned cluster) const;
    /** Writes the allocation table entry of a cluster. */
    void link(unsigned cluster, unsigned value);
    /** Checks the whole file system of a freshly loaded image and fills the chains. */
    bool validate();
    /** Reads the indirect table and the FAT table pages named by the super block. */
    bool load_tables(const uint8_t *super);
    /** Checks the error correction code of every page and tells whether all pages are blank. */
    bool check_ecc(bool &blank) const;
    /** Checks one entry, follows its clusters and queues the children of a directory. */
    bool validate_entry(const Item &item, ClusterSet &seen, std::vector<Item> &pending);
    /** Follows the FAT chain of an entry and records its clusters. */
    bool read_chain(unsigned entry, bool dir, unsigned length, unsigned cluster, ClusterSet &seen);
    /** Checks the dot and dot dot entries of a directory against its parent. */
    bool check_dots(const Item &item) const;
    /** Checks the children of a directory and queues them for the walk. */
    bool queue_children(unsigned entry, unsigned length, std::vector<Item> &pending) const;
    /** Writes the super block of a freshly formatted card. */
    void write_super_block();
    /** Writes the FAT tables and the root directory of a freshly formatted card. */
    void write_tables();
    /** Grows or shrinks the cluster chain of an entry to a cluster count. */
    void resize(unsigned entry, unsigned count);
    /** Makes room for a write that extends a file and updates its length. */
    int grow_for_write(const File &f, unsigned length, unsigned next);
    /** Returns the page of the entry at an index of a directory. */
    unsigned slot(unsigned dir, unsigned index) const;
    /** Finds the page of the entry at an absolute path, or zero. */
    unsigned lookup(const std::string &path) const;
    /** Turns a path into a clean absolute path, or an empty string when it is invalid. */
    std::string absolute(const std::string &path) const;
    /** Adds an entry to a directory and returns its page or an error. */
    int insert(unsigned parent, const std::string &name, bool directory);
    /** Creates the entry that an open call asked for. */
    int create_for_open(const std::string &path, unsigned flags);
    /** Removes an entry from a directory and shrinks the directory. */
    void detach(unsigned parent, unsigned entry);
    /** Writes the dot and dot dot entries of a directory. */
    void dots(unsigned dir, unsigned parent, unsigned index);
    /** Copies an entry to another directory and returns its new page or an error. */
    int relocate(unsigned entry, unsigned parent, unsigned dest, const std::string &leaf);
    /** Points the dot dot entries of the subdirectories of a moved directory to it. */
    void repair_dots(unsigned entry, unsigned dest);
    /** Tells whether an open handle uses an entry. */
    bool busy(unsigned entry) const;
};
} // namespace ps2_mc
