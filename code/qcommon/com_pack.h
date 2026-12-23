// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The editable pack: one canonical layout of open files beside the installed edition.
//   pack.json                   {"game":"dutyfree2000","edition":"<key>","sha256":"<digest>"}
//   textures/                   RGBA8 PNG
//   models/                     glTF 2.0 glb, with OBJ as the fallback
//   levels/                     geometry plus level.json per level
//   audio/sfx/  audio/music/    WAV sound effects and OGG music
//   ui/strings/                 JSON strings
//   defs/                       JSON registries
// Layers resolve in a fixed order: base, then expansions/<name> by name, then user/mods/<name> by
// name from the user bucket. A later layer overrides an earlier one.
// Settings, mods and saves live only under <root>/user. A pack folder never holds them.
// A later layer overrides an earlier one. No layer count or path count has a cap.
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dfs {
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

/** The text of pack.json. Edition keys and digests are plain tokens, so no escaping is needed. */
inline std::string pack_manifest_text(std::string_view edition, std::string_view sha256) {
    return std::string("{\"game\":\"") + pack_game + "\",\"edition\":\"" + std::string(edition) +
           "\",\"sha256\":\"" + std::string(sha256) + "\"}\n";
}

/** Writes pack.json and the standard editable directories. Existing files are left in place. */
inline void write_pack(const std::filesystem::path &root, std::string_view edition,
                       std::string_view sha256) {
    for (const char *dir : pack_dirs) {
        std::filesystem::create_directories(root / dir);
    }
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(root / pack_manifest_name, std::ios::binary);
    out << pack_manifest_text(edition, sha256);
}

/** Reads pack.json from a pack root. Empty when it is missing, malformed or for another game. */
std::optional<PackManifest> read_pack_manifest(const std::filesystem::path &root);

/** How healthy an install is. */
enum class PackState {
    Ready, // The manifest is valid and every standard directory and required asset is there.
    MissingAssets, // The manifest is valid but a directory or required asset is gone.
    NeedsDisc // No valid manifest. An older or incomplete install must be rebuilt from the disc.
};

/** The result of a pack check: the state and the directories and assets that are missing. */
struct PackCheck {
    PackState state = PackState::NeedsDisc;
    std::vector<std::string> missing;
};

/** Checks a pack. Required assets are pack relative paths that must resolve in some layer. */
PackCheck check_pack(const std::filesystem::path &root,
                     const std::vector<std::string> &required = {});

/** The text shown to the player for a state. Saves and settings are never touched. */
std::string pack_prompt(PackState state);

/** The ordered layers of a pack: the base, its expansions, then the user's mods. */
class PackLayers {
  public:
    /** Finds the layers. user_root is the user bucket, empty for a pack with no user bucket. */
    explicit PackLayers(const std::filesystem::path &root,
                        const std::filesystem::path &user_root = {});
    /** The layer roots from lowest to highest priority. The first is the base. */
    const std::vector<std::filesystem::path> &layers() const {
        return layers_;
    }
    /** The file from the highest priority layer that holds it, or nothing. */
    std::optional<std::filesystem::path> resolve(std::string_view path) const;

  private:
    std::vector<std::filesystem::path> layers_;
};
} // namespace dfs
