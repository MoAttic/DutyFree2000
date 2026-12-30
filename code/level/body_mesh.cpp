// SPDX-License-Identifier: GPL-3.0-or-later
#include "body_mesh.h"
#include "anim_glb.h"
#include "bytes.h"
#include "strips.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <map>
#include <stdexcept>
#include <utility>

extern "C" {
#include <motech/vec3.h>
}

namespace df::level {
namespace {
/** What a part of a model is: a bone, a joint between two bones, or a joint that also has a matrix
 *  of its own half way between them. */
enum PartKind : int8_t { kBonePart = 0, kJointPart = 1, kBentPart = 2 };
/** The number of a part or a matrix that is not there. */
constexpr int8_t kNone = -1;
/** The four bytes of an address in the file, and the start of each block. */
constexpr size_t kWord = sizeof(uint32_t), kAlign = 16;
/** The corners of a run come in groups of this many. */
constexpr size_t kGroup = 4;
/** The most strips and corners of a run, and its format, for a bone and for a joint. */
struct RunRule {
    size_t strips, corners;
    int32_t format;
};
constexpr size_t kBoneStrips = 24, kBoneCorners = 48, kJointStrips = 32, kJointCorners = 36;
constexpr int32_t kBoneFormat = 3, kJointFormat = 4;
constexpr RunRule kBoneRun{kBoneStrips, kBoneCorners, kBoneFormat},
    kJointRun{kJointStrips, kJointCorners, kJointFormat};
/** The words of a strip head behind its count: a textured, shaded strip of three registers. */
constexpr std::array<uint32_t, 3> kStripHead = {0x302e4000, 0x412, 0};
/** The color of a corner that takes all of its look from the texture and the lights. */
constexpr uint32_t kPlainTint = 0x80808080;
/** Marks a texture that lies in the file. */
constexpr uint32_t kInside = 0x10000000;
/** Keeps a part out of the line tests of the game, which hit a character by its bones. */
constexpr uint32_t kNoLineTest = 0x10000;
/** The words of a texture coordinate, of which the game reads two. */
constexpr size_t kCoordWords = 4;
using CoordWords = std::array<uint32_t, kCoordWords>;
/** The words of the model header. All but the first three are filled as the game loads the file. */
constexpr size_t kHeaderWords = 12;

/** One part of the model. */
struct Part {
    PartKind kind = kBonePart;
    int8_t matrix = kNone, parent = kNone, child = kNone, next = kNone;
    uint8_t bone = kHips; /**< Its bone, or the lower bone of a joint. */
};

/** Tells whether the joint above a bone bends far enough to have a matrix of its own. */
bool bends(int bone) {
    switch (bone) {
    case kLeftForearm:
    case kLeftHand:
    case kRightForearm:
    case kRightHand:
    case kLeftThigh:
    case kLeftShin:
    case kRightThigh:
    case kRightShin:
        return true;
    default:
        return false;
    }
}

/** Lists the parts as the game counts its bones: each bone, then what hangs on it. */
class PartTree {
  public:
    PartTree() {
        add_bone(kHips, kNone);
    }
    const std::vector<Part> &parts() const {
        return parts_;
    }
    int matrices() const {
        return matrices_;
    }
    /** The matrix of a bone. */
    int8_t matrix_of(int bone) const {
        const auto at = std::ranges::find_if(
            parts_, [&](const Part &part) { return part.kind == kBonePart && part.bone == bone; });
        return at->matrix;
    }

