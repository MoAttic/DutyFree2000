// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_native.h"
extern "C" {
#include "g_scene.h"
}
#include <cfloat>

/** Named numbers of the scene routines: record offsets, strides, masks and part layout. */
namespace {
constexpr int kAnimEndOffset = 16;
constexpr int kAnimKeysOffset = 20;
constexpr int kBgLightLimit = 300;
constexpr int kByteRange = 256;
constexpr int kByteSignLimit = 128;
constexpr float kBoundsInfinity = 1e30f;
constexpr int kChunkVertexIndexOffset = 12;
constexpr int kFloorVertexOffset = 8;
constexpr int kFullTurnDegrees = 360;
constexpr int kGlassCountOffset = 12;
constexpr int kGlassVertexFloats = 10;
constexpr int kGlassVertexOffset = 16;
constexpr int kLaneW = 3;
constexpr int kMatrixBytes = 64;
constexpr uint32_t kMatrixBytesUnsigned = 64u;
constexpr int kMatrixFloatCount = 16;
constexpr int kMatrixRow2Offset = 8;
constexpr int kMatrixRow3Offset = 12;
constexpr int kPacketBytes = 16;
constexpr int kPacketCountMask = 0x7fff;
constexpr int kPacketLastFlag = 0x8000;
constexpr int kPartBytes = 80;
constexpr uint32_t kPartBytesUnsigned = 80u;
constexpr int kPartHeaderBytes = 5;
constexpr int kPartLeafKind = 3;
constexpr int kPartLeftChild = 3;
constexpr int kPartLightCountOffset = 6;
constexpr int kPartLightListOffset = 16;
constexpr int kPartRightChild = 4;
constexpr int kPortalBoxBytes = 48;
constexpr int kPortalCountOffset = 20;
constexpr int kPortalNormalOffset = 8;
constexpr int kPortalPointsOffset = 24;
constexpr int kRoomBoundsOffset = 4;
constexpr int kRoomBoxBytes = 48;
constexpr int kRoomRotationOffset = 16;
constexpr int kTexinfoBytes = 16;
constexpr int kTexinfoFlagsOffset = 12;
constexpr int kTexinfoRelocateFlag = 0x10000000;
constexpr int kTilePortalBaseOffset = 36;
constexpr int kTileRoomCountOffset = 16;
constexpr int kTranslationRow = 3;
constexpr int kVertexBytes = 12;
constexpr int kVolumeAngleOffset = 36;
constexpr int kVolumeRotationOffset = 20;
constexpr int kVolumeVectorOffset = 8;
constexpr int kWallBodyOffset = 4;
constexpr int kWallHeightOffset = 8;
constexpr int kWallsResource = 3;
constexpr uint32_t kWordBytesUnsigned = 4u;
} // namespace

