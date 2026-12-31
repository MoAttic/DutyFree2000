// SPDX-License-Identifier: GPL-3.0-or-later
// A made up pack of characters, built in memory. Every file of it can be changed or left out before
// the archive is made, so a test breaks one thing at a time.
#pragma once
#include <array>
#include <bit>
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace dfs::test {
using Json = nlohmann::json;

/** Adds a little endian number. */
inline void put_number(std::string &out, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; ++i) {
        out.push_back(static_cast<char>(value >> (8 * i)));
    }
}

/** Adds floats. */
inline void put_floats(std::string &out, const std::vector<float> &values) {
    for (const float value : values) {
        put_number(out, std::bit_cast<uint32_t>(value), 4);
    }
}

/** The checksum of a ZIP archive. */
inline uint32_t zip_check(const std::string &bytes) {
    uint32_t sum = UINT32_MAX;
    for (const char byte : bytes) {
        sum ^= static_cast<uint8_t>(byte);
        for (int bit = 0; bit < 8; ++bit) {
            sum = (sum & 1u) != 0 ? sum >> 1u ^ 0xedb88320u : sum >> 1u;
        }
    }
    return ~sum;
}

/** A stored ZIP archive of files by path. */
inline std::string make_zip(const std::map<std::string, std::string> &files) {
    std::string out, list;
    for (const auto &[name, bytes] : files) {
        std::string facts;
        for (const uint32_t zero : {2, 2, 4}) {
            put_number(facts, 0, static_cast<int>(zero));
        }
        put_number(facts, zip_check(bytes), 4);
        put_number(facts, static_cast<uint32_t>(bytes.size()), 4);
        put_number(facts, static_cast<uint32_t>(bytes.size()), 4);
        put_number(facts, static_cast<uint32_t>(name.size()), 2);
        put_number(facts, 0, 2);
        put_number(list, 0x02014b50, 4);
        put_number(list, 20, 2);
        put_number(list, 20, 2);
        list += facts + std::string(10, '\0');
        put_number(list, static_cast<uint32_t>(out.size()), 4);
        list += name;
        put_number(out, 0x04034b50, 4);
        put_number(out, 20, 2);
        out += facts + name + bytes;
    }
    const auto at = static_cast<uint32_t>(out.size());
    out += list;
    put_number(out, 0x06054b50, 4);
    put_number(out, 0, 4);
    put_number(out, static_cast<uint32_t>(files.size()), 2);
    put_number(out, static_cast<uint32_t>(files.size()), 2);
    put_number(out, static_cast<uint32_t>(list.size()), 4);
    put_number(out, at, 4);
    put_number(out, 0, 2);
    return out;
}

/** A glb file of one triangle for each node that has a mesh. A bone moves every corner of it. */
inline std::string make_glb(Json nodes, const std::string &picture, uint32_t bones) {
    std::string numbers;
    put_floats(numbers, {0, 0, 0, 1, 0, 0, 0, 1, 0});
    numbers += std::string(12, '\0');
    put_floats(numbers, {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0});
    Json attributes = {{"POSITION", 0}};
    Json doc = {{"asset", {{"version", "2.0"}}},
                {"nodes", std::move(nodes)},
                {"images", {{{"uri", picture}}}},
                {"textures", {{{"source", 0}}}},
                {"materials", {{{"pbrMetallicRoughness", {{"baseColorTexture", {{"index", 0}}}}}}}},
                {"bufferViews",
                 {{{"byteLength", 36}},
                  {{"byteOffset", 36}, {"byteLength", 12}},
                  {{"byteOffset", 48}, {"byteLength", 48}}}},
                {"accessors",
                 {{{"bufferView", 0}, {"componentType", 5126}, {"count", 3}, {"type", "VEC3"}},
                  {{"bufferView", 1}, {"componentType", 5121}, {"count", 3}, {"type", "VEC4"}},
                  {{"bufferView", 2}, {"componentType", 5126}, {"count", 3}, {"type", "VEC4"}}}}};
    if (bones > 0) {
        attributes["JOINTS_0"] = 1;
        attributes["WEIGHTS_0"] = 2;
        Json joints = Json::array();
        for (uint32_t i = 0; i < bones; ++i) {
            joints.push_back(i);
        }
        doc["skins"] = Json::array({{{"joints", joints}}});
    }
    doc["meshes"] = Json::array(
        {{{"primitives", Json::array({{{"attributes", attributes}, {"material", 0}}})}}});
    std::string text = doc.dump();
    text.resize((text.size() + 3) / 4 * 4, ' ');
    std::string out = "glTF";
    put_number(out, 2, 4);
    put_number(out, static_cast<uint32_t>(28 + text.size() + numbers.size()), 4);
    put_number(out, static_cast<uint32_t>(text.size()), 4);
    out += "JSON" + text;
    put_number(out, static_cast<uint32_t>(numbers.size()), 4);
    out += std::string("BIN\0", 4) + numbers;
    return out;
}

