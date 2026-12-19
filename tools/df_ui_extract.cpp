// SPDX-License-Identifier: GPL-3.0-or-later
#include "df_ui_extract.h"
#include "chd.h"
#include "df_elf.h"
#include "df_recomp.h"
#include "df_versions.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <map>
#include <memory>
#include <set>
#include <sstream>
#include <stdexcept>
#include <zlib.h>

namespace fs = std::filesystem;

namespace df {

namespace {

constexpr size_t kMaxEntry = 64u * 1024u * 1024u;
constexpr size_t kMaxDirectory = 8u * 1024u * 1024u;
const std::array<const char *, 5> kFontTextures = {"font09", "font07", "newsfont", "squarefont",
                                                   "itckabelfont"};
const std::array<const char *, 5> kFontSymbols = {"h09font", "h07font", "newsfont", "squarefont",
                                                  "itckabelfont"};
const std::array<const char *, 5> kLanguages = {"english", "french", "italian", "german",
                                                "spanish"};

void append_u16_le(std::vector<uint8_t> &out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

void append_u32_le(std::vector<uint8_t> &out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

std::vector<uint8_t> inflate_gzip_exact(std::span<const uint8_t> src, size_t expected) {
    z_stream zs{};
    if (inflateInit2(&zs, 16 + MAX_WBITS) != Z_OK)
        throw std::runtime_error("zlib init failed");
    std::vector<uint8_t> out(expected + 1);
    zs.next_in = const_cast<Bytef *>(src.data());
    zs.avail_in = static_cast<uInt>(src.size());
    zs.next_out = out.data();
    zs.avail_out = static_cast<uInt>(out.size());
    int ret = inflate(&zs, Z_FINISH);
    size_t produced = zs.total_out;
    uInt leftover = zs.avail_in;
    inflateEnd(&zs);
    if (ret != Z_STREAM_END || leftover != 0 || produced != expected) {
        throw std::runtime_error("Invalid compressed P4CK texture");
    }
    out.resize(expected);
    return out;
}

unsigned bit_length_u32(uint32_t x) {
    unsigned n = 0;
    while (x > 0) {
        x >>= 1;
        ++n;
    }
    return n;
}

std::vector<uint8_t> encode_string_table(const std::vector<std::string> &strings) {
    std::vector<uint8_t> out;
    append_u32_le(out, static_cast<uint32_t>(strings.size()));
    for (const auto &s : strings) {
        append_u32_le(out, static_cast<uint32_t>(s.size()));
        out.insert(out.end(), s.begin(), s.end());
    }
    return out;
}

std::vector<uint8_t> encode_widget_table(std::span<const uint8_t> items) {
    if ((items.size() % 32) != 0)
        throw std::runtime_error("Invalid widget table size");
    size_t count = items.size() / 32;
    std::vector<uint8_t> out;
    append_u32_le(out, static_cast<uint32_t>(count));
    for (size_t i = 0; i < count; ++i) {
        const uint8_t *p = &items[i * 32];
        // Input: <I4HI4H2I (32 bytes), output: <I3HI4H (22 bytes)
        append_u32_le(out, read_u32_le(p + 0));
        append_u16_le(out, read_u16_le(p + 6));
        append_u16_le(out, read_u16_le(p + 8));
        append_u16_le(out, read_u16_le(p + 10));
        append_u32_le(out, read_u32_le(p + 12));
        append_u16_le(out, read_u16_le(p + 16));
        append_u16_le(out, read_u16_le(p + 18));
        append_u16_le(out, read_u16_le(p + 20));
        append_u16_le(out, read_u16_le(p + 22));
    }
    return out;
}

std::vector<UiRecord> extract_program_assets(const std::vector<uint8_t> &elf_bytes,
                                             const std::string &version,
                                             const fs::path &symbols_path) {
    Elf elf(elf_bytes);
    const ElfSection *rodata = elf.section(".rodata");
    if (!rodata)
        throw std::runtime_error("Missing ELF read-only data");

    struct SymRow {
        std::string kind, name;
        uint32_t addr, size;
    };
    std::vector<SymRow> symbols;
    std::ifstream in(symbols_path);
    if (!in)
        throw std::runtime_error("cannot open " + symbols_path.string());
    std::string line;
    std::string prefix = version + "\t";
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        if (line.rfind(prefix, 0) != 0)
            continue;
        std::vector<std::string> f;
        size_t pos = 0;
        while (true) {
            size_t t = line.find('\t', pos);
            if (t == std::string::npos) {
                f.push_back(line.substr(pos));
                break;
            }
            f.push_back(line.substr(pos, t - pos));
            pos = t + 1;
        }
        if (f.size() == 5) {
            symbols.push_back(SymRow{f[1], f[2],
                                     static_cast<uint32_t>(std::stoul(f[3], nullptr, 16)),
                                     static_cast<uint32_t>(std::stoul(f[4], nullptr, 16))});
        }
    }

    std::map<std::string, std::pair<uint32_t, uint32_t>> tables;
    std::map<uint32_t, uint32_t> items_at;
    for (const auto &s : symbols) {
        if (s.kind == "data")
            tables[s.name] = {s.addr, s.size};
        else if (s.kind == "items")
            items_at[s.addr] = s.size;
    }

    std::vector<UiRecord> out;
    auto [f_addr, f_size] = tables.at("fonts");
    auto font_table = elf.view(f_addr, f_size);
    for (size_t i = 0; i < 5 && (i + 1) * 24 <= font_table.size(); ++i) {
        const uint8_t *p = &font_table[i * 24];
        uint32_t glyphs = read_u32_le(p + 0);
        uint32_t extra = read_u32_le(p + 4);
        uint32_t grid = read_u32_le(p + 8);
        uint32_t height = read_u32_le(p + 12);
        uint32_t line_height = read_u32_le(p + 20);
        auto [addr, sz] = tables.at(kFontSymbols[i]);
        if (addr != glyphs || (sz % 10) != 0)
            throw std::runtime_error("Unexpected font glyph table");
        std::vector<uint8_t> metrics;
        append_u32_le(metrics, height);
        append_u32_le(metrics, line_height);
        append_u32_le(metrics, sz / 10u);
        auto gview = elf.view(glyphs, sz);
        metrics.insert(metrics.end(), gview.begin(), gview.end());
        append_u32_le(metrics, 0x480u / 2u);
        auto eview = elf.view(extra, 0x480u);
        metrics.insert(metrics.end(), eview.begin(), eview.end());
        append_u32_le(metrics, 0x1E4u / 2u);
        auto rview = elf.view(grid, 0x1E4u);
        metrics.insert(metrics.end(), rview.begin(), rview.end());
        out.push_back(UiRecord{2, std::string("font/") + kFontTextures[i], std::move(metrics)});
    }

    if (version == "us-1.1") {
        if (static_cast<uint64_t>(rodata->offset) + rodata->size > elf_bytes.size()) {
            throw std::runtime_error("Invalid .rodata bounds");
        }
        auto is_first = [](uint8_t c) { return c >= 0x20 && c != 0x7f; };
        auto is_rest = [](uint8_t c) {
            return (c >= 0x20 && c != 0x7f) || c == '\t' || c == '\r' || c == '\n';
        };
        size_t i = 0;
        while (i < rodata->size) {
            if (i == 0 || elf_bytes[rodata->offset + i - 1] == 0) {
                if (is_first(elf_bytes[rodata->offset + i])) {
                    size_t j = i + 1;
                    while (j < rodata->size && is_rest(elf_bytes[rodata->offset + j]))
                        ++j;
                    if (j < rodata->size && elf_bytes[rodata->offset + j] == 0) {
                        std::string s(
                            reinterpret_cast<const char *>(&elf_bytes[rodata->offset + i]), j - i);
                        std::ostringstream nm;
                        nm << "string/en/" << std::hex << std::setfill('0') << std::setw(8)
                           << (rodata->addr + static_cast<uint32_t>(i));
                        out.push_back(UiRecord{3, nm.str(), encode_string_table({s})});
                        i = j + 1;
                        continue;
                    }
                }
            }
            ++i;
        }
    } else {
        for (const char *lang : kLanguages) {
            auto [laddr, lsize] = tables.at(lang);
            auto view = elf.view(laddr, lsize);
            std::vector<uint32_t> ptrs;
            bool any_nz = false;
            for (size_t i = 0; i + 4 <= view.size(); i += 4) {
                uint32_t p = read_u32_le(&view[i]);
                if (p != 0)
                    any_nz = true;
                ptrs.push_back(p);
            }
            if (any_nz) {
                std::vector<std::string> strings;
                strings.reserve(ptrs.size());
                for (uint32_t p : ptrs)
                    strings.push_back(elf.string_at(p));
                out.push_back(
                    UiRecord{3, std::string("language/") + lang, encode_string_table(strings)});
            }
        }
    }

    for (const auto &s : symbols) {
        if (s.kind == "layout") {
            if (s.size != 16)
                throw std::runtime_error("Unexpected static layout header");
            auto hdr = elf.view(s.addr, s.size);
            uint32_t waddr = s.addr + s.size;
            std::vector<uint8_t> payload(hdr.begin(), hdr.end());
            std::span<const uint8_t> witems;
            if (s.name.find("_menu") != std::string::npos) {
                if (auto it = items_at.find(waddr); it != items_at.end()) {
                    witems = elf.view(waddr, it->second);
                }
            }
            auto wt = encode_widget_table(witems);
            payload.insert(payload.end(), wt.begin(), wt.end());
            std::ostringstream nm;
            nm << "layout/" << s.name << "/" << std::hex << std::setfill('0') << std::setw(8)
               << s.addr;
            out.push_back(UiRecord{4, nm.str(), std::move(payload)});
        } else if (s.kind == "items") {
            std::vector<uint8_t> payload(16, 0);
            auto wt = encode_widget_table(elf.view(s.addr, s.size));
            payload.insert(payload.end(), wt.begin(), wt.end());
            std::ostringstream nm;
            nm << "layout/" << s.name << "/" << std::hex << std::setfill('0') << std::setw(8)
               << s.addr;
            out.push_back(UiRecord{4, nm.str(), std::move(payload)});
        }
    }
    return out;
}

} // namespace

std::vector<uint8_t> decode_qpm_texture(std::span<const uint8_t> data) {
    size_t scan_limit = std::min<size_t>(data.size(), 128);
    std::vector<std::string> lines;
    size_t pos = 0;
    for (int k = 0; k < 3; ++k) {
        size_t nl = pos;
        while (nl < scan_limit && data[nl] != '\n')
            ++nl;
        if (nl >= scan_limit)
            throw std::runtime_error("Truncated QPM header");
        lines.emplace_back(reinterpret_cast<const char *>(&data[pos]), nl - pos);
        pos = nl + 1;
    }

    const std::string &magic = lines[0];
    if (magic != "Q8" && magic != "M8" && magic != "Q6") {
        throw std::runtime_error("Invalid QPM dimensions or type");
    }

    uint32_t width = 0, height = 0;
    {
        std::istringstream ds(lines[1]);
        std::string w_str, h_str, extra;
        if (!(ds >> w_str >> h_str) || (ds >> extra)) {
            throw std::runtime_error("Invalid QPM dimensions or type");
        }
        auto all_digits = [](const std::string &s) {
            return !s.empty() && s.size() <= 4 &&
                   std::all_of(s.begin(), s.end(),
                               [](unsigned char c) { return c >= '0' && c <= '9'; });
        };
        if (!all_digits(w_str) || !all_digits(h_str))
            throw std::runtime_error("Invalid QPM dimensions or type");
        width = static_cast<uint32_t>(std::stoul(w_str));
        height = static_cast<uint32_t>(std::stoul(h_str));
    }
    if (width == 0 || width > 4096 || height == 0 || height > 4096) {
        throw std::runtime_error("QPM dimensions exceed archive limits");
    }

    std::vector<std::string> opts;
    {
        std::istringstream ls(lines[2]);
        std::string tok;
        while (ls >> tok)
            opts.push_back(tok);
    }

    uint32_t levels = 1, colors = 0;
    if (magic == "Q6") {
        if (opts.size() != 1 || opts[0] != "255")
            throw std::runtime_error("Invalid Q6 header");
    } else {
        size_t want_len = (magic == "M8") ? 4 : 3;
        if (opts.size() != want_len || opts[0] != "255" || opts[1] != "v" || opts[2] != "256") {
            throw std::runtime_error("Invalid indexed QPM header");
        }
        colors = 256;
        if (magic == "M8") {
            if (opts[3].empty() || opts[3].size() > 2 ||
                !std::all_of(opts[3].begin(), opts[3].end(),
                             [](unsigned char c) { return c >= '0' && c <= '9'; })) {
                throw std::runtime_error("Invalid M8 level count");
            }
            levels = static_cast<uint32_t>(std::stoul(opts[3]));
        }
    }
    if (levels == 0 || levels > bit_length_u32(std::min(width, height))) {
        throw std::runtime_error("QPM mip levels exceed the image");
    }

    size_t expected = 4u * colors;
    for (uint32_t i = 0; i < levels; ++i) {
        expected +=
            static_cast<size_t>(width >> i) * static_cast<size_t>(height >> i) * (colors ? 1u : 4u);
    }
    if (data.size() - pos != expected) {
        throw std::runtime_error("QPM pixel or CLUT length differs from header");
    }

    std::vector<uint8_t> out;
    out.reserve(16 + expected);
    append_u32_le(out, width);
    append_u32_le(out, height);
    append_u32_le(out, levels);
    append_u32_le(out, colors);
    out.insert(out.end(), data.begin() + static_cast<std::ptrdiff_t>(pos), data.end());
    return out;
}

std::vector<std::pair<std::string, std::vector<uint8_t>>>
extract_pack_textures(const PackReader &read, size_t size) {
    if (size < 12)
        throw std::runtime_error("Invalid P4CK directory");
    auto hdr = read(0, 12);
    if (hdr.size() != 12 || std::memcmp(hdr.data(), "P4CK", 4) != 0)
        throw std::runtime_error("Invalid P4CK directory");
    uint32_t start = read_u32_le(&hdr[4]);
    uint32_t length = read_u32_le(&hdr[8]);
    if (start < 12 || static_cast<uint64_t>(start) + length != size || length > kMaxDirectory ||
        (length % 60) != 0) {
        throw std::runtime_error("Invalid P4CK directory");
    }
    auto directory = read(start, length);
    std::set<std::string> seen;
    std::vector<std::pair<std::string, std::vector<uint8_t>>> out;
    for (size_t off = 0; off < directory.size(); off += 60) {
        const uint8_t *rec = &directory[off];
        const void *nul = std::memchr(rec, 0, 48);
        uint32_t e_off = read_u32_le(rec + 48);
        uint32_t unpacked = read_u32_le(rec + 52);
        uint32_t compressed = read_u32_le(rec + 56);
        uint32_t stored = compressed ? compressed : unpacked;
        size_t nlen = nul ? static_cast<size_t>(static_cast<const uint8_t *>(nul) - rec) : 48;
        if (!nul || nlen == 0 || static_cast<uint64_t>(e_off) + stored > start ||
            (stored > 0 && e_off < 12)) {
            throw std::runtime_error("Invalid P4CK entry");
        }
        std::string name(reinterpret_cast<const char *>(rec), nlen);
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".qpm") != 0 || unpacked == 0)
            continue;
        if (!seen.insert(name).second || unpacked > kMaxEntry || stored > kMaxEntry) {
            throw std::runtime_error("Invalid P4CK texture entry");
        }
        auto raw = read(e_off, stored);
        if (compressed) {
            raw = inflate_gzip_exact(raw, unpacked);
        }
        try {
            out.emplace_back(name, decode_qpm_texture(raw));
        } catch (const std::exception &err) {
            throw std::runtime_error(name + ": " + err.what());
        }
    }
    return out;
}

