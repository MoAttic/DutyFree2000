// SPDX-License-Identifier: GPL-3.0-or-later
// The open files of the pack: textures as PNG, sounds as WAV and new packs, also of levels and
// models, from made up files held in memory.
#include "client/snd_adpcm.h"
#include "fakes/fake_host.h"
#include "level/music_ogg.h"
#include "level/open_export.h"
#include "level/open_pack.h"
#include "level/p4ck.h"
#include "level/png.h"
#include "level/qpm.h"
#include "level/sound_wav.h"
#include "level/texture_png.h"
#include "record_fixture.h"
#include "shape_fixture.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Bytes = std::vector<uint8_t>;
using df::level::Sound;
using df::level::SoundLoop;

/** Tells whether a call throws std::runtime_error. */
bool refused(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

/** A mipped texture of 8 by 4 whose 256 colors all differ, with 3 levels. */
Bytes mipped() {
    const std::string head = "M8\n8 4\n255 v 256 3\n";
    Bytes out(head.begin(), head.end());
    for (int i = 0; i < 256; ++i) {
        out.insert(out.end(), {static_cast<uint8_t>(i), 7, 9, static_cast<uint8_t>(i / 2)});
    }
    for (int i = 0; i < 32 + 8 + 2; ++i) {
        out.push_back(static_cast<uint8_t>(i * 5));
    }
    return out;
}

/** The texture that a picture gives. */
Bytes back(const df::png::Picture &picture, bool indexed, uint32_t levels) {
    return df::level::qpm_of(picture, {indexed, levels});
}

void a_picture_survives_its_file() {
    df::png::Picture picture;
    // Just above the bytes that one stored block of the file holds.
    picture.width = 130;
    picture.height = 128;
    for (int i = 0; i < 130 * 128 * 4; ++i) {
        picture.rgba.push_back(static_cast<uint8_t>(i * 7));
    }
    picture.hidden = {1, 2, 3};
    const auto read = df::png::decode(df::png::encode(picture));
    assert(read.width == 130 && read.height == 128);
    assert(read.rgba == picture.rgba && read.hidden == picture.hidden);
    picture.rgba.pop_back();
    assert(refused([&] { (void)df::png::encode(picture); }));
    picture.width = 1025;
    assert(refused([&] { (void)df::png::encode(picture); }));
}

void an_untouched_texture_comes_back_whole() {
    const Bytes file = mipped();
    const auto texture = df::qpm::parse(file);
    const auto kind = df::level::kind_of(texture);
    assert(kind.indexed && kind.levels == 3);
    auto picture = df::png::decode(df::png::encode(df::level::picture_of(texture)));
    // Index 5 has alpha 2 of 128, which the picture shows as 4 of 255.
    assert(picture.rgba[4] == 5 && picture.rgba[7] == 4);
    assert(back(picture, true, 3) == file);
    picture.hidden.pop_back();
    assert(refused([&] { (void)back(picture, true, 3); }));
    assert(refused([&] { (void)back(picture, true, 4); }));
    assert(refused([&] { (void)back(picture, false, 2); }));
}

void colors_that_look_alike_keep_their_own_index() {
    Bytes file = mipped();
    const size_t palette = std::string("M8\n8 4\n255 v 256 3\n").size();
    // Colors 5 and 10 differ only in an alpha that is above opaque.
    for (const size_t index : {size_t{5}, size_t{10}}) {
        file[palette + index * 4] = 50;
        file[palette + index * 4 + 3] = static_cast<uint8_t>(190 + index);
    }
    const auto picture = df::level::picture_of(df::qpm::parse(file));
    assert(picture.rgba[7] == 255 && picture.rgba[11] == 255);
    assert(back(picture, true, 3) == file);
}

void a_direct_texture_keeps_an_alpha_above_opaque() {
    const std::string head = "Q6\n2 1\n255\n";
    Bytes file(head.begin(), head.end());
    file.insert(file.end(), {1, 2, 3, 128, 4, 5, 6, 64});
    auto picture = df::level::picture_of(df::qpm::parse(file));
    assert(picture.hidden.empty() && picture.rgba[3] == 255);
    assert(back(picture, false, 1) == file);
    file.back() = 200;
    picture = df::level::picture_of(df::qpm::parse(file));
    assert(!picture.hidden.empty() && back(picture, false, 1) == file);
    // Once painted over, the alpha of the picture counts.
    picture.rgba[0] = 99;
    assert(back(picture, false, 1).back() == 128);
}

void a_painted_texture_gets_new_levels() {
    auto picture = df::level::picture_of(df::qpm::parse(mipped()));
    for (size_t i = 0; i < picture.rgba.size(); i += 4) {
        const bool left = i / 4 % 8 < 4;
        picture.rgba[i] = left ? 200 : 0;
        picture.rgba[i + 1] = 0;
        picture.rgba[i + 2] = left ? 0 : 100;
        picture.rgba[i + 3] = 255;
    }
    const Bytes file = back(picture, true, 3);
    const auto texture = df::qpm::parse(file);
    assert(texture.width == 8 && texture.height == 4 && texture.levels == 3);
    const auto color = [&](size_t at) { return &texture.palette[size_t{texture.pixels[at]} * 4]; };
    // The first and last pixel of the largest level, and both of the smallest.
    assert(color(0)[0] == 200 && color(0)[3] == 128 && color(31)[2] == 100);
    assert(color(40)[0] == 200 && color(41)[2] == 100);
}

void too_many_colors_become_the_nearest() {
    df::png::Picture picture;
    picture.width = picture.height = 17;
    for (int i = 0; i < 17 * 17; ++i) {
        picture.rgba.insert(picture.rgba.end(), {static_cast<uint8_t>(i % 17 * 15),
                                                 static_cast<uint8_t>(i / 17 * 15), 0, 255});
    }
    const Bytes file = back(picture, true, 1);
    const auto texture = df::qpm::parse(file);
    for (size_t i = 0; i < size_t{17} * 17; ++i) {
        for (size_t c = 0; c < 2; ++c) {
            const int apart = int{texture.palette[size_t{texture.pixels[i]} * 4 + c]} -
                              int{picture.rgba[i * 4 + c]};
            assert(std::abs(apart) <= 16);
        }
    }
}

/** A sound of these blocks, each a filter and shift, its flags and one byte of steps. */
Bytes vag(const std::vector<std::array<uint8_t, 3>> &blocks) {
    Bytes out(64);
    std::copy_n("VAGp", 4, out.begin());
    out[18] = 0x56; // 22050, the highest byte first
    out[19] = 0x22;
    out[40] = 'x';
    for (const auto &[head, flags, steps] : blocks) {
        out.insert(out.end(), {head, flags});
        for (int i = 0; i < 14; ++i) {
            out.push_back(static_cast<uint8_t>(steps + i * 17));
        }
    }
    return out;
}

void an_untouched_sound_comes_back_whole() {
    // The last block lies behind the end of the sound.
    const Bytes file = vag({{0x04, 0, 0x21}, {0x15, 0, 0x93}, {0x46, 1, 0x5a}, {0, 7, 0x77}});
    const Sound sound = df::level::read_vag(file);
    assert(sound.rate == 22050 && sound.samples.size() == 84 && !sound.loop);
    const Sound read = df::level::read_wav(df::level::write_wav(sound));
    assert(read.rate == 22050 && read.samples == sound.samples && !read.loop);
    assert(df::level::write_vag(read) == file);
    Sound damaged = read;
    damaged.hidden.resize(20);
    assert(refused([&] { (void)df::level::write_vag(damaged); }));
}

void a_sound_at_full_volume_comes_back_whole() {
    // Past the loudest sample several steps sound the same, so the samples do not tell which.
    const Bytes file = vag({{0x10, 0, 0x77}, {0x40, 0, 0x66}, {0x10, 1, 0x88}});
    const Sound sound = df::level::read_vag(file);
    assert(std::ranges::count(sound.samples, INT16_MAX) > 1);
    assert(sound.hidden.size() > 4 + 64 + 3 * 2 + 4);
    assert(df::level::write_vag(df::level::read_wav(df::level::write_wav(sound))) == file);
}

void a_header_keeps_its_blanks() {
    for (const auto &[head, bytes] :
         {std::pair(std::string("Q6\n1 1\n255   \n"), size_t{4}),
          std::pair(std::string("Q8\n2 1\n255 v 256 \n"), size_t{1024 + 2})}) {
        Bytes file(head.begin(), head.end());
        file.resize(head.size() + bytes, 9);
        const auto texture = df::qpm::parse(file);
        const auto picture = df::png::decode(df::png::encode(df::level::picture_of(texture)));
        assert(back(picture, texture.colors != 0, 1) == file);
    }
}

void a_loop_is_seen_and_kept() {
    const Bytes file = vag({{0x04, 0, 1}, {0x04, 6, 2}, {0x04, 2, 3}, {0x04, 3, 4}});
    Sound sound = df::level::read_wav(df::level::write_wav(df::level::read_vag(file)));
    assert(sound.loop == (SoundLoop{28, 111}) && df::level::write_vag(sound) == file);
    // A moved loop has new flags. The first block repeats now.
    sound.loop = SoundLoop{0, 55};
    const Bytes moved = df::level::write_vag(sound);
    assert(moved.size() == 64 + 2 * 16 && moved[65] == 6 && moved[81] == 3);
    sound.loop = SoundLoop{0, 5000};
    assert(refused([&] { (void)df::level::write_vag(sound); }));
}

void a_new_sound_is_encoded_close_to_its_samples() {
    Sound sound;
    sound.rate = 44100;
    for (int i = 0; i < 300; ++i) {
        sound.samples.push_back(static_cast<int16_t>(12000 * std::sin(i * 0.1)));
    }
    const Bytes file = df::level::write_vag(sound);
    const Sound heard = df::level::read_vag(file);
    assert(heard.rate == 44100 && heard.samples.size() == 308 && !heard.loop);
    for (size_t i = 0; i < sound.samples.size(); ++i) {
        assert(std::abs(heard.samples[i] - sound.samples[i]) < 400);
    }
}

void other_sound_files_are_refused() {
    Bytes file = vag({{0, 1, 0}});
    file.pop_back();
    assert(refused([&] { (void)df::level::read_vag(file); }));
    file = vag({{0, 1, 0}});
    file[0] = 'X';
    assert(refused([&] { (void)df::level::read_vag(file); }));
    Bytes wav = df::level::write_wav(df::level::read_vag(vag({{0, 1, 0}})));
    wav[22] = 2; // two channels
    assert(refused([&] { (void)df::level::read_wav(wav); }));
    assert(refused([] { (void)df::level::read_wav(Bytes(12)); }));
    assert(refused([] { (void)df::level::write_vag(Sound{}); }));
}

using df::p4ck::Held;

/** The bytes of a planned pack and its files. */
Bytes pack_of(const std::vector<std::pair<std::string, Bytes>> &files, Held held = Held::OnDisc) {
    std::vector<df::p4ck::Planned> planned;
    for (const auto &[name, bytes] : files) {
        planned.push_back({name, static_cast<uint32_t>(bytes.size())});
    }
    const auto plan = df::p4ck::plan(planned, held);
    Bytes out(plan.size);
    std::ranges::copy(plan.header, out.begin());
    std::ranges::copy(plan.directory, out.begin() + plan.directory_at);
    for (size_t i = 0; i < files.size(); ++i) {
        assert(plan.offsets[i] % (held == Held::OnDisc ? 2048 : 16) == 0);
        std::ranges::copy(files[i].second, out.begin() + plan.offsets[i]);
    }
    return out;
}

void a_new_pack_reads_like_one_of_the_disc() {
    const Bytes pack = pack_of({{"a.raw", Bytes(3000, 1)}, {"b.raw", {}}, {"c.raw", {5, 6}}});
    const df::p4ck::Reader read = [&](size_t offset, size_t size) {
        return Bytes(pack.begin() + static_cast<std::ptrdiff_t>(offset),
                     pack.begin() + static_cast<std::ptrdiff_t>(offset + size));
    };
    const auto entries = df::p4ck::directory(read, pack.size());
    assert(entries.size() == 3 && entries[0].offset == 2048 && entries[2].offset == 6144);
    assert(df::p4ck::file(read, entries, "a.raw", 4096) == Bytes(3000, 1));
    assert(df::p4ck::file(read, entries, "c.raw", 4096) == (Bytes{5, 6}));
    using Files = std::vector<df::p4ck::Planned>;
    for (const Files &bad :
         {Files{{"", 1}}, Files{{std::string(48, 'a'), 1}}, Files{{"a", UINT32_MAX}, {"b", 1}}}) {
        assert(refused([&] { (void)df::p4ck::plan(bad, Held::OnDisc); }));
    }
    // A pack that the game keeps in memory wastes no sectors. A name may be there twice.
    const auto close = df::p4ck::plan(Files{{"a", 17}, {"a", 1}}, Held::InMemory);
    assert(close.offsets == (std::vector<uint32_t>{16, 48}) && close.directory_at == 64);
    assert(close.size == 64 + 2 * 60);
    Files many;
    for (int i = 0; i < 4097; ++i) {
        many.push_back({std::to_string(i), 0});
    }
    assert(refused([&] { (void)df::p4ck::plan(many, Held::InMemory); }));
    many.pop_back();
    assert(df::p4ck::plan(many, Held::InMemory).directory.size() == 0x3c000);
}

void the_open_files_of_the_packs_are_written() {
    auto &disk = df::host::fake_disk();
    disk.clear();
    const auto put = [&](const char *path, const Bytes &bytes) {
        disk.put(path, {bytes.begin(), bytes.end()});
    };
    const Bytes sound = vag({{0x04, 1, 9}});
    // A file that the game does not read from open files may be refused.
    put("/stage/PAK/asset-EXTRA.PAK", pack_of({{"textures/0070.qpm", mipped()},
                                               {"new/a.raw", {1}},
                                               {"textures/../x.qpm", mipped()},
                                               {"textures/misc/bad.qpm", {1}}}));
    put("/stage/PAK/asset-MISC.PAK", pack_of({{"Textures/0070.qpm", mipped()}}));
    put("/stage/PAK/asset-SFX.PAK", pack_of({{"sfx/gong.vag", sound}, {"sfx/none.vag", {}}}));
    disk.put("/stage/PAK/asset-TEXT.PAK", "this file is no pack");
    const auto report = df::level::export_open_files("/stage", {});
    assert(report.converted == 2 && report.refused.size() == 2);
    assert(report.closed == std::vector<std::string>{"new/a.raw"});
    assert(report.refused[0].starts_with("textures/../x.qpm: "));
    assert(report.refused[1].starts_with("textures/misc/bad.qpm: "));
    const std::string png = disk.text("/stage/textures/0070.png");
    assert(back(df::png::decode(Bytes(png.begin(), png.end())), true, 3) == mipped());
    const std::string wav = disk.text("/stage/audio/sfx/gong.wav");
    assert(df::level::write_vag(df::level::read_wav(Bytes(wav.begin(), wav.end()))) == sound);
    // The name of the disc keeps its case, by which the game looks it up.
    assert(disk.text("/stage/defs/disc.json") ==
           "{\n  \"schema\": 6,\n  \"packs\": {\n"
           "    \"EXTRA.PAK\": [\n"
           "      {\"disc\": \"textures/0070.qpm\", \"file\": \"textures/0070.png\", \"note\": "
           "\"indexed 3\"}\n    ],\n"
           "    \"MISC.PAK\": [\n"
           "      {\"disc\": \"Textures/0070.qpm\", \"file\": \"textures/0070.png\", \"note\": "
           "\"indexed 3\"}\n    ],\n"
           "    \"SFX.PAK\": [\n"
           "      {\"disc\": \"sfx/gong.vag\", \"file\": \"audio/sfx/gong.wav\", \"note\": \"\"},\n"
           "      {\"disc\": \"sfx/none.vag\", \"file\": \"\", \"note\": \"empty\"}\n"
           "    ]\n  }\n}\n");
    const auto check = df::level::check_open_files("/stage", "/stage", {});
    // The check converts the texture of each pack.
    assert(check.converted == 3 && check.differing.empty() && check.refused == report.refused);
}

/** Reads the files of the fake stage. */
Bytes stage_file(const std::string &path) {
    const std::string text = df::host::fake_disk().text(std::filesystem::path("/stage") / path);
    return {text.begin(), text.end()};
}

/** Puts one pack with sounds on an empty fake stage. */
void put_sounds(const Bytes &pack) {
    auto &disk = df::host::fake_disk();
    disk.clear();
    disk.put("/stage/PAK/asset-SFX.PAK", {pack.begin(), pack.end()});
}

void the_sounds_give_their_pack_again() {
    const Bytes gong = vag({{0x04, 0, 9}, {0x04, 1, 7}}), full = vag({{0x10, 1, 0x77}});
    const Bytes pack = pack_of({{"sfx/gong.vag", gong}, {"sfx/none.vag", {}}, {"sfx/a.vag", full}});
    put_sounds(pack);
    df::level::export_open_files("/stage", {});
    const Bytes list = stage_file(df::level::kDiscListFile);
    const std::string text(list.begin(), list.end());
    assert(df::level::build_open_pack(text, "SFX.PAK", stage_file) == pack);
    // A sound the player changed is the only part that differs.
    Sound other = df::level::read_vag(gong);
    std::ranges::fill(other.samples, int16_t{0});
    const Bytes wav = df::level::write_wav(other);
    const auto changed = [&](const std::string &path) {
        return path == "audio/sfx/gong.wav" ? wav : stage_file(path);
    };
    assert(df::level::build_open_pack(text, "SFX.PAK", changed) ==
           pack_of({{"sfx/gong.vag", df::level::write_vag(other)},
                    {"sfx/none.vag", {}},
                    {"sfx/a.vag", full}}));
    assert(refused([&] { (void)df::level::build_open_pack(text, "MISC.PAK", stage_file); }));
    for (const char *bad : {"", "[]", R"({"schema": 5, "packs": {"SFX.PAK": []}})",
                            R"({"schema": 6, "packs": {"SFX.PAK": [1]}})",
                            R"({"schema": 6, "packs": {"SFX.PAK": [
                                {"disc": "new/a.raw", "file": "new/a", "note": ""}]}})"}) {
        assert(refused([&] { (void)df::level::build_open_pack(bad, "SFX.PAK", stage_file); }));
    }
}