/** The start of a PNG file of one pixel, as far as the check of a pack reads it. */
inline std::string make_png() {
    std::string out("\x89PNG\r\n\x1a\n\0\0\0\x0dIHDR\0\0\0\x01\0\0\0\x01\x08\x06\0\0\0", 29);
    return out + std::string(16, '\0');
}

/** A WAV file of two samples. */
inline std::string make_wav() {
    std::string out = "RIFF";
    put_number(out, 40, 4);
    out += "WAVEfmt ";
    put_number(out, 16, 4);
    put_number(out, 1, 2);
    put_number(out, 1, 2);
    put_number(out, 22050, 4);
    put_number(out, 44100, 4);
    put_number(out, 2, 2);
    put_number(out, 16, 2);
    out += "data";
    put_number(out, 4, 4);
    return out + std::string(4, '\0');
}

/** A pack named fixture with the characters scout and medic. The scout leaves on a cart. */
struct MadePack {
    std::map<std::string, std::string> files;
    std::map<std::string, Json> documents;

    MadePack() {
        const Json at = {{"position", {0, 1, 0}}, {"rotation", {0, 0, 0, 1}}};
        documents["data/fixture/pack.json"] = {{"schema", "motech.pack/1"},
                                               {"id", "fixture"},
                                               {"kind", "modpak"},
                                               {"title", "A Pack"},
                                               {"content",
                                                {{"characters", Json::array()},
                                                 {"arenas", Json::array()},
                                                 {"weapons", Json::array()},
                                                 {"ammo_pools", Json::array()}}}};
        documents["data/fixture/cues.json"] = {{"schema", "motech.cues/1"},
                                               {"pack", "fixture"},
                                               {"owners", Json::array()},
                                               {"cues", Json::array()}};
        add_character("scout", "A Scout", 2);
        add_character("medic", "A Medic", 1);
        documents["data/fixture/scout/select_exit.json"] = {
            {"schema", "motech.select-exit/1"},
            {"move", "move-0012"},
            {"loop", true},
            {"prop",
             {{"model", "models/fixture/cart.glb"},
              {"position", {0, 0, 0}},
              {"rotation", {0, 0, 0, 1}},
              {"rolling", Json::array({{{"node", "wheel"}, {"radius", 0.5}}})}}},
            {"path", Json::array({{{"time", 0}, {"position", {0, 0, 0}}, {"yaw", 0}},
                                  {{"time", 2}, {"position", {6, 0, 0}}, {"yaw", 90}}})}};
        files["models/fixture/cart.glb"] = make_glb(
            {{{"name", "frame"}, {"mesh", 0}, {"children", {1}}}, {{"name", "wheel"}, {"mesh", 0}}},
            "textures/fixture/cart.png", 0);
        files["textures/fixture/cart.png"] = make_png();
        files["audio/fixture/hey.wav"] = make_wav();
    }

    /** One bone that falls. */
    static Json fall(const std::string &bone, int parent, const char *anatomy) {
        return {
            {"bone", bone}, {"parent", parent}, {"anatomy", anatomy}, {"mass", 1}, {"strength", 1}};
    }

    /** Gives a character every joint of a body in place of its two. Its arms point to its sides. */
    void stand_up(const std::string &id) {
        struct Joint {
            const char *anatomy;
            int parent;
            std::array<float, 3> place;
        };
        const std::vector<Joint> joints = {
            {"root", -1, {0, 0.5f, 0}},       {"spine", 0, {0, 0.6f, 0}},
            {"neck", 1, {0, 0.8f, 0}},        {"shoulder", 1, {0.1f, 0.75f, 0}},
            {"elbow", 3, {0.25f, 0.75f, 0}},  {"wrist", 4, {0.4f, 0.75f, 0}},
            {"hip", 0, {0.05f, 0.45f, 0}},    {"knee", 6, {0.05f, 0.25f, 0}},
            {"ankle", 7, {0.05f, 0.05f, 0}},  {"shoulder", 1, {-0.1f, 0.75f, 0}},
            {"elbow", 9, {-0.25f, 0.75f, 0}}, {"wrist", 10, {-0.4f, 0.75f, 0}},
            {"hip", 0, {-0.05f, 0.45f, 0}},   {"knee", 12, {-0.05f, 0.25f, 0}},
            {"ankle", 13, {-0.05f, 0.05f, 0}}};
        const std::string folder = "data/fixture/" + id + "/";
        Json rig = Json::array(), doll = Json::array(), nodes = Json::array();
        for (size_t i = 0; i < joints.size(); ++i) {
            const auto &[anatomy, parent, place] = joints[i];
            std::array<float, 3> step = place;
            for (size_t axis = 0; parent >= 0 && axis < step.size(); ++axis) {
                step[axis] -= joints[static_cast<size_t>(parent)].place[axis];
            }
            const std::string name = "joint" + std::to_string(i);
            rig.push_back({{"name", name},
                           {"parent", parent},
                           {"position", step},
                           {"rotation", {0, 0, 0, 1}}});
            doll.push_back(fall(name, parent, anatomy));
            nodes.push_back({{"name", name}});
        }
        nodes.push_back({{"name", "body"}, {"mesh", 0}});
        documents[folder + "rig.json"]["joints"] = rig;
        documents[folder + "rig.json"]["masks"][0]["joints"] = {"joint1"};
        for (Json &socket : documents[folder + "rig.json"]["sockets"]) {
            socket["joint"] = "joint2";
        }
        documents[folder + "ragdoll.json"]["joints"] = doll;
        const auto count = static_cast<uint32_t>(joints.size());
        documents[folder + "clips.json"]["joints"] = count;
        documents[folder + "clips.json"]["clips"][1]["offset"] = 16 + 28 * count;
        std::string tracks = "MTCL";
        for (const uint32_t word : {1u, count, 2u}) {
            put_number(tracks, word, 4);
        }
        for (uint32_t key = 0; key < 2 * count; ++key) {
            put_floats(tracks, {0, 1, 0, 0, 0, 0, 1});
        }
        files[folder + "clips.bin"] = tracks;
        files["models/fixture/" + id + ".glb"] =
            make_glb(nodes, "textures/fixture/" + id + ".png", count);
    }