  private:
    /** Adds a bone and, one after the other, the joints below it. */
    int8_t add_bone(int bone, int8_t joint) {
        const auto at = static_cast<int8_t>(parts_.size());
        parts_.push_back({kBonePart, matrices_++, joint, kNone, kNone, static_cast<uint8_t>(bone)});
        int8_t last = kNone;
        for (int below = bone + 1; below < kBodyBones; ++below) {
            if (bone_above(below) != bone) {
                continue;
            }
            const int8_t added = add_joint(below, at);
            Part &before = parts_.at(static_cast<size_t>(last == kNone ? at : last));
            (last == kNone ? before.child : before.next) = added;
            last = added;
        }
        return at;
    }
    /** Adds the joint above a bone and the bone. */
    int8_t add_joint(int below, int8_t bone_part) {
        const auto at = static_cast<int8_t>(parts_.size());
        const bool bent = bends(below);
        Part joint{kJointPart, kNone, bone_part, kNone, kNone, static_cast<uint8_t>(below)};
        if (bent) {
            joint.kind = kBentPart;
            joint.matrix = matrices_++;
        }
        parts_.push_back(joint);
        const int8_t child = add_bone(below, at);
        parts_.at(static_cast<size_t>(at)).child = child;
        return at;
    }

    std::vector<Part> parts_;
    int8_t matrices_ = 0;
};

/** One run of strips that share a texture. */
struct Run {
    int32_t slot = 0;
    std::vector<Strip> strips;
    size_t corners = 0;
};

/** Tells whether a run has room for one more strip. */
bool has_room(const Run &run, const Strip &strip, const RunRule &rule) {
    return run.corners + strip.corners.size() <= rule.corners && run.strips.size() < rule.strips;
}

/** Packs the strips of one texture into runs of their own, each into the first that has room. */
void pack_strips(int32_t slot, std::vector<Strip> strips, const RunRule &rule,
                 std::vector<Run> &out) {
    const auto first = static_cast<std::ptrdiff_t>(out.size());
    for (Strip &strip : strips) {
        auto at = std::find_if(out.begin() + first, out.end(),
                               [&](const Run &run) { return has_room(run, strip, rule); });
        if (at == out.end()) {
            at = out.insert(out.end(), Run{slot, {}, 0});
        }
        at->corners += strip.corners.size();
        at->strips.push_back(std::move(strip));
    }
}

/** Packs the triangles of a part into runs. */
std::vector<Run> runs_of(const std::vector<const BodyTriangle *> &triangles, const RunRule &rule) {
    std::map<int32_t, std::vector<ObTriangle>> by_slot;
    for (const BodyTriangle *triangle : triangles) {
        by_slot[triangle->slot].push_back(triangle->corners);
    }
    std::vector<Run> out;
    for (const auto &[slot, group] : by_slot) {
        pack_strips(slot, strips_of(group, rule.corners), rule, out);
    }
    return out;
}

/** Builds the bytes of the file from its start to its end. */
class BodyWriter {
  public:
    BodyWriter(const BodyMesh &mesh, std::span<const BodyTexture> textures)
        : mesh_(mesh), textures_(textures) {}

    std::vector<uint8_t> write() {
        out_.resize(kAlign);
        add_textures();
        const auto groups = triangles_by_part();
        std::vector<std::array<uint32_t, kObPartBytes / kWord>> records;
        for (size_t i = 0; i < groups.size(); ++i) {
            records.push_back(add_part(tree_.parts()[i], groups[i]));
        }
        align();
        for (const auto &record : records) {
            for (const uint32_t word : record) {
                append(out_, word);
            }
        }
        put(kWord, place());
        std::array<uint32_t, kHeaderWords> header{};
        header[0] = static_cast<uint32_t>(records.size());
        header[1] = static_cast<uint32_t>(tree_.matrices());
        header[2] = 1; // the instances need room for their lights
        for (const uint32_t word : header) {
            append(out_, word);
        }
        return std::move(out_);
    }

  private:
    /** The offset of what is added next. */
    uint32_t place() const {
        return static_cast<uint32_t>(out_.size());
    }
    /** Fills up to the start of a block. */
    void align() {
        out_.resize((out_.size() + kAlign - 1) / kAlign * kAlign);
    }
    /** Writes a word over one that is there. */
    void put(size_t at, uint32_t word) {
        for (size_t i = 0; i < kWord; ++i) {
            out_.at(at + i) = static_cast<uint8_t>(word >> (kBitsOfByte * i));
        }
    }

