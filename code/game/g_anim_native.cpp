// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_anim_native.h"
extern "C" {
#include "g_queries.h"
#include "g_util.h"
}
#include "g_cast.h"
#include "g_public.h"
#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace {
/** Record offsets, sizes and limits of anim/anim.c. */
constexpr int kMatrixBytes = 64;
constexpr int kPartBytes = 80;
constexpr int kPartHeaderBytes = 5;
constexpr int kPartLeafKind = 3;
constexpr int kPartLeftChild = 3;
constexpr int kPartRightChild = 4;
constexpr int kTranslationRow = 3;
constexpr int kObjectModelOffset = 0;
constexpr int kObjectMatricesOffset = 4;
constexpr int kObjectPropOffset = 244;
constexpr int kModelMatricesOffset = 4;
constexpr int kPropIdOffset = 4;
constexpr int kPropTypeOffset = 8;
constexpr int kPropCharacterOffset = 352;

/** From a prop: its state bits, and among them one for each viewport that shows it. */
constexpr int kPropStateOffset = 16;
constexpr uint32_t kPropViewportBits = 0x0f000000;

/** The bytes of an object instance and of a prop, as far as calMatrices writes them, and the most
 *  matrices a model has. */
constexpr uint32_t kInstanceBytes = 296, kPropBytes = 608;
constexpr int32_t kMostMatrices = 127;
constexpr int kCharacterModeOffset = 8;
constexpr int kPlayerLiveOffset = 1764;
constexpr uint32_t kCharacterProp = 8;
constexpr uint32_t kPickupProp = 16;
constexpr uint32_t kSpecialProp = 4096;
constexpr int32_t kAnimatedProps = 80;
constexpr uint32_t kHeldMode = 3;

/** calMatrices stands right behind animUpdate in every edition. */
constexpr uint32_t kUpdateBytes = 272;
constexpr int kAnimRangeLength = 11;
constexpr int kAnimRangeLengthC = 32;
constexpr int kAnimRangeStartA = 3;
constexpr int kAnimRangeStartB = 113;
constexpr int kAnimRangeStartC = 443;
constexpr int kAnimShiftC = 38;
constexpr int kAnimSlot1CompleteOffset = 152;
constexpr int kAnimSlot1Offset = 96;
constexpr int kAnimSlot2CompleteOffset = 216;
constexpr int kAnimSlot2Offset = 160;
constexpr int kAnimStateFlagOffset = 12;
constexpr int kAnimStateOffset = 88;
constexpr int kChrAnimOffset = 32;
constexpr int kChrBodyOffset = 352;
constexpr int kChrVariantOffset = 344;
constexpr int kModeAnyMask = 3;
constexpr int kSubTargetOffset = 8;

/** Tells whether a prop is a character that the game does not hold still. */
bool is_character(const GuestCall &c, uint32_t prop) {
    return c.word(prop + kPropTypeOffset) == kCharacterProp &&
           c.word(c.word(prop + kPropCharacterOffset) + kCharacterModeOffset) != kHeldMode;
}

/** Tells whether the guest rebuilds every matrix of a character. For a bot that no viewport shows
 *  it animates the root alone and still chains every part onto its parent, so the other matrices
 *  hold the last ones chained once more, far from any body. Bots come after the players. */
bool is_posed_whole(const GuestCall &c, uint32_t prop) {
    const uint32_t character = c.word(prop + kPropCharacterOffset);
    return static_cast<int32_t>(c.word(character)) <
               static_cast<int32_t>(c.word(c.globals.local_count)) ||
           (c.word(prop + kPropStateOffset) & kPropViewportBits) != 0;
}

/** Tells whether a prop is one of the pickups and specials with an animation. */
bool is_animated(const GuestCall &c, uint32_t prop) {
    const uint32_t type = c.word(prop + kPropTypeOffset);
    const bool pickup = type == kPickupProp || type == kSpecialProp;
    return pickup && static_cast<int32_t>(c.word(prop + kPropIdOffset)) < kAnimatedProps;
}

/** Keeps runs of guest bytes and puts them back when it goes. */
class Kept {
    std::vector<std::pair<uint8_t *, std::vector<uint8_t>>> runs;