/** Puts a file on the fake stage. */
void put_stage(const std::string &path, const Bytes &bytes) {
    df::host::fake_disk().put(std::filesystem::path("/stage") / path, {bytes.begin(), bytes.end()});
}

/** The text of the list of the fake stage. */
std::string stage_list() {
    return df::host::fake_disk().text("/stage/defs/disc.json");
}

/** The made up packs of a disc that the game gets from open files. */
struct OpenPacks {
    Bytes levels = pack_of({{"bg/level3/level3.raw", dfs::test::level_file()}});
    Bytes models = pack_of({{"ob/tile1_2/tile1_2.raw", dfs::test::level_file()},
                            {"ob/box/box.raw", dfs::test::object_file()},
                            {"ob/zzz.raw", {}}});
    Bytes sounds = pack_of({{"sfx/a.vag", vag({{0x04, 1, 9}})}});

    Bytes records = pack_of({{"pad/data/level3.raw", dfs::test::pad_file()},
                             {"propsetup/data/level3.raw", dfs::test::prop_file()},
                             {"textures/0070.qpm", mipped()},
                             {"textures/zzz.qpm", {}},
                             {"game/demos/demo01.raw", dfs::test::demo_file()},
                             {"mapmaker/builtinmaps/001.dat", dfs::test::map_file()},
                             {"mcard/TSsave.ico", dfs::test::icon_file()}});
    Bytes moves = pack_of({{"anim/data/run.raw", dfs::test::animation_file()},
                           {"anim/data/walk.raw", dfs::test::animation_file()}},
                          Held::InMemory);
    // The sound has the name of one in the pack of the sounds and other bytes, and the animation
    // is that of the other pack.
    Bytes front = pack_of({{"front/menu/menu.raw", dfs::test::object_file()},
                           {"anim/data/run.raw", dfs::test::animation_file()},
                           {"sfx/a.vag", vag({{0x04, 0, 3}, {0x04, 1, 5}})}},
                          Held::InMemory);

