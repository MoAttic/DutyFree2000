// SPDX-License-Identifier: GPL-3.0-or-later
// The packs of the disc that the game gets from the open files of an edition and of a mod, from
// made up sounds, models, levels and animations on a fake disk.
#include "boot/disc_files.h"
#include "boot/game_open_packs.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "fakes/fake_pack.h"
#include "level/open_export.h"
#include "level/p4ck.h"
#include "level/sound_wav.h"
#include "record_fixture.h"
#include "shape_fixture.h"
#include <cstdio>
#include <stdexcept>
#include <string>
#include <system_error>

namespace fs = std::filesystem;
using dfs::test::fake_disk;

namespace {
using Bytes = std::vector<uint8_t>;
const fs::path kFolder = "/packs/eu", kMods = "/user/mods";
constexpr const char *kPack = "PAK/SFX.PAK";

/** A sound of one block that holds one value. */
df::level::Sound sound_of(int16_t value) {
    df::level::Sound sound;
    sound.rate = 22050;
    sound.samples.assign(28, value);
    return sound;
}

/** The text of the WAV file of a sound. */
std::string wav_of(int16_t value) {
    const Bytes wav = df::level::write_wav(sound_of(value));
    return {wav.begin(), wav.end()};
}

/** The text of the open file of a file of the disc. */
std::string open_of(const char *name, const Bytes &disc) {
    const Bytes open = df::level::open_place(name).kind->open(disc).bytes;
    return {open.begin(), open.end()};
}

/** A model whose one word without a meaning has this value. */
Bytes model_of(uint32_t word) {
    Bytes model = dfs::test::object_file();
    dfs::test::put(model, 8, word);
    return model;
}

/** An animation whose tag of a foot has this value. */
Bytes moves_of(uint32_t tag) {
    Bytes moves = dfs::test::animation_file();
    dfs::test::put(moves, 12, tag);
    return moves;
}

/** An edition with files of each pack, and a mod that has one of the sounds. */
void put_edition() {
    fake_disk().clear();
    dfs::test::put_pack(kFolder, "eu", "digest");
    fake_disk().put(kFolder / "defs/disc.json", R"({"schema": 6, "packs": {"SFX.PAK": [
        {"disc": "sfx/a.vag", "file": "audio/sfx/a.wav", "note": ""},
        {"disc": "sfx/b.vag", "file": "audio/sfx/b.wav", "note": ""}], "OB.PAK": [
        {"disc": "ob/a/a.raw", "file": "models/a/a.glb", "note": "model"},
        {"disc": "ob/b/b.raw", "file": "models/b/b.glb", "note": "model"}], "BG.PAK": [
        {"disc": "bg/level3/level3.raw", "file": "levels/level3/level3.glb", "note": "level"}],
        "MISC.PAK": [
        {"disc": "pad/data/level3.raw", "file": "defs/pads/data/level3.json", "note": ""},
        {"disc": "pad/data/level4.raw", "file": "defs/pads/data/level4.json", "note": ""},
        {"disc": "mcard/a.ico", "file": "defs/icons/a.json", "note": ""}], "ANIM.PAK": [
        {"disc": "anim/data/run.raw", "file": "models/anim/data/run.glb", "note": "4096"},
        {"disc": "anim/data/walk.raw", "file": "models/anim/data/walk.glb", "note": "4096"}],
        "FRONTEND.PAK": [
        {"disc": "front/a.raw", "file": "models/front/a.glb", "note": "model"},
        {"disc": "anim/data/menu.raw", "file": "models/anim/data/menu.glb", "note": "4096"},
        {"disc": "sfx/b.vag", "file": "audio/sfx/b.2.wav", "note": ""}]}})");
    for (const char *name : {"run", "walk", "menu"}) {
        fake_disk().put(kFolder / "models/anim/data" / (std::string(name) + ".glb"),
                        open_of("anim/a.raw", moves_of(1)));
    }
    fake_disk().put(kFolder / "models/front/a.glb", open_of("front/a.raw", model_of(6)));
    fake_disk().put(kFolder / "audio/sfx/b.2.wav", wav_of(700));
    fake_disk().put(kFolder / "defs/pads/data/level3.json",
                    open_of("pad/data/level3.raw", dfs::test::pad_file(1)));
    fake_disk().put(kFolder / "defs/pads/data/level4.json",
                    open_of("pad/data/level4.raw", dfs::test::pad_file(2)));
    fake_disk().put(kFolder / "defs/icons/a.json", open_of("mcard/a.ico", dfs::test::icon_file()));
    fake_disk().put(kFolder / "models/a/a.glb", open_of("ob/a/a.raw", model_of(1)));
    fake_disk().put(kFolder / "models/b/b.glb", open_of("ob/b/b.raw", model_of(2)));
    fake_disk().put(kFolder / "levels/level3/level3.glb",
                    open_of("bg/level3/level3.raw", dfs::test::level_file()));
    fake_disk().put(kFolder / "audio/sfx/a.wav", wav_of(100));
    fake_disk().put(kFolder / "audio/sfx/b.wav", wav_of(200));
    fake_disk().put(kMods / "loud/mod.json", R"({"name":"loud"})");
    fake_disk().put(kMods / "loud/audio/sfx/b.wav", wav_of(3000));
}

