// SPDX-License-Identifier: GPL-3.0-or-later
// motech:cartridge-boundary the recompiled game owns its rates and sizes
#include "g_ob_native.h"
extern "C" {
#include "g_environment.h"
#include "g_queries.h"
#include "g_scene.h"
}

namespace {
/** Record offsets, sizes and limits of ob/ob.c. */
constexpr int kBgLightLimit = 300;
constexpr int kByteRange = 256;
constexpr int kByteSignLimit = 128;
constexpr int kPartBytes = 80;
constexpr int kPartLightCountOffset = 6;
constexpr int kPartLightListOffset = 16;
constexpr int kTexinfoBytes = 16;
constexpr int kTexinfoFlagsOffset = 12;
constexpr int kTexinfoRelocateFlag = 0x10000000;
constexpr uint32_t kWordBytesUnsigned = 4u;
constexpr int kInstanceWordCount = 8;
constexpr int kOverrideFlagsIndex = 3;
constexpr int kOverrideStateCount = 4;
constexpr int kOverrideStatesOffset = 296;
constexpr int kModelListOffset = 12;
constexpr int kOverrideClearedCount = 5;
constexpr int kOverrideClearedFirst = 3;
constexpr int kOverrideFieldCount = 8;
constexpr uint32_t kPartBytesUnsigned = 80u;
constexpr int kPartHeaderBytes = 5;
constexpr int kPartLeafKind = 3;
constexpr int kPartLeftChild = 3;
constexpr int kPartPrimaryListOffset = 8;
constexpr int kPartRightChild = 4;
constexpr int kPartSecondaryListOffset = 12;
constexpr int kPartWordCount = 20;
constexpr int kTextureEntryBytes = 24;
constexpr int kTextureEntryFlagsOffset = 20;

/** Adds a texture offset to every texture entry of a model part and its children. */
void textures(GuestCall &c, uint32_t base, uint32_t index, uint32_t offset) {
    auto part = base + index * kPartBytes;
    for (int field : {kPartPrimaryListOffset, kPartSecondaryListOffset}) {
        auto p = c.word(part + static_cast<uint32_t>(field));
        for (; p && int32_t(c.word(p + kTextureEntryFlagsOffset)) >= 0; p += kTextureEntryBytes) {
            auto &value = *c.memory<uint32_t>(p);
            if (int32_t(value) >= 0) {
                value += offset;
            }
        }
    }
    auto header = c.memory<int8_t>(part, kPartHeaderBytes);
    if (header[kPartLeftChild] >= 0 && header[0] != kPartLeafKind) {
        textures(c, base, static_cast<uint32_t>(header[kPartLeftChild]), offset);
    }
    if (header[kPartRightChild] >= 0) {
        textures(c, base, static_cast<uint32_t>(header[kPartRightChild]), offset);
    }
}
} // namespace

/** Stands in for the restart entry of the background lights, which only returns. */
void ObUnit::bglightRestart() {}

/** Clears the count of background lights. */
void ObUnit::bglightReset() {
    *memory<int32_t>(globals.numbglights) = 0;
}

/** Adds the lights of every part of a model to the background light list. */
void ObUnit::bglightAdd() {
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
void ObUnit::texinfoRelocate() {
    for (auto p = arg(0); word(p) != UINT32_MAX; p += kTexinfoBytes) {
        if (word(p + kTexinfoFlagsOffset) & kTexinfoRelocateFlag) {
            *memory<uint32_t>(p) += arg(1);
        }
    }
}

/** Resets the object instance counters. */
void ObUnit::obRestart() {
    slot(globals.num_instances) = 0;
    slot(globals.num_deleted_instances) = 0;
}

/** Stores the clip setting of the object loader. */
void ObUnit::obLoadSetClip() {
    slot(globals.doclip) = arg(0);
}

/** Deletes an object instance and counts it as deleted. */
void ObUnit::obInstDelete() {
    dfs_deleteInstance(memory<uint32_t>(arg(0), kInstanceWordCount),
                       &slot(globals.num_deleted_instances));
}

/** Stores the four override state words of an object instance. */
void ObUnit::obInstSetOverrideStates() {
    auto states = memory<uint32_t>(arg(0) + kOverrideStatesOffset, kOverrideStateCount);
    states[0] = arg(1);
    states[1] = arg(2);
    states[2] = arg(kArg3);
    states[kOverrideFlagsIndex] = static_cast<uint8_t>(arg(kArg4));
}

/** Offsets the textures of a model and stores its texture list. */
void setTextureList(GuestCall &c, uint32_t model, uint32_t list, uint32_t offset) {
    textures(c, model - c.word(model) * kPartBytes, 0, offset);
    *c.memory<uint32_t>(model + kModelListOffset) = list;
}

/** Relocates the parts of an object by an offset. */
void ObUnit::obRelocate() {
    const auto n = static_cast<int32_t>(word(arg(0)));
    if (n > 0) {
        const auto count = static_cast<uint32_t>(n);
        dfs_relocateParts(
            memory<uint32_t[kPartWordCount]>(arg(0) - count * kPartBytesUnsigned, count), n,
            arg(1));
    }
}

/** Offsets the textures of one part of an object. */
void ObUnit::partSetTextureOffset() {
    textures(*this, arg(0) - word(arg(0)) * kPartBytes, arg(1), arg(2));
}

/** Sets the texture list of an object with a texture offset. */
void ObUnit::obSetTexList() {
    // The caller supplies the offset in a2, which survives the call with index zero.
    setTextureList(*this, arg(0), arg(1), arg(2));
}

/** Resets the override fields of an object instance. */
void ObUnit::obInstResetOverride() {
    auto fields = memory<uint32_t>(arg(0) + kOverrideStatesOffset, kOverrideFieldCount);
    fields[0] = globals.overrideStart;
    fields[1] = fields[2] = UINT32_MAX;
    std::memset(fields + kOverrideClearedFirst, 0, kOverrideClearedCount * sizeof(uint32_t));
}