    /** Puts them on the fake stage as the disc has them. */
    void put() const {
        df::host::fake_disk().clear();
        put_stage("PAK/asset-BG.PAK", levels);
        put_stage("PAK/asset-OB.PAK", models);
        put_stage("PAK/asset-SFX.PAK", sounds);
        put_stage("PAK/asset-MISC.PAK", records);
        put_stage("PAK/asset-ANIM.PAK", moves);
        put_stage("PAK/asset-FRONTEND.PAK", front);
    }
};

void the_open_files_give_their_packs_again() {
    const OpenPacks packs;
    packs.put();
    const auto report = df::level::export_open_files("/stage", {});
    assert(report.converted == 14 && report.refused.empty() && report.closed.empty());
    assert(df::level::build_open_pack(stage_list(), "BG.PAK", stage_file) == packs.levels);
    assert(df::level::build_open_pack(stage_list(), "OB.PAK", stage_file) == packs.models);
    assert(df::level::build_open_pack(stage_list(), "MISC.PAK", stage_file) == packs.records);
    assert(df::level::build_open_pack(stage_list(), "ANIM.PAK", stage_file) == packs.moves);
    assert(df::level::build_open_pack(stage_list(), "FRONTEND.PAK", stage_file) == packs.front);
    assert(df::host::fake_disk().has("/stage/defs/icons/tssave.json"));
    assert(df::host::fake_disk().has("/stage/audio/sfx/a.2.wav"));
    assert(!df::host::fake_disk().has("/stage/models/anim/data/run.2.glb"));
    assert(df::level::check_open_files("/stage", "/stage", {}).differing.empty());
    // The check names the packs that the game gets other than the disc has them.
    const auto pads = df::level::open_place("pad/data/level3.raw");
    put_stage(pads.path, pads.kind->open(dfs::test::pad_file(7)).bytes);
    Bytes other = dfs::test::object_file();
    dfs::test::put(other, 8, 0xbeefu);
    const auto box = df::level::open_place("ob/box/box.raw");
    put_stage(box.path, box.kind->open(other).bytes);
    put_stage("models/front/menu/menu.glb", box.kind->open(other).bytes);
    Bytes step = dfs::test::animation_file();
    dfs::test::put(step, 12, 78); // the tag of a foot
    put_stage("models/anim/data/walk.glb",
              df::level::open_place("anim/a.raw").kind->open(step).bytes);
    assert(df::level::check_open_files("/stage", "/stage", {}).differing ==
           std::vector<std::string>({"MISC.PAK", "OB.PAK", "ANIM.PAK", "FRONTEND.PAK"}));
    df::host::fake_disk().files.erase("/stage/levels/level3/level3.glb");
    assert(df::level::check_open_files("/stage", "/stage", {}).refused ==
           std::vector<std::string>{"BG.PAK: The pack has no levels/level3/level3.glb"});
}

