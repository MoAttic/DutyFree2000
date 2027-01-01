// SPDX-License-Identifier: GPL-3.0-or-later
#include "pack_file.h"
#include "host.h"
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace df::level {
namespace {
namespace fs = std::filesystem;

constexpr uint32_t kMaxFileBytes = 64u * 1024u * 1024u;
constexpr size_t kPackHeadBytes = 12;
/** What the setup puts before the name of a pack, since Windows reserves some names. */
constexpr std::string_view kStoredPrefix = "asset-";

/** A reader of byte ranges of a file. */
p4ck::Reader reader_of(std::istream &in) {
    return [&in](size_t offset, size_t size) {
        std::vector<uint8_t> bytes(size);
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));
        return bytes;
    };
}

/** The place of a pack in the search of the game. */
size_t rank(const fs::path &path) {
    constexpr std::array<std::string_view, 4> resident = {"MISC.PAK", "BG.PAK", "OB.PAK",
                                                          "SFX.PAK"};
    return static_cast<size_t>(std::ranges::find(resident, name_on_disc(path)) - resident.begin());
}
} // namespace

std::optional<PackFile> open_pack(const fs::path &path) {
    const uint64_t size = host::size(path);
    if (size < kPackHeadBytes || !std::in_range<size_t>(size)) {
        return std::nullopt;
    }
    PackFile pack{host::open_read(path), {}};
    const p4ck::Reader read = reader_of(*pack.in);
    if (!p4ck::is_pack(read(0, kPackHeadBytes))) {
        return std::nullopt;
    }
    pack.entries = p4ck::directory(read, static_cast<size_t>(size));
    return pack;
}

std::vector<uint8_t> load_entry(const PackFile &pack, const p4ck::Entry &entry) {
    if (entry.unpacked > kMaxFileBytes || entry.stored > kMaxFileBytes) {
        throw std::runtime_error("pack entry is too large");
    }
    return p4ck::unpack(reader_of(*pack.in)(entry.offset, entry.stored), entry);
}

std::vector<fs::path> packs_of(const fs::path &root) {
    if (!host::is_dir(root / "PAK")) {
        return {};
    }
    std::vector<fs::path> packs = host::list(root / "PAK");
    std::ranges::sort(packs, {}, [](const fs::path &path) { return std::pair(rank(path), path); });
    return packs;
}

std::string name_on_disc(const fs::path &path) {
    const std::string stored = path.filename().string();
    return stored.substr(stored.starts_with(kStoredPrefix) ? kStoredPrefix.size() : size_t{0});
}

OpenFileReader files_under(const fs::path &root) {
    return [root](const std::string &name) {
        const fs::path path = root / name;
        if (!host::is_file(path)) {
            throw std::runtime_error("The pack has no " + name);
        }
        std::vector<uint8_t> bytes(static_cast<size_t>(host::size(path)));
        host::open_read(path)->read(reinterpret_cast<char *>(bytes.data()),
                                    static_cast<std::streamsize>(bytes.size()));
        return bytes;
    };
}

std::vector<Listed> listed_in(const fs::path &root, std::string_view name) {
    const std::vector<uint8_t> list = files_under(root)(kDiscListFile);
    return listed_files({reinterpret_cast<const char *>(list.data()), list.size()}, name);
}

std::vector<uint8_t> listed_form(const fs::path &root, std::string_view pack,
                                 std::string_view name) {
    const std::vector<Listed> files = listed_in(root, pack);
    const auto found = std::ranges::find(files, name, &Listed::disc);
    if (found == files.end()) {
        throw std::runtime_error("no such file in " + std::string(pack));
    }
    return disc_form(*found, files_under(root));
}

void write_file(const fs::path &path, const std::vector<uint8_t> &bytes) {
    auto out = host::create(path);
    out->write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    out->flush();
}

std::string lower(std::string name) {
    for (char &c : name) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return name;
}

} // namespace df::level
