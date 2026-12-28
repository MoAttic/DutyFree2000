// SPDX-License-Identifier: GPL-3.0-or-later
#include "r_lighting.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace dfs::renderer {
namespace {
constexpr uint32_t kRgbm8Bytes = 4, kRgba16fBytes = 8, kChannels = 3;
constexpr float kByteScale = 1.0f / 255.0f;
/** The size of a half float, and the bits of its low byte. */
constexpr uint32_t kHalfBytes = 2, kLowByteBits = 8;
/** The fields of a half float. */
constexpr uint32_t kHalfMantissaBits = 10, kHalfMantissaMask = 0x3ff, kHalfExponentMask = 0x1f;
/** The power of two of a half float: its exponent bias, plus its mantissa bits. */
constexpr int kHalfBias = 15, kHalfScale = kHalfBias + static_cast<int>(kHalfMantissaBits);

constexpr const char *kNoBake = "No baked lighting for this level yet";
constexpr const char *kNoScene = "No lighting data for this level";
constexpr const char *kNoBakeAnywhere = "No level has baked lighting yet";
constexpr const char *kNoSceneAnywhere = "No level has lighting data yet";
constexpr const char *kNoAlbedo = "No textures for this level yet";
constexpr const char *kNoLamp = "The lamps of this level give no light";
constexpr const char *kNoLampAnywhere = "No level has a lamp that gives light";
/** The levels that can have lighting data are numbered below the menus of the guest. */
constexpr uint32_t kLevelNumbers = 100;

/** The name of the lighting files of a level in the data folder, without its ending. */
std::string level_name(uint32_t number) {
    return "levels/level" + std::to_string(number);
}

/** Tells whether a choice reads the bake. */
bool needs_bake(const LightChoice &choice) {
    return choice.mode == MOTECH_LIGHT_BACKEND_BAKED;
}

/** The bytes of a file as MoTech takes them. */
const uint8_t *bytes_of(const std::string &file) {
    return reinterpret_cast<const uint8_t *>(file.data());
}

/** Reads the bake of a level and holds it against its scene. */
std::string load_bake(const std::string &file, LightLevel &level) {
    MoTechLightBake *bake = nullptr;
    if (motech_light_bake_read(bytes_of(file), file.size(), MOTECH_LIGHT_FILE_BINARY, &bake) !=
        MOTECH_OK) {
        return "The baked lighting of this level is broken";
    }
    level.bake.reset(bake);
    if (motech_light_bake_binds(bake, level.scene.get()) != MOTECH_OK) {
        return "The baked lighting does not match this level";
    }
    const std::span<const MoTechLightImage> images{bake->images, bake->image_count};
    const bool blocks = std::any_of(images.begin(), images.end(), [](const auto &image) {
        return image.encoding == MOTECH_LIGHT_ENCODING_BC6H;
    });
    return blocks ? "BC6H lightmaps cannot be sampled" : std::string();
}

/** The value of a half float that is finite and not negative, as a valid bake holds them. */
float half_value(const uint8_t *at) {
    const uint32_t half = at[0] | static_cast<uint32_t>(at[1]) << kLowByteBits;
    const uint32_t exponent = (half >> kHalfMantissaBits) & kHalfExponentMask;
    const uint32_t mantissa = half & kHalfMantissaMask;
    const uint32_t whole = exponent == 0 ? mantissa : mantissa | (1u << kHalfMantissaBits);
    return std::ldexp(static_cast<float>(whole),
                      static_cast<int>(std::max(exponent, 1u)) - kHalfScale);
}

/** The two texels around a coordinate along one side of a rectangle, and the share of the second.
 */
struct Taps {
    uint32_t low, high;
    float share;
};

/** Places a coordinate of the image on the texel centers of a rectangle, never outside it. */
Taps taps(float at, uint32_t side, uint32_t start, uint32_t length) {
    const float first = static_cast<float>(start);
    const float last = static_cast<float>(start + length - 1);
    const float center = std::clamp(at * static_cast<float>(side) - 0.5f, first, last);
    const auto low = static_cast<uint32_t>(center);
    return {low, std::min(low + 1, start + length - 1), center - static_cast<float>(low)};
}

/** The color a share of the way from one color to another. */
MoTechVec3 mix(MoTechVec3 a, MoTechVec3 b, float share) {
    return {std::lerp(a.x, b.x, share), std::lerp(a.y, b.y, share), std::lerp(a.z, b.z, share)};
}

/** Adds the live lights of the scene, those of a room in its color of this frame. */
std::string add_scene_lights(const MoTechLightScene &scene, const LightChoice &choice,
                             std::span<const RoomScale> rooms, std::vector<MoTechLight> &out) {
    for (const auto &entry : std::span{scene.lights, scene.light_count}) {
        if (!light_is_live(entry, choice)) {
            continue;
        }
        MoTechLight light = entry.light;
        if (entry.group != 0) {
            const auto room = std::find_if(rooms.begin(), rooms.end(), [&entry](const auto &r) {
                return r.room == entry.group;
            });
            if (room == rooms.end()) {
                return "No color for the light of room " + std::to_string(entry.group);
            }
            light.color = {light.color.x * room->scale.x, light.color.y * room->scale.y,
                           light.color.z * room->scale.z};
        }
        out.push_back(light);
    }
    return {};
}

/** Plans the shadow tiles of the lights of a frame. */
std::string plan_shadows(const LightFrameInput &input, LightFrame &frame) {
    const MoTechShadowRequest request{frame.lights.data(),
                                      input.casters.data(),
                                      input.eyes.data(),
                                      static_cast<uint32_t>(frame.lights.size()),
                                      static_cast<uint32_t>(input.casters.size()),
                                      static_cast<uint32_t>(input.eyes.size()),
                                      input.budget};
    return motech_shadow_plan(&request, &frame.plan) == MOTECH_OK
               ? std::string()
               : "The shadows of this frame were refused";
}
/** Reads the albedo textures of a level. */
std::string load_albedo(const std::string &file, LightLevel &level) {
    try {
        level.albedo = df::level::read_albedo({bytes_of(file), file.size()});
    } catch (const std::runtime_error &) {
        return "The textures of this level are broken";
    }
    return {};
}

/** Tells whether any lamp of a scene sends out light. A scene of dark lamps would draw its rooms
 *  black, and the lamps of a retail disc carry no intensity. */
bool gives_light(const MoTechLightScene &scene) {
    const std::span lamps{scene.lights, scene.light_count};
    return std::any_of(lamps.begin(), lamps.end(), [](const MoTechLightSceneLight &lamp) {
        return (lamp.light.flags & MOTECH_LIGHT_DISABLED) == 0 && lamp.light.intensity > 0;
    });
}
} // namespace

