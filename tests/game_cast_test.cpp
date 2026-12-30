// SPDX-License-Identifier: GPL-3.0-or-later
// The rows, the files and the sounds that the characters of a pack get, from made up characters.
#include "boot/game_cast.h"
#include "cast_fixture.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "level/png.h"
#include <algorithm>
#include <string>

using dfs::test::fake_disk;
using dfs::test::MadePack;

namespace {
/** A made up resting body. It is no pose of the game. */
constexpr df::level::BodyRest kRest = {{{0, 1, 0},
                                        {0, 1.1f, 0},
                                        {0, 1.2f, 0},
                                        {0.1f, 1.5f, 0},
                                        {0.2f, 1.5f, 0},
                                        {0.2f, 1.2f, 0},
                                        {0.2f, 0.9f, 0},
                                        {-0.1f, 1.5f, 0},
                                        {-0.2f, 1.5f, 0},
                                        {-0.2f, 1.2f, 0},
                                        {-0.2f, 0.9f, 0},
                                        {0, 1.6f, 0},
                                        {0.1f, 0.9f, 0},
                                        {0.1f, 0.5f, 0},
                                        {0.1f, 0.1f, 0},
                                        {-0.1f, 0.9f, 0},
                                        {-0.1f, 0.5f, 0},
                                        {-0.1f, 0.1f, 0}}};
/** The same body with no bone turned. */
df::level::BodyPose resting() {
    df::level::BodyPose out;
    std::ranges::transform(kRest, out.begin(),
                           [](const df::level::Triple &at) { return df::level::BonePose{at}; });
    return out;
}
constexpr const char *kLine = "audio/fixture/hey.wav";

/** The scout and the medic, each with a whole body and pictures that the game can load. */
dfs::Cast made_cast(bool medic_stands = true) {
    MadePack pack;
    pack.stand_up("scout");
    if (medic_stands) {
        pack.stand_up("medic");
    }
    df::png::Picture white{8, 8, std::vector<uint8_t>(8 * 8 * 4, 255)};
    const std::vector<uint8_t> bytes = df::png::encode(white);
    for (const char *id : {"scout", "medic"}) {
        pack.files[std::string("textures/fixture/") + id + ".png"] = {bytes.begin(), bytes.end()};
    }
    fake_disk().clear();
    fake_disk().put("/packs/fixture/fixture.modpak", pack.archive());
    return dfs::read_cast("/packs");
}

/** Gives a character a count of lines for a cue. */
void speak(dfs::CastMember &member, const char *cue, int count) {
    for (int i = 0; i < count; ++i) {
        member.sounds.push_back({cue, kLine, 0.25f});
    }
}

void gives_rows() {
    const dfs::cast::Roster roster = dfs::cast::make_roster(made_cast(), resting());
    CHECK(roster.faults.empty() && roster.rows.size() == 2);
    // The medic comes first in the menu of the pack.
    CHECK(roster.rows[0].row == 25 && roster.rows[0].title == "A Medic");
    CHECK(roster.rows[1].row == 39 && roster.rows[1].title == "A Scout");
    CHECK(roster.rules == "|fixture:medic|fixture:scout");
    CHECK(roster.files.contains("ob/chrs/chr26.raw") && roster.files.contains("ob/chrs/chr40.raw"));
    const auto &select = roster.rows[0].select;
    CHECK(select && select->file == "cast/0.vag" && select->volume == 50);
    CHECK(select && select->pitch == 1882); // 22050 Hz
    CHECK(roster.files.contains("cast/0.vag") && roster.files.contains("cast/1.vag"));
}

void leaves_out_one() {
    const dfs::cast::Roster roster = dfs::cast::make_roster(made_cast(false), resting());
    CHECK(roster.rows.size() == 1 && roster.rows[0].title == "A Scout");
    CHECK(roster.rows[0].row == 25);
    CHECK(roster.faults.size() == 1 && roster.faults[0].starts_with("fixture:medic: "));
    CHECK(roster.rules == "|fixture:scout");
}

void shares_sounds() {
    dfs::Cast cast = made_cast();
    speak(cast.members[0], "pain", 30);
    speak(cast.members[0], "death", 9);
    speak(cast.members[1], "pain", 2);
    speak(cast.members[1], "death", 1);
    const dfs::cast::Roster roster = dfs::cast::make_roster(cast, resting());
    const GameCastRow &loud = roster.rows[0], &quiet = roster.rows[1];
    CHECK(loud.select && quiet.select);
    CHECK(quiet.pain.size() == 2 && quiet.death.size() == 1);
    CHECK(loud.death.size() == kGameCastDeaths && loud.pain.size() == 6);
    const size_t all =
        2 + quiet.pain.size() + quiet.death.size() + loud.death.size() + loud.pain.size();
    CHECK(all == kGameCastSounds);
    CHECK(quiet.pain[0].volume == 25);
}

void leaves_out_a_sound() {
    dfs::Cast cast = made_cast();
    cast.members[0].files["audio/long.wav"] = [] {
        std::string wav = dfs::test::make_wav();
        const uint32_t bytes = 2 * 28 * 5000; // more than a line in a match may have
        wav.resize(wav.size() - 4);
        wav.append(bytes, '\0');
        const auto put = [&wav](size_t at, uint32_t value) {
            for (size_t i = 0; i < 4; ++i) {
                wav[at + i] = static_cast<char>(value >> (8 * i));
            }
        };
        put(4, bytes + 36);
        put(40, bytes);
        return wav;
    }();
    cast.members[0].sounds.push_back({"pain", "audio/long.wav", 1});
    speak(cast.members[0], "pain", 1);
    const dfs::cast::Roster roster = dfs::cast::make_roster(cast, resting());
    CHECK(roster.rows[0].pain.size() == 1);
    CHECK(roster.faults.size() == 1 &&
          roster.faults[0] == "fixture:medic: audio/long.wav: it is too long for the game");
}
} // namespace

int main() {
    test_begin();
    gives_rows();
    leaves_out_one();
    shares_sounds();
    leaves_out_a_sound();
    return test_finish();
}
