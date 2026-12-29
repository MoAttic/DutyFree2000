// SPDX-License-Identifier: GPL-3.0-or-later
// A made up game for the thread tests: a guest program of real MIPS code and the GS packets it
// sends. In every field the main thread mixes the pads, sends one of a few scenes over the GIF
// DMA channel, reads pixels back now and then, computes for a while and waits for the vertical
// blank.
#pragma once
#include "fakes/guest_program.h"
#include "gs/gs_state.h"
#include <cassert>
#include <cstdint>
#include <cstring>
#include <vector>

namespace dfs::test {
/** The size of the picture, how much a field draws and how long the guest computes in it. */
struct SceneLoad {
    int width = 320, height = 224;
    /** Triangles and textured sprites of a field, one of each in turn. */
    U shapes = 200;
    /** The side of a shape in pixels. */
    U side = 48;
    /** Rounds of guest arithmetic in a field, at least one. */
    U rounds = 2000;
};

/** The scenes the main thread goes through, and where they and the pixels read back lie. */
constexpr U kSceneCount = 16, kSceneShift = 18, kSceneBase = 0x1200000, kReadBack = 0x1700000;
/** The scene whose field reads pixels back, and the square it reads. */
constexpr U kReadScene = 7, kReadSide = 32, kReadQuads = kReadSide * kReadSide / 4;
/** Where the guest counts its fields and keeps its arithmetic. */
constexpr U kFieldCount = 0x920, kArithmetic = 0x924;
/** Where the display registers of the two picture buffers lie. */
constexpr U kDisplayTable = 0x930;

/** Builds one packet stream of A+D register writes and images. */
class PacketBuilder {
  public:
    /** Opens a run of register writes. */
    void registers() {
        close();
        tag_ = words_.size();
        words_.insert(words_.end(), {0, 0xE});
    }
    /** Writes one register. */
    void put(int id, uint64_t value) {
        words_.insert(words_.end(), {value, static_cast<uint64_t>(id)});
    }
    /** Sends pixels to the open image move. The count is a whole number of quadwords. */
    void image(const std::vector<uint32_t> &pixels) {
        close();
        words_.insert(words_.end(), {uint64_t{2} << 58 | kEnd | pixels.size() / 4, 0});
        const size_t at = words_.size();
        words_.resize(at + pixels.size() / 2);
        std::memcpy(words_.data() + at, pixels.data(), pixels.size() * sizeof(uint32_t));
    }
    /** The finished stream. */
    const std::vector<uint64_t> &words() {
        close();
        return words_;
    }

  private:
    static constexpr uint64_t kEnd = 0x8000;
    static constexpr size_t kNone = SIZE_MAX;

    /** Writes the count of the open run into its tag. */
    void close() {
        if (tag_ != kNone) {
            const uint64_t writes = (words_.size() - tag_) / 2 - 1;
            assert(writes > 0 && writes < kEnd);
            words_[tag_] = uint64_t{1} << 60 | kEnd | writes;
            tag_ = kNone;
        }
    }

