// SPDX-License-Identifier: GPL-3.0-or-later
#include "boot/cast_exit.h"
#include "boot/game_figure.h"
#include "level/png.h"
#include <algorithm>
#include <cmath>
#include <numbers>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>

namespace dfs::cast {
namespace {
using df::level::BodyPose;
using figure::Affine;

constexpr float kHalfTurnDegrees = 180.0f;
/** The light of a corner that faces away from the lamp, and what one that faces it gets more. */
constexpr float kShade = 0.55f, kLamp = 0.45f;
/** The way to the lamp of a menu from any prop, of length one. */
constexpr float kLampSide = 0.3f, kLampUp = 0.8f, kLampFront = 0.52f;
constexpr MoTechVec3 kLampWay{kLampSide, kLampUp, kLampFront};
/** The guest stores a depth of 65535 - 65534 * z / w for a clip depth of 0 to w. */
constexpr float kNearDepthUnits = 65535.0f, kDepthSpanUnits = 65534.0f;
constexpr renderer::GuestDepth kDepth{kNearDepthUnits, kDepthSpanUnits};
constexpr uint32_t kByteBits = 8, kTexelBytes = 4;

/** A turn about an axis of length one, in radians. */
MoTechQuat turn_about(MoTechVec3 axis, float radians) {
    const float half = radians / 2;
    const MoTechVec3 part = motech_vec3_scale(axis, std::sin(half));
    return {part.x, part.y, part.z, std::cos(half)};
}

/** The exit of a character, which only one that leaves its own way has. */
const CastExit &exit_of(const CastMember &member) {
    if (!member.exit) {
        throw std::runtime_error("it has no exit");
    }
    return *member.exit;
}

/** The clip of the exit of a character. */
const MoTechClip *clip_of(const CastMember &member, const CastExit &exit) {
    const MoTechClip *clip = motech_clips_find(&*member.clips, exit.plan.move);
    if (clip == nullptr) {
        throw std::runtime_error(std::string("its exit plays ") + exit.plan.move +
                                 ", which it does not have");
    }
    return clip;
}

/** The way a rolling part has turned about its axle, which lies across the way it goes. */
MoTechQuat rolled(const MoTechSelectExit &plan, const char *node, float distance) {
    for (size_t i = 0; i < plan.rolling_count; ++i) {
        if (std::string_view(plan.rolling[i].node) == node) {
            return turn_about(motech_vec3(1, 0, 0),
                              motech_select_exit_roll(&plan.rolling[i], distance));
        }
    }
    return {0, 0, 0, 1};
}

/** The texture of a material of a prop, or none for one of a color alone. */
renderer::TextureHandle texture_of(const CastMember &member, const MoTechModelMaterial &material) {
    if (material.picture[0] == 0) {
        return renderer::kNoTexture;
    }
    const std::string &file = member.files.at(material.picture);
    const df::png::Picture picture =
        df::png::decode({reinterpret_cast<const uint8_t *>(file.data()), file.size()});
    std::vector<uint32_t> texels(size_t{picture.width} * picture.height);
    for (size_t i = 0; i < texels.size() * kTexelBytes; ++i) {
        texels[i / kTexelBytes] |= uint32_t{picture.rgba[i]} << (i % kTexelBytes * kByteBits);
    }
    return renderer::register_texture(picture.width, picture.height, texels);
}

/** Writes an affine matrix as the renderer takes it. */
void put_matrix(const Affine &from, float (&to)[sys::kMatrixFloats]) {
    const std::array<std::pair<MoTechVec3, float>, 4> rows = {
        {{from.x, 0.0f}, {from.y, 0.0f}, {from.z, 0.0f}, {from.origin, 1.0f}}};
    float *cell = to;
    for (const auto &[row, last] : rows) {
        for (const float value : {row.x, row.y, row.z, last}) {
            *cell++ = value;
        }
    }
}
} // namespace

std::vector<PropMesh> prop_meshes(const MoTechModel &model) {
    std::vector<PropMesh> out;
    for (size_t p = 0; p < model.part_count; ++p) {
        const MoTechModelPart &part = model.parts[p];
        const MoTechModelMaterial &material = model.materials[part.material];
        const auto &[red, green, blue, alpha] = material.color;
        PropMesh mesh;
        mesh.material = part.material;
        mesh.node = part.node;
        for (uint32_t i = 0; i < part.index_count; ++i) {
            const MoTechModelVertex &from = model.vertices[model.indices[part.first_index + i]];
            const float light =
                kShade + kLamp * std::max(0.0f, motech_vec3_dot(from.normal, kLampWay));
            mesh.indices.push_back(i);
            mesh.vertices.push_back({from.position.x, from.position.y, from.position.z, from.u,
                                     from.v, red * light, green * light, blue * light, alpha});
        }
        out.push_back(std::move(mesh));
    }
    return out;
}

ExitShow::ExitShow(std::shared_ptr<const CastMember> member, const BodyPose &rest)
    : member_(std::move(member)), exit_(&exit_of(*member_)), clip_(clip_of(*member_, *exit_)),
      poser_(*member_->rig, member_->doll, rest) {}

ExitFrame ExitShow::at(float seconds) const {
    const MoTechSelectExit &plan = exit_->plan;
    const MoTechSelectExitPose now = motech_select_exit_at(&plan, seconds);
    const float size = poser_.size();
    const MoTechPose root{
        motech_vec3_scale(now.position, size),
        turn_about(motech_vec3(0, 1, 0), now.yaw * std::numbers::pi_v<float> / kHalfTurnDegrees)};
    ExitFrame out;
    out.scale = size;
    out.bones = poser_.at(*clip_, seconds);
    for (df::level::BonePose &bone : out.bones) {
        bone = df::level::bone_of(figure::within(root, df::level::pose_of(bone)));
    }
    // The path and the prop grow with the character, so that its hands and feet stay on the prop
    // and a crank keeps step with its legs.
    const MoTechPose prop = figure::within(
        root, {motech_vec3_scale(plan.prop_position, out.scale), plan.prop_rotation});
    const MoTechModel &model = *exit_->prop;
    for (size_t i = 0; i < model.node_count; ++i) {
        const MoTechModelNode &node = model.nodes[i];
        const MoTechPose &above = node.parent < 0 ? prop : out.nodes.at(size_t(node.parent));
        out.nodes.push_back(figure::within(
            above, {motech_vec3_scale(node.position, out.scale),
                    motech_quat_mul(node.rotation, rolled(plan, node.name, now.distance))}));
    }
    return out;
}

void ExitStage::add(uint32_t row, ExitShow show) {
    acts_.erase(row);
    acts_.emplace(row, Act{std::move(show), {}});
}

/** Registers the meshes of a prop, again after the renderer forgot them. */
void ExitStage::upload(Act &act) {
    if (act.prop.epoch == renderer::registry_epoch()) {
        return;
    }
    act.prop = {};
    act.prop.epoch = renderer::registry_epoch();
    const CastMember &member = act.show.member();
    const MoTechModel &model = *act.show.exit().prop;
    for (const PropMesh &mesh : prop_meshes(model)) {
        renderer::MaterialDef look;
        look.texture = texture_of(member, model.materials[mesh.material]);
        look.filter = renderer::Filter::Linear;
        look.wrap = renderer::Wrap::Repeat;
        look.depth_test = look.depth_write = true;
        look.cutout = model.materials[mesh.material].cutoff > 0;
        renderer::MeshDraw draw;
        draw.mesh = renderer::register_mesh(mesh.vertices, mesh.indices);
        draw.material = renderer::register_material(look);
        draw.cull = renderer::Cull::None;
        draw.guest_depth = kDepth;
        act.prop.draws.push_back(std::move(draw));
        act.prop.nodes.push_back(mesh.node);
    }
}

void ExitStage::pose(const GameStage &stage) {
    const auto at = acts_.find(stage.row);
    const auto model = figure::peek<uint32_t>(stage.object + figure::kObjectModel);
    const auto skeleton = at != acts_.end() && model ? figure::read_skeleton(*model) : std::nullopt;
    if (!skeleton || skeleton->bones.size() != df::level::kBodyBones) {
        return;
    }
    std::vector<std::optional<Affine>> places;
    for (const df::level::BonePose &bone : at->second.show.at(stage.seconds).bones) {
        places.emplace_back(figure::matrix_of(df::level::pose_of(bone)));
    }
    figure::move_bones(stage.object, *skeleton, places);
    stands_[stage.object] = figure::drawn_placement(stage.prop);
}

uint64_t ExitStage::draw(const GameStage &stage) {
    const auto at = acts_.find(stage.row);
    const auto posed = stands_.find(stage.object);
    if (at == acts_.end() || !stage.seen || posed == stands_.end()) {
        return 0;
    }
    const std::optional<Affine> &placed = posed->second;
    if (!placed) {
        return 0;
    }
    const Affine &stand = *placed;
    const ExitFrame frame = at->second.show.at(stage.seconds);
    upload(at->second);
    std::vector<renderer::MeshDraw> draws = at->second.prop.draws;
    for (size_t i = 0; i < draws.size(); ++i) {
        Affine node = figure::matrix_of(frame.nodes.at(at->second.prop.nodes[i]));
        for (MoTechVec3 *axis : {&node.x, &node.y, &node.z}) {
            *axis = motech_vec3_scale(*axis, frame.scale);
        }
        put_matrix(figure::then(node, stand), draws[i].model);
        std::ranges::copy(stage.view_projection, std::begin(draws[i].view_projection));
    }
    return draws.empty() ? 0 : renderer::submit_meshes(std::move(draws));
}

} // namespace dfs::cast
