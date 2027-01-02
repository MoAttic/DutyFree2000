// SPDX-License-Identifier: GPL-3.0-or-later
#include "g_em_native.h"
extern "C" {
#include "g_fx.h"
}

namespace {
/** Record offsets, sizes and limits of em/em.c. */
constexpr int kTextureBufferLimit = 512;
constexpr int kTextureFormatWordIndex = 9;
constexpr int kTextureSizeCount = 28;
constexpr int kTextureWordCount = 10;
} // namespace

/** Returns the buffer width of a texture on the GS. */
void EmUnit::GSBufferWidth() {
    auto tex = memory<uint32_t>(arg(0), kTextureWordCount);
    result(dfs_bufferWidth(tex[1], static_cast<uint8_t>(tex[kTextureFormatWordIndex])));
}

/** Returns the place of a texture in the texture buffer. */
void EmUnit::emGetNextPos() {
    auto buffer = memory<TextureBuffer>(*memory<uint32_t>(globals.textureBuffer));
    if (buffer->count < 0 || buffer->count > kTextureBufferLimit) {
        runtime->SignalException(ctx, EXCEPTION_ADDRESS_ERROR);
        std::abort();
    }
    result(dfs_nextPosition(buffer, memory<TextureSize>(globals.sizes, kTextureSizeCount),
                            globals.sizes, memory<uint32_t>(arg(0), kTextureWordCount), sarg(1)));
}