    std::vector<uint64_t> words_;
    size_t tag_ = kNone;
};

/** Packs a position in pixels with its depth. */
constexpr uint64_t gs_point(U x, U y, U z) {
    return static_cast<uint64_t>(x * 16) | static_cast<uint64_t>(y * 16) << 16 |
           static_cast<uint64_t>(z) << 32;
}
/** Packs a texel position. */
constexpr uint64_t gs_texel(U u, U v) {
    return static_cast<uint64_t>(u * 16) | static_cast<uint64_t>(v * 16) << 16;
}

/** The side of the texture each scene uploads and where it lies, in blocks of local memory. */
constexpr U kTextureSide = 64, kTextureBlock = 0x3500;
/** The page of local memory where a scene draws. The scenes take turns with two buffers, so the one
 *  on screen is never drawn into. */
constexpr U picture_page(const SceneLoad &load, U scene) {
    constexpr U kPageWidth = 64, kPageHeight = 32;
    const U rows = (static_cast<U>(load.height) + kPageHeight - 1) / kPageHeight;
    return scene % 2 * (static_cast<U>(load.width) / kPageWidth) * rows;
}
/** A repeatable number for shape i of a scene, below the limit. */
constexpr U scattered(U scene, U i, U salt, U limit) {
    U value = (scene + 1) * 2654435761u ^ (i + 7) * 40503u ^ salt * 2246822519u;
    value ^= value >> 15;
    value *= 2246822519u;
    value ^= value >> 13;
    return value % limit;
}

/** Uploads the texture of a scene. */
inline void add_texture(PacketBuilder &out, U scene) {
    out.registers();
    out.put(R_BITBLTBUF, uint64_t{kTextureBlock} << 32 | uint64_t{1} << 48);
    out.put(R_TRXPOS, 0);
    out.put(R_TRXREG, kTextureSide | uint64_t{kTextureSide} << 32);
    out.put(R_TRXDIR, 0);
    std::vector<uint32_t> pixels(size_t{kTextureSide} * kTextureSide);
    for (U i = 0; i < pixels.size(); ++i) {
        pixels[i] = 0x80000000u | (i * 5 + scene * 977) * 4099 % 0xFFFFFF;
    }
    out.image(pixels);
}

/** Clears the picture and its depth and sets the state of the shapes. */
inline void add_clear(PacketBuilder &out, const SceneLoad &load, U scene) {
    constexpr uint64_t kDepthPage = 0x118, kAlways = 1, kGreaterEqual = 2;
    const auto right = static_cast<U>(load.width), bottom = static_cast<U>(load.height);
    out.registers();
    out.put(R_FRAME_1, picture_page(load, scene) | static_cast<uint64_t>(right / 64) << 16);
    out.put(R_ZBUF_1, kDepthPage);
    out.put(R_XYOFFSET_1, 0);
    out.put(R_SCISSOR_1, uint64_t{right - 1} << 16 | uint64_t{bottom - 1} << 48);
    out.put(R_COLCLAMP, 1);
    out.put(R_PRMODECONT, 1);
    out.put(R_TEST_1, 1 << 16 | kAlways << 17);
    out.put(R_PRIM, 6);
    out.put(R_RGBAQ, 0x80402010);
    out.put(R_XYZ2, gs_point(0, 0, 0));
    out.put(R_XYZ2, gs_point(right, bottom, 0));
    out.put(R_TEST_1, 1 << 16 | kGreaterEqual << 17);
    // The source over the destination by the source alpha.
    out.put(R_ALPHA_1, 1 << 2 | 1 << 6);
    out.put(R_TEX0_1, kTextureBlock | 1 << 14 | 6 << 26 | uint64_t{6} << 30 | uint64_t{1} << 34);
    out.put(R_TEX1_1, 0);
}

/** Adds one shaded triangle or one blended sprite with the texture. */
inline void add_shape(PacketBuilder &out, const SceneLoad &load, U scene, U i) {
    constexpr U kDepths = 1u << 24;
    const U side = load.side;
    const U x = scattered(scene, i, 1, static_cast<U>(load.width) - side);
    const U y = scattered(scene, i, 2, static_cast<U>(load.height) - side);
    const U z = scattered(scene, i, 3, kDepths);
    const U color = 0x40000000u | scattered(scene, i, 4, 0x808080);
    if (i % 2 == 0) {
        out.put(R_PRIM, 3 | 1 << 3);
        out.put(R_RGBAQ, color);
        out.put(R_XYZ2, gs_point(x, y, z));
        out.put(R_RGBAQ, color ^ 0x404040);
        out.put(R_XYZ2, gs_point(x + side, y + side / 3, z / 2));
        out.put(R_RGBAQ, color ^ 0x007F00);
        out.put(R_XYZ2, gs_point(x + side / 2, y + side, z));
        return;
    }
    out.put(R_PRIM, 6 | 1 << 4 | 1 << 6 | 1 << 8);
    out.put(R_RGBAQ, color);
    out.put(R_UV, gs_texel(0, 0));
    out.put(R_XYZ2, gs_point(x, y, z));
    out.put(R_UV, gs_texel(kTextureSide, kTextureSide));
    out.put(R_XYZ2, gs_point(x + side, y + side, z));
}

/** Ends a scene with a move of pixels to the guest, or with as many writes that do nothing. */
inline void add_read(PacketBuilder &out, const SceneLoad &load, bool reads) {
    if (!reads) {
        for (int i = 0; i < 4; ++i) {
            out.put(R_TEXFLUSH, 0);
        }
        return;
    }
    constexpr U kBlocksPerPage = 32;
    out.put(R_BITBLTBUF, picture_page(load, kReadScene) * kBlocksPerPage |
                             static_cast<uint64_t>(load.width / 64) << 16);
    out.put(R_TRXPOS, 16 | uint64_t{16} << 16);
    out.put(R_TRXREG, kReadSide | uint64_t{kReadSide} << 32);
    out.put(R_TRXDIR, 1);
}

/** Lays every scene into guest memory and returns the quadwords of each, which are alike. */
inline U lay_scenes(uint8_t *ram, const SceneLoad &load) {
    size_t bytes = 0;
    for (U scene = 0; scene < kSceneCount; ++scene) {
        PacketBuilder out;
        add_texture(out, scene);
        add_clear(out, load, scene);
        for (U i = 0; i < load.shapes; ++i) {
            add_shape(out, load, scene, i);
        }
        add_read(out, load, scene == kReadScene);
        const std::vector<uint64_t> &words = out.words();
        assert(scene == 0 || bytes == words.size() * sizeof(uint64_t));
        bytes = words.size() * sizeof(uint64_t);
        assert(bytes <= 1u << kSceneShift);
        std::memcpy(ram + kSceneBase + (scene << kSceneShift), words.data(), bytes);
    }
    return static_cast<U>(bytes / 16);
}

/** Registers of the main thread beside those of guest_program.h. */
constexpr U t3 = 11, t4 = 12, t5 = 13, s1 = 17;
constexpr U lui(U t, U high) {
    return immediate(15, 0, t, high);
}
constexpr U ori(U t, U s, U low) {
    return immediate(13, s, t, low);
}
constexpr U addiu(U t, U s, U value) {
    return immediate(9, s, t, value);
}
constexpr U andi(U t, U s, U mask) {
    return immediate(12, s, t, mask);
}
/** Branches over a number of instructions when two registers differ. */
constexpr U bne(U s, U t, U instructions) {
    return immediate(5, s, t, instructions);
}
/** Stores into a register of the DMA window, whose upper half t5 holds. */
constexpr U dma(U t, U address) {
    return immediate(43, t5, t, address - 0x10010000u);
}

/** The DMA channels a scene goes out and its pixels come back over: control, address and count. */
constexpr U kGifControl = 0x1000A000, kVifControl = 0x10009000, kDmaAddress = 0x10,
            kDmaCount = 0x20;

/** Appends a list of instructions. */
inline void append(std::vector<U> &code, std::initializer_list<U> more) {
    code.insert(code.end(), more);
}

/** The part of a field that sends the scene and reads pixels back in one of them. */
inline void add_transfers(std::vector<U> &code, U quads) {
    append(code, {andi(t3, s1, kSceneCount - 1), shift_left(t4, t3, kSceneShift),
                  lui(t0, kSceneBase >> 16), addu(t4, t4, t0), lui(t5, 0x1001),
                  dma(t4, kGifControl + kDmaAddress), li(t0, quads),
                  dma(t0, kGifControl + kDmaCount), li(t0, 0x101), dma(t0, kGifControl)});
    // The buffer of this scene is on screen from the next field on.
    append(code, {andi(t4, s1, 1), shift_left(t4, t4, 2), immediate(35, t4, t0, kDisplayTable),
                  lui(t4, 0x1200), immediate(43, t4, t0, 0x90)});
    append(code, {li(t0, kReadScene), bne(t3, t0, 7), kNop, lui(t4, kReadBack >> 16),
                  dma(t4, kVifControl + kDmaAddress), li(t0, kReadQuads),
                  dma(t0, kVifControl + kDmaCount), li(t0, 0x100), dma(t0, kVifControl)});
}

/** The arithmetic of a field. */
inline void add_arithmetic(std::vector<U> &code, U rounds) {
    append(code, {lui(t3, rounds >> 16), ori(t3, t3, rounds & 0xFFFF), lw(t0, kArithmetic)});
    const size_t loop = code.size();
    append(code, {addu(s0, s0, t0), exclusive_or(t0, t0, s0), shift_left(t1, t0, 7),
                  addu(t0, t0, t1), sw(t0, kArithmetic), addiu(t3, t3, 0xFFFF)});
    const auto back = static_cast<U>(static_cast<int>(loop) - static_cast<int>(code.size()) - 1);
    append(code, {bne(t3, zero, back), kNop});
}

/** Lays the program and its scenes into memory. The worker thread and the handler are the ones of
 *  guest_program.h. */
inline void load_scene_program(uint8_t *ram, const SceneLoad &load) {
    assert(load.width % 64 == 0 && load.rounds > 0);
    load_program(ram, true);
    const U quads = lay_scenes(ram, load);
    for (const U scene : {0u, 1u}) {
        put(ram, kDisplayTable + scene * 4,
            picture_page(load, scene) | static_cast<U>(load.width / 64) << 9);
    }
    assert(quads < 0x8000);
    // The start of the program of guest_program.h makes the semaphore, the worker and the handler.
    constexpr size_t kStartWords = 20;
    std::vector<U> main(kStartWords);
    std::memcpy(main.data(), ram + kBase, kStartWords * sizeof(U));
    append(main, {li(s1, 0)});
    const size_t loop = main.size();
    append(main,
           {lw(t0, kPadBuffer), addu(s0, s0, t0), lw(t1, kSecondPad), exclusive_or(s0, s0, t1)});
    add_transfers(main, quads);
    add_arithmetic(main, load.rounds);
    append(main, {sw(s0, kMixed), addiu(s1, s1, 1), sw(s1, kFieldCount), li(v1, kWait), li(a0, 1),
                  kSyscall});
    assert((main.size() + 2) * sizeof(U) <= kWorker - kBase);
    assemble(ram, kBase, main, loop);
}
} // namespace dfs::test