void files_of_one_name_keep_their_own_bytes() {
    // The disc has names twice. The game finds the first, and the case of a name counts for it.
    const Bytes one = vag({{0x04, 1, 9}}), two = vag({{0x04, 1, 7}}), three = vag({{0x04, 1, 5}});
    const Bytes pack = pack_of({{"sfx/a.vag", one},
                                {"sfx/a.vag", one},
                                {"SFX/A.vag", two},
                                {"sfx/a.vag", three},
                                {"sfx/A.vag", two}});
    put_sounds(pack);
    assert(df::level::export_open_files("/stage", {}).converted == 3);
    const auto files = df::level::listed_files(stage_list(), "SFX.PAK");
    assert(files[1].file == "audio/sfx/a.wav" && files[2].file == "audio/sfx/a.2.wav");
    assert(files[3].file == "audio/sfx/a.3.wav" && files[4].file == "audio/sfx/a.2.wav");
    assert(df::level::build_open_pack(stage_list(), "SFX.PAK", stage_file) == pack);
    assert(df::level::check_open_files("/stage", "/stage", {}).differing.empty());
}

void a_pack_above_its_memory_is_refused() {
    // The game keeps the animations whole in memory and reads the sounds from the disc.
    using Files = std::vector<df::p4ck::Planned>;
    assert(df::level::plan_pack("ANIM.PAK", Files{{"a", 6800352}}).size == 6800428);
    assert(df::level::plan_pack("SFX.PAK", Files{{"a", 6800353}}).offsets[0] == 2048);
    std::string why;
    try {
        (void)df::level::plan_pack("ANIM.PAK", Files{{"a", 6800353}});
    } catch (const std::runtime_error &e) {
        why = e.what();
    }
    assert(why == "The files of ANIM.PAK take 6800444 bytes and the game has room for 6800436. "
                  "Make an edited file smaller");
}