/** A file of a built pack. */
Bytes file_of(const Bytes &pack, const char *name) {
    const df::p4ck::Reader read = [&pack](size_t offset, size_t size) {
        const auto from = pack.begin() + static_cast<std::ptrdiff_t>(offset);
        return Bytes(from, from + static_cast<std::ptrdiff_t>(size));
    };
    return df::p4ck::file(read, df::p4ck::directory(read, pack.size()), name, 65536);
}

/** What a build throws, or nothing. */
std::string refusal(const CdBuild &build) {
    try {
        (void)build(kPack);
    } catch (const std::system_error &) {
        return "a system error, which the disc server takes for a missing file";
    } catch (const std::runtime_error &e) {
        return e.what();
    }
    return {};
}

void the_sounds_come_from_the_open_files() {
    put_edition();
    const CdBuild build = dfs::open_pack_build(kFolder, {});
    const auto pack = build(kPack);
    CHECK(pack && file_of(*pack, "sfx/a.vag") == df::level::write_vag(sound_of(100)));
    CHECK(pack && file_of(*pack, "sfx/b.vag") == df::level::write_vag(sound_of(200)));
    for (const char *other : {"PAK/TEXT.PAK", "SFX.PAK", "MUSIC/1027.MSC", "PAK/"}) {
        CHECK(!build(other));
    }
}

void a_sound_of_the_mod_wins() {
    put_edition();
    const auto pack = dfs::open_pack_build(kFolder, dfs::ModPack::load(kMods, "loud"))(kPack);
    CHECK(pack && file_of(*pack, "sfx/a.vag") == df::level::write_vag(sound_of(100)));
    CHECK(pack && file_of(*pack, "sfx/b.vag") == df::level::write_vag(sound_of(3000)));
}

void the_models_and_levels_come_from_the_open_files() {
    put_edition();
    const CdBuild build = dfs::open_pack_build(kFolder, {});
    const auto models = build("PAK/OB.PAK"), levels = build("PAK/BG.PAK");
    CHECK(models && file_of(*models, "ob/a/a.raw") == model_of(1));
    CHECK(models && file_of(*models, "ob/b/b.raw") == model_of(2));
    CHECK(levels && file_of(*levels, "bg/level3/level3.raw") == dfs::test::level_file());
}

void a_model_and_a_level_of_an_expansion_and_a_mod_win() {
    put_edition();
    Bytes level = dfs::test::level_file();
    dfs::test::put(level, 12, 7); // a word without a meaning
    fake_disk().put(kFolder / "expansions/more/models/a/a.glb", open_of("ob/a/a.raw", model_of(3)));
    fake_disk().put(kFolder / "expansions/more/models/b/b.glb", open_of("ob/b/b.raw", model_of(4)));
    fake_disk().put(kMods / "loud/models/b/b.glb", open_of("ob/b/b.raw", model_of(5)));
    fake_disk().put(kMods / "loud/levels/level3/level3.glb",
                    open_of("bg/level3/level3.raw", level));
    const CdBuild build = dfs::open_pack_build(kFolder, dfs::ModPack::load(kMods, "loud"));
    const auto models = build("PAK/OB.PAK"), levels = build("PAK/BG.PAK");
    CHECK(models && file_of(*models, "ob/a/a.raw") == model_of(3));
    CHECK(models && file_of(*models, "ob/b/b.raw") == model_of(5));
    CHECK(levels && file_of(*levels, "bg/level3/level3.raw") == level);
}

void the_records_come_from_the_open_files_of_every_layer() {
    put_edition();
    const auto own = dfs::open_pack_build(kFolder, {})("PAK/MISC.PAK");
    CHECK(own && file_of(*own, "pad/data/level3.raw") == dfs::test::pad_file(1));
    CHECK(own && file_of(*own, "mcard/a.ico") == dfs::test::icon_file());
    for (const char *level : {"level3", "level4"}) {
        fake_disk().put(kFolder / "expansions/more/defs/pads/data" / (std::string(level) + ".json"),
                        open_of("pad/a.raw", dfs::test::pad_file(3)));
    }
    fake_disk().put(kMods / "loud/defs/pads/data/level4.json",
                    open_of("pad/a.raw", dfs::test::pad_file(4)));
    const auto pack =
        dfs::open_pack_build(kFolder, dfs::ModPack::load(kMods, "loud"))("PAK/MISC.PAK");
    CHECK(pack && file_of(*pack, "pad/data/level3.raw") == dfs::test::pad_file(3));
    CHECK(pack && file_of(*pack, "pad/data/level4.raw") == dfs::test::pad_file(4));
}

