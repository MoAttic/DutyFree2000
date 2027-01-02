// SPDX-License-Identifier: GPL-3.0-or-later
#include "game_packs.h"
#include "editions.h"
#include "host.h"
#include "install.h"
#include "level/bytes.h"
#include "level/cursor_files.h"
#include "level/level_export.h"
#include "level/music_ogg.h"
#include "level/open_export.h"
#include "level/open_pack.h"
#include "qcommon/com_mod.h"
#include "qcommon/com_pack.h"
#include "sys/sys_report.h"
#include "ui_strings.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <nlohmann/json.hpp>
#include <stdexcept>
extern "C" {
#include <motech/pack.h>
}

namespace dfs::boot {
namespace {
namespace fs = std::filesystem;
using dfs::intake::Status;

/** The id and the name of the essential pack. */
constexpr const char *kGameEntry = "timesplitters";
constexpr const char *kGameTitle = "TimeSplitters";
/** The disc image that an edition of pack schema 1 to 5 kept. Only the conversion of one reads it,
 * and it stays where it is. */
constexpr const char *kImage = "disc.bin";
/** The keys of the list of open files that name the pack schema and the files of each disc pack. */
constexpr const char *kSchemaKey = "schema", *kPacksKey = "packs";
/** The folder of the disc packs that an earlier release kept and what comes before their names. */
constexpr const char *kPakPrefix = "PAK/asset-";
/** The key of the list of open files that names the file of an entry. */
constexpr const char *kFileKey = "file";
/** The manifest of a mod. */
constexpr const char *kModManifest = "mod.json";
/** The record in the user folder that the player has the game, with the disc it came from. */
constexpr const char *kDiscRecord = "disc_source";

/** The files of an edition, each under the lowercase path the audit knows it by. */
using Files = std::map<std::string, std::string>;

/** A path of a pack as MoTech takes it. */
std::string pack_path(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return text;
}

/** The text of a file, or nothing when it cannot be read. */
std::string read_text(const fs::path &path) {
    if (!df::host::is_file(path)) {
        return {};
    }
    std::string text(df::level::memory_size(df::host::size(path)), '\0');
    df::host::open_read(path)->read(text.data(), static_cast<std::streamsize>(text.size()));
    return text;
}

/** Tells whether the entries of one disc pack each name their open file. */
bool names_files(const nlohmann::json &entries) {
    return entries.is_array() && std::all_of(entries.begin(), entries.end(), [](const auto &entry) {
               return entry.is_object() && entry.contains(kFileKey) && entry[kFileKey].is_string();
           });
}

/** Tells whether the open files of every pack that the game builds from them are listed, and those
 *  of the music. */
bool lists_open_packs(const nlohmann::json &packs) {
    const auto &open = df::level::kOpenPacks;
    return packs.contains(std::string(df::level::kMusicList)) &&
           std::all_of(open.begin(), open.end(), [&packs](const auto &pack) {
               return packs.contains(std::string(pack.name));
           });
}

/** The open files of each disc pack from a list of one pack schema. Discarded when the list is
 *  missing, broken or of another schema. */
nlohmann::json list_of(const fs::path &folder, int schema) {
    const auto list =
        nlohmann::json::parse(read_text(folder / df::level::kDiscListFile), nullptr, false);
    const bool keyed = list.is_object() && list.contains(kSchemaKey) && list.contains(kPacksKey);
    nlohmann::json none(nlohmann::json::value_t::discarded);
    if (!keyed || list[kSchemaKey] != schema) {
        return none;
    }
    const nlohmann::json &packs = list[kPacksKey];
    const bool sound = packs.is_object() && std::all_of(packs.begin(), packs.end(), names_files);
    return sound ? packs : none;
}

/** The open files of each disc pack. Discarded when their list is missing, not whole or of another
 *  pack schema. */
nlohmann::json disc_list(const fs::path &folder) {
    auto packs = list_of(folder, DF_PACK_SCHEMA_VERSION);
    if (!packs.is_discarded() && !lists_open_packs(packs)) {
        return nlohmann::json(nlohmann::json::value_t::discarded);
    }
    return packs;
}

/** Tells whether an edition of an earlier release holds what its open files are made from: those
 *  that stay in use, its own copy of every other pack, and the disc image for the music. */
bool holds_sources(const fs::path &folder) {
    nlohmann::json kept(nlohmann::json::value_t::discarded);
    int schema = DF_PACK_SCHEMA_VERSION;
    while (kept.is_discarded() && schema > df::level::kFirstKeptSchema) {
        kept = list_of(folder, --schema);
    }
    const auto holds = [&](std::string_view list, int since, const std::string &source) {
        const bool stays = since <= schema && kept.contains(std::string(list));
        return stays || df::host::is_file(folder / source);
    };
    const auto &open = df::level::kOpenPacks;
    return holds(df::level::kMusicList, df::level::kMusicSince, kImage) &&
           std::all_of(open.begin(), open.end(), [&](const auto &pack) {
               return holds(pack.name, pack.since, kPakPrefix + std::string(pack.name));
           });
}

/** Every file an edition should hold. Its list of open files names most of them. */
Files expected_files(const fs::path &folder, const installer::Version &version) {
    Files files;
    const auto add = [&files](const std::string &path) { files.emplace(pack_path(path), path); };
    for (const char *path :
         {version.boot, "version.json", pack_manifest_name, df::level::kDiscListFile}) {
        add(path);
    }
    for (const auto &path : df::level::cursor_files()) {
        add(path);
    }
    const auto list = disc_list(folder);
    if (list.is_discarded()) {
        return files;
    }
    for (const auto &[pack, entries] : list.items()) {
        for (const auto &entry : entries) {
            // A file of the disc without a byte has no open file.
            if (const auto file = entry[kFileKey].template get<std::string>(); !file.empty()) {
                add(file);
            }
        }
    }
    return files;
}

/** Tells whether the content of a file that is there is what an edition needs. */
bool sound_content(const fs::path &folder, const installer::Version &version,
                   const std::string &path) {
    if (path == version.boot) {
        return df::host::size(folder / path) == version.size;
    }
    if (path == pack_manifest_name) {
        const auto manifest = read_pack_manifest(folder);
        return manifest && manifest->edition == version.key;
    }
    return path != df::level::kDiscListFile || !disc_list(folder).is_discarded();
}

/** Looks at one expected file of an edition. */
int look_at(const fs::path &folder, const installer::Version &version, const std::string &path) {
    if (!df::host::is_file(folder / path)) {
        return MOTECH_ERR_NOT_FOUND;
    }
    return sound_content(folder, version, path) ? MOTECH_OK : MOTECH_ERR_FORMAT;
}

/** The edition of a key, or null. */
const installer::Version *version_of(const std::string &key) {
    for (const auto &version : installer::versions) {
        if (key == version.key) {
            return &version;
        }
    }
    return nullptr;
}

/** The edition installed in a folder, or null when the folder holds none. */
const installer::Version *installed_in(const fs::path &folder) {
    if (const auto manifest = read_pack_manifest(folder)) {
        return version_of(manifest->edition);
    }
    // An edition from before pack.json has the disc image.
    if (!df::host::is_file(folder / kImage)) {
        return nullptr;
    }
    // Two editions share a program name, so the name of the folder decides first.
    const auto *named = version_of(folder.filename().string());
    if (named && df::host::is_file(folder / named->boot)) {
        return named;
    }
    for (const auto &version : installer::versions) {
        if (df::host::is_file(folder / version.boot)) {
            return &version;
        }
    }
    return nullptr;
}

/** A pack from before the cursors were open files writes them once from its own files. */
void write_cursors(const fs::path &folder) {
    const auto cursors = df::level::cursor_files();
    const bool whole = std::all_of(cursors.begin(), cursors.end(), [&folder](const auto &path) {
        return df::host::is_file(folder / path);
    });
    if (whole) {
        return;
    }
    try {
        for (const auto &reason : df::level::export_cursors(folder)) {
            dfs_write_text(stderr, "DutyFree2000: no mouse cursor from %s\n", reason.c_str());
        }
    } catch (const std::exception &e) {
        dfs_write_text(stderr, "DutyFree2000: cannot write the mouse cursors: %s\n", e.what());
    }
}

/** A pack from before the text was an open file writes it once from its own program. */
void write_text_files(const fs::path &folder, const installer::Version &version) {
    try {
        installer::write_ui_strings(folder, version.key, version.boot);
    } catch (const std::exception &e) {
        dfs_write_text(stderr, "DutyFree2000: cannot write the text files: %s\n", e.what());
    }
}

/** An edition from before this pack schema converts its own disc packs and the music of its own
 * disc image once. One that lacks what an open file is made from cannot, and the audit then asks
 * for the disc. */
void convert_packs(const fs::path &folder) {
    if (!disc_list(folder).is_discarded() || !holds_sources(folder)) {
        return;
    }
    dfs_write_text(stderr,
                   "DutyFree2000: converting the game files in %s once. This may take minutes...\n",
                   folder.string().c_str());
    try {
        const auto music = installer::disc_music(folder / kImage);
        for (const auto &reason : df::level::export_open_files(folder, music).refused) {
            dfs_write_text(stderr, "DutyFree2000: not converted: %s\n", reason.c_str());
        }
    } catch (const std::exception &e) {
        dfs_write_text(stderr, "DutyFree2000: cannot convert the game files: %s\n", e.what());
    }
}

/** An installed edition with the files it should hold. */
struct Installed {
    fs::path folder;
    const installer::Version *version = nullptr;
    Files files;