bool light_is_live(const MoTechLightSceneLight &entry, const LightChoice &choice) {
    if ((entry.light.flags & MOTECH_LIGHT_DISABLED) != 0) {
        return false;
    }
    return !needs_bake(choice) || entry.group != 0 ||
           (entry.light.flags & MOTECH_LIGHT_EFFECT) != 0;
}

std::string missing_lighting(const LightLevel &level, const LightChoice &choice) {
    if (needs_bake(choice) && !level.bake) {
        return kNoBake;
    }
    if (!level.scene) {
        return kNoScene;
    }
    if (level.albedo.empty()) {
        return kNoAlbedo;
    }
    return gives_light(*level.scene) ? std::string() : std::string(kNoLamp);
}

std::string load_light_level(uint32_t number, const LightFiles &files, LightLevel &out) {
    const std::string name = level_name(number);
    const auto scene_file = files(name + ".light_scene.bin");
    if (!scene_file) {
        return {};
    }
    LightLevel level;
    MoTechLightScene *scene = nullptr;
    if (motech_light_scene_read(bytes_of(*scene_file), scene_file->size(), MOTECH_LIGHT_FILE_BINARY,
                                &scene) != MOTECH_OK) {
        return "The lighting data of this level is broken";
    }
    level.scene.reset(scene);
    if (const auto bake_file = files(name + ".light_bake.bin")) {
        if (auto error = load_bake(*bake_file, level); !error.empty()) {
            return error;
        }
    }
    if (const auto albedo_file = files(name + ".albedo.bin")) {
        if (auto error = load_albedo(*albedo_file, level); !error.empty()) {
            return error;
        }
    }
    out = std::move(level);
    return {};
}