/** A track of the disc: a steady level on the left, and the same one below zero on the right. */
Bytes track_of(uint8_t step, size_t blocks) {
    Bytes track(blocks * 2 * 16);
    for (size_t block = 0; block < blocks * 2; ++block) {
        // Two blocks up and two down, so that the level is no constant.
        const bool low = (block / 2 + block / blocks) % 2 == 1;
        const auto nibble = static_cast<uint8_t>(low ? 16 - step : step);
        track[block * 16] = 2;
        std::fill_n(track.begin() + static_cast<std::ptrdiff_t>(block * 16 + 2), 14,
                    static_cast<uint8_t>(nibble | nibble << 4));
    }
    return track;
}

/** The music of a made up disc. */
struct Tracks {
    std::map<std::string, Bytes> files{{"1001.MSC", track_of(3, 40)},
                                       {"1002.MSC", track_of(5, 70)}};
    std::vector<std::string> told{};

    /** Gives it to an export or a check. */
    df::level::DiscMusic music() {
        df::level::DiscMusic out;
        for (const auto &[name, bytes] : files) {
            out.tracks.push_back(name);
        }
        out.read = [this](const std::string &track) { return files.at(track); };
        out.done = [this](const std::string &track, size_t done) {
            told.push_back(track + " " + std::to_string(done));
        };
        return out;
    }
};

