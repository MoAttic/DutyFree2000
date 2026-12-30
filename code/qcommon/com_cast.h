// SPDX-License-Identifier: GPL-3.0-or-later
// The characters that the packs of the player bring. A pack is the archive
// user/packs/<pack>/<pack>.rompack or .modpak in the format motech.pack/1, the one that every game
// on MoTech reads. This file knows no pack, no character and no other game.
#pragma once
#include "sys/sys_motech.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

extern "C" {
#include <motech/character_doll.h>
#include <motech/character_model.h>
#include <motech/character_rig.h>
#include <motech/select_exit.h>
}

namespace dfs {

/** The folder of the packs in the user folder. */
inline constexpr const char *kPacksFolder = "packs";

/** A value of MoTech that is released with its own call. */
template <class T, void (*Release)(T *)> class Held {
  public:
    Held() = default;
    Held(Held &&other) noexcept : value_(other.value_) {
        other.value_ = {};
    }
    Held &operator=(Held &&other) noexcept {
        if (this != &other) {
            Release(&value_);
            value_ = other.value_;
            other.value_ = {};
        }
        return *this;
    }
    Held(const Held &) = delete;
    Held &operator=(const Held &) = delete;
    ~Held() {
        Release(&value_);
    }
    /** Where a reader of MoTech puts the value. It holds nothing before. */
    T *slot() {
        return &value_;
    }
    const T &operator*() const {
        return value_;
    }
    const T *operator->() const {
        return &value_;
    }

  private:
    T value_{};
};
using HeldRig = Held<MoTechRig, motech_rig_free>;
using HeldClips = Held<MoTechClips, motech_clips_free>;
using HeldModel = Held<MoTechModel, motech_model_free>;

/** One way to play a cue of a character. */
struct CastSound {
    std::string cue;  /**< Such as select. */
    std::string file; /**< The path of its WAV file in the pack. */
    float gain = 1;
};

/** How a character leaves Character Select. */
struct CastExit {
    MoTechSelectExit plan{};
    HeldModel prop; /**< Without parts when the exit has no prop. */
};

/** One character with all that its pack holds of it. */
struct CastMember {
    std::string name; /**< <pack>:<character>, which no other one has. */
    std::string title;
    HeldRig rig;
    MoTechDoll doll{}; /**< Says which joint is a knee or an elbow. */
    HeldClips clips;
    HeldModel model;
    std::vector<CastSound> sounds;
    std::optional<CastExit> exit;
    /** The bytes of every picture and sound it names, by the path in the pack. */
    std::map<std::string, std::string> files;
};

/** What the packs hold. */
struct Cast {
    std::vector<CastMember> members;
    /** One line for each pack and each character that was left out, with the reason. */
    std::vector<std::string> faults;
};

/**
 * Reads every pack under a folder: the packs by name, and the characters of each in the order of
 * its menu. One that is broken is left out alone. A character for bosses alone is no member. A
 * folder that is not there holds no pack.
 */
Cast read_cast(const std::filesystem::path &packs);

} // namespace dfs
