// SPDX-License-Identifier: GPL-3.0-or-later
#include "level_export.h"
#include "host.h"
#include "level_light.h"
#include "level_scene.h"
#include "level_texture.h"
#include "pack_file.h"
#include <charconv>
#include <ios>
#include <map>
#include <optional>
#include <string_view>
#include <utility>

namespace df::level {
namespace {
namespace fs = std::filesystem;

/** The most bytes of decoded texels of one level. */
constexpr size_t kMaxAlbedoBytes = 256ull * 1024ull * 1024ull;
/** The folder of the stage that takes the light scenes and albedo files. */
constexpr const char *kLevelsFolder = "levels";
/** The packs of the disc that hold the levels and their textures. */
constexpr const char *kLevelPack = "BG.PAK", *kTexturePack = "MISC.PAK";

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

/** The level number of a disc name that is a level background file. */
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

/** The texture number of a disc name that is a numbered texture, textures/NNNN.qpm. */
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

/** The open files of the levels and of the numbered textures. */
struct Index {
    fs::path root;
    std::map<uint32_t, Listed> levels, textures;
};

/** The files that the list of the open files names for a pack, by the numbers in their disc names.
 *  None and a note in the report when there is no such list. */
std::map<uint32_t, Listed> numbered_files(const fs::path &root, const char *pack,
                                          std::optional<uint32_t> (*number_of)(const std::string &),
                                          ExportReport &report) {
    std::map<uint32_t, Listed> files;
    try {
        for (const Listed &file : listed_in(root, pack)) {
            if (const auto number = number_of(file.disc)) {
                files.try_emplace(*number, file);
            }
        }
    } catch (const std::ios_base::failure &) {
        throw;
    } catch (const std::runtime_error &e) {
        report.refused.push_back(std::string(pack) + ": " + e.what());
    }
    return files;
}

/** The disc form of a texture. Throws std::runtime_error when its pack does not have it. */
std::vector<uint8_t> load_texture(const Index &index, uint32_t material) {
    const auto texture = index.textures.find(material);
    if (texture == index.textures.end()) {
        throw std::runtime_error("it is not in " + std::string(kTexturePack));
    }
    return disc_form(texture->second, files_under(index.root));
}

/** The decoded texture of one material. Its refusal names the texture. */
AlbedoTexture texture_named(const Index &index, uint32_t material) {
    const std::string subject = "texture " + std::to_string(material);
    try {
        return decode_albedo(load_texture(index, material));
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
void export_level(const Index &index, uint32_t number, const Listed &level) {
    const fs::path &root = index.root;
    // Story and arcade levels never call roomlightSet, so none of their rooms is live.
    const Scene scene = decode(disc_form(level, files_under(root)), {});
    const auto binary = encode(scene, MOTECH_LIGHT_FILE_BINARY);
    const auto json = encode(scene, MOTECH_LIGHT_FILE_JSON);
    const auto albedo = encode_albedo(albedo_of(index, scene));
    std::vector<Painted> painted;
    for (const Surface &surface : scene.surfaces) {
        for (size_t i = 0; i < surface.colors.size(); ++i) {
            painted.push_back({surface.colors[i], surface.alphas[i]});
        }
    }
    const auto painted_light = encode_painted_light(painted);
    const std::string name = "level" + std::to_string(number);
    write_file(root / kLevelsFolder / (name + ".light_scene.bin"), binary);
    write_file(root / kLevelsFolder / (name + ".light_scene.json"), json);
    write_file(root / kLevelsFolder / (name + ".albedo.bin"), albedo);
    write_file(root / kLevelsFolder / (name + ".painted_light.bin"), painted_light);
}

/** Tells whether a file of the levels folder is lighting data: levelN.<kind>.<ending>. The open
 *  files of a level lie in a folder of their own. */
bool is_lighting_file(const std::string &name) {
    constexpr std::string_view kPrefix = "level";
    const auto number = number_after(name, kPrefix);
    if (!number) {
        return false;
    }
    const std::string_view rest =
        std::string_view(name).substr(kPrefix.size() + std::to_string(*number).size());
    return rest.starts_with('.') && rest.find('.', 1) != std::string_view::npos;
}

/** Removes a file and throws when it is still there. */
void remove_file(const fs::path &path) {
    host::remove_all(path);
    if (host::exists(path)) {
        throw std::ios_base::failure("Cannot remove " + path.string());
    }
}

/** Removes the lighting data of every earlier export and the bakes made from it. The stamp goes
 *  first, so that a removal cut short does not leave a folder that counts as current. */
void remove_lighting(const fs::path &root) {
    remove_file(root / kLightingStampFile);
    for (const fs::path &path : host::list(root / kLevelsFolder)) {
        if (host::is_file(path) && is_lighting_file(path.filename().string())) {
            remove_file(path);
        }
    }
}

} // namespace

bool lighting_is_current(const fs::path &root) {
    const fs::path stamp = root / kLightingStampFile;
    if (!host::is_file(stamp) || host::size(stamp) != kLightingStamp.size()) {
        return false;
    }
    std::string text(kLightingStamp.size(), '\0');
    host::open_read(stamp)->read(text.data(), static_cast<std::streamsize>(text.size()));
    return text == kLightingStamp;
}

ExportReport export_lighting(const fs::path &root) {
    ExportReport report;
    host::make_dirs(root / kLevelsFolder);
    remove_lighting(root);
    Index index{root, {}, {}};
    index.levels = numbered_files(root, kLevelPack, level_of, report);
    index.textures = numbered_files(root, kTexturePack, texture_of, report);
    for (const auto &[number, level] : index.levels) {
        try {
            export_level(index, number, level);
            ++report.levels;
        } catch (const std::ios_base::failure &) {
            throw;
        } catch (const std::runtime_error &e) {
            report.refused.push_back("level " + std::to_string(number) + ": " + e.what());
        }
    }
    write_file(root / kLightingStampFile, {kLightingStamp.begin(), kLightingStamp.end()});
    return report;
}

} // namespace df::level
