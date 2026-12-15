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
using TableEntry = std::array<uint8_t, 64>;
class Card {
  public:
    bool mount(std::filesystem::path path);
    int format(bool formatted);
    bool formatted() const {
        return ready;
    }
    int free_clusters() const;
    int free_entries(const std::string &path);
    int open(const std::string &path, unsigned flags, int fd);
    int close(int fd);
    int flush();
    int flush(int fd);
    int seek(int fd, int32_t delta, unsigned origin);
    int read(int fd, std::span<uint8_t> out);
    int write(int fd, std::span<const uint8_t> head, std::span<const uint8_t> data);
    int chdir(const std::string &path);
    const std::string &cwd() const {
        return current;
    }
    int getdir(const std::string &path, bool more, std::vector<TableEntry> &out, unsigned limit);
    int setinfo(const std::string &path, unsigned fields, const uint8_t *info);
    int remove(const std::string &path);
    int move(const std::string &from, const std::string &to);
    void reset();

  private:
    using Chain = std::vector<unsigned>;
    struct File {
        unsigned entry, pos, flags;
    };
    std::filesystem::path location;
    std::string image;
    unsigned stride = 528;
    bool ready = false;
    std::bitset<16384> dirty;
    std::string current = "/", query;
    unsigned cursor = 0;
    std::map<int, File> files;
    // Directory entry page -> validated, allocation-relative cluster numbers.
    std::map<unsigned, Chain> chains;
    std::array<unsigned, 32> tables{};
    const uint8_t *page(unsigned n) const;
    uint8_t *edit(unsigned n);
    unsigned fat(unsigned cluster) const;
    void link(unsigned cluster, unsigned value);
    bool validate();
    void resize(unsigned entry, unsigned count);
    unsigned slot(unsigned dir, unsigned index) const;
    unsigned lookup(const std::string &path) const;
    std::string absolute(const std::string &path) const;
    int insert(unsigned parent, const std::string &name, bool directory);
    void detach(unsigned parent, unsigned entry);
    void dots(unsigned dir, unsigned parent, unsigned index);
    bool busy(unsigned entry) const;
};
} // namespace ps2_mc