void the_animations_and_the_menu_come_from_the_open_files_of_every_layer() {
    put_edition();
    const auto own = dfs::open_pack_build(kFolder, {})("PAK/FRONTEND.PAK");
    CHECK(own && file_of(*own, "front/a.raw") == model_of(6));
    CHECK(own && file_of(*own, "anim/data/menu.raw") == moves_of(1));
    CHECK(own && file_of(*own, "sfx/b.vag") == df::level::write_vag(sound_of(700)));
    for (const char *name : {"run.glb", "walk.glb"}) {
        fake_disk().put(kFolder / "expansions/more/models/anim/data" / name,
                        open_of("anim/a.raw", moves_of(2)));
    }
    fake_disk().put(kMods / "loud/models/anim/data/walk.glb", open_of("anim/a.raw", moves_of(3)));
    fake_disk().put(kMods / "loud/models/front/a.glb", open_of("front/a.raw", model_of(8)));
    const CdBuild build = dfs::open_pack_build(kFolder, dfs::ModPack::load(kMods, "loud"));
    const auto moves = build("PAK/ANIM.PAK"), front = build("PAK/FRONTEND.PAK");
    CHECK(moves && file_of(*moves, "anim/data/run.raw") == moves_of(2));
    CHECK(moves && file_of(*moves, "anim/data/walk.raw") == moves_of(3));
    CHECK(front && file_of(*front, "front/a.raw") == model_of(8));
}

void a_broken_or_missing_file_is_named() {
    put_edition();
    fake_disk().put(kMods / "loud/audio/sfx/b.wav", "no sound");
    const auto mod = dfs::ModPack::load(kMods, "loud");
    CHECK(refusal(dfs::open_pack_build(kFolder, mod)).starts_with("audio/sfx/b.wav: "));
    fake_disk().files.erase((kMods / "loud/audio/sfx/b.wav").string());
    fake_disk().link(kMods / "loud/audio/sfx/b.wav");
    CHECK(refusal(dfs::open_pack_build(kFolder, mod)).starts_with("audio/sfx/b.wav of the mod: "));
    fake_disk().files.erase((kFolder / "audio/sfx/a.wav").string());
    CHECK(refusal(dfs::open_pack_build(kFolder, {})).find("audio/sfx/a.wav") != std::string::npos);
}

/** The guest finds each pack where the disc of its edition had it, and reads it from there. */
void an_edition_is_mounted_without_a_disc() {
    put_edition();
    struct Place {
        const char *edition, *pack;
        uint32_t start, sectors;
    };
    for (const Place &at :
         {Place{"us-2.0", "PAK/MISC.PAK", 270074, 12233},
          Place{"us-2.0", "PAK/SFX.PAK", 282307, 8830},
          Place{"us-1.1", "PAK/MISC.PAK", 270041, 11926},
          Place{"us-1.1", "PAK/ANIM.PAK", 235640, 3321}, Place{"eu", "PAK/MISC.PAK", 239047, 12233},
          Place{"eu", "PAK/FRONTEND.PAK", 251280, 9046}, Place{"eu", "PAK/OB.PAK", 272297, 10063},
          Place{"eu", "PAK/BG.PAK", 260326, 11971}}) {
        dfs::test::put_pack(kFolder, at.edition, "digest");
        const auto volume = dfs::edition_volume(kFolder);
        CHECK(volume && volume->places.size() == 6);
        CHECK(volume && volume->places.at(at.pack).start == at.start &&
              volume->places.at(at.pack).sectors == at.sectors);
    }
    cd_mount(*dfs::edition_volume(kFolder), dfs::host_file_lookup(kFolder, {}),
             dfs::open_pack_build(kFolder, {}));
    const auto pack = dfs::find_disc_file("\\PAK\\SFX.PAK;1");
    CHECK(pack && pack->start == 282360);
    if (pack) {
        const Bytes bytes = dfs::read_disc_range(*pack, 0, pack->size);
        CHECK(file_of(bytes, "sfx/b.vag") == df::level::write_vag(sound_of(200)));
    }
    CHECK(!dfs::find_disc_file("\\SYSTEM.CNF;1"));
    dfs::test::put_pack(kFolder, "jp", "digest");
    std::string why;
    try {
        (void)dfs::edition_volume(kFolder);
    } catch (const std::runtime_error &e) {
        why = e.what();
    }
    CHECK(why.find("jp") != std::string::npos);
}

