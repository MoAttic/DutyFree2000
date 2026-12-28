// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <filesystem>
#include <istream>
#include <map>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace chd {
class Image;
}

namespace df {

/** The bytes in the user data of one ISO 9660 sector. */
inline constexpr uint32_t kIsoSectorBytes = 2048;

/** One entry of the versions registry with its disc identity and ELF fingerprint. */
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

/** The SHA-256 hex digest of a byte range. */
std::string sha256_hex(const void *data, size_t size);
/** The SHA-256 hex digest of the whole file. Throws when the file cannot be opened. */
std::string sha256_file(const std::filesystem::path &path);
/** The bytes of a file of the host. Throws when there is no file to read. */
std::vector<uint8_t> read_bytes(const std::filesystem::path &path);
/** The same as one text. */
std::string read_text(const std::filesystem::path &path);
/** Copies the text with its ASCII letters in upper case. */
std::string to_upper_ascii(std::string_view s);
/** Copies the text with its ASCII letters in lower case. */
std::string to_lower_ascii(std::string_view s);

/** Loads the versions registry from its JSON file in file order. Throws on a missing field. */
std::vector<VersionInfo> load_versions(const std::filesystem::path &path);
/** Finds the version with this id, or null when the registry has none. */
const VersionInfo *find_version_by_id(const std::vector<VersionInfo> &versions,
                                      std::string_view id);
/** Finds the version whose ELF digest equals the digest, ignoring case, or null when none does. */
const VersionInfo *detect_version_by_sha256(const std::vector<VersionInfo> &versions,
                                            std::string_view digest);
/** Parses the lines of a SYSTEM.CNF into lower case keys, with the boot file named boot_file. */
std::map<std::string, std::string> parse_system_cnf(std::string_view text);
/** The disc ids of the registry, each once, in registry order. */
std::vector<std::string> candidate_disc_ids(const std::vector<VersionInfo> &versions);
/** The binary file that a cue sheet names, or its sibling bin file. Throws when neither exists. */
std::filesystem::path resolve_cue_bin(const std::filesystem::path &cue_path);
/** The source text of the version table rows, one brace row per version. */
std::string generate_versions_inc(const std::vector<VersionInfo> &versions);

/** A file of an ISO 9660 image with its full path, first sector and size in bytes. */
struct IsoFile {
    std::string path;
    uint32_t lba = 0;
    uint32_t size = 0;
};

/** Reads the directory tree and the file extents of an ISO 9660 disc image or CHD image. */
class IsoReader {
  public:
    /** Opens a raw or cooked image file and reads its directory tree. */
    explicit IsoReader(const std::filesystem::path &image_path);
    /** Reads the directory tree of a CHD image that outlives the reader. */
    explicit IsoReader(chd::Image &image);

    /** Every file of the image with its full path. */
    const std::vector<IsoFile> &files() const {
        return files_;
    }
    /** Reads the bytes of an extent. Throws when the extent runs past the image. */
    std::vector<uint8_t> read_extent(uint32_t lba, uint32_t size);

  private:
    /** Checks the primary volume descriptor and walks the tree from its root directory. */
    void init();
    /** Reads the user data of one sector. Throws when the sector is past the image. */
    std::vector<uint8_t> read_sector(uint32_t lba);
    /** Reads a byte range of the CHD image. Throws the given message when the image ends early. */
    std::vector<uint8_t> read_chd(uint32_t lba, uint32_t size, const char *truncated);
    /** Lists a directory extent and the directories below it into the file list. */
    void walk(uint32_t lba, uint32_t size, const std::string &prefix, int depth,
              std::vector<uint32_t> &visited);
    /** Adds the file of one directory record, or walks into the directory it names. */
    void visit_record(const uint8_t *rec, const std::string &prefix, int depth,
                      std::vector<uint32_t> &visited);

    chd::Image *chd_ = nullptr;
    std::unique_ptr<std::istream> file_;
    uint32_t sector_size_ = kIsoSectorBytes;
    uint32_t user_off_ = 0;
    uint64_t sectors_ = 0;
    std::vector<IsoFile> files_;
};

} // namespace df
