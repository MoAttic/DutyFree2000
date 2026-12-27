// SPDX-License-Identifier: GPL-3.0-or-later
// Finds and reads the demo files of the selected mod and of the user.
#include "com_demo.h"
#include "sys/sys_asset.h"
#include "sys/sys_disk.h"
#include <algorithm>
#include <cstdio>
#include <stdexcept>

namespace dfs {
namespace fs = std::filesystem;

namespace {
constexpr std::string_view kModFolder = "game/demos/";
constexpr std::string_view kSuffix = ".raw";
constexpr size_t kDigits = 2;
constexpr uint32_t kTen = 10;
constexpr size_t kReadBytes = 65536;
/** The most bytes a demo file may hold. */
constexpr size_t kMaxBytes = size_t(4) << 20;

/** Reads a whole open file up to the size limit. */
std::string read_all(std::FILE *file, const std::string &name) {
    std::string out;
    char block[kReadBytes];
    for (size_t got = 0; (got = std::fread(block, 1, sizeof block, file)) != 0;) {
        out.append(block, got);
        if (out.size() > kMaxBytes) {
            throw std::runtime_error("Demo file " + name + " is larger than 4 MiB");
        }
    }
    if (std::ferror(file)) {
        throw std::runtime_error("Cannot read demo file " + name);
    }
    return out;
}
} // namespace

DemoLibrary::DemoLibrary(std::string stem, fs::path user_dir, std::optional<ModPack> mod)
    : stem_(std::move(stem)), user_dir_(std::move(user_dir)), mod_(std::move(mod)) {
    if (mod_) {
        for (const auto &path : mod_->files()) {
            if (path.starts_with(kModFolder)) {
                found_.push_back(number_of(std::string_view(path).substr(kModFolder.size())));
            }
        }
    }
    if (sys::is_folder(user_dir_)) {
        std::vector<fs::path> names;
        if (!sys::list_names(user_dir_, names)) {
            throw std::runtime_error("Cannot list the demo folder " + user_dir_.string());
        }
        for (const auto &name : names) {
            if (sys::path_kind(user_dir_ / name) == MOTECH_FS_FILE) {
                found_.push_back(number_of(name.string()));
            }
        }
    }
    std::erase(found_, 0u);
    std::sort(found_.begin(), found_.end());
    found_.erase(std::unique(found_.begin(), found_.end()), found_.end());
}

std::string DemoLibrary::file_name(uint32_t number) const {
    if (number == 0 || number > kLastNumber) {
        throw std::invalid_argument("A demo number is 1 to 99");
    }
    return stem_ + char('0' + number / kTen) + char('0' + number % kTen) + std::string(kSuffix);
}

uint32_t DemoLibrary::number_of(std::string_view name) const {
    if (name.size() != stem_.size() + kDigits + kSuffix.size() || !name.starts_with(stem_) ||
        !name.ends_with(kSuffix)) {
        return 0;
    }
    const char tens = name[stem_.size()], ones = name[stem_.size() + 1];
    const bool bad_tens = tens < '0' || tens > '9';
    const bool bad_ones = ones < '0' || ones > '9';
    if (bad_tens || bad_ones) {
        return 0;
    }
    return uint32_t(tens - '0') * kTen + uint32_t(ones - '0');
}

std::vector<uint32_t> DemoLibrary::cycle() const {
    std::vector<uint32_t> out = found_;
    for (uint32_t number = 1; number <= kDiscDemos; ++number) {
        out.push_back(number);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

std::optional<std::string> DemoLibrary::read(uint32_t number) const {
    if (!std::binary_search(found_.begin(), found_.end(), number)) {
        return {};
    }
    const auto name = file_name(number);
    sys::Asset file{nullptr, std::fclose};
    if (mod_) {
        file = mod_->lookup(std::string(kModFolder) + name);
    }
    if (!file) {
        file = sys::open_asset(user_dir_, name);
    }
    if (!file) {
        throw std::runtime_error("Demo file " + name + " was removed during the run");
    }
    return read_all(file.get(), name);
}
} // namespace dfs
