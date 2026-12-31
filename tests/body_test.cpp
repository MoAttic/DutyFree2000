// SPDX-License-Identifier: GPL-3.0-or-later
// The model file of a body and the fit of a made up character on it.
#include "dfs_check.h"
#include "level/body_fit.h"
#include "level/body_mesh.h"
#include <algorithm>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstring>
#include <functional>
#include <iterator>
#include <set>
#include <string>
#include <vector>

using namespace df::level;

namespace {
/** A made up resting body. It is no pose of the game. */
constexpr BodyRest kRest = {{{0, 1, 0},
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

uint32_t word_at(const std::vector<uint8_t> &file, size_t at) {
    return ob_record<uint32_t>(file, at);
}

/** Runs a call that must throw and gives its words. */
std::string refusal(const std::function<void()> &call) {
    try {
        call();
    } catch (const std::runtime_error &refused) {
        return refused.what();
    }
    return {};
}

/** A patch of triangles between two bones, as many as asked. */
BodyMesh patch(uint8_t upper, uint8_t lower, uint32_t triangles) {
    BodyMesh mesh;
    for (uint32_t i = 0; i < triangles + 2; ++i) {
        mesh.corners.push_back({{static_cast<float>(i), static_cast<float>(i % 2), 0},
                                {0, 0, 1},
                                0.5f,
                                0.25f,
                                i % 2 != 0 ? lower : upper});
    }
    for (uint32_t i = 0; i < triangles; ++i) {
        mesh.triangles.push_back({{i, i + 1, i + 2}, static_cast<int32_t>(i % 2)});
    }
    return mesh;
}

/** The part tree is that of every character of the game. */
void writes_part_tree() {
    const std::vector<uint8_t> file =
        write_body(patch(kHips, kHips, 1), std::vector<BodyTexture>{{7}, {9}});
    const uint32_t header = word_at(file, 4);
    assert(word_at(file, header) == 35 && word_at(file, header + 4) == 26 &&
           word_at(file, header + 8) == 1);
    const auto part = [&](size_t i) {
        return ob_record<std::array<int8_t, 5>>(file, header - (35 - i) * kObPartBytes);
    };
    assert((part(0) == std::array<int8_t, 5>{0, 0, -1, 1, -1}));
    assert((part(1) == std::array<int8_t, 5>{1, -1, 0, 2, 23}));
    assert((part(9) == std::array<int8_t, 5>{2, 5, 8, 10, -1}));
    assert((part(13) == std::array<int8_t, 5>{1, -1, 4, 14, 21}));
    assert((part(22) == std::array<int8_t, 5>{0, 15, 21, -1, -1}));
    assert((part(29) == std::array<int8_t, 5>{2, 21, 0, 30, -1}));
    assert((part(34) == std::array<int8_t, 5>{0, 25, 33, -1, -1}));
    assert(word_at(file, 0) == 16 && word_at(file, 16) == 7 && word_at(file, 32) == 9 &&
           word_at(file, 48) == UINT32_MAX);
}

/** Every triangle comes back out of the strips, inside the limits of a run. */
void writes_runs() {
    const BodyMesh mesh = patch(kLeftArm, kLeftForearm, 200);
    const std::vector<uint8_t> file = write_body(mesh, std::vector<BodyTexture>{{7}, {9}});
    const std::vector<ObSet> sets = read_sets(file, word_at(file, 4));
    assert(sets.size() == 1 && sets[0].part == 9);
    std::multiset<std::set<float>> found, wanted;
    for (const BodyTriangle &triangle : mesh.triangles) {
        std::set<float> places;
        for (const uint32_t corner : triangle.corners) {
            places.insert(mesh.corners[corner].place[0]);
        }
        wanted.insert(places);
    }
    for (const ObChunk &chunk : sets[0].chunks) {
        assert(chunk.format == 4 && chunk.vertices <= 36 && chunk.packets <= 32 &&
               chunk.first_vertex % 4 == 0);
        const ObGeometry &from = sets[0].from;
        const uint32_t used = visit_triangles(file, from, chunk, [&](const ObTriangle &triangle) {
            std::set<float> places;
            for (const uint32_t corner : triangle) {
                const uint32_t at = chunk.first_vertex + corner;
                const auto x = ob_record<float>(file, from.places + at * kObPlaceBytes);
                const bool lower = static_cast<int>(x) % 2 != 0;
                assert(word_at(file, from.binds + at * 4) == (lower ? 6u : 4u));
                assert(ob_record<float>(file, from.coords + at * kObCoordBytes + 4) == 0.25f);
                places.insert(x);
            }
            found.insert(places);
        });
        assert(used == chunk.vertices);
    }
    assert(found == wanted);
}

void keeps_pictures_inside() {
    const std::vector<BodyTexture> textures = {{0, {1, 2, 3}}, {0, {4}}};
    const std::vector<uint8_t> file = write_body(patch(kHead, kHead, 2), textures);
    assert(word_at(file, 16 + 12) == 0x10000000u && word_at(file, 16) % 16 == 0);
    assert(file.at(word_at(file, 16) + 2) == 3 && file.at(word_at(file, 32)) == 4);
}

void refuses_wrong_meshes() {
    const std::vector<BodyTexture> one = {{7}}, two = {{7}, {9}}, mixed = {{7}, {0, {1}}};
    assert(refusal([&] { write_body({}, one); }).find("no triangles") != std::string::npos);
    assert(refusal([&] { write_body(patch(kHips, kHips, 2), one); }).find("texture") !=
           std::string::npos);
    assert(refusal([&] { write_body(patch(kHips, kHips, 2), mixed); }).find("inside") !=
           std::string::npos);
    assert(refusal([&] { write_body(patch(kHips, kHead, 2), two); }).find("touch") !=
           std::string::npos);
    BodyMesh lost = patch(kHips, kHips, 1);
    lost.triangles[0].corners[1] = 99;
    assert(refusal([&] { write_body(lost, two); }).find("corner") != std::string::npos);
}

/** Two corners at one place stay on one bone, whichever triangle moves them. */
void joins_bones() {
    BodyMesh mesh = patch(kChest, kLeftForearm, 3);
    const auto again = static_cast<uint32_t>(mesh.corners.size());
    mesh.corners.push_back(mesh.corners[1]);
    mesh.triangles.push_back({{again, 3, 1}, 0});
    join_bones(mesh);
    assert(mesh.corners[0].bone == kChest && mesh.corners[1].bone == kLeftClavicle);
    assert(mesh.corners[again].bone == mesh.corners[1].bone);
    (void)write_body(mesh, std::vector<BodyTexture>{{7}, {9}});
}

/** The seam of a sleeve moves with the clavicle, and the corners of the arm stay with the arm. */
void sews_sleeves() {
    BodyMesh mesh = patch(kChest, kRightArm, 3);
    std::vector<uint8_t> before;
    std::ranges::transform(mesh.corners, std::back_inserter(before), &BodyCorner::bone);
    join_bones(mesh);
    for (size_t i = 0; i < before.size(); ++i) {
        assert(mesh.corners[i].bone == (before[i] == kChest ? kRightClavicle : kRightArm));
    }
    // A corner that also hangs on the hips cannot follow the clavicle, so there the arm gives way.
    BodyMesh low = patch(kChest, kRightArm, 3);
    const auto hip = static_cast<uint32_t>(low.corners.size());
    low.corners.push_back(low.corners[0]);
    low.corners.back().place = {9, 9, 9};
    low.corners.back().bone = kWaist;
    low.triangles.push_back({{0, hip, hip}, 0});
    assert(low.corners[0].bone == kChest);
    join_bones(low);
    assert(low.corners[0].bone == kChest && low.corners[hip].bone == kWaist);
}

/** A character half the size of the body, with arms that point to its sides, and one corner at the
 *  start and one on the way of each limb. */
struct Made {
    std::vector<MoTechRigJoint> joints;
    std::vector<MoTechModelBone> bones;
    std::vector<MoTechModelVertex> vertices;
    std::vector<uint32_t> indices;
    MoTechModelPart part{};
    MoTechDoll doll{};
    MoTechRig rig{};
    MoTechModel model{};

    void add(int parent, MoTechVec3 place, uint32_t anatomy, bool falls = true) {
        MoTechRigJoint joint{};
        joint.parent = parent;
        joint.rotation = {0, 0, 0, 1};
        joint.position = place;
        for (int up = parent; up >= 0; up = joints[static_cast<size_t>(up)].parent) {
            joint.position =
                motech_vec3_sub(joint.position, joints[static_cast<size_t>(up)].position);
        }
        const auto index = static_cast<uint32_t>(joints.size());
        joints.push_back(joint);
        MoTechModelBone bone{};
        for (const size_t one : {0, 5, 10, 15}) {
            bone.inverse_bind[one] = 1;
        }
        bone.inverse_bind[12] = -place.x;
        bone.inverse_bind[13] = -place.y;
        bone.inverse_bind[14] = -place.z;
        bones.push_back(bone);
        for (const float far : {0.0f, 0.05f}) {
            vertices.push_back({{place.x, place.y - far, place.z}, {0, 0, 1}, 0, 0, index});
        }
        if (falls) {
            doll.bones[doll.bone_count++] = {index, static_cast<int32_t>(doll.bone_count) - 1,
                                             anatomy, 1, 1};
        }
    }

    Made() {
        add(-1, {0, 0.5f, 0}, 0);
        add(0, {0, 0.6f, 0}, MOTECH_ANATOMY_SPINE);
        add(1, {0, 0.8f, 0}, MOTECH_ANATOMY_NECK);
        add(2, {0, 0.9f, 0}, 0, false);
        for (const float side : {1.0f, -1.0f}) {
            const int first = static_cast<int>(joints.size());
            add(1, {side * 0.1f, 0.75f, 0}, MOTECH_ANATOMY_SHOULDER);
            add(first, {side * 0.25f, 0.75f, 0}, MOTECH_ANATOMY_ELBOW);
            add(first + 1, {side * 0.4f, 0.75f, 0}, MOTECH_ANATOMY_WRIST);
            add(0, {side * 0.05f, 0.45f, 0}, MOTECH_ANATOMY_HIP);
            add(first + 3, {side * 0.05f, 0.25f, 0}, MOTECH_ANATOMY_KNEE);
            add(first + 4, {side * 0.05f, 0.05f, 0}, MOTECH_ANATOMY_ANKLE);
        }
        for (uint32_t i = 0; i + 2 < vertices.size(); ++i) {
            indices.insert(indices.end(), {i, i + 1, i + 2});
        }
        part.index_count = static_cast<uint32_t>(indices.size());
    }
    BodyMesh fit() {
        rig = {joints.data(), joints.size(), {}, 0};
        model = {};
        model.vertices = vertices.data();
        model.vertex_count = vertices.size();
        model.indices = indices.data();
        model.index_count = indices.size();
        model.parts = &part;
        model.part_count = 1;
        model.bones = bones.data();
        model.bone_count = bones.size();
        return fit_body(rig, doll, model, kRest);
    }
};

bool near(const Triple &a, const Triple &b) {
    return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]) < 1e-4f;
}

void fits_limbs() {
    Made made;
    // The middle of the left upper arm, which points to the side, and the tip of the chest bone.
    made.vertices[9].position = {0.175f, 0.75f, 0};
    const BodyMesh mesh = made.fit();
    assert(mesh.corners.size() == made.vertices.size() &&
           mesh.triangles.size() * 3 == made.indices.size());
    // The first corner of a joint lies on the bone of the game that it follows.
    const std::pair<size_t, BodyBone> starts[] = {
        {0, kHips},        {1, kChest},     {2, kHead},       {4, kLeftArm},
        {5, kLeftForearm}, {6, kLeftHand},  {7, kLeftThigh},  {8, kLeftShin},
        {9, kLeftFoot},    {10, kRightArm}, {12, kRightHand}, {15, kRightFoot}};
    for (const auto &[joint, bone] : starts) {
        assert(near(mesh.corners[2 * joint].place, kRest[bone]));
    }
    // The arm hangs now, so half its way is half way down.
    assert(near(mesh.corners[9].place, {0.2f, 1.35f, 0}));
    for (const BodyCorner &corner : mesh.corners) {
        assert(std::fabs(std::hypot(corner.normal[0], corner.normal[1], corner.normal[2]) - 1) <
               1e-4f);
    }
    (void)write_body(mesh, std::vector<BodyTexture>{{7}});
}

void refuses_other_bodies() {
    Made made;
    made.doll.bone_count -= 1;
    assert(refusal([&] { made.fit(); }) == "its ragdoll names no right ankle");
    Made flat;
    flat.joints[2].position = {0, -2, 0};
    assert(!refusal([&] { flat.fit(); }).empty());
}

/** A resting pose of 18 still tracks. A bone below one that turned is turned along. */
void reads_rest() {
    std::vector<uint8_t> file;
    const auto word = [&](uint32_t value) {
        for (int i = 0; i < 4; ++i) {
            file.push_back(static_cast<uint8_t>(value >> (8 * i)));
        }
    };
    for (int i = 0; i < 12; ++i) {
        word(i == 1 ? 1 : i == 7 ? 18 : 0);
    }
    for (int i = 0; i < 4; ++i) {
        word(0);
    }
    file.resize(file.size() + size_t{18} * 32);
    for (int track = 0; track < 18; ++track) {
        const float half = std::sqrt(0.5f);
        for (const float value :
             {0.0f, 1.0f, 0.0f, 0.0f, 0.0f, track == 0 ? half : 0.0f, track == 0 ? half : 1.0f}) {
            word(std::bit_cast<uint32_t>(value));
        }
        file.resize((file.size() + 15) / 16 * 16);
    }
    const BodyRest rest = places_of(read_rest(file, 2));
    assert(near(rest[kHips], {0, 2, 0}) && near(rest[kWaist], {-2, 2, 0}) &&
           near(rest[kChest], {-4, 2, 0}));
    file[28] = 17;
    assert(!refusal([&] { read_rest(file, 1); }).empty());
}
} // namespace

int main() {
    writes_part_tree();
    writes_runs();
    keeps_pictures_inside();
    refuses_wrong_meshes();
    joins_bones();
    sews_sleeves();
    fits_limbs();
    refuses_other_bodies();
    reads_rest();
    return 0;
}
