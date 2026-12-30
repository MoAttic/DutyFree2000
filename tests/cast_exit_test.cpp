// SPDX-License-Identifier: GPL-3.0-or-later
// The exit of a made up character: its bones follow its move, and its cart goes along on a wheel
// that rolls.
#include "boot/cast_exit.h"
#include "boot/game_figure.h"
#include "cast_fixture.h"
#include "dfs_check.h"
#include "fakes/fake_disk.h"
#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
#include <vector>

using df::level::BodyPose;
using df::level::BonePose;
using dfs::test::fake_disk;
using dfs::test::MadePack;

namespace {
constexpr float kHalf = 0.70710678f; // the sine and the cosine of an eighth of a turn

/** A made up body whose bones are turned at rest, as those of the game are. */
BodyPose resting() {
    constexpr df::level::BodyRest places = {{{0, 1, 0},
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
    BodyPose out;
    for (size_t bone = 0; bone < out.size(); ++bone) {
        out[bone] = {places[bone], {kHalf, 0, 0, kHalf}};
    }
    return out;
}

/** The scout, which has a whole body and leaves on a cart. */
std::shared_ptr<dfs::CastMember> scout() {
    MadePack pack;
    pack.stand_up("scout");
    fake_disk().clear();
    fake_disk().put("/packs/fixture/fixture.modpak", pack.archive());
    dfs::Cast cast = dfs::read_cast("/packs");
    for (dfs::CastMember &member : cast.members) {
        if (member.name == "fixture:scout") {
            return std::make_shared<dfs::CastMember>(std::move(member));
        }
    }
    CHECK(false);
    return nullptr;
}

/** A clip of two frames: the character as it stands, and the same with its hips turned a quarter
 *  about the way up. */
struct MadeClip {
    std::vector<float> keys;
    MoTechClip clip{};

    explicit MadeClip(const MoTechRig &rig) {
        for (const bool turned : {false, true}) {
            for (size_t i = 0; i < rig.joint_count; ++i) {
                const MoTechVec3 &at = rig.joints[i].position;
                const float spin = turned && i == 0 ? kHalf : 0.0f;
                keys.insert(keys.end(), {at.x, at.y, at.z, 0, spin, 0, spin > 0 ? kHalf : 1.0f});
            }
        }
        clip.frames = 2;
        clip.rate = 1;
        clip.keys = keys.data();
    }
};

bool near(float a, float b) {
    return std::fabs(a - b) < 1e-4f;
}
/** The way a bone goes from the one above it. */
std::array<float, 3> step(const BodyPose &pose, size_t bone, size_t above) {
    const auto &a = pose[bone].place, &b = pose[above].place;
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}

/** A character that stands as its rig does leaves the body at rest but for the way its arms point:
 *  the fixture holds them out, so the bones of the game go out too, with the lengths they have. */
void follows_the_clip() {
    const auto member = scout();
    const df::level::BodyPoser poser(*member->rig, member->doll, resting());
    const MadeClip made(*member->rig);
    const BodyPose stands = poser.at(made.clip, 0);
    const auto arm = step(stands, df::level::kLeftForearm, df::level::kLeftArm);
    CHECK(near(arm[0], 0.3f) && near(arm[1], 0) && near(arm[2], 0));
    const auto leg = step(stands, df::level::kLeftShin, df::level::kLeftThigh);
    CHECK(near(leg[0], 0) && near(leg[1], -0.4f) && near(leg[2], 0));
    // A trunk that did not turn keeps the turn that its bone has at rest.
    const auto &hips = stands[df::level::kHips].turn;
    CHECK(near(hips[0], kHalf) && near(hips[1], 0) && near(hips[3], kHalf));
    // A quarter about the way up takes the left arm from +x to -z.
    const auto turned = step(poser.at(made.clip, 1), df::level::kLeftForearm, df::level::kLeftArm);
    CHECK(near(turned[0], 0) && near(turned[2], -0.3f));
}

void holds_or_repeats() {
    const auto member = scout();
    const df::level::BodyPoser poser(*member->rig, member->doll, resting());
    MadeClip made(*member->rig);
    const auto arm = [&](float seconds) {
        return step(poser.at(made.clip, seconds), df::level::kLeftForearm, df::level::kLeftArm)[0];
    };
    CHECK(near(arm(5), 0));
    made.clip.loop = true;
    CHECK(near(arm(5), 0.3f) && arm(0.5f) > 0.1f && arm(0.5f) < 0.29f);
}

void rides_away() {
    const auto member = scout();
    const dfs::cast::ExitShow show(member, resting());
    const dfs::cast::ExitFrame start = show.at(0), end = show.at(2);
    CHECK(near(start.scale, 1.5f / 0.75f)); // from the ankle to the neck
    CHECK(start.nodes.size() == 2 && near(start.nodes[0].position.x, 0));
    // Six metres of the pack in two seconds, at the size of the body, and a quarter turn.
    CHECK(near(end.nodes[0].position.x, 6 * end.scale));
    CHECK(near(end.nodes[0].rotation.y, kHalf));
    const auto &before = start.bones[df::level::kHips].place,
               &after = end.bones[df::level::kHips].place;
    CHECK(near(after[0] - before[0], 6 * end.scale));
    // The wheel of half a metre rolled 6 / 0.5 rad, about its own axle.
    const MoTechQuat wheel = dfs::figure::seen_from(end.nodes[0], end.nodes[1]).rotation;
    CHECK(near(std::fabs(wheel.w), std::fabs(std::cos(6.0f))));
    CHECK(near(wheel.y, 0) && near(wheel.z, 0));
}

void cuts_the_prop() {
    const auto member = scout();
    const auto meshes = dfs::cast::prop_meshes(*member->exit->prop);
    CHECK(meshes.size() == 2 && meshes[0].node != meshes[1].node);
    for (const dfs::cast::PropMesh &mesh : meshes) {
        CHECK(mesh.indices.size() % 3 == 0 && mesh.vertices.size() == mesh.indices.size());
        CHECK(mesh.vertices[0].r > 0.5f && mesh.vertices[0].r <= 1.0f);
    }
}

void refuses_a_missing_move() {
    const auto member = scout();
    member->exit->plan.move[0] = 'x';
    bool refused = false;
    try {
        const dfs::cast::ExitShow show(member, resting());
    } catch (const std::runtime_error &why) {
        refused = std::string(why.what()).find("does not have") != std::string::npos;
    }
    CHECK(refused);
}
} // namespace

int main() {
    test_begin();
    follows_the_clip();
    holds_or_repeats();
    rides_away();
    cuts_the_prop();
    refuses_a_missing_move();
    return test_finish();
}
