// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_native.h"
#include "g_scene.h"
#include <cfloat>

void Call::bgVolumeTransform() {
    auto m = matrix(2);
    util_matrixVecMul(m, memory<float>(arg(0) + 8, 3));
    util_matrixVecRot(m, memory<float>(arg(0) + 20, 3));
    auto &angle = *memory<float>(arg(0) + 36);
    angle += *memory<float>(globals.tilerotang + 4 * word(arg(1) + 16));
    if (angle >= 360)
        angle -= 360;
}
void Call::bgFloorTransform() {
    auto n = word(arg(0));
    if (n)
        dfs_transformPoints(*memory<float[3]>(arg(0) + 8, n), n, 3, matrix(1));
}
void Call::bgGlassTransform() {
    auto n = word(arg(0) + 12);
    if (n)
        dfs_transformPoints(*memory<float[10]>(arg(0) + 16, n), n, 10, matrix(1));
}
void Call::bgWallTransform() {
    dfs_transformWall(memory<SceneWall>(arg(0) + 4), matrix(2), *memory<float>(arg(1) + 8));
}
void Call::bgRoombbTransform() {
    dfs_rotateBounds(memory<SceneBounds>(arg(0)), memory<float>(arg(1) + 4, 3), word(arg(1) + 16));
}
void Call::bgPortalTransform() {
    int n = *memory<int16_t>(arg(0) + 20);
    if (n > 0)
        dfs_transformPoints(memory<float>(arg(0) + 24, 3 * n), n, 3, matrix(1));
    util_matrixVecRot(matrix(1), memory<float>(arg(0) + 8, 3));
}
void Call::bgRoomInitBB() {
    int n = word(globals.bgNumRooms);
    for (int i = 1; i <= n; i++) {
        auto room = memory<WorldRoom>(word(globals.levelrooms) + i * sizeof(WorldRoom));
        auto boxes = memory<SceneBounds>(word(globals.roombb) + i * 48, 2);
        dfs_initBounds(boxes, FLT_MAX);
        dfs_initBounds(boxes + 1, FLT_MAX);
        for (auto p = room->resources[2]; auto floor = word(p); p += 4) {
            auto count = word(floor);
            auto vertices = memory<float[3]>(floor + 8, count);
            if (count)
                dfs_extendBounds(boxes, *vertices, count);
        }
        for (auto p = room->resources[3]; auto wall = word(p); p += 4)
            dfs_wallBounds(boxes + 1, memory<SceneWall>(wall + 4));
    }
}
void Call::bgPortalInitBB() {
    int n = word(globals.bgNumPortals);
    for (int i = 1; i <= n; i++) {
        auto portal = word(word(globals.levelportals) + i * 4);
        auto box = memory<SceneBounds>(word(globals.portaldata) + i * 48);
        dfs_initBounds(box, FLT_MAX);
        int count = *memory<int16_t>(portal + 20);
        if (count > 0)
            dfs_extendBounds(box, memory<float>(portal + 24, 3 * count), count);
    }
}
void Call::bgTileSetPortalNums() {
    int n = word(arg(0) + 16);
    for (int i = 1; i <= n; i++) {
        auto p = word(word(arg(0)) + i * sizeof(WorldRoom) + 4);
        int count = word(p);
        if (count <= 0)
            continue;
        auto list = memory<uint32_t>(p + 4, count);
        for (int j = 0; j < count; j++)
            list[j] += word(arg(0) + 36);
    }
}

// The restart entry is a leaf return. Reset owns the count.
void Call::bglightRestart() {}
void Call::bglightReset() {
    *memory<int32_t>(globals.numbglights) = 0;
}
void Call::bglightAdd() {
    auto model = word(arg(0));
    auto &count = *memory<int32_t>(globals.numbglights);
    for (auto part = model - word(model) * 80; part < model && count < 300; part += 80) {
        int n = *memory<int8_t>(part + 6);
        if (n > 0)
            dfs_addLights(memory<uint32_t>(globals.bglights + count * 4u, n), &count,
                          word(part + 16), n);
    }
}
void Call::obCalcChunkBounds() {
    auto packet = word(arg(0)) + 16 * word(arg(1) + 4);
    auto vertices = word(arg(0) + 4) + 12 * word(arg(1) + 12);
    SceneBounds box;
    dfs_initBounds(&box, 1e30f);
    for (;; packet += 16) {
        auto flags = word(packet);
        auto count = flags & 0x7fff;
        if (count)
            dfs_extendBounds(&box, memory<float>(vertices, 3 * count), count);
        vertices += 12 * count;
        if (flags & 0x8000)
            break;
    }
    *memory<SceneBounds>(arg(2)) = box;
}
void Call::texinfoRelocate() {
    for (auto p = arg(0); word(p) != UINT32_MAX; p += 16)
        if (word(p + 12) & 0x10000000)
            *memory<uint32_t>(p) += arg(1);
}

