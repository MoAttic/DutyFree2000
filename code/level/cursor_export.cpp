// SPDX-License-Identifier: GPL-3.0-or-later
#include "cursor_files.h"
#include "cursor_models.h"
#include "host.h"
#include "menu_textures.h"
#include "pack_file.h"
#include "png.h"
#include <ios>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>

namespace df::level {
namespace {
namespace fs = std::filesystem;

/** The pack of the disc that holds the models, which are read from its open files. */
constexpr const char *kModelPack = "OB.PAK";
/** The pack of the disc with the textures, as the setup names it. */
constexpr const char *kTexturePack = "PAK/asset-MISC.PAK";
constexpr const char *kBrickModel = "ob/brick/brick.raw";
constexpr const char *kCrystalModel = "ob/defend/crystals.raw";
/** The part of the crystals that shows them whole. The later ones show them shattered. */
constexpr uint32_t kWholeCrystals = 1;

/** Where the files of one cursor come from on the disc. */
struct Origin {
    const CursorFiles &files;
    const char *model;
    std::array<const char *, 2> textures;
};
constexpr std::array<Origin, 2> kOrigins{
    {{kCrystalFiles, kCrystalModel, {"textures/0781.qpm", nullptr}},
     {kBrickFiles, kBrickModel, {"textures/0709.qpm", "textures/0708.qpm"}}}};

/** The disc form of a model of an edition, from its open file. */
std::vector<uint8_t> model_bytes(const fs::path &root, std::string_view name) {
    const std::vector<Listed> models = listed_in(root, kModelPack);
    const auto found =
        std::ranges::find_if(models, [name](const Listed &file) { return file.disc == name; });
    if (found == models.end()) {
        throw std::runtime_error(std::string("no such model in ") + kModelPack);
    }
    return disc_form(*found, files_under(root));
}

/** Reads the textures of a pack of the disc. */
TextureReader textures_of(const fs::path &path) {
    if (!host::is_file(path)) {
        throw std::runtime_error("the disc has no " + path.filename().string());
    }
    const std::shared_ptr<std::istream> in = host::open_read(path);
    return pack_textures(
        [in](size_t offset, size_t size) {
            std::vector<uint8_t> bytes(size);
            in->seekg(static_cast<std::streamoff>(offset));
            in->read(reinterpret_cast<char *>(bytes.data()), static_cast<std::streamsize>(size));
            return bytes;
        },
        static_cast<size_t>(host::size(path)));
}

/** Writes a file unless it is there. It gets its name once it is whole, so that a start after a
 *  broken write makes it again. */
void write_new(const fs::path &path, std::string_view bytes) {
    if (host::exists(path)) {
        return;
    }
    host::make_dirs(path.parent_path());
    fs::path part = path;
    part += ".part";
    auto out = host::create(part);
    out->write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out->flush();
    out.reset(); // Windows moves no open file.
    host::rename(part, path);
}

/** Says whether a pack lacks a file of a cursor. */
bool lacks(const fs::path &root, const CursorFiles &files) {
    bool out = !host::exists(root / files.model);
    for (const char *texture : files.textures) {
        const bool absent = texture != nullptr && !host::exists(root / texture);
        out = out || absent;
    }
    return out;
}

/** Writes the files of one cursor. All of them are built before any is written. */
void export_cursor(const fs::path &root, const Origin &from) {
    const TextureReader textures = textures_of(root / kTexturePack);
    auto model = read_model(model_bytes(root, from.model));
    if (std::string_view(from.model) == kCrystalModel) {
        model = second_piece(model, kWholeCrystals);
    }
    const std::string mesh = write_obj(model);
    std::vector<std::vector<uint8_t>> pictures;
    for (const char *texture : from.textures) {
        if (texture != nullptr) {
            pictures.push_back(png::encode(png_picture(read_picture(textures, texture))));
        }
    }
    write_new(root / from.files.model, mesh);
    for (size_t i = 0; i < pictures.size(); ++i) {
        write_new(root / from.files.textures[i],
                  {reinterpret_cast<const char *>(pictures[i].data()), pictures[i].size()});
    }
}
} // namespace

std::vector<std::string> export_cursors(const fs::path &root) {
    std::vector<std::string> refused;
    for (const Origin &from : kOrigins) {
        if (!lacks(root, from.files)) {
            continue;
        }
        try {
            export_cursor(root, from);
        } catch (const std::ios_base::failure &) {
            throw;
        } catch (const std::runtime_error &e) {
            refused.push_back(std::string(from.model) + ": " + e.what());
        }
    }
    return refused;
}

} // namespace df::level
