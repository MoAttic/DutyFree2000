// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_versions.h"
#include "chd.h"
#include "df_elf.h"
#include "host.h"
extern "C" {
#include "qcommon/com_sha256.h"
}
#include <algorithm>
#include <cstring>
#include <iterator>
#include <sstream>
#include <stdexcept>
#include <tuple>

namespace fs = std::filesystem;

namespace df {

namespace {

constexpr size_t kSha256HexChars = 64;

constexpr std::string_view kBootKey = "BOOT2";
constexpr std::string_view kBootFileKey = "boot_file";
constexpr std::string_view kCdromPrefix = "cdrom0:";
constexpr std::string_view kBootFileEnd = "; \t\r";

constexpr std::string_view kCueFileKeyword = "FILE";
constexpr size_t kCueFileLineMin = 6;

constexpr uint32_t kRawSectorBytes = 2352;
constexpr uint32_t kMode1UserOffset = 16;
constexpr uint32_t kMode2UserOffset = 24;
constexpr size_t kProbeBytes = 32;
constexpr size_t kRawHeaderBytes = 16;
constexpr size_t kModeByteIndex = 15;
constexpr uint8_t kSyncPattern[] = {0,    0xff, 0xff, 0xff, 0xff, 0xff,
                                    0xff, 0xff, 0xff, 0xff, 0xff, 0};

constexpr uint32_t kPvdSector = 16;
constexpr uint8_t kPvdMagic[] = {1, 'C', 'D', '0', '0', '1', 1};
constexpr size_t kPvdRootRecord = 156;

constexpr size_t kRecLbaOffset = 2;
constexpr size_t kRecSizeOffset = 10;
constexpr size_t kRecFlagsOffset = 25;
constexpr size_t kRecNameLenOffset = 32;
constexpr size_t kRecNameOffset = 33;
constexpr size_t kRecMinLength = 34;
constexpr uint8_t kRecDirectoryFlag = 2;

constexpr int kMaxDirectoryDepth = 32;
constexpr uint32_t kMaxDirectoryBytes = 16777216;

/** Cuts the spaces, tabs and line ends off both ends of the text. */
std::string trim_ws(std::string_view s) {
    constexpr std::string_view kSpace = " \t\r\n";
    size_t a = s.find_first_not_of(kSpace);
    if (a == std::string_view::npos) {
        return std::string();
    }
    size_t b = s.find_last_not_of(kSpace);
    return std::string(s.substr(a, b - a + 1));
}

/** The boot file that a BOOT2 value names after its cdrom0: prefix, or the whole value. */
std::string boot_file_name(const std::string &v) {
    size_t cd = to_lower_ascii(v).find(kCdromPrefix);
    if (cd == std::string::npos) {
        return to_upper_ascii(v);
    }
    size_t start = cd + kCdromPrefix.size();
    const auto separator = [](char c) { return c == '\\' || c == '/'; };
    if (start >= v.size() || !separator(v[start])) {
        return to_upper_ascii(v);
    }
    std::string tail = v.substr(start + 1);
    return to_upper_ascii(tail.substr(0, tail.find_first_of(kBootFileEnd)));
}

/** The binary file that a cue FILE line names when the line is one and the file exists. */
std::optional<fs::path> cue_file_target(const std::string &trimmed, const fs::path &base_dir) {
    if (trimmed.size() < kCueFileLineMin ||
        to_upper_ascii(trimmed.substr(0, kCueFileKeyword.size())) != kCueFileKeyword) {
        return std::nullopt;
    }
    size_t q1 = trimmed.find('"');
    if (q1 == std::string::npos) {
        return std::nullopt;
    }
    size_t q2 = trimmed.find('"', q1 + 1);
    if (q2 == std::string::npos) {
        return std::nullopt;
    }
    fs::path cand = base_dir / trimmed.substr(q1 + 1, q2 - q1 - 1);
    if (!host::is_file(cand)) {
        return std::nullopt;
    }
    return cand;
}

/** The sector size and the user data offset of an image, read from the head of its first sector. */
std::pair<uint32_t, uint32_t> image_layout(const uint8_t *head, std::streamsize got) {
    bool raw = got >= static_cast<std::streamsize>(kRawHeaderBytes) &&
               std::memcmp(head, kSyncPattern, sizeof kSyncPattern) == 0;
    if (!raw) {
        return {kIsoSectorBytes, 0};
    }
    return {kRawSectorBytes, (head[kModeByteIndex] == 1) ? kMode1UserOffset : kMode2UserOffset};
}

/** Throws unless the length byte of the record at the offset fits one sector of the extent. */
void check_record_length(size_t offset, size_t length, size_t extent_size) {
    if (length < kRecMinLength || offset + length > extent_size ||
        (offset % kIsoSectorBytes) + length > kIsoSectorBytes) {
        throw std::runtime_error("Invalid ISO directory record length");
    }
}

} // namespace

std::string sha256_hex(const void *data, size_t size) {
    char out[kSha256HexChars + 1]{};
    Com_SHA256(data, size, out);
    return std::string(out, kSha256HexChars);
}

std::string sha256_file(const fs::path &path) {
    if (!host::is_file(path)) {
        throw std::runtime_error("cannot open file for sha256: " + path.string());
    }
    auto in = host::open_read(path);
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(*in)),
                             std::istreambuf_iterator<char>());
    return sha256_hex(buf.data(), buf.size());
}