    /** Adds a character of two joints with two moves and one sound. */
    void add_character(const std::string &id, const std::string &title, int order) {
        const Json place = {{"position", {0, 1, 0}}, {"rotation", {0, 0, 0, 1}}};
        const std::string folder = "data/fixture/" + id + "/";
        Json hips = place, top = place, sockets = Json::array();
        hips.update({{"name", "hips"}, {"parent", -1}});
        top.update({{"name", "top"}, {"parent", 0}});
        for (const char *name : {"tag_weapon", "tag_muzzle", "tag_head", "tag_chest", "tag_flag"}) {
            Json socket = place;
            socket.update({{"name", name}, {"joint", "top"}});
            sockets.push_back(socket);
        }
        documents[folder + "ragdoll.json"] = {
            {"schema", "motech.ragdoll/1"},
            {"joints", Json::array({fall("hips", -1, "root"), fall("top", 0, "neck")})}};
        documents[folder + "rig.json"] = {{"schema", "motech.rig/1"},
                                          {"joints", {hips, top}},
                                          {"sockets", sockets},
                                          {"masks", {{{"name", "upper"}, {"joints", {"top"}}}}}};
        const auto clip = [](const char *name, int offset) {
            return Json{{"name", name}, {"source_clip", 0}, {"frames", 1},
                        {"rate", 30},   {"loop", true},     {"offset", offset}};
        };
        documents[folder + "clips.json"] = {{"schema", "motech.clips/1"},
                                            {"tracks", folder + "clips.bin"},
                                            {"joints", 2},
                                            {"clips", {clip("run", 16), clip("move-0012", 72)}}};
        std::string tracks = "MTCL";
        for (const uint32_t word : {1u, 2u, 2u}) {
            put_number(tracks, word, 4);
        }
        for (int key = 0; key < 4; ++key) {
            put_floats(tracks, {0, 1, 0, 0, 0, 0, 1});
        }
        files[folder + "clips.bin"] = tracks;
        files["models/fixture/" + id + ".glb"] = make_glb({{{"name", "hips"}, {"children", {1}}},
                                                           {{"name", "top"}},
                                                           {{"name", "body"}, {"mesh", 0}}},
                                                          "textures/fixture/" + id + ".png", 2);
        files["textures/fixture/" + id + ".png"] = make_png();
        const Json owner = {{"kind", "character"}, {"id", id}};
        documents["data/fixture/pack.json"]["content"]["characters"].push_back(
            {{"id", id},
             {"title", title},
             {"order", order},
             {"model", "models/fixture/" + id + ".glb"},
             {"moves", {"run", "move-0012"}}});
        documents["data/fixture/cues.json"]["owners"].push_back(
            {{"owner", owner},
             {"missing",
              {"footstep", "jump", "land", "swim", "splash", "pain", "death", "gib", "attack"}}});
        documents["data/fixture/cues.json"]["cues"].push_back({{"owner", owner},
                                                               {"cue", "select"},
                                                               {"pick", "random"},
                                                               {"path", "audio/fixture/hey.wav"},
                                                               {"gain", 0.5},
                                                               {"falloff", 1},
                                                               {"loop", false},
                                                               {"loop_start", 0},
                                                               {"loop_end", 0},
                                                               {"cents", 0},
                                                               {"swing_base", 0},
                                                               {"swing_reach", 0}});
    }

    /** The bytes of the archive. */
    std::string archive() const {
        std::map<std::string, std::string> all = files;
        for (const auto &[path, document] : documents) {
            all[path] = document.dump();
        }
        return make_zip(all);
    }
};
} // namespace dfs::test
