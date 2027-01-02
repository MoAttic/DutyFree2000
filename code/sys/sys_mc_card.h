// SPDX-License-Identifier: GPL-3.0-or-later
// A memory card as the game uses it: the file system calls of the guest library, with their open
// handles, working directory and listing.
#pragma once
#include "sys_mc_tree.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace dfs::sys::mc {
/** Bytes of one directory table entry as the guest library reads it. */
inline constexpr size_t kTableEntryBytes = 64;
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
    /** One open handle with its entry page, position and open flags. */
    struct File {
        unsigned entry, pos, flags;
    };

    Tree tree;
    bool ready = false;
    std::string current = "/", query;
    unsigned cursor = 0;
    std::map<int, File> files;

    /** Turns a path into a clean absolute path, or an empty string when it is invalid. */
    std::string absolute(const std::string &path) const;
    /** Creates the entry that an open call asked for. */
    int create_for_open(const std::string &path, unsigned flags);
    /** Makes room for a write that extends a file and updates its length. */
    int grow_for_write(const File &f, unsigned length, unsigned next);
    /** Tells whether an open handle uses an entry. */
    bool busy(unsigned entry) const;
};
} // namespace dfs::sys::mc