std::string read_text(const fs::path &path) {
    if (!host::is_file(path)) {
        throw std::runtime_error("cannot open " + path.string());
    }
    auto in = host::open_read(path);
    std::ostringstream text;
    text << in->rdbuf();
    return std::move(text).str();
}

std::vector<uint8_t> read_bytes(const fs::path &path) {
    const std::string text = read_text(path);
    return {text.begin(), text.end()};
}

std::string to_upper_ascii(std::string_view s) {
    std::string out(s);
    for (char &c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return out;
}

std::vector<VersionInfo> load_versions(const fs::path &path) {
    nlohmann::ordered_json root = nlohmann::ordered_json::parse(read_text(path));
    const auto &vers = root.at("versions");
    std::vector<VersionInfo> out;
    for (auto it = vers.begin(); it != vers.end(); ++it) {
        VersionInfo info;
        info.id = it.key();
        info.raw = it.value();
        info.name = info.raw.value("name", "");
        info.disc_id = info.raw.at("disc_id").get<std::string>();
        info.elf_size = info.raw.at("elf_size").get<uint64_t>();
        info.sha256 = info.raw.at("sha256").get<std::string>();
        info.region = info.raw.value("region", "");
        info.vmode = info.raw.value("vmode", "");
        info.romver = info.raw.value("romver", "");
        out.push_back(std::move(info));
    }
    return out;
}

const VersionInfo *find_version_by_id(const std::vector<VersionInfo> &versions,
                                      std::string_view id) {
    for (const auto &v : versions) {
        if (v.id == id) {
            return &v;
        }
    }
    return nullptr;
}

const VersionInfo *detect_version_by_sha256(const std::vector<VersionInfo> &versions,
                                            std::string_view digest) {
    std::string low = to_lower_ascii(digest);
    for (const auto &v : versions) {
        if (to_lower_ascii(v.sha256) == low) {
            return &v;
        }
    }
    return nullptr;
}

std::map<std::string, std::string> parse_system_cnf(std::string_view text) {
    std::map<std::string, std::string> out;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        std::string_view line =
            (nl == std::string_view::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
        pos = (nl == std::string_view::npos) ? text.size() : nl + 1;
        size_t eq = line.find('=');
        if (eq == std::string_view::npos) {
            continue;
        }
        std::string k = to_upper_ascii(trim_ws(line.substr(0, eq)));
        std::string v = trim_ws(line.substr(eq + 1));
        if (k == kBootKey) {
            out[std::string(kBootFileKey)] = boot_file_name(v);
        } else {
            out[to_lower_ascii(k)] = v;
        }
    }
    return out;
}

std::vector<std::string> candidate_disc_ids(const std::vector<VersionInfo> &versions) {
    std::vector<std::string> seen;
    for (const auto &v : versions) {
        if (std::find(seen.begin(), seen.end(), v.disc_id) == seen.end()) {
            seen.push_back(v.disc_id);
        }
    }
    return seen;
}

fs::path resolve_cue_bin(const fs::path &cue_path) {
    fs::path base_dir = fs::absolute(cue_path).parent_path();
    if (!host::is_file(cue_path)) {
        throw std::runtime_error("cannot locate binary for cue sheet " + cue_path.string());
    }
    std::istringstream in(read_text(cue_path));
    std::string line;
    while (std::getline(in, line)) {
        if (auto target = cue_file_target(trim_ws(line), base_dir)) {
            return *target;
        }
    }
    fs::path sib = cue_path;
    sib.replace_extension(".bin");
    if (host::is_file(sib)) {
        return sib;
    }
    throw std::runtime_error("cannot locate binary for cue sheet " + cue_path.string());
}

std::string generate_versions_inc(const std::vector<VersionInfo> &versions) {
    std::ostringstream out;
    for (const auto &v : versions) {
        nlohmann::ordered_json meta = v.raw;
        meta["version"] = v.id;
        std::string meta_str = meta.dump(2) + "\n";
        out << "{" << nlohmann::json(v.id).dump() << ", " << nlohmann::json(v.disc_id).dump()
            << ", " << v.elf_size << ", " << nlohmann::json(v.sha256).dump() << ", "
            << nlohmann::json(meta_str).dump() << ", " << nlohmann::json(v.name).dump() << "},\n";
    }
    return out.str();
}

IsoReader::IsoReader(const fs::path &image_path) {
    if (!host::is_file(image_path)) {
        throw std::runtime_error("cannot open disc image: " + image_path.string());
    }
    const uint64_t total_size = host::size(image_path);
    file_ = host::open_read(image_path);
    file_->exceptions(std::ios::badbit); // a short read is told by its count

    uint8_t head[kProbeBytes]{};
    file_->read(reinterpret_cast<char *>(head), sizeof head);
    std::tie(sector_size_, user_off_) = image_layout(head, file_->gcount());
    file_->clear();
    sectors_ = total_size / sector_size_;
    init();
}

IsoReader::IsoReader(chd::Image &image) : chd_(&image), sectors_(image.sector_count()) {
    init();
}

void IsoReader::init() {
    auto pvd = read_sector(kPvdSector);
    if (std::memcmp(pvd.data(), kPvdMagic, sizeof kPvdMagic) != 0) {
        throw std::runtime_error("Missing ISO primary volume descriptor");
    }
    uint32_t root_lba = read_u32_le(&pvd[kPvdRootRecord + kRecLbaOffset]);
    uint32_t root_sz = read_u32_le(&pvd[kPvdRootRecord + kRecSizeOffset]);
    std::vector<uint32_t> visited;
    walk(root_lba, root_sz, "", 0, visited);
}

std::vector<uint8_t> IsoReader::read_sector(uint32_t lba) {
    if (lba >= sectors_) {
        throw std::runtime_error("ISO sector exceeds image");
    }
    if (chd_) {
        std::vector<uint8_t> buf;
        buf.reserve(kIsoSectorBytes);
        chd_->sectors(lba, kIsoSectorBytes, [&](const char *block, unsigned count) {
            buf.insert(buf.end(), reinterpret_cast<const uint8_t *>(block),
                       reinterpret_cast<const uint8_t *>(block) + count);
        });
        if (buf.size() != kIsoSectorBytes) {
            throw std::runtime_error("Truncated ISO sector");
        }
        return buf;
    }
    std::vector<uint8_t> buf(kIsoSectorBytes);
    file_->seekg(
        static_cast<std::streamoff>(static_cast<uint64_t>(lba) * sector_size_ + user_off_));
    file_->read(reinterpret_cast<char *>(buf.data()), kIsoSectorBytes);
    if (file_->gcount() != kIsoSectorBytes) {
        throw std::runtime_error("Truncated ISO sector");
    }
    return buf;
}

std::vector<uint8_t> IsoReader::read_extent(uint32_t lba, uint32_t size) {
    uint64_t count = (static_cast<uint64_t>(size) + kIsoSectorBytes - 1) / kIsoSectorBytes;
    if (static_cast<uint64_t>(lba) + count > sectors_) {
        throw std::runtime_error("ISO extent exceeds image");
    }
    if (chd_) {
        std::vector<uint8_t> out;
        out.reserve(size);
        chd_->sectors(lba, size, [&](const char *block, unsigned n) {
            out.insert(out.end(), reinterpret_cast<const uint8_t *>(block),
                       reinterpret_cast<const uint8_t *>(block) + n);
        });
        if (out.size() != size) {
            throw std::runtime_error("Truncated ISO extent");
        }
        return out;
    }
    std::vector<uint8_t> out(count * kIsoSectorBytes);
    for (uint64_t i = 0; i < count; ++i) {
        auto sec = read_sector(static_cast<uint32_t>(lba + i));
        std::memcpy(&out[i * kIsoSectorBytes], sec.data(), kIsoSectorBytes);
    }
    out.resize(size);
    return out;
}

void IsoReader::walk(uint32_t lba, uint32_t size, const std::string &prefix, int depth,
                     std::vector<uint32_t> &visited) {
    if (std::find(visited.begin(), visited.end(), lba) != visited.end() ||
        depth > kMaxDirectoryDepth || size > kMaxDirectoryBytes) {
        throw std::runtime_error("Invalid ISO directory tree");
    }
    visited.push_back(lba);
    auto data = read_extent(lba, size);
    size_t i = 0;
    while (i < data.size()) {
        uint8_t ln = data[i];
        if (ln == 0) {
            i = (i / kIsoSectorBytes + 1) * kIsoSectorBytes;
            continue;
        }
        check_record_length(i, ln, data.size());
        const uint8_t *rec = &data[i];
        i += ln;
        visit_record(rec, prefix, depth, visited);
    }
}

void IsoReader::visit_record(const uint8_t *rec, const std::string &prefix, int depth,
                             std::vector<uint32_t> &visited) {
    uint8_t ln = rec[0];
    uint32_t elba = read_u32_le(rec + kRecLbaOffset);
    uint32_t esz = read_u32_le(rec + kRecSizeOffset);
    uint8_t nlen = rec[kRecNameLenOffset];
    uint64_t extent_sectors = (static_cast<uint64_t>(esz) + kIsoSectorBytes - 1) / kIsoSectorBytes;
    if (nlen == 0 || nlen > ln - kRecNameOffset ||
        static_cast<uint64_t>(elba) + extent_sectors > sectors_) {
        throw std::runtime_error("Invalid ISO directory record extent");
    }
    const bool dot_name = rec[kRecNameOffset] == 0 || rec[kRecNameOffset] == 1;
    if (nlen == 1 && dot_name) {
        return;
    }
    std::string name(reinterpret_cast<const char *>(rec + kRecNameOffset), nlen);
    size_t semi = name.find(';');
    if (semi != std::string::npos) {
        name.resize(semi);
    }
    if (rec[kRecFlagsOffset] & kRecDirectoryFlag) {
        walk(elba, esz, prefix + name + "/", depth + 1, visited);
    } else {
        files_.push_back(IsoFile{prefix + name, elba, esz});
    }
}

} // namespace df
