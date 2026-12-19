// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chd {
class Image;
}

namespace df {

struct VersionInfo {
    std::string id;
    std::string name;
    std::string disc_id;
    uint64_t elf_size = 0;
    std::string sha256;
    std::string region;
    std::string vmode;
    std::string romver;
    nlohmann::ordered_json raw;
};

std::string sha256_hex(const void *data, size_t size);
std::string sha256_file(const std::filesystem::path &path);
std::string to_upper_ascii(std::string_view s);
std::string to_lower_ascii(std::string_view s);

std::vector<VersionInfo> load_versions(const std::filesystem::path &path);
const VersionInfo *find_version_by_id(const std::vector<VersionInfo> &versions,
                                      std::string_view id);
const VersionInfo *detect_version_by_sha256(const std::vector<VersionInfo> &versions,
                                            std::string_view digest);
std::map<std::string, std::string> parse_system_cnf(std::string_view text);
std::vector<std::string> candidate_disc_ids(const std::vector<VersionInfo> &versions);
std::filesystem::path resolve_cue_bin(const std::filesystem::path &cue_path);
std::string generate_versions_inc(const std::vector<VersionInfo> &versions);

struct IsoFile {
    std::string path;
    uint32_t lba = 0;
    uint32_t size = 0;
};

class IsoReader {
  public:
    explicit IsoReader(const std::filesystem::path &image_path);
    explicit IsoReader(chd::Image &image);

    const std::vector<IsoFile> &files() const {
        return files_;
    }
    std::vector<uint8_t> read_extent(uint32_t lba, uint32_t size);

  private:
    void init();
    std::vector<uint8_t> read_sector(uint32_t lba);
    void walk(uint32_t lba, uint32_t size, const std::string &prefix, int depth,
              std::vector<uint32_t> &visited);

    chd::Image *chd_ = nullptr;
    std::ifstream file_;
    uint32_t sector_size_ = 2048;
    uint32_t user_off_ = 0;
    uint64_t sectors_ = 0;
    std::vector<IsoFile> files_;
};

} // namespace df
