// SPDX-License-Identifier: GPL-3.0-or-later
// The pads, props, demos, maps and icons of MISC.PAK as JSON, both ways, from made up files.
#include "level/misc_records.h"
#include "record_fixture.h"
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <functional>
#include <limits>
#include <nlohmann/json.hpp>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Bytes = std::vector<uint8_t>;
using Json = nlohmann::ordered_json;
using Convert = Bytes (*)(std::span<const uint8_t>);

/** One kind of file and a made up one. */
struct Kind {
    Convert open, close;
    Bytes file;
};

std::vector<Kind> kinds() {
    using namespace df::level;
    return {{open_pads, close_pads, dfs::test::pad_file()},
            {open_props, close_props, dfs::test::prop_file()},
            {open_demo, close_demo, dfs::test::demo_file()},
            {open_map, close_map, dfs::test::map_file()},
            {open_icon, close_icon, dfs::test::icon_file()}};
}

/** Tells whether a call throws std::runtime_error. */
bool refused(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

Json parsed(const Bytes &text) {
    return Json::parse(text.begin(), text.end());
}

/** The disc form of an open file that was changed. */
Bytes closed(Convert close, const Json &file) {
    const std::string text = file.dump();
    return close(Bytes(text.begin(), text.end()));
}

void every_file_comes_back_whole() {
    for (const Kind &kind : kinds()) {
        const Bytes text = kind.open(kind.file);
        assert(kind.close(text) == kind.file && !parsed(text).contains("rest"));
        // Bytes behind the records stay too.
        Bytes longer = kind.file;
        dfs::test::add(longer, {9, 0, 200}, 1);
        assert(parsed(kind.open(longer)).contains("rest"));
        assert(kind.close(kind.open(longer)) == longer);
    }
    const Bytes plain = dfs::test::icon_file(false);
    const Bytes text = df::level::open_icon(plain);
    assert(parsed(text).at("pixels").size() == 128 && df::level::close_icon(text) == plain);
    // A level without a pad has a file too.
    Bytes none;
    dfs::test::add(none, {1, 0, 0});
    assert(df::level::close_pads(df::level::open_pads(none)) == none);
}

void a_cut_file_is_refused_or_comes_back_whole() {
    for (const Kind &kind : kinds()) {
        for (size_t size = 0; size < kind.file.size(); size += 7) {
            const Bytes cut(kind.file.begin(),
                            kind.file.begin() + static_cast<std::ptrdiff_t>(size));
            Bytes back = cut;
            const bool bad = refused([&] { back = kind.close(kind.open(cut)); });
            assert(bad || back == cut);
        }
    }
}

/** A pad file that counts one link more than it holds and ends behind the last whole one. */
void a_count_of_links_past_the_end_stays() {
    Bytes file = dfs::test::pad_file();
    file[8] = 2;
    const Bytes text = df::level::open_pads(file);
    Json open = parsed(text);
    assert(open.at("links").size() == 1 && open.at("links_past_end") == 1);
    assert(!open.contains("rest") && df::level::close_pads(text) == file);
    assert(!parsed(df::level::open_pads(dfs::test::pad_file())).contains("links_past_end"));
    // The count follows the list of an edit.
    open.at("links").clear();
    assert(closed(df::level::close_pads, open)[8] == 1);
    for (const Json &value : {Json(0), Json(-1), Json(1.5), Json("1"), Json(4401)}) {
        open["links_past_end"] = value;
        assert(refused([&] { (void)closed(df::level::close_pads, open); }));
    }
    // A link that is cut in its middle is no such file.
    file.pop_back();
    assert(refused([&] { (void)df::level::open_pads(file); }));
}

void every_float_keeps_its_bits() {
    using Limits = std::numeric_limits<float>;
    for (const float value : {0.1f, -0.0f, 16777216.0f, 3.4e38f, -Limits::max(), Limits::min(),
                              Limits::denorm_min(), Limits::infinity(), Limits::quiet_NaN()}) {
        const Bytes file = dfs::test::pad_file(value);
        assert(df::level::close_pads(df::level::open_pads(file)) == file);
    }
    const Json pads = parsed(df::level::open_pads(dfs::test::pad_file()));
    assert(pads.at("pads").at(1).at("position").dump() == "[0.1,-2.25,1e+20]");
}

void an_edit_reaches_the_file_of_the_game() {
    Json file = parsed(df::level::open_pads(dfs::test::pad_file()));
    file.at("pads").at(0).at("position").at(0) = 8;
    assert(closed(df::level::close_pads, file) == dfs::test::pad_file(8.0f));
    file.at("links").clear();
    assert(closed(df::level::close_pads, file).size() == 12 + 2 * 28);

    Json map = parsed(df::level::open_map(dfs::test::map_file()));
    assert(map.at("name") == "Duplex" && map.at("description") == "Caf\xc3\xa9 of two rooms");
    map.at("name") = "\xc3\x89t\xc3\xa9";
    map.at("tiles").erase(0);
    const Bytes bytes = closed(df::level::close_map, map);
    assert(bytes[20] == 1 && bytes[28] == 0xc9 && bytes[30] == 0xe9 && bytes[31] == 0);
    assert(bytes.size() == dfs::test::map_file().size() - 36 - 8);
    map.at("tiles").clear();
    const Bytes empty = closed(df::level::close_map, map);
    assert(empty.size() == 16 + 172 + 8);
    assert(df::level::close_map(df::level::open_map(empty)) == empty);
}

/** Tells whether a change of an open file is refused. */
bool refuses(const Kind &kind, const std::function<void(Json &)> &change) {
    Json file = parsed(kind.open(kind.file));
    change(file);
    return refused([&] { (void)closed(kind.close, file); });
}

void an_edit_that_does_not_fit_is_refused() {
    const std::vector<Kind> all = kinds();
    const Kind &pads = all[0], &demo = all[2], &map = all[3], &icon = all[4];
    for (const Kind &kind : all) {
        for (const char *text : {"", "[]", "{}", "{\"a\""}) {
            const std::string bad = text;
            assert(refused([&] { (void)kind.close(Bytes(bad.begin(), bad.end())); }));
        }
        assert(refuses(kind, [](Json &file) { file["rest"] = 5; }));
    }
    for (const Json &value : {Json(40000), Json(-40000), Json(1.5), Json("3"), Json(nullptr),
                              Json(std::numeric_limits<uint64_t>::max())}) {
        assert(refuses(pads, [&](Json &file) { file["pads"][0]["hall"] = value; }));
    }
    for (const Json &value : {Json("x"), Json(1e39), Json(true), Json::array()}) {
        assert(refuses(pads, [&](Json &file) { file["pads"][0]["heading"] = value; }));
    }
    assert(refuses(pads, [](Json &file) { file["pads"][0]["headin"] = 1; }));
    assert(refuses(pads, [](Json &file) { file["pads"][0].erase("heading"); }));
    assert(refuses(pads, [](Json &file) { file["pads"][0]["position"].push_back(1); }));
    assert(refuses(pads, [](Json &file) { file["pads"] = Json::array_t(2401); }));
    assert(refuses(pads, [](Json &file) { file["links"] = Json::array_t(4401); }));
    assert(refuses(demo, [](Json &file) { file["frame_names"][0] = "tick"; }));
    assert(refuses(demo, [](Json &file) { file["frames"][0].push_back(0); }));
    assert(refuses(map, [](Json &file) { file["name"] = std::string(33, 'a'); }));
    assert(refuses(map, [](Json &file) { file["name"] = "\xe2\x82\xac"; }));
    assert(refuses(map, [](Json &file) { file["name_field"] = "AAAA"; }));
    assert(refuses(map, [](Json &file) { file["tiles"][0]["colour"] = 1; }));
    assert(refuses(map, [](Json &file) {
        const Json item = {{"item", 1}, {"pad", 2}};
        file["tiles"][0]["items"] = Json::array_t(2048, item);
    }));
    assert(refuses(icon, [](Json &file) { file["shapes"] = 0; }));
    assert(refuses(icon, [](Json &file) { file["runs"].erase(0); }));
    assert(refuses(icon, [](Json &file) { file["runs"][0]["repeat"] = 0x8000; }));
    assert(refuses(icon, [](Json &file) { file["pixels"] = {{1, 2}}; }));
}

void other_files_are_no_maps_and_no_icons() {
    for (const size_t at : {0, 4, 8, 12, 184 + 4}) {
        Bytes map = dfs::test::map_file();
        map[at] ^= 1;
        assert(refused([&] { (void)df::level::open_map(map); }));
    }
    Bytes icon = dfs::test::icon_file();
    icon[0] = 1;
    assert(refused([&] { (void)df::level::open_icon(icon); }));
    // A picture whose runs do not fill it is kept as it is.
    Bytes odd = dfs::test::icon_file();
    odd[odd.size() - 206] ^= 1;
    const Bytes text = df::level::open_icon(odd);
    assert(!parsed(text).contains("runs") && df::level::close_icon(text) == odd);
}
} // namespace

int main() {
    every_file_comes_back_whole();
    a_cut_file_is_refused_or_comes_back_whole();
    a_count_of_links_past_the_end_stays();
    every_float_keeps_its_bits();
    an_edit_reaches_the_file_of_the_game();
    an_edit_that_does_not_fit_is_refused();
    other_files_are_no_maps_and_no_icons();
}
