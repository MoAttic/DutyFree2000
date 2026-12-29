// SPDX-License-Identifier: GPL-3.0-or-later
// Stands in for host.cpp. The test defines every symbol of the seam, so the linker never pulls the
// real object from the library.
#include "fake_host.h"
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace df::host {
namespace {

/** True when path is the folder or sits below it. */
bool within(const fs::path &path, const fs::path &folder) {
    auto part = path.begin();
    for (const auto &want : folder) {
        if (part == path.end() || *part != want)
            return false;
        ++part;
    }
    return true;
}

[[noreturn]] void refuse(const fs::path &path) {
    throw std::ios_base::failure("fake host: " + path.string());
}

/** A file being written. Every flush and the close put the bytes on the fake host. */
class Written final : public std::ostream {
  public:
    explicit Written(fs::path path) : std::ostream(nullptr), buffer_(std::move(path)) {
        rdbuf(&buffer_);
    }

  private:
    class Buffer final : public std::stringbuf {
      public:
        explicit Buffer(fs::path path) : path_(std::move(path)) {
            fake_disk().files[path_].clear();
        }
        ~Buffer() override {
            Buffer::sync();
        }
        int sync() override {
            fake_disk().files[path_] = str();
            return 0;
        }

      private:
        fs::path path_;
    };
    Buffer buffer_;
};

/** Moves or copies every entry at or below one path to another. */
void transfer(const fs::path &from, const fs::path &to, bool keep) {
    FakeDisk &disk = fake_disk();
    if (!disk.has(from))
        refuse(from);
    const auto target = [&](const fs::path &path) {
        return path == from ? to : to / path.lexically_relative(from);
    };
    std::map<fs::path, std::string> files;
    for (const auto &[path, bytes] : disk.files)
        if (within(path, from))
            files[path] = bytes;
    for (const auto &[path, bytes] : files) {
        disk.files[target(path)] = bytes;
        if (!keep)
            disk.files.erase(path);
    }
    for (auto *set : {&disk.folders, &disk.links, &disk.runnable}) {
        std::set<fs::path> moved;
        for (const auto &path : *set)
            if (within(path, from))
                moved.insert(path);
        for (const auto &path : moved) {
            set->insert(target(path));
            if (!keep)
                set->erase(path);
        }
    }
}

} // namespace

void FakeDisk::put(const fs::path &path, const std::string &bytes) {
    make_dirs(path.parent_path());
    files[path] = bytes;
}

std::string FakeDisk::text(const fs::path &path) const {
    const auto found = files.find(path);
    return found == files.end() ? std::string{} : found->second;
}

bool FakeDisk::has(const fs::path &path) const {
    return files.count(path) || folders.count(path) || links.count(path);
}

FakeDisk &fake_disk() {
    static FakeDisk disk;
    return disk;
}

bool is_file(const fs::path &path) {
    return fake_disk().files.count(path) != 0;
}

bool is_dir(const fs::path &path) {
    return fake_disk().folders.count(path) && !fake_disk().links.count(path);
}

bool is_link(const fs::path &path) {
    return fake_disk().links.count(path) != 0;
}

bool exists(const fs::path &path) {
    return fake_disk().has(path);
}

uint64_t free_space(const fs::path &folder) {
    if (!is_dir(folder))
        refuse(folder);
    return fake_disk().available;
}

uint64_t size(const fs::path &path) {
    const auto found = fake_disk().files.find(path);
    if (found == fake_disk().files.end())
        refuse(path);
    return found->second.size();
}

std::unique_ptr<std::istream> open_read(const fs::path &path) {
    if (!is_file(path))
        refuse(path);
    auto stream = std::make_unique<std::istringstream>(fake_disk().files.at(path));
    stream->exceptions(std::ios::badbit | std::ios::failbit);
    return stream;
}

std::unique_ptr<std::ostream> create(const fs::path &path) {
    if (!fake_disk().folders.count(path.parent_path()) || fake_disk().folders.count(path))
        refuse(path);
    auto stream = std::make_unique<Written>(path);
    stream->exceptions(std::ios::badbit | std::ios::failbit);
    return stream;
}

bool make_dir(const fs::path &path) {
    if (fake_disk().folders.count(path))
        return false;
    if (fake_disk().has(path) || !fake_disk().folders.count(path.parent_path()))
        refuse(path);
    fake_disk().folders.insert(path);
    return true;
}

void make_dirs(const fs::path &path) {
    fs::path at;
    for (const auto &part : path) {
        at /= part;
        if (fake_disk().files.count(at))
            refuse(at);
        fake_disk().folders.insert(at);
    }
}

void rename(const fs::path &from, const fs::path &to) {
    if (fake_disk().files.count(to) || (is_dir(to) && !list(to).empty()))
        refuse(to);
    transfer(from, to, false);
}

void rename_back(const fs::path &from, const fs::path &to) noexcept {
    try {
        host::rename(from, to);
    } catch (const std::exception &) {
    }
}

void remove_all(const fs::path &path) noexcept {
    FakeDisk &disk = fake_disk();
    std::erase_if(disk.files, [&](const auto &file) { return within(file.first, path); });
    for (auto *set : {&disk.folders, &disk.links, &disk.runnable})
        std::erase_if(*set, [&](const fs::path &entry) { return within(entry, path); });
}

std::vector<fs::path> list(const fs::path &folder) {
    if (!fake_disk().folders.count(folder))
        refuse(folder);
    std::set<fs::path> entries;
    const auto take = [&](const fs::path &path) {
        if (path != folder && path.parent_path() == folder)
            entries.insert(path);
    };
    for (const auto &file : fake_disk().files)
        take(file.first);
    for (const auto &path : fake_disk().folders)
        take(path);
    for (const auto &path : fake_disk().links)
        take(path);
    return {entries.begin(), entries.end()};
}

void copy_tree(const fs::path &from, const fs::path &to) {
    transfer(from, to, true);
}

void copy_file(const fs::path &from, const fs::path &to) {
    if (!is_file(from) || !fake_disk().folders.count(to.parent_path()))
        refuse(from);
    fake_disk().files[to] = fake_disk().files.at(from);
}

void add_owner_exec(const fs::path &path) {
    if (!fake_disk().has(path))
        refuse(path);
    fake_disk().runnable.insert(path);
}

fs::path canonical(const fs::path &path) {
    if (!fake_disk().has(path))
        refuse(path);
    return path.lexically_normal();
}

bool change_dir(const fs::path &path) {
    if (!is_dir(path))
        return false;
    fake_disk().working = path;
    return true;
}

} // namespace df::host
