// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_export.h"
#include "host.h"
#include "level_scene.h"
#include "level_texture.h"
#include "p4ck.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <ios>
#include <map>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

namespace df::level {
namespace {
namespace fs = std::filesystem;

constexpr uint32_t kMaxFileBytes = 64u * 1024u * 1024u;
constexpr size_t kPackHeadBytes = 12;
/** The most bytes of decoded texels of one level. */
constexpr size_t kMaxAlbedoBytes = 256ull * 1024ull * 1024ull;
/** The folder of the stage that takes the light scenes and albedo files. */
constexpr const char *kLevelsFolder = "levels";

/** A pack entry name in lower case. */
std::string lower(std::string name) {
    for (char &c : name) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return name;
}

/** The number after a prefix of a name, when the name starts so. */
std::optional<uint32_t> number_after(const std::string &name, std::string_view prefix) {
    uint32_t number = 0;
    if (!name.starts_with(prefix) ||
        std::from_chars(name.data() + prefix.size(), name.data() + name.size(), number).ec !=
            std::errc{}) {
        return std::nullopt;
    }
    return number;
}

/** The level number of a pack entry that is a level background file. */
std::optional<uint32_t> level_of(const std::string &entry) {
    const std::string name = lower(entry);
    const auto number = number_after(name, "bg/level");
    if (!number) {
        return std::nullopt;
    }
    const std::string digits = std::to_string(*number);
    if (name != "bg/level" + digits + "/level" + digits + ".raw") {
        return std::nullopt;
    }
    return number;
}

/** The texture number of a pack entry that is a numbered texture, textures/NNNN.qpm. */
std::optional<uint32_t> texture_of(const std::string &entry) {
    constexpr size_t kDigits = 4;
    const std::string name = lower(entry);
    const auto number = number_after(name, "textures/");
    if (!number) {
        return std::nullopt;
    }
    std::string digits = std::to_string(*number);
    if (digits.size() < kDigits) {
        digits.insert(0, kDigits - digits.size(), '0');
    }
    if (name != "textures/" + digits + ".qpm") {
        return std::nullopt;
    }
    return number;
}

/** A reader of byte ranges of a file. */
p4ck::Reader reader_of(std::istream &in) {
    return [&in](size_t offset, size_t size) {
        std::vector<uint8_t> bytes(size);
        in.seekg(static_cast<std::streamoff>(offset));
        in.read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));
        return bytes;
    };
}

/** Writes one file of a level. */
void write(const fs::path &path, const std::vector<uint8_t> &bytes) {
    auto out = host::create(path);
    out->write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    out->flush();
}

/** One open pack and its directory. */
struct Pack {
    std::unique_ptr<std::istream> in;
    std::vector<p4ck::Entry> entries;
};

/** An entry of a pack of the index. */
struct Place {
    size_t pack;
    size_t entry;
};

/** Where the levels and numbered textures of all packs are. The first pack that holds one wins. */
struct Index {
    std::vector<Pack> packs;
    std::map<uint32_t, Place> levels;
    std::map<uint32_t, Place> textures;
};

/** Opens a pack and notes what it holds. Other files are not packs. */
void index_pack(const fs::path &path, Index &index, ExportReport &report) {
    const uint64_t size = host::size(path);
    if (size < kPackHeadBytes || !std::in_range<size_t>(size)) {
        return;
    }
    Pack pack{host::open_read(path), {}};
    const p4ck::Reader read = reader_of(*pack.in);
    // The game passes over a file without the magic.
    if (!p4ck::is_pack(read(0, kPackHeadBytes))) {
        return;
    }
    try {
        pack.entries = p4ck::directory(read, static_cast<size_t>(size));
    } catch (const std::ios_base::failure &) {
        throw;
    } catch (const std::runtime_error &e) {
        report.refused.push_back(path.filename().string() + ": " + e.what());
        return;
    }
    const size_t at = index.packs.size();
    for (size_t i = 0; i < pack.entries.size(); ++i) {
        if (const auto level = level_of(pack.entries[i].name)) {
            index.levels.try_emplace(*level, Place{at, i});
        } else if (const auto texture = texture_of(pack.entries[i].name)) {
            index.textures.try_emplace(*texture, Place{at, i});
        }
    }
    index.packs.push_back(std::move(pack));
}

/** The unpacked bytes of an entry of the index. */
std::vector<uint8_t> load(const Index &index, const Place &place) {
    const Pack &pack = index.packs[place.pack];
    const p4ck::Entry &entry = pack.entries[place.entry];
    if (entry.unpacked > kMaxFileBytes || entry.stored > kMaxFileBytes) {
        throw Refused("pack entry is too large");
    }
    const p4ck::Reader read = reader_of(*pack.in);
    return p4ck::unpack(read(entry.offset, entry.stored), entry);
}

/** The decoded texture of one material. Its refusal names the texture. */
AlbedoTexture texture_named(const Index &index, uint32_t material) {
    const std::string subject = "texture " + std::to_string(material);
    const auto place = index.textures.find(material);
    if (place == index.textures.end()) {
        throw Refused(subject + " is in no pack");
    }
    try {
        return decode_albedo(load(index, place->second));
    } catch (const std::ios_base::failure &) {
        throw;
    } catch (const std::runtime_error &e) {
        throw Refused(subject + ": " + e.what());
    }
}

/** The decoded textures of the materials of a scene, in the order of their numbers. */
std::vector<AlbedoTexture> albedo_of(const Index &index, const Scene &scene) {
    std::vector<AlbedoTexture> textures;
    size_t bytes = 0;
    for (const auto &[material, flags] : scene.materials) {
        AlbedoTexture texture = texture_named(index, material);
        texture.material = material;
        texture.flags = flags;
        bytes += texture.rgba.size();
        if (bytes > kMaxAlbedoBytes) {
            throw Refused("level textures are too large");
        }
        textures.push_back(std::move(texture));
    }
    return textures;
}

/** Decodes one level and writes its files. All of them are built before any is written. */
void export_level(const fs::path &root, const Index &index, uint32_t number, const Place &place) {
    // Story and arcade levels never call roomlightSet, so none of their rooms is live.
    const Scene scene = decode(load(index, place), {});
    const auto binary = encode(scene, MOTECH_LIGHT_FILE_BINARY);
    const auto json = encode(scene, MOTECH_LIGHT_FILE_JSON);
    const auto albedo = encode_albedo(albedo_of(index, scene));
    const std::string name = "level" + std::to_string(number);
    write(root / kLevelsFolder / (name + ".light_scene.bin"), binary);
    write(root / kLevelsFolder / (name + ".light_scene.json"), json);
    write(root / kLevelsFolder / (name + ".albedo.bin"), albedo);
}

} // namespace

ExportReport export_lighting(const fs::path &root) {
    ExportReport report;
    std::vector<fs::path> packs = host::list(root / "PAK");
    std::sort(packs.begin(), packs.end());
    host::make_dirs(root / kLevelsFolder);
    Index index;
    for (const fs::path &pack : packs) {
        index_pack(pack, index, report);
    }
    for (const auto &[number, place] : index.levels) {
        try {
            export_level(root, index, number, place);
            ++report.levels;
        } catch (const std::ios_base::failure &) {
            throw;
        } catch (const std::runtime_error &e) {
            report.refused.push_back("level " + std::to_string(number) + ": " + e.what());
        }
    }
    return report;
}

} // namespace df::level
