// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/game_cast.h"
#include "boot/cast_exit.h"
#include "boot/disc_files.h"
#include "level/p4ck.h"
#include "level/sound_wav.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

namespace dfs::cast {
namespace {
/** The pack of the disc with the skeletons, the resting pose of a male body in it, and the most
 *  bytes that such a file has. */
constexpr const char *kSkeletonPack = "PAK/ANIM.PAK", *kSkeleton = "anim/data/male_skeleton.raw";
constexpr size_t kMostSkeletonBytes = 1u << 20;
/** The size that every character of the table has, by which the game multiplies its skeleton. */
constexpr float kBodyScale = 1.05f;

/** The pitch at which the sound chip plays a sample as it is, and the rate of that. */
constexpr double kPlainPitch = 4096.0, kPlainRate = 48000.0;
constexpr int32_t kMostPitch = 0x3fff;
constexpr float kPercent = 100.0f;
/** A block of the sound chip: its bytes and the samples in it. */
constexpr size_t kBlockBytes = 16, kBlockSamples = 28;
/** The room for one spoken line. A match has 32 KB for one, and so has the memory from which
 *  Character Select takes it. The guest reads up to two heads of a file past the end. */
constexpr size_t kLineBytes = 0x8000 - 0x80;

std::string g_rules;

/** The lines of a character by what they are for. */
struct Lines {
    std::vector<const CastSound *> select, death, pain;
};

/** Where the skeleton of the disc puts the bones of a body. */
df::level::BodyPose disc_rest() {
    const auto pack = find_disc_file(kSkeletonPack);
    if (!pack) {
        throw std::runtime_error(std::string("the disc has no ") + kSkeletonPack);
    }
    const df::p4ck::Reader read = [file = *pack](size_t offset, size_t size) {
        return read_disc_range(file, offset, size);
    };
    const std::vector<uint8_t> skeleton =
        df::p4ck::file(read, df::p4ck::directory(read, pack->size), kSkeleton, kMostSkeletonBytes);
    return df::level::read_rest(skeleton, kBodyScale);
}

/** Gives the rows to the characters. */
class RosterMaker {
  public:
    RosterMaker(const Cast &cast, const df::level::BodyPose &rest)
        : cast_(cast), files_(df::level::places_of(rest)) {}

    Roster make() {
        out_.faults = cast_.faults;
        for (const CastMember &member : cast_.members) {
            add(member);
        }
        share_sounds();
        out_.files.insert(files_.files().begin(), files_.files().end());
        return std::move(out_);
    }

  private:
    /** Says why something of a character stays out. */
    void leave_out(const CastMember &member, const std::string &why) {
        out_.faults.push_back(member.name + ": " + why);
    }

    void add(const CastMember &member) {
        if (out_.rows.size() == kGameBlankRows.size()) {
            return leave_out(member, "the game has no row left for it");
        }
        const uint32_t row = kGameBlankRows.at(out_.rows.size());
        try {
            files_.add(member, row);
        } catch (const std::runtime_error &fault) {
            return leave_out(member, fault.what());
        }
        GameCastRow entry;
        entry.row = row;
        entry.title = member.title;
        out_.rows.push_back(std::move(entry));
        out_.rules += "|" + member.name;
        out_.members.push_back(static_cast<size_t>(&member - cast_.members.data()));
        taken_.push_back(&member);
        lines_.push_back(lines_of(member));
    }

    static Lines lines_of(const CastMember &member) {
        Lines out;
        for (const CastSound &sound : member.sounds) {
            if (sound.cue == "select") {
                out.select.push_back(&sound);
            } else if (sound.cue == "death") {
                out.death.push_back(&sound);
            } else if (sound.cue == "pain") {
                out.pain.push_back(&sound);
            }
        }
        return out;
    }

    /** Goes round the characters, so that each has its line for Character Select before any has two
     *  lines of pain. The game has room for a fixed count of lines. */
    void share_sounds() {
        for (size_t i = 0; i < taken_.size(); ++i) {
            if (!lines_[i].select.empty() && sounds_ < kGameCastSounds) {
                out_.rows[i].select = line(*taken_[i], *lines_[i].select.front(), kLineBytes);
            }
        }
        size_t most = 0;
        for (const Lines &lines : lines_) {
            most = std::max({most, lines.death.size(), lines.pain.size()});
        }
        for (size_t round = 0; round < most; ++round) {
            for (size_t i = 0; i < taken_.size(); ++i) {
                share(*taken_[i], lines_[i].death, round, out_.rows[i].death);
                share(*taken_[i], lines_[i].pain, round, out_.rows[i].pain);
            }
        }
    }