/** Transforms a level volume by a matrix and advances its angle. */
void Call::bgVolumeTransform() {
    auto m = matrix(2);
    util_matrixVecMul(m, memory<float>(arg(0) + kVolumeVectorOffset, kVec3Count));
    util_matrixVecRot(m, memory<float>(arg(0) + kVolumeRotationOffset, kVec3Count));
    auto &angle = *memory<float>(arg(0) + kVolumeAngleOffset);
    angle += *memory<float>(globals.tilerotang + kWordBytes * word(arg(1) + kRoomRotationOffset));
    if (angle >= kFullTurnDegrees) {
        angle -= kFullTurnDegrees;
    }
}
/** Transforms the points of a level floor by a matrix. */
void Call::bgFloorTransform() {
    auto n = word(arg(0));
    if (n) {
        dfs_transformPoints(*memory<float[kVec3Count]>(arg(0) + kFloorVertexOffset, n), n,
                            kVec3Count, matrix(1));
    }
}
/** Transforms the vertices of a level glass pane by a matrix. */
void Call::bgGlassTransform() {
    auto n = word(arg(0) + kGlassCountOffset);
    if (n) {
        dfs_transformPoints(*memory<float[kGlassVertexFloats]>(arg(0) + kGlassVertexOffset, n), n,
                            kGlassVertexFloats, matrix(1));
    }
}
/** Transforms a level wall by a matrix and a height. */
void Call::bgWallTransform() {
    dfs_transformWall(memory<SceneWall>(arg(0) + kWallBodyOffset), matrix(2),
                      *memory<float>(arg(1) + kWallHeightOffset));
}
/** Rotates the bounds of a room by its rotation. */
void Call::bgRoombbTransform() {
    dfs_rotateBounds(memory<SceneBounds>(arg(0)),
                     memory<float>(arg(1) + kRoomBoundsOffset, kVec3Count),
                     word(arg(1) + kRoomRotationOffset));
}
/** Transforms the points and the normal of a level portal. */
void Call::bgPortalTransform() {
    const int n = *memory<int16_t>(arg(0) + kPortalCountOffset);
    if (n > 0) {
        const auto count = static_cast<uint32_t>(n);
        dfs_transformPoints(memory<float>(arg(0) + kPortalPointsOffset, kVec3Count * count), count,
                            kVec3Count, matrix(1));
    }
    util_matrixVecRot(matrix(1), memory<float>(arg(0) + kPortalNormalOffset, kVec3Count));
}
/** Builds the floor and wall bounding boxes of every room. */
void Call::bgRoomInitBB() {
    const uint32_t n = word(globals.bgNumRooms);
    for (uint32_t i = 1; i <= n; i++) {
        auto room = memory<WorldRoom>(word(globals.levelrooms) + i * kWorldRoomBytes);
        auto boxes = memory<SceneBounds>(word(globals.roombb) + i * kRoomBoxBytes, 2);
        dfs_initBounds(boxes, FLT_MAX);
        dfs_initBounds(boxes + 1, FLT_MAX);
        for (auto p = room->resources[2];; p += kWordBytes) {
            const auto floor = word(p);
            if (!floor) {
                break;
            }
            auto count = word(floor);
            auto vertices = memory<float[kVec3Count]>(floor + kFloorVertexOffset, count);
            if (count) {
                dfs_extendBounds(boxes, *vertices, count);
            }
        }
        for (auto p = room->resources[kWallsResource];; p += kWordBytes) {
            const auto wall = word(p);
            if (!wall) {
                break;
            }
            dfs_wallBounds(boxes + 1, memory<SceneWall>(wall + kWordBytes));
        }
    }
}
/** Builds the bounding box of every portal. */
void Call::bgPortalInitBB() {
    const uint32_t n = word(globals.bgNumPortals);
    for (uint32_t i = 1; i <= n; i++) {
        auto portal = word(word(globals.levelportals) + i * kWordBytes);
        auto box = memory<SceneBounds>(word(globals.portaldata) + i * kPortalBoxBytes);
        dfs_initBounds(box, FLT_MAX);
        const int count = *memory<int16_t>(portal + kPortalCountOffset);
        if (count > 0) {
            const auto points = static_cast<uint32_t>(count);
            dfs_extendBounds(box, memory<float>(portal + kPortalPointsOffset, kVec3Count * points),
                             points);
        }
    }
}
/** Offsets the portal numbers of a tile by the tile base. */
void Call::bgTileSetPortalNums() {
    const uint32_t n = word(arg(0) + kTileRoomCountOffset);
    for (uint32_t i = 1; i <= n; i++) {
        auto p = word(word(arg(0)) + i * kWorldRoomBytes + kWordBytes);
        const int32_t signedCount = sword(p);
        if (signedCount <= 0) {
            continue;
        }
        const auto count = static_cast<uint32_t>(signedCount);
        auto list = memory<uint32_t>(p + kWordBytes, count);
        for (uint32_t j = 0; j < count; j++) {
            list[j] += word(arg(0) + kTilePortalBaseOffset);
        }
    }
}

/** Stands in for the restart entry of the background lights, which only returns. */
void Call::bglightRestart() {}
/** Clears the count of background lights. */
void Call::bglightReset() {
    *memory<int32_t>(globals.numbglights) = 0;
}
/** Adds the lights of every part of a model to the background light list. */
void Call::bglightAdd() {
    auto model = word(arg(0));
    auto &count = *memory<int32_t>(globals.numbglights);
    for (auto part = model - word(model) * kPartBytes; part < model && count < kBgLightLimit;
         part += kPartBytes) {
        // The light count is a signed byte. Widen it from its unsigned bit pattern.
        const int raw = *memory<uint8_t>(part + kPartLightCountOffset);
        const int n = raw >= kByteSignLimit ? raw - kByteRange : raw;
        if (n > 0) {
            dfs_addLights(memory<uint32_t>(globals.bglights +
                                               static_cast<uint32_t>(count) * kWordBytesUnsigned,
                                           static_cast<uint32_t>(n)),
                          &count, word(part + kPartLightListOffset), n);
        }
    }
}
/** Computes the bounding box of one chunk of an object from its vertex packets. */
void Call::obCalcChunkBounds() {
    auto packet = word(arg(0)) + kPacketBytes * word(arg(1) + kWordBytes);
    auto vertices =
        word(arg(0) + kWordBytes) + kVertexBytes * word(arg(1) + kChunkVertexIndexOffset);
    SceneBounds box;
    dfs_initBounds(&box, kBoundsInfinity);
    for (;; packet += kPacketBytes) {
        auto flags = word(packet);
        auto count = flags & kPacketCountMask;
        if (count) {
            dfs_extendBounds(&box, memory<float>(vertices, kVec3Count * count), count);
        }
        vertices += kVertexBytes * count;
        if (flags & kPacketLastFlag) {
            break;
        }
    }
    *memory<SceneBounds>(arg(2)) = box;
}
/** Relocates the texture info entries that carry the relocation flag. */
void Call::texinfoRelocate() {
    for (auto p = arg(0); word(p) != UINT32_MAX; p += kTexinfoBytes) {
        if (word(p + kTexinfoFlagsOffset) & kTexinfoRelocateFlag) {
            *memory<uint32_t>(p) += arg(1);
        }
    }
}

