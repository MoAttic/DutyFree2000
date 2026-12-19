// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_versions.h"
#include "chd.h"
#include "df_elf.h"
#include "qcommon/com_sha256.h"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace df {

std::string sha256_hex(const void *data, size_t size) {
    char out[65]{};
    Com_SHA256(data, size, out);
    return std::string(out, 64);
}

std::string sha256_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw std::runtime_error("cannot open file for sha256: " + path.string());
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(in)),
                             std::istreambuf_iterator<char>());
    return sha256_hex(buf.data(), buf.size());
}

std::string to_upper_ascii(std::string_view s) {
    std::string out(s);
    for (char &c : out) {
        if (c >= 'a' && c <= 'z')
            c = static_cast<char>(c - 'a' + 'A');
    }
    return out;
}

std::string to_lower_ascii(std::string_view s) {
    std::string out(s);
    for (char &c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

static std::string trim_ws(std::string_view s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    return std::string(s.substr(a, b - a));
}

std::vector<VersionInfo> load_versions(const fs::path &path) {
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error("cannot open versions registry: " + path.string());
    nlohmann::ordered_json root = nlohmann::ordered_json::parse(in);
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
        if (v.id == id)
            return &v;
    }
    return nullptr;
}

const VersionInfo *detect_version_by_sha256(const std::vector<VersionInfo> &versions,
                                            std::string_view digest) {
    std::string low = to_lower_ascii(digest);
    for (const auto &v : versions) {
        if (to_lower_ascii(v.sha256) == low)
            return &v;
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
        if (eq == std::string_view::npos)
            continue;
        std::string k = to_upper_ascii(trim_ws(line.substr(0, eq)));
        std::string v = trim_ws(line.substr(eq + 1));
        if (k == "BOOT2") {
            std::string low = to_lower_ascii(v);
            size_t cd = low.find("cdrom0:");
            if (cd != std::string::npos && cd + 7 < v.size() &&
                (v[cd + 7] == '\\' || v[cd + 7] == '/')) {
                size_t start = cd + 8;
                size_t end = start;
                while (end < v.size() && v[end] != ';' && v[end] != ' ' && v[end] != '\t' &&
                       v[end] != '\r')
                    ++end;
                out["boot_file"] = to_upper_ascii(v.substr(start, end - start));
            } else {
                out["boot_file"] = to_upper_ascii(v);
            }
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
    std::ifstream in(cue_path);
    if (!in)
        throw std::runtime_error("cannot locate binary for cue sheet " + cue_path.string());
    std::string line;
    while (std::getline(in, line)) {
        std::string trimmed = trim_ws(line);
        if (trimmed.size() >= 6 && to_upper_ascii(trimmed.substr(0, 4)) == "FILE") {
            size_t q1 = trimmed.find('"');
            if (q1 != std::string::npos) {
                size_t q2 = trimmed.find('"', q1 + 1);
                if (q2 != std::string::npos) {
                    fs::path cand = base_dir / trimmed.substr(q1 + 1, q2 - q1 - 1);
                    if (fs::is_regular_file(cand))
                        return cand;
                }
            }
        }
    }
    fs::path sib = cue_path;
    sib.replace_extension(".bin");
    if (fs::is_regular_file(sib))
        return sib;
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
    file_.open(image_path, std::ios::binary);
    if (!file_)
        throw std::runtime_error("cannot open disc image: " + image_path.string());
    file_.seekg(0, std::ios::end);
    uint64_t total_size = static_cast<uint64_t>(file_.tellg());
    file_.seekg(0, std::ios::beg);

    uint8_t head[32]{};
    file_.read(reinterpret_cast<char *>(head), sizeof head);
    std::streamsize got = file_.gcount();
    static constexpr uint8_t sync[12] = {0,    0xff, 0xff, 0xff, 0xff, 0xff,
                                         0xff, 0xff, 0xff, 0xff, 0xff, 0};
    if (got >= 16 && std::memcmp(head, sync, 12) == 0) {
        sector_size_ = 2352;
        user_off_ = (head[15] == 1) ? 16 : 24;
    } else {
        sector_size_ = 2048;
        user_off_ = 0;
    }
    file_.clear();
    sectors_ = total_size / sector_size_;
    init();
}

IsoReader::IsoReader(chd::Image &image) : chd_(&image), sectors_(image.sector_count()) {
    init();
}

void IsoReader::init() {
    auto pvd = read_sector(16);
    static constexpr uint8_t magic[7] = {1, 'C', 'D', '0', '0', '1', 1};
    if (std::memcmp(pvd.data(), magic, 7) != 0) {
        throw std::runtime_error("Missing ISO primary volume descriptor");
    }
    uint32_t root_lba = read_u32_le(&pvd[158]);
    uint32_t root_sz = read_u32_le(&pvd[166]);
    std::vector<uint32_t> visited;
    walk(root_lba, root_sz, "", 0, visited);
}

std::vector<uint8_t> IsoReader::read_sector(uint32_t lba) {
    if (lba >= sectors_)
        throw std::runtime_error("ISO sector exceeds image");
    if (chd_) {
        std::vector<uint8_t> buf;
        buf.reserve(2048);
        chd_->sectors(lba, 2048, [&](const char *block, unsigned count) {
            buf.insert(buf.end(), reinterpret_cast<const uint8_t *>(block),
                       reinterpret_cast<const uint8_t *>(block) + count);
        });
        if (buf.size() != 2048)
            throw std::runtime_error("Truncated ISO sector");
        return buf;
    }
    std::vector<uint8_t> buf(2048);
    file_.seekg(static_cast<std::streamoff>(static_cast<uint64_t>(lba) * sector_size_ + user_off_));
    file_.read(reinterpret_cast<char *>(buf.data()), 2048);
    if (file_.gcount() != 2048)
        throw std::runtime_error("Truncated ISO sector");
    return buf;
}

std::vector<uint8_t> IsoReader::read_extent(uint32_t lba, uint32_t size) {
    uint64_t count = (static_cast<uint64_t>(size) + 2047) / 2048;
    if (static_cast<uint64_t>(lba) + count > sectors_)
        throw std::runtime_error("ISO extent exceeds image");
    if (chd_) {
        std::vector<uint8_t> out;
        out.reserve(size);
        chd_->sectors(lba, size, [&](const char *block, unsigned n) {
            out.insert(out.end(), reinterpret_cast<const uint8_t *>(block),
                       reinterpret_cast<const uint8_t *>(block) + n);
        });
        if (out.size() != size)
            throw std::runtime_error("Truncated ISO extent");
        return out;
    }
    std::vector<uint8_t> out(count * 2048);
    for (uint64_t i = 0; i < count; ++i) {
        auto sec = read_sector(static_cast<uint32_t>(lba + i));
        std::memcpy(&out[i * 2048], sec.data(), 2048);
    }
    out.resize(size);
    return out;
}

void IsoReader::walk(uint32_t lba, uint32_t size, const std::string &prefix, int depth,
                     std::vector<uint32_t> &visited) {
    if (std::find(visited.begin(), visited.end(), lba) != visited.end() || depth > 32 ||
        size > 16u * 1024u * 1024u) {
        throw std::runtime_error("Invalid ISO directory tree");
    }
    visited.push_back(lba);
    auto data = read_extent(lba, size);
    size_t i = 0;
    while (i < data.size()) {
        uint8_t ln = data[i];
        if (ln == 0) {
            i = (i / 2048 + 1) * 2048;
            continue;
        }
        if (ln < 34 || i + ln > data.size() || (i % 2048) + ln > 2048) {
            throw std::runtime_error("Invalid ISO directory record length");
        }
        const uint8_t *rec = &data[i];
        i += ln;
        uint32_t elba = read_u32_le(rec + 2);
        uint32_t esz = read_u32_le(rec + 10);
        uint8_t nlen = rec[32];
        if (nlen == 0 || nlen > ln - 33 ||
            static_cast<uint64_t>(elba) + (static_cast<uint64_t>(esz) + 2047) / 2048 > sectors_) {
            throw std::runtime_error("Invalid ISO directory record extent");
        }
        if (nlen == 1 && (rec[33] == 0 || rec[33] == 1))
            continue;
        std::string name(reinterpret_cast<const char *>(rec + 33), nlen);
        size_t semi = name.find(';');
        if (semi != std::string::npos)
            name.resize(semi);
        if (rec[25] & 2u) {
            walk(elba, esz, prefix + name + "/", depth + 1, visited);
        } else {
            files_.push_back(IsoFile{prefix + name, elba, esz});
        }
    }
}

} // namespace df
