// SPDX-License-Identifier: GPL-3.0-or-later
// Lets a character of a pack leave Character Select as its select_exit.json says. The bones of the
// guest follow the move of the pack, and the prop is a mesh of the host that moves with them.
#pragma once
#include "boot/game_figure.h"
#include "g_public.h"
#include "level/body_pose.h"
#include "qcommon/com_cast.h"
#include "renderer/r_native.h"
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace dfs::cast {

/** A part of a prop that shares a material, in the space of its node. */
struct PropMesh {
    std::vector<renderer::Vertex> vertices;
    std::vector<uint32_t> indices;
    uint32_t material = 0, node = 0;
};

/** Cuts the model of a prop into meshes. Its corners get the light of a lamp above the camera,
 *  since a menu has no lights for a prop. */
std::vector<PropMesh> prop_meshes(const MoTechModel &model);

/** How the bones of a character and the nodes of its prop stand at one time of an exit. */
struct ExitFrame {
    df::level::BodyPose bones{};
    std::vector<MoTechPose> nodes;
    float scale = 1; /**< How much larger the prop is than its model. */
};

/** The exit of one character. */
class ExitShow {
  public:
    /** Prepares an exit. Throws std::runtime_error when the pack has no such move or the character
     *  does not fit. */
    ExitShow(std::shared_ptr<const CastMember> member, const df::level::BodyPose &rest);

    /** Where everything is some seconds after the player confirmed the character. */
    ExitFrame at(float seconds) const;
    /** The character whose exit this is. */
    const CastMember &member() const {
        return *member_;
    }
    /** How that character leaves. */
    const CastExit &exit() const {
        return *exit_;
    }

  private:
    std::shared_ptr<const CastMember> member_;
    const CastExit *exit_; /**< The exit inside member_. */
    const MoTechClip *clip_;
    df::level::BodyPoser poser_;
};

/** Draws the exits of the characters in their rows. */
class ExitStage {
  public:
    /** Gives the character of a row its exit. */
    void add(uint32_t row, ExitShow show);
    /** Moves the bones of the character on a stage. */
    void pose(const GameStage &stage);
    /** Names the native draw of the prop on a stage, zero for none. */
    uint64_t draw(const GameStage &stage);

  private:
    /** The meshes of a prop on the device. They live until the renderer forgets its registry. */
    struct Uploaded {
        uint64_t epoch = 0;
        std::vector<renderer::MeshDraw> draws;
        std::vector<uint32_t> nodes;
    };
    struct Act {
        ExitShow show;
        Uploaded prop;
    };
    static void upload(Act &act);
    std::map<uint32_t, Act> acts_;
    /** Where each posed object stands. The guest turns a character for its animation and turns it
     *  otherwise later in the tick, so the prop takes the place of the pose. */
    std::map<uint32_t, std::optional<figure::Affine>> stands_;
};

} // namespace dfs::cast
