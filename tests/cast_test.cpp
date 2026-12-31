// SPDX-License-Identifier: GPL-3.0-or-later
#include "cast_fixture.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "qcommon/com_cast.h"
#include <cassert>
#include <functional>

using dfs::test::fake_disk;
using dfs::test::MadePack;

namespace {
const std::filesystem::path kPacks = "/user/packs";

/** Puts one pack on an empty disk and reads the cast. */
dfs::Cast cast_of(const MadePack &pack, const std::string &file = "fixture/fixture.modpak") {
    fake_disk().clear();
    fake_disk().put(kPacks / file, pack.archive());
    return dfs::read_cast(kPacks);
}

/** Tells whether the one fault of a cast says all of these words. */
bool blames(const dfs::Cast &cast, std::initializer_list<const char *> words) {
    if (cast.faults.size() != 1) {
        return false;
    }
    for (const char *word : words) {
        if (cast.faults.front().find(word) == std::string::npos) {
            std::fprintf(stderr, "no %s in: %s\n", word, cast.faults.front().c_str());
            return false;
        }
    }
    return true;
}

void reads_whole_pack() {
    const dfs::Cast cast = cast_of(MadePack());
    for (const std::string &fault : cast.faults) {
        std::fprintf(stderr, "%s\n", fault.c_str());
    }
    assert(cast.faults.empty() && cast.members.size() == 2);
    const dfs::CastMember &medic = cast.members[0], &scout = cast.members[1];
    assert(medic.name == "fixture:medic" && scout.name == "fixture:scout" &&
           scout.title == "A Scout");
    assert(scout.rig->joint_count == 2 && scout.model->bone_count == 2 &&
           scout.model->vertex_count == 3);
    assert(motech_clips_find(&*scout.clips, "move-0012") != nullptr);
    assert(scout.sounds.size() == 1 && scout.sounds[0].cue == "select" &&
           scout.sounds[0].gain == 0.5f);
    assert(scout.files.contains("audio/fixture/hey.wav") &&
           scout.files.contains("textures/fixture/scout.png"));
    assert(!medic.exit && scout.exit);
    assert(scout.exit->plan.key_count == 2 && scout.exit->prop->part_count == 2);
    assert(scout.files.contains("textures/fixture/cart.png"));
}

/** Breaks the scout in one way each time. The medic stays. */
void leaves_out_one_character() {
    const std::string folder = "data/fixture/scout/";
    const struct {
        std::function<void(MadePack &)> breaks;
        std::initializer_list<const char *> words;
    } cases[] = {
        {[&](MadePack &p) { p.documents.erase(folder + "rig.json"); },
         {"fixture:scout", "rig.json"}},
        {[&](MadePack &p) { p.documents.erase(folder + "ragdoll.json"); }, {"ragdoll.json"}},
        {[&](MadePack &p) { p.documents[folder + "clips.json"]["joints"] = 3; },
         {"clips.json: 3 joints where the rig has 2"}},
        {[&](MadePack &p) {
             p.documents[folder + "rig.json"]["sockets"][1]["name"] = "tag_weapon";
         },
         {"rig.json: tag_weapon stands twice"}},
        {[&](MadePack &p) {
             p.documents[folder + "ragdoll.json"]["joints"][1]["anatomy"] = "wing";
         },
         {"ragdoll.json: wing is no anatomy of bone top"}},
        {[&](MadePack &p) { p.files.erase(folder + "clips.bin"); }, {"clips.bin"}},
        {[](MadePack &p) { p.files["models/fixture/scout.glb"] = "none"; }, {"scout.glb"}},
        {[](MadePack &p) {
             p.files["models/fixture/scout.glb"] = p.files["models/fixture/cart.glb"];
         },
         {"bones"}},
        {[](MadePack &p) { p.files.erase("textures/fixture/scout.png"); }, {"scout.png"}},
        {[](MadePack &p) { p.documents["data/fixture/cues.json"]["cues"].erase(0); },
         {"cues.json: owner scout, cue select is in neither cues nor missing"}},
        {[&](MadePack &p) { p.documents[folder + "select_exit.json"]["move"] = "fly"; },
         {"select_exit.json", "move"}},
        {[](MadePack &p) { p.files.erase("models/fixture/cart.glb"); }, {"cart.glb"}},
        {[&](MadePack &p) {
             p.documents[folder + "select_exit.json"]["prop"]["rolling"][0]["node"] = "door";
         },
         {"rolls"}},
        {[](MadePack &p) {
             p.documents["data/fixture/pack.json"]["content"]["characters"][0]["order"] = -1;
         },
         {"pack.json: its order is wrong"}},
    };
    for (const auto &test : cases) {
        MadePack pack;
        test.breaks(pack);
        const dfs::Cast cast = cast_of(pack);
        assert(blames(cast, test.words));
        assert(cast.members.size() == 1 && cast.members[0].name == "fixture:medic");
    }
}

void leaves_out_one_pack() {
    MadePack other;
    other.documents["data/fixture/pack.json"]["id"] = "other";
    assert(blames(cast_of(other), {"fixture", "another pack"}));
    assert(blames(cast_of(MadePack(), "fixture/fixture.rompack"), {"another pack"}));
    assert(blames(cast_of(MadePack(), "fixture/else.modpak"), {"no archive"}));
    assert(blames(cast_of(MadePack(), "Fixture/Fixture.modpak"), {"pack name"}));
    fake_disk().put(kPacks / "fixture/fixture.modpak", MadePack().archive());
    fake_disk().put(kPacks / "broken/broken.modpak", "no archive at all");
    const dfs::Cast cast = dfs::read_cast(kPacks);
    assert(cast.faults.size() == 2 && cast.members.size() == 2);
}

void takes_no_packs() {
    fake_disk().clear();
    dfs::Cast cast = dfs::read_cast(kPacks);
    assert(cast.members.empty() && cast.faults.empty());
    MadePack pack;
    pack.documents["data/fixture/pack.json"]["content"]["characters"][0]["boss"] = true;
    cast = cast_of(pack);
    assert(cast.faults.empty() && cast.members.size() == 1);
}
} // namespace

int main() {
    reads_whole_pack();
    leaves_out_one_character();
    leaves_out_one_pack();
    takes_no_packs();
    return 0;
}