/** The message that an export of the fake stage ends with, or nothing. */
std::string export_refusal(const df::level::DiscMusic &music) {
    try {
        (void)df::level::export_open_files("/stage", music);
    } catch (const std::exception &e) {
        return e.what();
    }
    return {};
}

void the_music_becomes_ogg_files() {
    auto &disk = df::host::fake_disk();
    disk.clear();
    Tracks tracks;
    const auto report = df::level::export_open_files("/stage", tracks.music());
    assert(report.converted == 2);
    assert((tracks.told == std::vector<std::string>{"1001.MSC 1", "1002.MSC 2"}));
    assert(stage_list().find("\"MUSIC\": [\n      {\"disc\": \"1001.MSC\", \"file\": "
                             "\"audio/music/1001.ogg\", \"note\": \"\"}") != std::string::npos);
    assert(disk.has("/stage/audio/music/1002.ogg") &&
           !disk.has("/stage/audio/music/1002.ogg.part"));
    const auto check = df::level::check_open_files("/stage", "/stage", tracks.music());
    assert(check.tracks == 2 && check.differing.empty() && check.refused.empty());
    assert(check.least_match > 10 && check.least_match < 99);

    // The check names a file of other music of the same length, a shorter one and a lost one.
    const auto whole = [] { return false; };
    tracks.files["1001.MSC"] = track_of(13, 40); // the same levels below zero
    tracks.files["1002.MSC"] = track_of(5, 71);
    auto other = df::level::check_open_files("/stage", "/stage", tracks.music());
    assert(other.differing == std::vector<std::string>{"MUSIC/1001.MSC"} && other.least_match < 0);
    assert(other.refused == std::vector<std::string>{"MUSIC/1002.MSC: the open file is shorter"});
    put_stage("audio/music/1002.ogg", df::level::ogg_of(track_of(5, 72), whole));
    disk.files.erase("/stage/audio/music/1001.ogg");
    other = df::level::check_open_files("/stage", "/stage", tracks.music());
    assert((other.refused ==
            std::vector<std::string>{"MUSIC/1001.MSC: The pack has no audio/music/1001.ogg",
                                     "MUSIC/1002.MSC: the open file is longer"}));
}

void a_track_that_does_not_convert_stops_the_setup() {
    auto &disk = df::host::fake_disk();
    disk.clear();
    Tracks tracks;
    tracks.files["1003.MSC"] = {1, 2, 3};
    assert(export_refusal(tracks.music()) == "1003.MSC: The track has no frame");
    tracks.files.erase("1003.MSC");
    tracks.files["A B.MSC"] = track_of(3, 2);
    assert(export_refusal(tracks.music()).starts_with("A B.MSC: the name"));
    tracks.files.erase("A B.MSC");
    // The player may close the window while a track is converted.
    auto music = tracks.music();
    music.done = [](const std::string &, size_t) { throw std::logic_error("closed"); };
    assert(export_refusal(music) == "closed");
    assert(!disk.has("/stage/defs/disc.json"));
    for (const char *name : {"1001", "1001.TXT", ".MSC", "a/1001.MSC"}) {
        assert(!df::level::music_path(name));
    }
    assert(df::level::music_path("1001.MSC") == "audio/music/1001.ogg");
}

/** An edition of the schema before the music keeps every open file, edited ones too, and needs
 *  none of its packs again. */
void an_edition_with_every_pack_open_gains_the_music() {
    const OpenPacks packs;
    packs.put();
    Tracks tracks;
    df::level::export_open_files("/stage", tracks.music());
    const std::string current = stage_list();
    auto &disk = df::host::fake_disk();
    std::string earlier = current;
    earlier.replace(earlier.find("\"schema\": 6"), 11, "\"schema\": 5");
    const size_t music = earlier.find("    \"MUSIC\": ["), next = earlier.find("    \"OB.PAK\"");
    earlier.erase(music, next - music);
    disk.put("/stage/defs/disc.json", earlier);
    disk.remove_tree("/stage/PAK");
    // What the player edited stays, also where the game cannot use it. An Ogg file is the one of
    // the player, and one that cannot be played is no music.
    for (const char *file : {"audio/sfx/a.2.wav", "models/front/menu/menu.glb",
                             "levels/level3/level3.glb", "defs/icons/tssave.json"}) {
        disk.put(std::filesystem::path("/stage") / file, "edited");
    }
    const Bytes own = df::level::ogg_of(track_of(6, 9), [] { return false; });
    put_stage("audio/music/1001.ogg", own);
    disk.put("/stage/audio/music/1002.ogg", "no music");
    const auto before = disk.files;
    assert(df::level::export_open_files("/stage", tracks.music()).converted == 2);
    assert(stage_list() == current);
    for (const auto &[path, bytes] : before) {
        const bool changed =
            path == "/stage/defs/disc.json" || path == "/stage/audio/music/1002.ogg";
        assert((disk.text(path) == bytes) != changed);
    }
    assert(df::level::music_match(tracks.files.at("1002.MSC"), stage_file("audio/music/1002.ogg")) >
           10);
    // An image that gives no music leaves the earlier list, so that the next start tries again.
    disk.put("/stage/defs/disc.json", earlier);
    disk.files.erase("/stage/audio/music/1002.ogg");
    tracks.files["1002.MSC"] = {1};
    assert(export_refusal(tracks.music()).starts_with("1002.MSC: "));
    assert(stage_list() == earlier);
}