    /** Adds the texture list, whose end is a number of -1, and the pictures inside the file. */
    void add_textures() {
        put(0, place());
        const size_t list = place();
        for (const BodyTexture &texture : textures_) {
            if (texture.qpm.empty() != textures_.front().qpm.empty()) {
                throw std::runtime_error("A body has textures inside and numbered ones");
            }
            append(out_, texture.number);
            append(out_, 0);
            append(out_, 0);
            append(out_, texture.qpm.empty() ? 0 : kInside);
        }
        append(out_, UINT32_MAX);
        align();
        for (size_t i = 0; i < textures_.size(); ++i) {
            if (!textures_[i].qpm.empty()) {
                put(list + i * kAlign, place());
                append(out_, std::span<const uint8_t>(textures_[i].qpm));
                align();
            }
        }
    }

    /** The part that draws a triangle: that of its bone, or the joint between its two bones. */
    size_t part_of(const BodyTriangle &triangle) const {
        int upper = kBodyBones, lower = kHips;
        for (const uint32_t corner : triangle.corners) {
            if (corner >= mesh_.corners.size()) {
                throw std::runtime_error("A triangle of a body names a corner that is not there");
            }
            upper = std::min<int>(upper, mesh_.corners[corner].bone);
            lower = std::max<int>(lower, mesh_.corners[corner].bone);
        }
        const bool touch = upper == lower || bone_above(lower) == upper;
        const bool between = std::ranges::all_of(triangle.corners, [&](uint32_t corner) {
            const int bone = mesh_.corners[corner].bone;
            return bone == upper || bone == lower;
        });
        if (!touch || !between) {
            throw std::runtime_error("A triangle of a body has bones that do not touch");
        }
        const auto &parts = tree_.parts();
        const auto at = std::ranges::find_if(parts, [&](const Part &part) {
            return part.bone == lower && (part.kind == kBonePart) == (upper == lower);
        });
        return static_cast<size_t>(at - parts.begin());
    }

    /** The triangles that each part draws. */
    std::vector<std::vector<const BodyTriangle *>> triangles_by_part() const {
        if (mesh_.triangles.empty()) {
            throw std::runtime_error("A body has no triangles");
        }
        std::vector<std::vector<const BodyTriangle *>> out(tree_.parts().size());
        for (const BodyTriangle &triangle : mesh_.triangles) {
            if (triangle.slot < 0 || static_cast<size_t>(triangle.slot) >= textures_.size()) {
                throw std::runtime_error("A triangle of a body names a texture that is not there");
            }
            out[part_of(triangle)].push_back(&triangle);
        }
        return out;
    }

    /** Adds the runs of a part and gives its record. */
    std::array<uint32_t, kObPartBytes / kWord>
    add_part(const Part &part, const std::vector<const BodyTriangle *> &triangles) {
        std::array<uint32_t, kObPartBytes / kWord> record{};
        const std::array<int8_t, 2 * kWord> links = {
            part.kind, part.matrix, part.parent, part.child, part.next, kNone, 0, 0};
        std::memcpy(record.data(), links.data(), links.size());
        if (triangles.empty()) {
            return record;
        }
        constexpr size_t kMask = 17;
        const bool joint = part.kind != kBonePart;
        const std::vector<Run> runs = runs_of(triangles, joint ? kJointRun : kBoneRun);
        const ObGeometry from = add_streams(runs, joint);
        record[kObPartChunks / kWord] = add_list(runs, joint ? kJointRun.format : kBoneRun.format);
        const std::array<uint32_t, 6> streams = {from.packets, from.places, from.coords,
                                                 from.tints,   from.binds,  from.normals};
        std::ranges::copy(streams, record.begin() + kObPartGeometry / kWord);
        record[kMask] = kNoLineTest;
        return record;
    }

