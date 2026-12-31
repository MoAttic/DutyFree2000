// SPDX-License-Identifier: GPL-3.0-or-later
#include "com_cast.h"
#include "sys/sys_asset.h"
#include "sys/sys_disk.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <stdexcept>

extern "C" {
#include <motech/character_pack.h>
#include <motech/pack_archive.h>
#include <motech/pack_cues.h>
}

namespace dfs {
namespace {
namespace fs = std::filesystem;
using HeldPack = Held<MoTechCharacterPack, motech_character_pack_free>;
using HeldCues = Held<MoTechCueTable, motech_pack_cues_free>;

/** A kind of owner, and the cue that an owner of three kinds plays for one. */
constexpr const char *kPickup = "pickup";
/** The cues of each kind of owner, as the standard of the packs has them. The last two of a
 *  character are lines that it may have. */
constexpr std::array kCharacterCues = {"footstep", "jump",   "land",  "swim",
                                       "splash",   "pain",   "death", "gib",
                                       "select",   "attack", "quip",  "enemy_spot"};
constexpr size_t kCharacterLines = 2;
constexpr std::array kLevelCues = {"ambient", "water", "door", "lift", "portal", kPickup, "hazard"};
constexpr std::array kPickupCues = {kPickup, "announce", "respawn"};
constexpr std::array kWeaponCues = {"raise",  "lower",   "fire",   "alt_fire", "reload",  "empty",
                                    "charge", "spin_up", "flight", "impact",   "explode", kPickup};
constexpr std::array kCueKinds = {
    MoTechCueKind{"character", kCharacterCues.data(), kCharacterCues.size(),
                  kCharacterCues.size() - kCharacterLines},
    MoTechCueKind{"level", kLevelCues.data(), kLevelCues.size(), kLevelCues.size()},
    MoTechCueKind{kPickup, kPickupCues.data(), kPickupCues.size(), kPickupCues.size()},
    MoTechCueKind{"weapon", kWeaponCues.data(), kWeaponCues.size(), kWeaponCues.size()}};
/** The place of a character among the kinds. */
constexpr uint32_t kCharacterKind = 0;

/** The lists in the content of pack.json that belong to the rules of a game on MoTech. This game
 *  reads none of them, and a pack that has them still loads. */
constexpr std::array kPackLists = {"arenas", "weapons", "ammo_pools", "unlocks", "earned_only"};
/** The sockets and joint masks that every rig of a game on MoTech has. */
constexpr std::array kRigSockets = {"tag_weapon", "tag_muzzle", "tag_head", "tag_chest",
                                    "tag_flag"};
constexpr std::array kRigMasks = {"upper"};

/** Throws with the name of a file and the word of MoTech for a status that is no success. */
void require(int status, const std::string &file) {
    if (status != MOTECH_OK) {
        throw std::runtime_error(file + ": " + motech_status_name(status));
    }
}

/** Throws with the name of a file and the reason that its reader gave, or the word of its status.
 */
void require(int status, const std::string &file, const MoTechPackFault &fault) {
    if (status != MOTECH_OK && fault.text[0] != 0) {
        throw std::runtime_error(file + ": " + fault.text);
    }
    require(status, file);
}

/** Copies a range of the archive bytes. MoTech asks for no byte past them. */
int copy_range(void *self, uint64_t at, void *out, size_t size) {
    std::memcpy(out, static_cast<const std::string *>(self)->data() + at, size);
    return MOTECH_OK;
}

/** One open archive over its bytes in memory. */
class Archive {
  public:
    explicit Archive(const fs::path &path) {
        if (sys::read_file(path, *bytes_) != sys::Read::ok) {
            throw std::runtime_error("the archive cannot be read");
        }
        const MoTechArchiveSource source{bytes_.get(), bytes_->size(), copy_range};
        MoTechArchive *opened = nullptr;
        require(motech_archive_open(&source, &opened), path.filename().string());
        archive_.reset(opened);
    }
    /** Tells whether the archive holds a file. */
    bool holds(const std::string &path) const {
        return motech_archive_holds(archive_.get(), path.c_str());
    }
    /** The bytes of a file that must be there and be what its folder says. */
    std::string read(const std::string &path) const {
        const MoTechAssetKind kind = motech_pack_classify(path.c_str());
        void *data = nullptr;
        size_t size = 0;
        require(motech_archive_read(archive_.get(), path.c_str(), motech_pack_max_bytes(kind),
                                    &data, &size),
                path);
        const std::unique_ptr<void, void (*)(void *)> held(data, motech_archive_free);
        require(motech_pack_validate_data(kind, data, size), path);
        return {static_cast<const char *>(data), size};
    }