/** Finds the key frames around the current frame of an animation. */
void Call::getKeyFrames() {
    auto a = word(globals.pAnimations + kWordBytes * word(arg(1)));
    const int n = static_cast<int>(word(a + kWordBytes));
    float frame = *memory<float>(arg(1) + kWordBytes), end = *memory<float>(a + kAnimEndOffset);
    auto keys = frame != 0.0f && frame != end && n > 1
                    ? memory<int32_t>(word(a + kAnimKeysOffset), static_cast<uint32_t>(n - 1))
                    : nullptr;
    const KeyFrameQuery query = {frame, end, keys, n};
    dfs_keyFrames(&query, memory<int>(arg(2)), memory<int>(arg(kArg3)));
}
/** Fills in the matrices of the parts that join two animated parts. */
void Call::fillets(uint32_t index, bool translation) {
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
/** Multiplies one part matrix by its parent and walks the child parts. */
void Call::calGlobalMatricesNode(uint32_t parts, uint32_t matrices, int32_t idx, int32_t parent) {
    auto part =
        memory<int8_t>(parts + kPartBytesUnsigned * static_cast<uint32_t>(idx), kPartHeaderBytes);
    const int32_t origparent = parent;
    if (part[0] == 0) {
        if (parent >= 0) {
            const int8_t par_mtx =
                *memory<int8_t>(parts + kPartBytesUnsigned * static_cast<uint32_t>(parent) + 1);
            float *dst =
                memory<float>(matrices + kMatrixBytesUnsigned * static_cast<uint32_t>(part[1]),
                              kMatrixFloatCount);
            const float *m =
                memory<float>(matrices + kMatrixBytesUnsigned * static_cast<uint32_t>(par_mtx),
                              kMatrixFloatCount);
            const __m128 m0 = _mm_loadu_ps(m + 0);
            const __m128 m1 = _mm_loadu_ps(m + kVec4Count);
            const __m128 m2 = _mm_loadu_ps(m + kMatrixRow2Offset);
            const __m128 m3 = _mm_loadu_ps(m + kMatrixRow3Offset);
            for (int i = 0; i < kVec4Count; ++i) {
                float *const rowAt = dst + static_cast<ptrdiff_t>(i) * kVec4Count;
                const __m128 row = _mm_loadu_ps(rowAt);
                __m128 acc = _mm_mul_ps(m0, _mm_shuffle_ps(row, row, _MM_SHUFFLE(0, 0, 0, 0)));
                acc = _mm_add_ps(acc,
                                 _mm_mul_ps(m1, _mm_shuffle_ps(row, row, _MM_SHUFFLE(1, 1, 1, 1))));
                acc = _mm_add_ps(acc,
                                 _mm_mul_ps(m2, _mm_shuffle_ps(row, row, _MM_SHUFFLE(2, 2, 2, 2))));
                acc = _mm_add_ps(
                    acc, _mm_mul_ps(m3, _mm_shuffle_ps(row, row,
                                                       _MM_SHUFFLE(kLaneW, kVec3Count, kVec3Count,
                                                                   kVec3Count))));
                _mm_storeu_ps(rowAt, acc);
            }
        }
        parent = idx;
    }
    if (part[kPartLeftChild] >= 0 && part[0] != kPartLeafKind) {
        calGlobalMatricesNode(parts, matrices, part[kPartLeftChild], parent);
    }
    if (part[kPartRightChild] >= 0) {
        calGlobalMatricesNode(parts, matrices, part[kPartRightChild], origparent);
    }
}
/** Computes the global matrices of a model from its part tree. */
void Call::calGlobalMatrices() {
    auto model = word(arg(0));
    auto parts = model - kPartBytesUnsigned * word(model);
    calGlobalMatricesNode(parts, arg(1), static_cast<int32_t>(arg(2)),
                          static_cast<int32_t>(arg(kArg3)));
}
/** Fills in the joint matrices of both halves of a part. */
void Call::calDoubleFillets() {
    fillets(arg(1), false);
}
/** Fills in the joint translations of both halves of a part. */
void Call::calDoubleFilletTrans() {
    fillets(arg(1), true);
}