/** Puts the files of an edition of an earlier schema on the fake stage, without its copies of the
 *  packs that it read from open files. The player changed some files since. Returns its list. */
std::string put_earlier(const OpenPacks &packs, int schema, const Bytes &walk) {
    packs.put();
    df::level::export_open_files("/stage", {});
    std::string earlier = stage_list();
    earlier.replace(earlier.find("\"schema\": 6"), 11, "\"schema\": " + std::to_string(schema));
    // Those releases gave the two sounds one file.
    earlier.replace(earlier.find("a.2.wav"), 7, "a.wav");
    auto &disk = df::host::fake_disk();
    disk.put("/stage/defs/disc.json", earlier);
    disk.files.erase("/stage/audio/sfx/a.2.wav");
    for (const auto &pack : df::level::kOpenPacks) {
        if (pack.since <= schema) {
            disk.files.erase("/stage/PAK/asset-" + std::string(pack.name));
        }
    }
    disk.put("/stage/audio/sfx/a.wav", "edited sound");
    put_stage("models/anim/data/walk.glb", walk);
    disk.put("/stage/models/front/menu/menu.glb", "no glb file");
    if (schema >= 3) {
        disk.put("/stage/levels/level3/level3.glb", "edited level");
    }
    return earlier;
}

/** An edition of an earlier schema converts what became open since. */
template <int schema> void an_earlier_list_keeps_its_files_and_gains_the_open_packs() {
    const OpenPacks packs;
    packs.put();
    df::level::export_open_files("/stage", {});
    const std::string current = stage_list();
    auto &disk = df::host::fake_disk();
    Bytes step = dfs::test::animation_file();
    dfs::test::put(step, 12, 78); // the tag of a foot
    const Bytes walk = df::level::open_place("anim/a.raw").kind->open(step).bytes;
    const std::string earlier = put_earlier(packs, schema, walk);
    disk.files.erase("/stage/models/anim/data/run.glb");
    const auto report = df::level::export_open_files("/stage", {});
    // Two animations, the model and the sound, then six files of MISC, and the level and the
    // two models of the oldest.
    assert(report.converted == (schema == 4 ? 4u : schema == 3 ? 10u : 13u));
    assert(report.refused.empty() && stage_list() == current);
    // An edit stays, also one that the game did not read before. One that it cannot use does
    // not, in a pack that it now reads.
    assert(disk.text("/stage/audio/sfx/a.wav") == "edited sound");
    assert(stage_file("models/anim/data/walk.glb") == walk);
    assert((disk.text("/stage/levels/level3/level3.glb") == "edited level") == (schema >= 3));
    assert(df::level::build_open_pack(current, "FRONTEND.PAK", stage_file) == packs.front);
    assert(
        df::level::build_open_pack(current, "ANIM.PAK", stage_file) ==
        pack_of({{"anim/data/run.raw", dfs::test::animation_file()}, {"anim/data/walk.raw", step}},
                Held::InMemory));
    assert(df::level::build_open_pack(current, "MISC.PAK", stage_file) == packs.records);

    // A pack that does not convert leaves the earlier list, so that the next start tries again.
    disk.put("/stage/defs/disc.json", earlier);
    put_stage("PAK/asset-ANIM.PAK", pack_of({{"anim/data/run.raw", {1}}}, Held::InMemory));
    assert(refused([] { (void)df::level::export_open_files("/stage", {}); }));
    assert(stage_list() == earlier);
}

