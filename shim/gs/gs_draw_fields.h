// SPDX-License-Identifier: GPL-3.0-or-later
// The named bit fields of the GS registers the drawing decode reads, and the named sizes and masks
// it shares. Internal to shim/gs.
#pragma once
#include <cstdint>

namespace dfs::gs_draw {
/** Places a bit field inside a 64 bit register: the shift of its lowest bit and its width. */
struct Field {
    int shift;
    int width;
};

/** Reads the bits of one field out of a register value. */
constexpr uint64_t field_of(uint64_t v, Field f) {
    return (v >> f.shift) & ((1ull << f.width) - 1);
}

// Sizes of the decode state.
inline constexpr int kPrimTypes = 8;
inline constexpr int kMaxVertices = 3;
inline constexpr int kClutEntries = 256;
inline constexpr int kClut4Entries = 16;
inline constexpr int kFbpPages = 512;
inline constexpr int kMipLevels = 7;
inline constexpr int kIndexedBitsMax = 8;
inline constexpr int kWordBits = 32;

// Masks and shifts of the pixel and address words.
inline constexpr uint32_t kRgbMask = 0xFFFFFF;
inline constexpr uint32_t kOpaqueAlpha = 0x80000000u;
inline constexpr uint32_t kByteMask = 0xFF;
inline constexpr uint32_t kNarrowMask = 31;
inline constexpr uint32_t kTbpMask = 0x3FFF;
inline constexpr uint32_t kVramWordMask = 0xFFFFFu;
inline constexpr int kGreenShift = 8;
inline constexpr int kBlueShift = 16;
inline constexpr int kAlphaShift = 24;
inline constexpr int kAlphaTopBit = 31;
inline constexpr int kExpandShift = 3;
inline constexpr int kNarrowGreenShift = 5;
inline constexpr int kNarrowBlueShift = 10;
inline constexpr int kNarrowAlphaShift = 15;
inline constexpr int kPsmDepthBits = 0x30;
inline constexpr int kHalfPixelFrac = 8;

// PRIM.
inline constexpr Field kPrimType = {0, 3};
inline constexpr Field kPrimContext = {9, 1};

// XYOFFSET, XYZ, RGBA, UV and ST.
inline constexpr Field kOffsetX = {0, 16};
inline constexpr Field kOffsetY = {32, 16};
inline constexpr Field kOffsetYFrac = {32, 4};
inline constexpr Field kVertexX = {0, 16};
inline constexpr Field kVertexY = {16, 16};
inline constexpr Field kVertexZ = {32, 32};
inline constexpr Field kVertexZf = {32, 24};
inline constexpr Field kColorR = {0, 8};
inline constexpr Field kColorG = {8, 8};
inline constexpr Field kColorB = {16, 8};
inline constexpr Field kColorA = {24, 8};
inline constexpr Field kColorQ = {32, 32};
inline constexpr Field kUvU = {0, 14};
inline constexpr Field kUvV = {16, 14};
inline constexpr Field kStS = {0, 32};
inline constexpr Field kStT = {32, 32};

// TEX0.
inline constexpr Field kTex0Tbp = {0, 14};
inline constexpr Field kTex0Tbw = {14, 6};
inline constexpr Field kTex0Psm = {20, 6};
inline constexpr Field kTex0Tw = {26, 4};
inline constexpr Field kTex0Th = {30, 4};
inline constexpr Field kTex0Tcc = {34, 1};
inline constexpr Field kTex0Tfx = {35, 2};
inline constexpr Field kTex0Cbp = {37, 14};
inline constexpr Field kTex0Cpsm = {51, 4};
inline constexpr Field kTex0Csm = {55, 1};
inline constexpr Field kTex0Csa = {56, 4};
inline constexpr Field kTex0Cld = {61, 3};

// TEX1, CLAMP, TEXA and TEXCLUT.
inline constexpr Field kTex1Mtba = {9, 1};
inline constexpr Field kTex1MaxLevel = {2, 3};
inline constexpr Field kTex1MagLinear = {5, 1};
inline constexpr Field kTex1MinFilter = {6, 3};
inline constexpr Field kTex1LodBias = {32, 12};
inline constexpr Field kClampWms = {0, 2};
inline constexpr Field kClampWmt = {2, 2};
inline constexpr Field kClampMinU = {4, 10};
inline constexpr Field kClampMaxU = {14, 10};
inline constexpr Field kClampMinV = {24, 10};
inline constexpr Field kClampMaxV = {34, 10};
inline constexpr Field kTexaTa0 = {0, 8};
inline constexpr Field kTexaAem = {15, 1};
inline constexpr Field kTexaTa1 = {32, 8};
inline constexpr Field kTexclutAll = {0, 22};
inline constexpr Field kTexclutCbw = {0, 6};
inline constexpr Field kTexclutCou = {6, 6};
inline constexpr Field kTexclutCov = {12, 10};

// FRAME, ZBUF, SCISSOR, TEST, ALPHA and FOGCOL.
inline constexpr Field kFrameFbp = {0, 9};
inline constexpr Field kFrameFbw = {16, 6};
inline constexpr Field kFramePsm = {24, 6};
inline constexpr Field kFrameMask = {32, 32};
inline constexpr Field kZbufZbp = {0, 9};
inline constexpr Field kZbufPsm = {24, 4};
inline constexpr Field kZbufMask = {32, 1};
inline constexpr Field kScissorX0 = {0, 11};
inline constexpr Field kScissorX1 = {16, 11};
inline constexpr Field kScissorY0 = {32, 11};
inline constexpr Field kScissorY1 = {48, 11};
inline constexpr Field kTestAte = {0, 1};
inline constexpr Field kTestAtst = {1, 3};
inline constexpr Field kTestAref = {4, 8};
inline constexpr Field kTestAfail = {12, 2};
inline constexpr Field kTestDate = {14, 1};
inline constexpr Field kTestDatm = {15, 1};
inline constexpr Field kTestZte = {16, 1};
inline constexpr Field kTestZtst = {17, 2};
inline constexpr Field kAlphaA = {0, 2};
inline constexpr Field kAlphaB = {2, 2};
inline constexpr Field kAlphaC = {4, 2};
inline constexpr Field kAlphaD = {6, 2};
inline constexpr Field kAlphaFix = {32, 8};
inline constexpr Field kFogColor = {0, 24};
} // namespace dfs::gs_draw