    /** Adds the list of the runs. A format below zero ends it. */
    uint32_t add_list(const std::vector<Run> &runs, int32_t format) {
        align();
        const uint32_t at = place();
        uint32_t strips = 0, corners = 0;
        for (const Run &run : runs) {
            const auto count = static_cast<uint32_t>(run.strips.size());
            for (const uint32_t word :
                 {static_cast<uint32_t>(run.slot), strips, count, corners,
                  static_cast<uint32_t>(run.corners), static_cast<uint32_t>(format)}) {
                append(out_, word);
            }
            strips += count;
            corners += static_cast<uint32_t>((run.corners + kGroup - 1) / kGroup * kGroup);
        }
        for (const uint32_t word : {0u, 0u, 0u, 0u, 0u, UINT32_MAX}) {
            append(out_, word);
        }
        return at;
    }

    /** Adds one stream: some words for each corner of each run, and zeros up to a full group. */
    template <class Words> uint32_t add_stream(const std::vector<Run> &runs, Words words) {
        align();
        const uint32_t at = place();
        for (const Run &run : runs) {
            size_t bytes = 0;
            for (const Strip &strip : run.strips) {
                for (const uint32_t corner : strip.corners) {
                    const auto values = words(mesh_.corners[corner]);
                    for (const uint32_t word : values) {
                        append(out_, word);
                    }
                    bytes = values.size() * kWord;
                }
            }
            const size_t gap = (kGroup - run.corners % kGroup) % kGroup;
            out_.resize(out_.size() + gap * bytes);
        }
        return at;
    }

    /** Adds the heads of the strips and the streams of the corners. */
    ObGeometry add_streams(const std::vector<Run> &runs, bool joint) {
        ObGeometry out{};
        align();
        out.packets = place();
        for (const Run &run : runs) {
            for (const Strip &strip : run.strips) {
                const uint32_t end = &strip == &run.strips.back() ? kObStripEnd : 0;
                append(out_, static_cast<uint32_t>(strip.corners.size()) | end |
                                 (strip.flip ? kObStripFlip : 0));
                for (const uint32_t word : kStripHead) {
                    append(out_, word);
                }
            }
        }
        const auto triple = [](const Triple &value) {
            return std::bit_cast<std::array<uint32_t, kAxes>>(value);
        };
        out.places =
            add_stream(runs, [&](const BodyCorner &corner) { return triple(corner.place); });
        out.coords = add_stream(runs, [](const BodyCorner &corner) {
            return std::bit_cast<CoordWords>(
                std::array<float, kCoordWords>{corner.u, corner.v, 1, 0});
        });
        out.tints = add_stream(
            runs, [](const BodyCorner &) { return std::array<uint32_t, 1>{kPlainTint}; });
        if (joint) {
            out.binds = add_stream(runs, [&](const BodyCorner &corner) {
                return std::array<uint32_t, 1>{static_cast<uint32_t>(tree_.matrix_of(corner.bone))};
            });
        }
        out.normals =
            add_stream(runs, [&](const BodyCorner &corner) { return triple(corner.normal); });
        return out;
    }