  public:
    Kept() = default;
    Kept(const Kept &) = delete;
    Kept &operator=(const Kept &) = delete;
    void keep(uint8_t *at, size_t size) {
        runs.emplace_back(at, std::vector<uint8_t>(at, at + size));
    }
    ~Kept() {
        for (const auto &[at, bytes] : runs) {
            std::copy(bytes.begin(), bytes.end(), at);
        }
    }
};

/** Tells the listener of the characters and corpses that the matrices of an object were rebuilt. */
void tell_rebuilt(const GuestCall &c, uint32_t object, uint32_t prop, bool character) {
    if (character) {
        const auto hear =
            is_posed_whole(c, prop) ? game_body_hooks().posed : game_body_hooks().moved;
        if (hear) {
            hear(object, prop);
        }
    } else if (c.word(prop + kPropTypeOffset) == kSpecialProp && game_body_hooks().corpse) {
        game_body_hooks().corpse(object, prop); // the guest gives its corpses this type
    }
}

/** Applies one modelview stack operation chosen by the mode bits. */
void modelview(GuestCall &c, uint32_t source, unsigned mode) {
    auto &pos = *c.memory<uint32_t>(c.globals.animMTX_stackpos);
    auto &offset = *c.memory<uint32_t>(c.globals.animMTX_offset);
    auto base = c.globals.animMTX + pos * kMatrixBytes;
    auto out =
        c.memory<GuestCall::Row>(base + ((mode & kModeAnyMask) ? kMatrixBytes : 0), kVec4Count);
    auto in = c.memory<GuestCall::Row>(source, kVec4Count);
    if (mode & 2) {
        dfs_modelview(out, c.memory<GuestCall::Row>(base, kVec4Count), in);
    } else {
        std::memmove(out, in, kMatrixBytes);
    }
    if (mode & 1) {
        ++pos;
        offset = 0;
    } else if (mode & 2) {
        offset = 1;
    }
}

/** Tells whether the current animation of a character matches an id in a slot. */
int matches(const GuestCall &c, int slot) {
    auto chr = c.arg(0), id = c.arg(1), sub = c.word(chr + kChrBodyOffset),
         cur = c.word(chr + kChrAnimOffset);
    const bool holder = slot || sub;
    const bool ranged =
        id - kAnimRangeStartA < kAnimRangeLength || id - kAnimRangeStartB < kAnimRangeLength;
    if (holder && !c.word(sub + kSubTargetOffset) && ranged) {
        id += c.word(chr + kChrVariantOffset) * kAnimRangeLength;
    }
    if (id - kAnimRangeStartC < kAnimRangeLengthC &&
        c.word(c.word(cur + kAnimStateOffset) + kAnimStateFlagOffset) == 1) {
        id += kAnimShiftC;
    }
    if (slot != 2 && c.word(cur + kAnimSlot1Offset) == id) {
        return true;
    }
    return slot != 1 && c.word(cur + kAnimSlot2Offset) == id;
}
} // namespace

/** Fills in the matrices of the parts that join two animated parts. */
void AnimUnit::fillets(uint32_t index, bool translation) {
    auto model = word(arg(0));
    auto parts = model - kPartBytes * word(model);
    auto part = memory<int8_t>(parts + kPartBytes * index, kPartHeaderBytes);
    if (part[0] == 2) {
        auto matrices = word(arg(0) + kWordBytes);
        auto child =
            *memory<int8_t>(parts + kPartBytes * static_cast<uint32_t>(part[kPartLeftChild]) + 1);
        auto dst =
            memory<Row>(matrices + kMatrixBytes * static_cast<uint32_t>(part[1]), kVec4Count);
        auto src = memory<Row>(matrices + kMatrixBytes * static_cast<uint32_t>(child), kVec4Count);
        if (translation) {
            std::memmove(dst[kTranslationRow], src[kTranslationRow], kVec3Count * sizeof(float));
        } else {
            util_calInbetweenMatrix(src, dst);
        }
    }
    if (part[kPartLeftChild] >= 0 && part[0] != kPartLeafKind) {
        fillets(static_cast<uint32_t>(part[kPartLeftChild]), translation);
    }
    if (part[kPartRightChild] >= 0) {
        fillets(static_cast<uint32_t>(part[kPartRightChild]), translation);
    }
}

/** Fills in the joint matrices of both halves of a part. */
void AnimUnit::calDoubleFillets() {
    fillets(arg(1), false);
}