    /** Gives a character one more line of a kind, while there is one and room for it. */
    void share(const CastMember &member, const std::vector<const CastSound *> &from, size_t round,
               std::vector<GameCastSound> &to) {
        const bool full = to.size() == kGameCastDeaths || sounds_ >= kGameCastSounds;
        if (round >= from.size() || full) {
            return;
        }
        if (auto made = line(member, *from[round], kLineBytes)) {
            to.push_back(std::move(*made));
        }
    }

    /** Turns a sound of a pack into one of the game, or says why it cannot be. */
    std::optional<GameCastSound> line(const CastMember &member, const CastSound &sound,
                                      size_t room) {
        try {
            const std::string &file = member.files.at(sound.file);
            const auto *bytes = reinterpret_cast<const uint8_t *>(file.data());
            const df::level::Sound wav = df::level::read_wav({bytes, file.size()});
            if (wav.samples.size() / kBlockSamples * kBlockBytes >= room) {
                throw std::runtime_error("it is too long for the game");
            }
            const auto pitch =
                static_cast<int32_t>(std::lround(wav.rate * kPlainPitch / kPlainRate));
            if (pitch < 1 || pitch > kMostPitch) {
                throw std::runtime_error("the game has no pitch for its rate");
            }
            GameCastSound out;
            out.file = "cast/" + std::to_string(sounds_) + ".vag";
            out.pitch = static_cast<uint16_t>(pitch);
            out.volume =
                static_cast<uint16_t>(std::lround(std::clamp(sound.gain, 0.0f, 1.0f) * kPercent));
            out_.files[out.file] = df::level::write_vag(wav);
            ++sounds_;
            return out;
        } catch (const std::runtime_error &fault) {
            leave_out(member, sound.file + ": " + fault.what());
            return std::nullopt;
        }
    }

    const Cast &cast_;
    FileMaker files_;
    Roster out_;
    std::vector<const CastMember *> taken_;
    std::vector<Lines> lines_;
    uint32_t sounds_ = 0;
};

/** Gives the exits of the characters to their rows. One that cannot be shown is told, and its
 *  character stays. */
void show_exits(Cast &cast, Roster &roster, const df::level::BodyPose &rest) {
    const auto stage = std::make_shared<ExitStage>();
    for (size_t i = 0; i < roster.rows.size(); ++i) {
        auto member =
            std::make_shared<const CastMember>(std::move(cast.members.at(roster.members[i])));
        if (!member->exit) {
            continue;
        }
        try {
            stage->add(roster.rows[i].row, ExitShow(member, rest));
        } catch (const std::runtime_error &fault) {
            roster.faults.push_back(member->name + ": " + fault.what());
        }
    }
    game_set_stage_show({[stage](const GameStage &on) { stage->pose(on); },
                         [stage](const GameStage &on) { return stage->draw(on); }});
}

/** Reads the packs, fits their characters to the skeleton of the disc and prepares their exits. */
Roster read_roster(const std::filesystem::path &packs) {
    Cast cast = read_cast(packs);
    Roster out;
    out.faults = cast.faults;
    game_set_stage_show({});
    if (cast.members.empty()) {
        return out;
    }
    try {
        const df::level::BodyPose rest = disc_rest();
        out = make_roster(cast, rest);
        show_exits(cast, out, rest);
    } catch (const std::runtime_error &fault) {
        out.faults.push_back(std::string("no character of a pack fits: ") + fault.what());
    }
    return out;
}
} // namespace

Roster make_roster(const Cast &cast, const df::level::BodyPose &rest) {
    return RosterMaker(cast, rest).make();
}

void install(const std::filesystem::path &packs, uint8_t *ram) {
    Roster roster = read_roster(packs);
    for (const std::string &fault : roster.faults) {
        dfs_write_text(stderr, "cast: left out %s\n", fault.c_str());
    }
    for (const GameCastRow &row : roster.rows) {
        dfs_write_text(stderr, "cast: row %u is %s\n", row.row, row.title.c_str());
    }
    game_set_cast(ram, roster.rows);
    g_rules = roster.rules;
    const auto files = std::make_shared<const Files>(std::move(roster.files));
    game_set_file_source([files](std::string_view name) -> std::optional<std::span<const uint8_t>> {
        const auto at = files->find(name);
        if (at == files->end()) {
            return std::nullopt;
        }
        return at->second;
    });
}

const std::string &rules() {
    return g_rules;
}

} // namespace dfs::cast