void a_program_without_a_pack_builds_nothing() {
    fake_disk().clear();
    fake_disk().put("/tool/program", "elf");
    CHECK(!dfs::edition_volume("/tool"));
    CHECK(!dfs::open_pack_build("/tool", {}));
    CHECK(!dfs::host_file_lookup("/tool", {}));
}

/** The text of the file that stands for a path of the disc, or why there is none. */
std::string found(const CdLookup &files, std::string_view path) {
    try {
        const dfs::sys::Asset file = files(path);
        std::string text;
        for (int c = file ? std::getc(file.get()) : EOF; c != EOF; c = std::getc(file.get())) {
            text += static_cast<char>(c);
        }
        return file ? text : "the disc";
    } catch (const std::system_error &) {
        return "no file";
    }
}

void the_music_comes_from_the_open_files_alone() {
    put_edition();
    fake_disk().put(kFolder / "audio/music/1001.ogg", "base");
    fake_disk().put(kFolder / "audio/music/1002.ogg", "base");
    fake_disk().put(kFolder / "audio/music/1003.ogg", "base");
    fake_disk().put(kFolder / "expansions/more/audio/music/1002.ogg", "expansion");
    fake_disk().put(kFolder / "expansions/more/audio/music/1003.ogg", "expansion");
    fake_disk().put(kMods / "loud/audio/music/1003.ogg", "mod");
    fake_disk().put(kMods / "loud/music/1004.msc", "track of the mod");
    fake_disk().put(kMods / "loud/pak/misc.pak", "pack of the mod");
    const auto mod = dfs::ModPack::load(kMods, "loud");
    const CdLookup own = dfs::host_file_lookup(kFolder, {});
    CHECK(found(own, "MUSIC/1001.MSC") == "base" && found(own, "music/1001.msc") == "base");
    CHECK(found(own, "MUSIC/1003.MSC") == "expansion");
    const CdLookup modded = dfs::host_file_lookup(kFolder, mod);
    CHECK(found(modded, "MUSIC/1002.MSC") == "expansion" &&
          found(modded, "MUSIC/1003.MSC") == "mod");
    CHECK(found(modded, "MUSIC/1004.MSC") == "track of the mod");
    CHECK(found(modded, "PAK/MISC.PAK") == "pack of the mod");
    // The track of the disc never stands in for one that the pack lacks.
    for (const char *path : {"MUSIC/1004.MSC", "MUSIC/1001.TXT", "MUSIC/.MSC", "MUSIC/A/B.MSC"}) {
        CHECK(found(own, path) == "no file");
    }
    CHECK(found(own, "PAK/MISC.PAK") == "the disc" && found(own, "SYSTEM.CNF") == "the disc");
    // Without a pack only the files of the mod come from the host.
    const CdLookup bare = dfs::host_file_lookup("/tool", mod);
    CHECK(found(bare, "MUSIC/1003.MSC") == "the disc");
    CHECK(found(bare, "MUSIC/1004.MSC") == "track of the mod");
}

void the_region_comes_from_the_edition_of_the_pack() {
    fake_disk().clear();
    const auto region = [](const char *edition, const char *program) {
        dfs::test::put_pack(kFolder, edition, "digest");
        return dfs::console_region(kFolder / program);
    };
    CHECK(region("eu", "SLES_500.78") == "eu" && region("us-1.1", "SLUS_200.90") == "us");
    // The pack decides and not the name of the program.
    CHECK(region("us-2.0", "SLES_500.78") == "us");
    std::string why;
    try {
        (void)region("jp", "SLUS_200.90");
    } catch (const std::runtime_error &e) {
        why = e.what();
    }
    CHECK(why == "pack.json names the unknown edition jp");
    CHECK(dfs::console_region("/tool/SLES_500.78") == "eu");
    CHECK(dfs::console_region("/tool/SLUS_200.90") == "us");
}
} // namespace

int main() {
    test_begin();
    the_sounds_come_from_the_open_files();
    a_sound_of_the_mod_wins();
    the_models_and_levels_come_from_the_open_files();
    a_model_and_a_level_of_an_expansion_and_a_mod_win();
    the_records_come_from_the_open_files_of_every_layer();
    the_animations_and_the_menu_come_from_the_open_files_of_every_layer();
    a_broken_or_missing_file_is_named();
    an_edition_is_mounted_without_a_disc();
    a_program_without_a_pack_builds_nothing();
    the_music_comes_from_the_open_files_alone();
    the_region_comes_from_the_edition_of_the_pack();
    return test_finish();
}