/** Fills in the joint translations of both halves of a part. */
void AnimUnit::calDoubleFilletTrans() {
    fillets(arg(1), true);
}

/** Runs the guest animUpdate, then tells the body listener when it rebuilt the matrices of a
 *  moving character or prop from its animation. */
void AnimUnit::animUpdate() {
    const uint32_t object = arg(0), model = word(object + kObjectModelOffset);
    const bool modelled = model && word(model + kModelMatricesOffset);
    const bool live = word(word(globals.currentplayer) + kPlayerLiveOffset) != 0;
    const bool placed = word(object + kObjectMatricesOffset) != 0;
    const bool drawn = modelled && live && placed;
    const uint32_t prop = drawn ? word(object + kObjectPropOffset) : 0;
    const bool character = drawn && is_character(*this, prop);
    const bool animated = drawn && is_animated(*this, prop);
    const bool rebuilds = character || animated;
    runBody();
    cast_pose_stage(object);
    if (rebuilds && !game_demo_replaying(ram)) {
        tell_rebuilt(*this, object, prop, character);
    }
}

/** Runs calMatrices once for a character as if a viewport showed it, so a bot that none shows gets
 *  every matrix. The object, its prop, its matrices and the frame step go back as they were, so the
 *  match goes on as if nothing had asked. */
bool AnimUnit::poseWhole(uint32_t object, float frames, const std::function<void()> &read) {
    const uint32_t model = word(object + kObjectModelOffset),
                   prop = word(object + kObjectPropOffset),
                   matrices = word(object + kObjectMatricesOffset);
    const bool absent = !model || !matrices || !prop;
    if (absent || !is_character(*this, prop)) {
        return false;
    }
    const int32_t count = sword(model + kModelMatricesOffset);
    if (count < 1 || count > kMostMatrices) {
        return false;
    }
    float *step = memory<float>(globals.updateframesf);
    const uint32_t bytes = static_cast<uint32_t>(count) * kMatrixBytes;
    Kept kept;
    kept.keep(memory<uint8_t>(object, kInstanceBytes), kInstanceBytes);
    kept.keep(memory<uint8_t>(prop, kPropBytes), kPropBytes);
    kept.keep(memory<uint8_t>(matrices, bytes), bytes);
    kept.keep(reinterpret_cast<uint8_t *>(step), sizeof *step);
    *step *= frames;
    *memory<uint32_t>(prop + kPropStateOffset) |= kPropViewportBits;
    guestCall(globals.animUpdate + kUpdateBytes, object);
    read();
    return true;
}

/** Loads one matrix of the animation array into the modelview stack. */
void AnimUnit::anim_LoadMatrix() {
    modelview(*this, word(globals.animMTXarray) + kMatrixBytes * arg(0), 2);
}

/** Sets the animation matrix array. */
void AnimUnit::anim_SetMatrixArray() {
    *memory<uint32_t>(globals.animMTXarray) = arg(0);
}

/** Pops one matrix off the modelview stack. */
void AnimUnit::anim_PopModelview() {
    --*memory<uint32_t>(globals.animMTX_stackpos);
    *memory<uint32_t>(globals.animMTX_offset) = 0;
}

/** Returns the guest address of the current modelview matrix. */
void AnimUnit::anim_GetModelview() {
    result(globals.animMTX +
           kMatrixBytes * (word(globals.animMTX_stackpos) + word(globals.animMTX_offset)));
}

/** Tells whether a character plays the animation in either slot. */
void AnimUnit::curAnim() {
    result(matches(*this, 0));
}

/** Tells whether a character plays the animation in the first slot. */
void AnimUnit::curAnimSlot1() {
    result(matches(*this, 1));
}

/** Tells whether a character plays the animation in the second slot. */
void AnimUnit::curAnimSlot2() {
    result(matches(*this, 2));
}

/** Returns the completion of the animation of a character. */
void AnimUnit::curAnimComplete() {
    result(word(arg(0) + (word(arg(0) + kAnimSlot2Offset) ? kAnimSlot2CompleteOffset
                                                          : kAnimSlot1CompleteOffset)));
}

GamePose game_pose(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime) {
    return [=](uint32_t object, float frames, const std::function<void()> &read) {
        AnimUnit call{{ram, ctx, runtime, *game_symbols()}};
        return call.poseWhole(object, frames, read);
    };
}
