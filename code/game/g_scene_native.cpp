// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_native.h"
extern "C" {
#include "g_scene.h"
}
#include <cfloat>

/** Named numbers of the scene routines: record offsets, strides, masks and part layout. */
namespace {
constexpr int kBgLightLimit = 300;
constexpr int kByteRange = 256;
constexpr int kByteSignLimit = 128;
constexpr int kFloorVertexOffset = 8;
constexpr int kLaneW = 3;
constexpr int kMatrixBytes = 64;
constexpr uint32_t kMatrixBytesUnsigned = 64u;
constexpr int kMatrixFloatCount = 16;
constexpr int kMatrixRow2Offset = 8;
constexpr int kMatrixRow3Offset = 12;
constexpr int kPartBytes = 80;
constexpr uint32_t kPartBytesUnsigned = 80u;
constexpr int kPartHeaderBytes = 5;
constexpr int kPartLeafKind = 3;
constexpr int kPartLeftChild = 3;
constexpr int kPartLightCountOffset = 6;
constexpr int kPartLightListOffset = 16;
constexpr int kPartRightChild = 4;
constexpr int kPortalBoxBytes = 48;
constexpr int kRoomBoxBytes = 48;
constexpr int kTexinfoBytes = 16;
constexpr int kTexinfoFlagsOffset = 12;
constexpr int kTexinfoRelocateFlag = 0x10000000;
constexpr int kTilePortalBaseOffset = 36;
constexpr int kTileRoomCountOffset = 16;
constexpr int kTranslationRow = 3;
constexpr int kWallsResource = 3;
constexpr uint32_t kWordBytesUnsigned = 4u;
} // namespace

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
/** Relocates the texture info entries that carry the relocation flag. */
void Call::texinfoRelocate() {
    for (auto p = arg(0); word(p) != UINT32_MAX; p += kTexinfoBytes) {
        if (word(p + kTexinfoFlagsOffset) & kTexinfoRelocateFlag) {
            *memory<uint32_t>(p) += arg(1);
        }
    }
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
/** Fills in the joint matrices of both halves of a part. */
void Call::calDoubleFillets() {
    fillets(arg(1), false);
}
/** Fills in the joint translations of both halves of a part. */
void Call::calDoubleFilletTrans() {
    fillets(arg(1), true);
}
