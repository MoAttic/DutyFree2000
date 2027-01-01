// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The editable pack: one canonical layout of open files beside the installed edition.
//   pack.json                   {"game":"dutyfree2000","edition":"<key>","sha256":"<digest>"}
//   textures/                   RGBA8 PNG
//   models/                     glTF 2.0 glb, or OBJ
//   levels/                     geometry plus level.json per level
//   audio/sfx/  audio/music/    WAV sound effects and OGG music
//   ui/strings/                 JSON strings
//   defs/                       JSON registries
// Every path in a pack is lowercase. Layers resolve in a fixed order: base, then expansions/<name>
// by name, then user/mods/<name> by name from the user bucket. A later layer overrides an earlier
// one. Settings, mods and saves live only under <root>/user. A pack folder never holds them. No
// layer count or path count has a cap.
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs {
class Vfs;

/** The game key every pack manifest names. */
inline constexpr const char *pack_game = "dutyfree2000";
/** The file name of the manifest at the pack root. */
inline constexpr const char *pack_manifest_name = "pack.json";
/** The standard editable directories of a pack. */
inline constexpr const char *pack_dirs[] = {"textures",    "models",     "levels", "audio/sfx",
                                            "audio/music", "ui/strings", "defs"};

/** The folder of the user bucket that holds settings, mods and saves. */
inline constexpr const char *user_dir_name = "user";

/** The fields of pack.json: the game, the edition key and the digest. */
struct PackManifest {
    std::string game, edition, sha256;
};

/** The console region of an edition that pack.json names, eu or us. Empty for an edition that no
 *  release knows. */
inline std::string_view pack_region(std::string_view edition) {
    if (edition == "eu") {
        return "eu";
    }
    return edition.starts_with("us-") ? "us" : "";
}

/** The text of pack.json. Edition keys and digests are plain tokens, so no escaping is needed. */
inline std::string pack_manifest_text(std::string_view edition, std::string_view sha256) {
    return std::string("{\"game\":\"") + pack_game + "\",\"edition\":\"" + std::string(edition) +
           "\",\"sha256\":\"" + std::string(sha256) + "\"}\n";
}

/** Writes pack.json and the standard editable directories through the calls of the caller. The
 *  second call returns a pointer to the stream that replaces a file. */
template <class MakeDirs, class Create>
void write_pack(const std::filesystem::path &root, std::string_view edition,
                std::string_view sha256, MakeDirs make_dirs, Create create) {
    for (const char *dir : pack_dirs) {
        make_dirs(root / dir);
    }
    auto out = create(root / pack_manifest_name);
    *out << pack_manifest_text(edition, sha256);
    out->flush();
}

/** Reads pack.json from a pack root. Empty when it is missing, malformed or for another game. */
std::optional<PackManifest> read_pack_manifest(const std::filesystem::path &root);

/** The ordered layers of a pack: the base, its expansions, then the user's mods. */
class PackLayers {
  public:
    /** Finds the layers. user_root is the user bucket, empty for a pack with no user bucket. */
    explicit PackLayers(const std::filesystem::path &root,
                        const std::filesystem::path &user_root = {});
    /** The layer names from lowest to highest priority. The first is the base. */
    std::vector<std::string> layers() const;
    /** The file from the highest priority layer that holds it, or nothing. */
    std::optional<std::filesystem::path> resolve(std::string_view path) const;

  private:
    std::shared_ptr<const Vfs> files_;
};
} // namespace dfs