size_t write_ui_archive(const fs::path &disc_path, const fs::path &output_path,
                        const std::optional<std::string> &expected_version,
                        const fs::path &data_dir) {
    if (output_path.extension() != ".tsui") {
        throw std::runtime_error("Archive output must use the ignored .tsui suffix");
    }
    if (fs::weakly_canonical(output_path) == fs::weakly_canonical(disc_path)) {
        throw std::runtime_error("Archive output must differ from the input image");
    }
    fs::path parent = fs::absolute(output_path).parent_path();
    fs::create_directories(parent);
    fs::path scratch = parent / (".tsui-tmp-" + std::to_string(std::rand()));
    fs::create_directories(scratch);
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } cleanup{scratch};

    std::unique_ptr<chd::Image> chd_img;
    std::unique_ptr<IsoReader> iso_ptr;
    std::string ext = to_lower_ascii(disc_path.extension().string());
    if (ext == ".chd") {
        chd_img = std::make_unique<chd::Image>(disc_path);
        if (!chd_img->prepare()) {
            throw std::runtime_error("Invalid CHD image: " + disc_path.string());
        }
        iso_ptr = std::make_unique<IsoReader>(*chd_img);
    } else {
        fs::path source = (ext == ".cue") ? resolve_cue_bin(disc_path) : disc_path;
        iso_ptr = std::make_unique<IsoReader>(source);
    }

    IsoReader &iso = *iso_ptr;
    std::map<std::string, std::pair<uint32_t, uint32_t>> entries;
    for (const auto &f : iso.files()) {
        if (!entries.emplace(to_upper_ascii(f.path), std::make_pair(f.lba, f.size)).second) {
            throw std::runtime_error("Duplicate ISO file names");
        }
    }
    auto versions = load_versions(data_dir / "versions.json");
    std::string found_version;
    std::vector<uint8_t> elf_data;
    for (const auto &v : versions) {
        auto it = entries.find(v.disc_id);
        if (it != entries.end() && it->second.second == v.elf_size) {
            auto candidate = iso.read_extent(it->second.first, it->second.second);
            if (const auto *matched = detect_version_by_sha256(
                    versions, sha256_hex(candidate.data(), candidate.size()))) {
                found_version = matched->id;
                elf_data = std::move(candidate);
                break;
            }
        }
    }
    if (found_version.empty())
        throw std::runtime_error("Disc boot ELF does not match the version registry");
    if (expected_version && *expected_version != found_version) {
        throw std::runtime_error("Expected " + *expected_version + " disc. Found " + found_version);
    }

    auto records = extract_program_assets(elf_data, found_version, data_dir / "ui_symbols.tsv");
    if (!entries.count("PAK/MISC.PAK"))
        throw std::runtime_error("Missing UI texture bank PAK/MISC.PAK");

    std::set<std::string> font_textures;
    for (const char *ft : kFontTextures)
        font_textures.insert(std::string("textures/misc/") + ft + ".qpm");

    for (const auto &[path, loc] : entries) {
        if (path.size() < 4 || path.compare(path.size() - 4, 4, ".PAK") != 0)
            continue;
        uint32_t sector = loc.first;
        uint32_t psize = loc.second;
        PackReader reader = [&](size_t offset, size_t length) {
            if (offset + length > psize)
                throw std::runtime_error("PAK read exceeds its ISO extent");
            uint32_t block = static_cast<uint32_t>(offset / 2048);
            uint32_t local = static_cast<uint32_t>(offset % 2048);
            auto raw = iso.read_extent(sector + block, local + static_cast<uint32_t>(length));
            return std::vector<uint8_t>(raw.begin() + static_cast<std::ptrdiff_t>(local),
                                        raw.end());
        };
        std::string lower_path = to_lower_ascii(path);
        for (auto &[name, pixels] : extract_pack_textures(reader, psize)) {
            font_textures.erase(name);
            records.push_back(UiRecord{1, lower_path + "/" + name, std::move(pixels)});
        }
    }
    if (!font_textures.empty()) {
        throw std::runtime_error("Missing UI font texture " + *font_textures.begin());
    }

    fs::path temp = scratch / output_path.filename();
    {
        std::ofstream out(temp, std::ios::binary);
        uint8_t header[8] = {'T', 'S', 'U', 'I', 0, 0, 0, 0};
        uint32_t count = static_cast<uint32_t>(records.size());
        header[4] = static_cast<uint8_t>(count & 0xFFu);
        header[5] = static_cast<uint8_t>((count >> 8) & 0xFFu);
        header[6] = static_cast<uint8_t>((count >> 16) & 0xFFu);
        header[7] = static_cast<uint8_t>((count >> 24) & 0xFFu);
        out.write(reinterpret_cast<const char *>(header), 8);
        for (const auto &r : records) {
            std::vector<uint8_t> meta;
            append_u32_le(meta, r.kind);
            append_u32_le(meta, static_cast<uint32_t>(r.name.size()));
            append_u32_le(meta, static_cast<uint32_t>(r.payload.size()));
            out.write(reinterpret_cast<const char *>(meta.data()),
                      static_cast<std::streamsize>(meta.size()));
            out.write(r.name.data(), static_cast<std::streamsize>(r.name.size()));
            out.write(reinterpret_cast<const char *>(r.payload.data()),
                      static_cast<std::streamsize>(r.payload.size()));
        }
    }
    fs::rename(temp, output_path);
    return records.size();
}

} // namespace df