  private:
    /** They stay in one place, since the open archive points to them. */
    std::unique_ptr<std::string> bytes_ = std::make_unique<std::string>();
    std::unique_ptr<MoTechArchive, void (*)(MoTechArchive *)> archive_{nullptr,
                                                                       motech_archive_close};
};

/** One pack while its characters are read. */
struct OpenPack {
    Archive archive;
    HeldPack envelope;
    HeldCues cues;
};

/** The file of a pack in its folder. Throws when there is none or more than one. */
fs::path archive_path(const fs::path &folder, const std::string &id) {
    const fs::path rompack = folder / (id + ".rompack"), modpak = folder / (id + ".modpak");
    const bool made = sys::is_file(rompack), shared = sys::is_file(modpak);
    if (made == shared) {
        throw std::runtime_error(made ? "it has a rompack and a modpak" : "it has no archive");
    }
    return made ? rompack : modpak;
}

/** Opens a pack and holds it to its name. */
OpenPack open_pack(const fs::path &folder, const std::string &id) {
    const fs::path path = archive_path(folder, id);
    OpenPack out{Archive(path), {}, {}};
    const std::string envelope = "data/" + id + "/pack.json", sounds = "data/" + id + "/cues.json";
    std::string text = out.archive.read(envelope);
    MoTechPackFault fault{};
    const MoTechPackLists lists{kPackLists.data(), kPackLists.size()};
    require(
        motech_character_pack_read(text.data(), text.size(), &lists, out.envelope.slot(), &fault),
        envelope, fault);
    if (id != out.envelope->id || out.envelope->rompack != (path.extension() == ".rompack")) {
        throw std::runtime_error(envelope + ": it is the envelope of another pack");
    }
    text = out.archive.read(sounds);
    const MoTechCueSource source{text.data(), text.size(), id.c_str(), kCueKinds.data(),
                                 kCueKinds.size()};
    fault = {};
    require(motech_pack_cues_read(&source, out.cues.slot(), &fault), sounds, fault);
    return out;
}

/** Reads one character out of an open pack. */
class MemberReader {
  public:
    MemberReader(const OpenPack &pack, size_t index)
        : pack_(pack), index_(index), entry_(pack.envelope->characters[index]) {}

    /** Reads all of the character. Throws with the file and the reason when one is wrong. */
    CastMember read() {
        out_.name = std::string(pack_.envelope->id) + ":" + entry_.id;
        out_.title = entry_.title;
        read_body();
        read_moves();
        read_sounds();
        read_exit();
        return std::move(out_);
    }

  private:
    /** The path of a document of the character. */
    std::string document(const char *file) const {
        std::array<char, MOTECH_PACK_PATH_MAX> path{};
        require(
            motech_character_pack_file(&*pack_.envelope, index_, file, path.data(), path.size()),
            file);
        return path.data();
    }

    /** Keeps the bytes of a file that the character names. */
    void keep(const std::string &path) {
        if (!out_.files.contains(path)) {
            out_.files.emplace(path, pack_.archive.read(path));
        }
    }

    /** Reads a model and keeps its pictures. */
    void read_model(const std::string &path, HeldModel &model) {
        const std::string bytes = pack_.archive.read(path);
        require(motech_model_read(bytes.data(), bytes.size(), model.slot()), path);
        for (size_t i = 0; i < model->material_count; ++i) {
            if (model->materials[i].picture[0] != 0) {
                keep(model->materials[i].picture);
            }
        }
    }

    /** Reads the rig, its ragdoll and the mesh, whose bones are the joints of the rig in their
     * order. */
    void read_body() {
        const std::string rig = document("rig.json");
        const std::string text = pack_.archive.read(rig);
        MoTechPackFault fault{};
        const MoTechRigNames names{kRigSockets.data(), kRigSockets.size(), kRigMasks.data(),
                                   kRigMasks.size()};
        require(motech_rig_read(text.data(), text.size(), &names, out_.rig.slot(), &fault), rig,
                fault);
        const std::string doll = document("ragdoll.json");
        const std::string bones = pack_.archive.read(doll);
        require(motech_doll_read(bones.data(), bones.size(), &*out_.rig, &out_.doll, &fault), doll,
                fault);
        read_model(entry_.model, out_.model);
        if (out_.model->bone_count != out_.rig->joint_count) {
            throw std::runtime_error(std::string(entry_.model) +
                                     ": its bones are not those of the rig");
        }
    }