namespace {
/** Says why a level cannot be drawn under the choice, empty when it can. */
std::string level_refusal(uint32_t number, const LightChoice &choice, const LightFiles &files) {
    LightLevel loaded;
    if (auto error = load_light_level(number, files, loaded); !error.empty()) {
        return error;
    }
    return missing_lighting(loaded, choice);
}

/** Says why no level of the data folder can be drawn under the choice, empty when one can. Broken
 *  data of a level is named over data that is only missing. */
std::string folder_refusal(const LightChoice &choice, const LightFiles &files) {
    std::string broken;
    bool dark = false;
    for (uint32_t number = 0; number < kLevelNumbers; ++number) {
        // The bake is asked for first, so a folder without one is not read through.
        if (needs_bake(choice) && !files(level_name(number) + ".light_bake.bin")) {
            continue;
        }
        LightLevel loaded;
        const auto error = load_light_level(number, files, loaded);
        const auto missing = error.empty() ? missing_lighting(loaded, choice) : std::string();
        if (error.empty() && missing.empty()) {
            return {};
        }
        dark = dark || missing == kNoLamp;
        if (broken.empty()) {
            broken = error;
        }
    }
    if (!broken.empty()) {
        return broken;
    }
    if (dark) {
        return kNoLampAnywhere;
    }
    return needs_bake(choice) ? kNoBakeAnywhere : kNoSceneAnywhere;
}
} // namespace

std::string lighting_refusal(const LightChoice &next, const LightChoice &previous,
                             std::optional<uint32_t> level, const LightFiles &files,
                             bool networked) {
    if (next.mode == MOTECH_LIGHT_BACKEND_AUTHENTIC) {
        // Shadows stay as they were on the way back, but cannot be turned on over Authentic.
        const bool turned_on = next.shadows && !previous.shadows;
        return turned_on ? "Shadows need Baked or Dynamic lighting" : std::string();
    }
    if (networked) {
        return "A networked match draws Authentic lighting";
    }
    auto error = level ? level_refusal(*level, next, files) : folder_refusal(next, files);
    if (!error.empty()) {
        return error;
    }
    return next.shadows ? std::string("Character shadows are not drawn yet") : std::string();
}

MoTechVec3 lightmap_texel(const MoTechLightImage &image, uint32_t x, uint32_t y) {
    const size_t index = size_t{y} * image.width + x;
    if (image.encoding == MOTECH_LIGHT_ENCODING_RGBM8) {
        const uint8_t *at = image.bytes + index * kRgbm8Bytes;
        const float scale = static_cast<float>(at[kChannels]) * kByteScale * image.range;
        return {static_cast<float>(at[0]) * kByteScale * scale,
                static_cast<float>(at[1]) * kByteScale * scale,
                static_cast<float>(at[2]) * kByteScale * scale};
    }
    const uint8_t *at = image.bytes + index * kRgba16fBytes;
    return {half_value(at), half_value(at + kHalfBytes), half_value(at + size_t{2} * kHalfBytes)};
}

std::optional<MoTechVec3> sample_lightmap(const LightLevel &level, uint32_t room, uint32_t surface,
                                          const float (&uv2)[2]) {
    if (!level.bake) {
        return std::nullopt;
    }
    const MoTechLightBinding *binding = motech_light_bake_find(level.bake.get(), room, surface);
    if (!binding) {
        return std::nullopt;
    }
    const MoTechLightImage &image = level.bake->images[binding->image];
    float uv[2];
    if (!motech_light_binding_uv(binding, &image, uv2, uv)) {
        return std::nullopt;
    }
    const Taps x = taps(uv[0], image.width, binding->x, binding->width);
    const Taps y = taps(uv[1], image.height, binding->y, binding->height);
    const MoTechVec3 top =
        mix(lightmap_texel(image, x.low, y.low), lightmap_texel(image, x.high, y.low), x.share);
    const MoTechVec3 bottom =
        mix(lightmap_texel(image, x.low, y.high), lightmap_texel(image, x.high, y.high), x.share);
    return mix(top, bottom, y.share);
}

std::string compose_lighting(const LightLevel &level, const LightChoice &choice,
                             const LightFrameInput &input, LightFrame &out) {
    const auto backend = static_cast<MoTechLightBackend>(choice.mode);
    LightFrame frame;
    frame.toggles = motech_light_backend_toggles(backend);
    if (frame.toggles == 0) {
        return "Unknown lighting mode";
    }
    if (backend != MOTECH_LIGHT_BACKEND_AUTHENTIC) {
        if (auto error = missing_lighting(level, choice); !error.empty()) {
            return error;
        }
        if (auto error = add_scene_lights(*level.scene, choice, input.rooms, frame.lights);
            !error.empty()) {
            return error;
        }
        frame.lights.insert(frame.lights.end(), input.effects.begin(), input.effects.end());
    }
    if (!choice.shadows) {
        frame.toggles &= ~static_cast<uint32_t>(MOTECH_LIGHTING_SHADOWS);
    } else if ((frame.toggles & MOTECH_LIGHTING_SHADOWS) != 0) {
        if (auto error = plan_shadows(input, frame); !error.empty()) {
            return error;
        }
    }
    out = std::move(frame);
    return {};
}
} // namespace dfs::renderer
