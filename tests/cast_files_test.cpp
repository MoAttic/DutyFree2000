// SPDX-License-Identifier: GPL-3.0-or-later
// The files that a character of a pack becomes, from a made up character with a whole body.
#include "boot/cast_files.h"
#include "cast_fixture.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include "level/ob_model.h"
#include "level/png.h"
#include "level/qpm.h"
#include <cstring>
#include <functional>

using dfs::test::fake_disk;
using dfs::test::MadePack;
using dfs::test::put_floats;
using Json = nlohmann::json;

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

/** A picture whose left half is red and whose right half is blue. */
std::string two_colors(uint32_t side) {
    df::png::Picture picture{side, side, {}};
    for (uint32_t i = 0; i < side * side; ++i) {
        const bool left = i % side < side / 2;
        for (const int channel : {left ? 255 : 0, 0, left ? 0 : 255, 255}) {
            picture.rgba.push_back(static_cast<uint8_t>(channel));
        }
    }
    const std::vector<uint8_t> bytes = df::png::encode(picture);
    return {bytes.begin(), bytes.end()};
}

/** A character with every joint of a body, read through the loader of the packs. */
dfs::CastMember made_member(const std::function<void(MadePack &)> &change = {}) {
    MadePack pack;
    pack.stand_up("scout");
    pack.files["textures/fixture/scout.png"] = two_colors(16);
    if (change) {
        change(pack);
    }
    fake_disk().clear();
    fake_disk().put("/packs/fixture/fixture.modpak", pack.archive());
    dfs::Cast cast = dfs::read_cast("/packs");
    for (const std::string &fault : cast.faults) {
        std::fprintf(stderr, "%s\n", fault.c_str());
    }
    for (dfs::CastMember &member : cast.members) {
        if (member.name == "fixture:scout") {
            return std::move(member);
        }
    }
    CHECK(false);
    return {};
}

uint32_t word_at(const std::vector<uint8_t> &file, size_t at) {
    return df::level::ob_record<uint32_t>(file, at);
}

void makes_every_file() {
    dfs::cast::FileMaker maker(kRest);
    const dfs::CastMember member = made_member();
    maker.add(member, 25);
    maker.add(member, 39);
    const dfs::cast::Files &files = maker.files();
    for (const char *name :
         {"ob/chrs/chr26.raw", "front/data/fe_chrs/chr26.raw", "textures/2480.qpm",
          "ob/chrs/chr40.raw", "front/data/fe_chrs/chr40.raw", "textures/2481.qpm"}) {
        CHECK(files.contains(name));
    }
    CHECK(files.size() == 6);
    // The match names its texture by number and Character Select holds it.
    const std::vector<uint8_t> &match = files.at("ob/chrs/chr40.raw"),
                               &select = files.at("front/data/fe_chrs/chr40.raw");
    CHECK(word_at(match, 16) == 2481 && word_at(match, 28) == 0);
    CHECK(word_at(select, 28) == 0x10000000u);
    const std::vector<uint8_t> &texture = files.at("textures/2481.qpm");
    CHECK(std::memcmp(select.data() + word_at(select, 16), texture.data(), texture.size()) == 0);
    const df::qpm::Texture read = df::qpm::parse(texture);
    CHECK(read.width == 16 && read.height == 16 && read.colors == 256 && read.levels == 1);
}

/** A mirrored picture gets twice as wide, and the places on it half as far. */
void unfolds_mirrors() {
    dfs::CastMember member = made_member();
    member.model.slot()->materials[0].wrap_u = MOTECH_WRAP_MIRROR;
    dfs::cast::FileMaker maker(kRest);
    maker.add(member, 25);
    const std::vector<uint8_t> &file = maker.files().at("textures/2480.qpm");
    const df::qpm::Texture read = df::qpm::parse(file);
    CHECK(read.width == 32 && read.height == 16);
    const auto red = [&](uint32_t x) { return read.palette[size_t{read.pixels[x]} * 4] == 255; };
    CHECK(red(0) && !red(15) && !red(16) && red(31));
}

std::string refusal(const std::function<void(MadePack &)> &change) {
    const dfs::CastMember member = made_member(change);
    dfs::cast::FileMaker maker(kRest);
    try {
        maker.add(member, 25);
    } catch (const std::runtime_error &refused) {
        CHECK(maker.files().empty());
        return refused.what();
    }
    return {};
}

void refuses_what_does_not_fit() {
    CHECK(refusal({}).empty());
    CHECK(refusal([](MadePack &pack) {
              pack.files["textures/fixture/scout.png"] = two_colors(12);
          }).find("12 pixels") != std::string::npos);
    CHECK(refusal([](MadePack &pack) {
              pack.files["textures/fixture/scout.png"] = two_colors(512);
          }).find("512 pixels") != std::string::npos);
    CHECK(refusal([](MadePack &pack) {
              pack.documents["data/fixture/scout/ragdoll.json"]["joints"].erase(13);
          }).find("right ankle") != std::string::npos);
}
} // namespace

int main() {
    test_begin();
    makes_every_file();
    unfolds_mirrors();
    refuses_what_does_not_fit();
    return test_finish();
}