void Call::getKeyFrames() {
    auto a = word(globals.pAnimations + 4 * word(arg(1)));
    int n = word(a + 4);
    float frame = *memory<float>(arg(1) + 4), end = *memory<float>(a + 16);
    auto keys = frame && frame != end && n > 1 ? memory<int32_t>(word(a + 20), n - 1) : nullptr;
    dfs_keyFrames(frame, end, keys, n, memory<int>(arg(2)), memory<int>(arg(3)));
}
void Call::fillets(uint32_t index, bool translation) {
    auto model = word(arg(0));
    auto parts = model - 80 * word(model);
    auto part = memory<int8_t>(parts + 80 * index, 5);
    if (part[0] == 2) {
        auto matrices = word(arg(0) + 4);
        auto child = *memory<int8_t>(parts + 80 * part[3] + 1);
        auto dst = memory<Row>(matrices + 64 * part[1], 4);
        auto src = memory<Row>(matrices + 64 * child, 4);
        if (translation)
            std::memmove(dst[3], src[3], 3 * sizeof(float));
        else
            util_calInbetweenMatrix(src, dst);
    }
    if (part[3] >= 0 && part[0] != 3)
        fillets(part[3], translation);
    if (part[4] >= 0)
        fillets(part[4], translation);
}
void Call::calGlobalMatricesNode(uint32_t parts, uint32_t matrices, int32_t idx, int32_t parent) {
    auto part = memory<int8_t>(parts + 80u * static_cast<uint32_t>(idx), 5);
    const int32_t origparent = parent;
    if (part[0] == 0) {
        if (parent >= 0) {
            const int8_t par_mtx = *memory<int8_t>(parts + 80u * static_cast<uint32_t>(parent) + 1);
            float *dst = memory<float>(matrices + 64u * static_cast<uint32_t>(part[1]), 16);
            const float *m = memory<float>(matrices + 64u * static_cast<uint32_t>(par_mtx), 16);
            const __m128 m0 = _mm_loadu_ps(m + 0);
            const __m128 m1 = _mm_loadu_ps(m + 4);
            const __m128 m2 = _mm_loadu_ps(m + 8);
            const __m128 m3 = _mm_loadu_ps(m + 12);
            for (int i = 0; i < 4; ++i) {
                const __m128 row = _mm_loadu_ps(dst + i * 4);
                __m128 acc = _mm_mul_ps(m0, _mm_shuffle_ps(row, row, _MM_SHUFFLE(0, 0, 0, 0)));
                acc = _mm_add_ps(acc,
                                 _mm_mul_ps(m1, _mm_shuffle_ps(row, row, _MM_SHUFFLE(1, 1, 1, 1))));
                acc = _mm_add_ps(acc,
                                 _mm_mul_ps(m2, _mm_shuffle_ps(row, row, _MM_SHUFFLE(2, 2, 2, 2))));
                acc = _mm_add_ps(acc,
                                 _mm_mul_ps(m3, _mm_shuffle_ps(row, row, _MM_SHUFFLE(3, 3, 3, 3))));
                _mm_storeu_ps(dst + i * 4, acc);
            }
        }
        parent = idx;
    }
    if (part[3] >= 0 && part[0] != 3)
        calGlobalMatricesNode(parts, matrices, part[3], parent);
    if (part[4] >= 0)
        calGlobalMatricesNode(parts, matrices, part[4], origparent);
}
void Call::calGlobalMatrices() {
    auto model = word(arg(0));
    auto parts = model - 80u * word(model);
    calGlobalMatricesNode(parts, arg(1), static_cast<int32_t>(arg(2)),
                          static_cast<int32_t>(arg(3)));
}
void Call::calDoubleFillets() {
    fillets(arg(1), false);
}
void Call::calDoubleFilletTrans() {
    fillets(arg(1), true);
}