    const BodyMesh &mesh_;
    std::span<const BodyTexture> textures_;
    PartTree tree_;
    std::vector<uint8_t> out_;
};

/** How many bones hang above a bone. */
int depth_of(int bone) {
    int depth = 0;
    for (int up = bone_above(bone); up != kNoBone; up = bone_above(up)) {
        ++depth;
    }
    return depth;
}

/** Tells whether two bones are one or hang on each other. */
bool bones_touch(int a, int b) {
    return a == b || bone_above(a) == b || bone_above(b) == a;
}
/** The bones of a mesh by place, so corners at one place share one. */
class SharedBones {
  public:
    explicit SharedBones(const BodyMesh &mesh) {
        std::map<Triple, size_t> known;
        for (const BodyCorner &corner : mesh.corners) {
            const auto [at, added] = known.try_emplace(corner.place, bone_.size());
            if (added) {
                bone_.push_back(corner.bone);
            }
            spot_.push_back(at->second);
        }
    }
    /** The bone of a corner. */
    uint8_t &of(size_t corner) {
        return bone_.at(spot_.at(corner));
    }
    /** Gives each corner of the chest that a triangle joins to an upper arm to the clavicle between
     *  the two. It hardly moves against the chest, and the sleeve keeps all of its corners. One
     * that a triangle joins to any other bone as well stays with the chest. */
    void sew_arms(const BodyMesh &mesh) {
        std::vector<uint32_t> beside(bone_.size());
        for (const auto &[corners, slot] : mesh.triangles) {
            uint32_t bones = 0;
            for (const uint32_t corner : corners) {
                bones |= bit_of(of(corner));
            }
            for (const uint32_t corner : corners) {
                beside.at(spot_.at(corner)) |= bones;
            }
        }
        for (const auto &[clavicle, arm] :
             {std::pair{kLeftClavicle, kLeftArm}, std::pair{kRightClavicle, kRightArm}}) {
            const uint32_t allowed = bit_of(kChest) | bit_of(clavicle) | bit_of(arm);
            for (size_t spot = 0; spot < bone_.size(); ++spot) {
                const bool seam = bone_[spot] == kChest && (beside[spot] & bit_of(arm)) != 0;
                if (seam && (beside[spot] & ~allowed) == 0) {
                    bone_[spot] = clavicle;
                }
            }
        }
    }
    /** Lets the deeper of two bones that do not touch give way. Tells whether one did. */
    bool settle(size_t corner, size_t other) {
        uint8_t &a = of(corner), &b = of(other);
        if (bones_touch(a, b)) {
            return false;
        }
        uint8_t &deeper = depth_of(a) >= depth_of(b) ? a : b;
        deeper = static_cast<uint8_t>(bone_above(deeper));
        return true;
    }

  private:
    /** The bit of a bone in a set of bones. */
    static uint32_t bit_of(uint8_t bone) {
        return uint32_t{1} << bone;
    }

    std::vector<size_t> spot_;
    std::vector<uint8_t> bone_;
};
} // namespace

std::vector<uint8_t> write_body(const BodyMesh &mesh, std::span<const BodyTexture> textures) {
    return BodyWriter(mesh, textures).write();
}

void join_bones(BodyMesh &mesh) {
    SharedBones bones(mesh);
    bones.sew_arms(mesh);
    // Every change takes one place one bone up the tree, so the passes come to an end.
    for (bool changed = true; changed;) {
        changed = false;
        for (const auto &[corners, slot] : mesh.triangles) {
            const auto [a, b, c] = corners;
            changed |= bones.settle(a, b);
            changed |= bones.settle(b, c);
            changed |= bones.settle(c, a);
        }
    }
    for (size_t i = 0; i < mesh.corners.size(); ++i) {
        mesh.corners[i].bone = bones.of(i);
    }
}
BodyPose read_rest(std::span<const uint8_t> animation, float scale) {
    const std::vector<FirstKey> keys = first_keys(animation);
    if (keys.size() != kBodyBones) {
        throw std::runtime_error("The skeleton of the disc has other bones than a body");
    }
    std::array<MoTechVec3, kBodyBones> place{};
    std::array<MoTechQuat, kBodyBones> turn{};
    BodyPose out{};
    for (size_t bone = 0; bone < kBodyBones; ++bone) {
        const auto &[at, spin] = keys[bone];
        const MoTechVec3 step = motech_vec3_scale(motech_vec3(at[0], at[1], at[2]), scale);
        const auto [x, y, z, w] = spin;
        turn.at(bone) = {x, y, z, w};
        place.at(bone) = step;
        if (const int above = kBodyAbove.at(bone); above != kNoBone) {
            const MoTechQuat base = turn.at(static_cast<size_t>(above));
            place.at(bone) = motech_vec3_add(place.at(static_cast<size_t>(above)),
                                             motech_quat_rotate(base, step));
            turn.at(bone) = motech_quat_mul(base, turn.at(bone));
        }
        const MoTechQuat &whole = turn.at(bone);
        out.at(bone) = {{place.at(bone).x, place.at(bone).y, place.at(bone).z},
                        {whole.x, whole.y, whole.z, whole.w}};
    }
    return out;
}

BodyRest places_of(const BodyPose &rest) {
    BodyRest out;
    std::ranges::transform(rest, out.begin(), &BonePose::place);
    return out;
}
} // namespace df::level
