// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "chd.h"
#include "editions.h"
#include "install.h"
#include <memory>
extern "C" {
extern "C" {
#include <motech/pack.h>
}
}
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>

namespace installer {

inline void require(bool valid) {
    if (!valid)
        throw std::runtime_error("Invalid disc. Select a complete TimeSplitters ISO, BIN or CHD.");
}

inline unsigned word(const char *p) {
    uint32_t value = 0;
    std::memcpy(&value, p, sizeof value); // Target architectures are little endian.
    return value;
}

struct Entry {
    unsigned sector, size;
};
using Directory = std::map<std::string, Entry>;

class Disc {
    chd::Image *compressed = nullptr;
    std::unique_ptr<std::istream> input;
    unsigned stride = 2048, offset = 0;
    uint64_t sectors = 0;

    std::string read(Entry file) {
        require(uint64_t(file.sector) + (uint64_t(file.size) + 2047) / 2048 <= sectors);
        if (compressed) {
            std::string result;
            result.reserve(file.size);
            compressed->sectors(file.sector, file.size, [&](const char *block, unsigned count) {
                result.append(block, count);
            });
            return result;
        }
        std::string data(file.size, '\0');
        input->seekg(static_cast<std::streamoff>(uint64_t(file.sector) * stride + offset));
        for (size_t pos = 0; pos < file.size; pos += 2048) {
            if (pos && stride != 2048)
                input->ignore(static_cast<std::streamsize>(stride - 2048));
            input->read(data.data() + pos,
                        static_cast<std::streamsize>(std::min<size_t>(2048, file.size - pos)));
        }
        return data;
    }

    Directory directory(Entry dir) {
        require(dir.size <= 16u * 1024u * 1024u);
        auto data = read(dir);
        Directory entries;
        for (size_t pos = 0; pos < data.size();) {
            auto p = data.data() + pos;
            unsigned len = static_cast<unsigned char>(p[0]);
            if (!len) {
                pos += 2048 - pos % 2048;
                continue;
            }
            require(len >= 34 && pos + len <= data.size() && pos % 2048 + len <= 2048);
            pos += len;
            unsigned count = static_cast<unsigned char>(p[32]);
            require(count && count <= len - 33);
            if (count == 1 && (p[33] == 0 || p[33] == 1))
                continue;
            std::string name(p + 33, count);
            name = name.substr(0, name.find(';'));
            for (char &c : name)
                if (c >= 'a' && c <= 'z')
                    c = static_cast<char>(c - ('a' - 'A'));
            require(entries.emplace(name, Entry{word(p + 2), word(p + 10)}).second);
        }
        return entries;
    }

  public:
    explicit Disc(const fs::path &path) : input(df::host::open_read(path)) {
        char head[16]{};
        input->read(head, sizeof head);
        if (!std::memcmp(head, "\0\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\0", 12)) {
            stride = 2352;
            offset = head[15] == 1 ? 16 : 24;
        }
        sectors = df::host::size(path) / stride;
    }

    explicit Disc(chd::Image &image) : compressed(&image), sectors(image.sector_count()) {}

    struct Contents {
        const Version &version;
        std::string elf;
        Directory packs, music;
    };

    /** A part of a file of the disc. */
    std::string range(Entry file, size_t from, size_t size) {
        require(from <= file.size && size <= file.size - from);
        const size_t skip = from % 2048;
        return read({file.sector + static_cast<unsigned>(from / 2048),
                     static_cast<unsigned>(skip + size)})
            .substr(skip);
    }

    Contents identify() {
        auto pvd = read({16, 2048});
        require(!pvd.compare(0, 7, "\1CD001\1"));
        auto files = directory({word(&pvd[158]), word(&pvd[166])});
        for (const auto &v : versions) {
            auto match = files.find(v.boot);
            if (match == files.end() || match->second.size != v.size)
                continue;
            auto elf = read(match->second);
            MoTechDigest digest{};
            motech_pack_sha256(elf.data(), elf.size(), &digest);
            char hash[65]{};
            motech_pack_digest_hex(&digest, hash);
            if (std::strcmp(hash, v.digest))
                continue;
            require(files.count("PAK") != 0);
            auto packs = directory(files.at("PAK"));
            require(packs.count("MISC.PAK") != 0 && files.count("MUSIC") != 0);
            auto music = directory(files.at("MUSIC"));
            std::erase_if(music, [](const auto &file) { return !file.first.ends_with(".MSC"); });
            require(!music.empty());
            return {v, std::move(elf), std::move(packs), std::move(music)};
        }
        throw std::runtime_error("Unsupported program. Choose USA v2.00, USA v1.10 or Europe.");
    }

    template <class Report> std::string extract(const fs::path &stage, Report report) {
        auto [v, elf, packs, music] = identify();
        df::host::make_dir(stage / "PAK");
        uint64_t bytes = 0;
        for (const auto &[name, e] : packs)
            if (name.ends_with(".PAK"))
                bytes += e.size;
        uint64_t total = 0;
        for (auto [name, e] : packs) {
            if (name.size() < 5 || name.substr(name.size() - 4) != ".PAK")
                continue;
            require(name.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-.") ==
                    std::string::npos);
            total += e.size;
            require(e.size && total <= sectors * 2048);
            // Prefix avoids reserved device names on Windows.
            auto out = output(stage / "PAK" / ("asset-" + name));
            const auto size = e.size;
            while (e.size) {
                unsigned chunk = std::min(e.size, 1024u * 1024u);
                *out << read({e.sector, chunk});
                e.sector += chunk / 2048;
                e.size -= chunk;
                report(name, size - e.size, size, total - e.size, bytes);
            }
            out->flush();
        }
        auto program = output(stage / v.boot);
        *program << elf;
        program->flush();
        auto metadata = output(stage / "version.json");
        *metadata << v.json;
        metadata->flush();
        return v.key;
    }
};

/** A disc image of the player, an ISO, a raw BIN or a CHD. It is read as it is and never
 *  written. */
class DiscImage {
    chd::Image image;
    bool packed;

  public:
    Disc disc;

    explicit DiscImage(const fs::path &path)
        : image(path), packed(image.prepare()), disc(packed ? Disc(image) : Disc(path)) {}

    // The disc reads through the image beside it.
    DiscImage(const DiscImage &) = delete;
    DiscImage &operator=(const DiscImage &) = delete;
};

} // namespace installer