void only_a_whole_list_of_an_earlier_schema_is_kept() {
    const std::string packs = R"(, "packs": {"ANIM.PAK": [], "BG.PAK": [], "EXTRA.PAK": [],
        "FRONTEND.PAK": [], "MISC.PAK": [], "OB.PAK": [], "SFX.PAK": [{"disc": "sfx/a.vag", "file": "audio/sfx/a.wav", "note": ""}]}})";
    const auto sounds = df::level::kept_packs(R"({"schema": 2)" + packs);
    assert(sounds.size() == 2 && sounds.contains("EXTRA.PAK"));
    assert(sounds.at("SFX.PAK").at(0).file == "audio/sfx/a.wav");
    const auto models = df::level::kept_packs(R"({"schema": 3)" + packs);
    assert(models.size() == 4 && !models.contains("MISC.PAK"));
    const auto records = df::level::kept_packs(R"({"schema": 4)" + packs);
    assert(records.size() == 5 && records.contains("MISC.PAK"));
    assert(!records.contains("ANIM.PAK") && !records.contains("FRONTEND.PAK"));
    assert(df::level::kept_packs(R"({"schema": 5)" + packs).size() == 7);
    for (const std::string &other :
         {std::string(), std::string("[]"), R"({"schema": 1)" + packs, R"({"schema": 6)" + packs,
          R"({"schema": "3")" + packs, std::string(R"({"schema": 2, "packs": {"MISC.PAK": []}})"),
          std::string(R"({"schema": 3, "packs": {"SFX.PAK": [], "BG.PAK": []}})"),
          std::string(R"({"schema": 2, "packs": {"SFX.PAK": [1]}})")}) {
        assert(df::level::kept_packs(other).empty());
    }
}

void an_open_pack_that_does_not_convert_stops_the_setup() {
    const Bytes sound = vag({{0x04, 1, 9}}), model = dfs::test::object_file();
    const std::vector<std::pair<std::string, Bytes>> bad{
        {"SFX.PAK", pack_of({{"sfx/a.vag", sound}, {"new/a.raw", {1}}})},
        {"SFX.PAK", pack_of({{"sfx/a.vag", sound}, {"sfx/b.vag", {1}}})},
        {"SFX.PAK", Bytes(40, 1)},
        {"OB.PAK", pack_of({{"ob/a.raw", model}, {"ob/b.raw", {1}}})},
        {"OB.PAK", pack_of({{"ob/a.raw", model}, {"new/a.raw", {1}}})},
        {"MISC.PAK", pack_of({{"textures/a.qpm", mipped()}, {"textures/b.qpm", {1}}})},
        {"MISC.PAK", pack_of({{"pad/a.raw", {1}}})},
        {"MISC.PAK", pack_of({{"mcard/icon.sys", {1}}})},
        {"ANIM.PAK", pack_of({{"anim/a.raw", {1}}})},
        {"ANIM.PAK", pack_of({{"new/a.raw", {1}}})},
        {"FRONTEND.PAK", pack_of({{"front/a.raw", model}, {"front/b.raw", {1}}})},
        {"BG.PAK", pack_of({{"bg/level3/level3.raw", model}, {"bg/sky.raw", model}})}};
    for (const auto &[name, pack] : bad) {
        df::host::fake_disk().clear();
        put_stage("PAK/asset-" + name, pack);
        assert(refused([] { (void)df::level::export_open_files("/stage", {}); }));
        assert(!df::host::fake_disk().has("/stage/defs/disc.json"));
    }
}

void every_kind_converts_both_ways() {
    const auto texture = df::level::open_place("TEXTURES/misc/a.qpm");
    assert(texture.path == "textures/misc/a.png");
    const auto open = texture.kind->open(mipped());
    assert(open.note == "indexed 3" && texture.kind->close(open.bytes, open.note) == mipped());
    for (const char *note : {"", "indexed", "indexed ", "indexed 3x", "3"}) {
        assert(refused([&] { (void)texture.kind->close(open.bytes, note); }));
    }
    assert(df::level::open_place("new/a.raw").kind == nullptr);
    assert(refused([] { (void)df::level::open_place("sfx/.vag"); }));
}
} // namespace

/** Runs the cases from an index on, each a count after the last, so that they share the work. */
int main(int argc, char **argv) {
    assert(argc == 3);
    const std::array<void (*)(), 27> cases{
        a_picture_survives_its_file,
        an_untouched_texture_comes_back_whole,
        colors_that_look_alike_keep_their_own_index,
        a_direct_texture_keeps_an_alpha_above_opaque,
        a_painted_texture_gets_new_levels,
        too_many_colors_become_the_nearest,
        an_untouched_sound_comes_back_whole,
        a_sound_at_full_volume_comes_back_whole,
        a_header_keeps_its_blanks,
        a_loop_is_seen_and_kept,
        a_new_sound_is_encoded_close_to_its_samples,
        other_sound_files_are_refused,
        a_new_pack_reads_like_one_of_the_disc,
        the_open_files_of_the_packs_are_written,
        the_sounds_give_their_pack_again,
        the_open_files_give_their_packs_again,
        files_of_one_name_keep_their_own_bytes,
        a_pack_above_its_memory_is_refused,
        an_earlier_list_keeps_its_files_and_gains_the_open_packs<2>,
        an_earlier_list_keeps_its_files_and_gains_the_open_packs<3>,
        an_earlier_list_keeps_its_files_and_gains_the_open_packs<4>,
        only_a_whole_list_of_an_earlier_schema_is_kept,
        an_open_pack_that_does_not_convert_stops_the_setup,
        every_kind_converts_both_ways,
        the_music_becomes_ogg_files,
        a_track_that_does_not_convert_stops_the_setup,
        an_edition_with_every_pack_open_gains_the_music};
    const size_t count = std::stoul(argv[2]);
    for (size_t i = std::stoul(argv[1]); i < cases.size(); i += count) {
        cases[i]();
    }
}