    /** Reads the moves. */
    void read_moves() {
        const std::string path = document("clips.json");
        const std::string text = pack_.archive.read(path);
        std::array<char, MOTECH_RIG_PATH_MAX> tracks{};
        require(motech_clips_tracks(text.data(), text.size(), tracks.data(), tracks.size()), path);
        const std::string keys = pack_.archive.read(tracks.data());
        const MoTechClipFiles files{text.data(), text.size(), keys.data(), keys.size()};
        MoTechPackFault fault{};
        require(motech_clips_read(&files, &*out_.rig, out_.clips.slot(), &fault), path, fault);
    }

    /** Lists the sounds of every cue that the character has. */
    void read_sounds() {
        const MoTechCueTable &cues = *pack_.cues;
        const auto *owner = motech_pack_cues_owner(&cues, kCharacterKind, entry_.id);
        if (owner == nullptr) {
            const char *why = motech_pack_cues_fault(&cues, kCharacterKind, entry_.id);
            throw std::runtime_error(std::string("cues.json: ") +
                                     (why != nullptr ? why : "it has no entry in owners"));
        }
        for (uint32_t cue = 0; cue < kCharacterCues.size(); ++cue) {
            for (size_t row = motech_pack_cues_next(&cues, owner, cue, 0); row < cues.row_count;
                 row = motech_pack_cues_next(&cues, owner, cue, row + 1)) {
                out_.sounds.push_back(
                    {kCharacterCues.at(cue), cues.rows[row].path, cues.rows[row].gain});
                keep(cues.rows[row].path);
            }
        }
    }

    /** Reads the way out of Character Select, which most characters do not have. */
    void read_exit() {
        const std::string path = document("select_exit.json");
        if (!pack_.archive.holds(path)) {
            return;
        }
        const std::string text = pack_.archive.read(path);
        CastExit exit;
        require(motech_select_exit_read(text.data(), text.size(), &exit.plan), path);
        if (motech_clips_find(&*out_.clips, exit.plan.move) == nullptr) {
            throw std::runtime_error(path + ": it plays a move that the character lacks");
        }
        if (exit.plan.prop_model[0] != 0) {
            read_model(exit.plan.prop_model, exit.prop);
        }
        for (size_t i = 0; i < exit.plan.rolling_count; ++i) {
            if (motech_model_node(&*exit.prop, exit.plan.rolling[i].node) < 0) {
                throw std::runtime_error(path + ": it rolls a part that the prop lacks");
            }
        }
        out_.exit = std::move(exit);
    }

    const OpenPack &pack_;
    size_t index_;
    const MoTechPackCharacter &entry_;
    CastMember out_;
};

/** Reads the characters of a pack in the order of its menu. */
void read_pack(const fs::path &folder, const std::string &id, Cast &out) {
    const OpenPack pack = open_pack(folder, id);
    std::vector<size_t> order;
    for (size_t i = 0; i < pack.envelope->character_count; ++i) {
        const MoTechPackCharacter &entry = pack.envelope->characters[i];
        if (entry.hidden) {
            out.faults.push_back(id + ":" + entry.id + ": pack.json: " + entry.fault.text);
        } else if (!entry.boss) {
            order.push_back(i);
        }
    }
    std::ranges::sort(order, {}, [&](size_t i) { return pack.envelope->characters[i].order; });
    for (const size_t i : order) {
        try {
            out.members.push_back(MemberReader(pack, i).read());
        } catch (const std::runtime_error &fault) {
            out.faults.push_back(id + ":" + pack.envelope->characters[i].id + ": " + fault.what());
        }
    }
}
} // namespace

Cast read_cast(const fs::path &packs) {
    Cast out;
    std::vector<fs::path> names;
    if (!sys::is_folder(packs)) {
        return out;
    }
    if (!sys::list_names(packs, names)) {
        out.faults.push_back("the folder of the packs cannot be read");
        return out;
    }
    std::ranges::sort(names);
    for (const fs::path &name : names) {
        const std::string id = name.filename().string();
        if (!sys::is_folder(packs / id)) {
            continue;
        }
        try {
            if (!motech_pack_name_valid(id.c_str())) {
                throw std::runtime_error("its folder has no valid pack name");
            }
            read_pack(packs / id, id, out);
        } catch (const std::runtime_error &fault) {
            out.faults.push_back(id + ": " + fault.what());
        }
    }
    return out;
}
} // namespace dfs