    bool whole() const {
        return std::all_of(files.begin(), files.end(), [this](const auto &file) {
            return look_at(folder, *version, file.second) == MOTECH_OK;
        });
    }
};

/** A mod of the player, with the id and the name of its pack. */
struct Mod {
    std::string folder, id, title;
};

/** Everything the calls of the MoTech pack store work on. */
struct Store {
    const PackHome &home;
    fs::path mods_root;
    std::vector<Mod> mods;
    Installed game;  // The edition of the essential pack, no version when none is installed.
    fs::path mod;    // The folder of the mod that is looked at.
    fs::path found;  // The disc the ROM search found.
    fs::path reread; // The disc that was read again.
    bool cancelled = false;

    /** The first whole edition in the order of the search, else the first installed one. */
    void choose() {
        game = {};
        for (const auto &folder : home.folders) {
            const auto *version = installed_in(folder);
            if (!version) {
                continue;
            }
            convert_packs(folder);
            write_cursors(folder); // They are made from the open models.
            write_text_files(folder, *version);
            Installed here{folder, version, expected_files(folder, *version)};
            const bool whole = here.whole();
            if (whole || !game.version) {
                game = std::move(here);
            }
            if (whole) {
                return;
            }
        }
    }

    const Mod *mod_of(const char *id) const {
        const auto at =
            std::find_if(mods.begin(), mods.end(), [id](const Mod &one) { return one.id == id; });
        return at == mods.end() ? nullptr : &*at;
    }
};

/** The store behind the self pointer of a call. */
Store &store_of(void *self) {
    return *static_cast<Store *>(self);
}

/** The expected file of the edition at an index. */
const char *game_file(void *self, size_t index) {
    const auto &files = store_of(self).game.files;
    return std::next(files.begin(), static_cast<std::ptrdiff_t>(index))->first.c_str();
}

/** Looks at one expected file of the edition. */
int check_game_file(void *self, const char *path) {
    const Installed &game = store_of(self).game;
    return look_at(game.folder, *game.version, game.files.at(path));
}

/** A mod expects its manifest. */
const char *mod_file(void *, size_t) {
    return kModManifest;
}

/** A mod is sound when it loads. */
int check_mod(void *self, const char *) {
    const Store &store = store_of(self);
    return mod_loads(store.mods_root, store.mod.filename().string()) ? MOTECH_OK
                                                                     : MOTECH_ERR_FORMAT;
}

/** Gives the view of a mod, or of the installed edition when there is one. */
int open_pack_view(void *self, const char *id, MoTechPackView *out) {
    Store &store = store_of(self);
    if (const Mod *mod = store.mod_of(id)) {
        store.mod = store.mods_root / mod->folder;
        *out = {self, 1, mod_file, check_mod, nullptr};
        return MOTECH_OK;
    }
    store.choose();
    if (!store.game.version) {
        return MOTECH_ERR_NOT_FOUND;
    }
    *out = {self, store.game.files.size(), game_file, check_game_file, nullptr};
    return MOTECH_OK;
}

/** Tells whether the player ever had the game. A mod that is gone is no loss. */
bool had_game(void *self, const char *id) {
    const Store &store = store_of(self);
    const fs::path &root = store.home.request.root;
    if (store.mod_of(id) || root.empty()) {
        return false;
    }
    return df::host::is_file(root / user_dir_name / kDiscRecord);
}

/** Only the game comes from a disc. Where no folder holds it, a phone asks the player for one. */
bool disc_found(void *self, const char *id) {
    Store &store = store_of(self);
    if (store.mod_of(id)) {
        return false;
    }
    const std::string edition = store.game.version ? store.game.version->key : "";
    auto disc = dfs::intake::find_disc(store.home.request, edition);
    const bool installed = store.game.version || had_game(self, id);
    if (!disc && installed) {
        disc = dfs::intake::fetch_disc();
    }
    if (!disc) {
        return false;
    }
    store.found = *disc;
    return true;
}

/** Reads the found disc again: the lost files of an installed edition, else the whole of it. */
int read_again(void *self, const char *, const MoTechPackResult *lost) {
    Store &store = store_of(self);
    dfs::intake::Result result;
    if (store.game.version) {
        const Installed &game = store.game;
        // Without a list of this release the open files are of an older one, so each is written
        // over.
        const bool listed = !disc_list(game.folder).is_discarded();
        const auto sound = [&game, listed](const fs::path &path) {
            const auto at = game.files.find(pack_path(path.generic_string()));
            return at == game.files.end()
                       ? listed
                       : look_at(game.folder, *game.version, at->second) == MOTECH_OK;
        };
        result = dfs::intake::repair(store.home.request, store.found, game.folder, sound,
                                     {kGameTitle, *lost, true});
        if (result.status == Status::Failed) {
            dfs_write_text(stderr, "DutyFree2000: %s\n", result.error.c_str());
        }
    } else {
        dfs::intake::Request request = store.home.request;
        request.disc = store.found;
        result = dfs::intake::run(request);
    }
    store.cancelled = result.status == Status::Cancelled;
    if (result.status != Status::Extracted) {
        return MOTECH_ERR_IO;
    }
    store.reread = result.disc;
    return MOTECH_OK;
}

/** The name of a mod in printable ASCII, which a row of the screen holds. */
std::string printable(std::string name) {
    std::replace_if(name.begin(), name.end(), [](char c) { return c < ' ' || c > '~'; }, '?');
    return name;
}

/** The mods of the player in name order, each a pack of its own. */
std::vector<Mod> mods_in(const fs::path &root) {
    std::vector<Mod> mods;
    if (!df::host::is_dir(root)) {
        return mods;
    }
    auto entries = df::host::list(root);
    std::sort(entries.begin(), entries.end());
    for (const auto &entry : entries) {
        const std::string name = entry.filename().string();
        if (!name.starts_with('.') && df::host::is_dir(entry)) {
            mods.push_back({name, "mod-" + std::to_string(mods.size()), "mod " + printable(name)});
        }
    }
    return mods;
}
} // namespace

PackStart audit_packs(const PackHome &home) {
    Store store{home, {}, {}, {}, {}, {}, {}, false};
    if (!home.request.root.empty()) {
        store.mods_root = home.request.root / user_dir_name / MOTECH_PACK_MODS_DIR;
        store.mods = mods_in(store.mods_root);
    }
    std::vector<MoTechPackEntry> entries{{kGameEntry, kGameTitle, MOTECH_PACK_ESSENTIAL}};
    for (const Mod &mod : store.mods) {
        entries.push_back({mod.id.c_str(), mod.title.c_str(), MOTECH_PACK_OPTIONAL});
    }
    const MoTechPackSet set{entries.data(),
                            entries.size(),
                            {&store, open_pack_view, nullptr, had_game, disc_found, read_again}};
    std::vector<MoTechPackResult> results(entries.size());
    if (const int status = motech_pack_audit(&set, results.data()); status != MOTECH_OK) {
        throw std::runtime_error(std::string("The pack audit refused: ") +
                                 motech_status_name(status));
    }
    PackStart start;
    start.verdict = motech_pack_verdict(&set, results.data());
    for (size_t i = 0; i < entries.size(); ++i) {
        if (results[i].state == MOTECH_PACK_FAILED) {
            start.failed.push_back(
                {entries[i].title, results[i], entries[i].need == MOTECH_PACK_ESSENTIAL});
        }
    }
    if (store.game.version) {
        start.folder = store.game.folder;
        start.boot = store.game.version->boot;
    }
    start.disc = store.reread;
    start.cancelled = store.cancelled;
    return start;
}

void remember_packs(const fs::path &root, const fs::path &disc) {
    if (root.empty()) {
        return;
    }
    const fs::path record = root / user_dir_name / kDiscRecord;
    if (disc.empty() && df::host::is_file(record)) {
        return;
    }
    try {
        df::host::make_dirs(record.parent_path());
        auto out = df::host::create(record);
        *out << disc.string();
        out->flush();
    } catch (const std::exception &e) {
        dfs_write_text(stderr, "DutyFree2000: cannot record the installed game: %s\n", e.what());
    }
}

fs::path remembered_disc(const fs::path &root) {
    return root.empty() ? fs::path{} : fs::path(read_text(root / user_dir_name / kDiscRecord));
}

} // namespace dfs::boot
