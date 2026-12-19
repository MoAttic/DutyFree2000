// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <cstdint>
#include <functional>
#include <span>
#include <string>

struct TsOptions;
enum class OptionsContext;
enum class OptionsKey;

namespace dfs::renderer {
// Borrowed for the duration of submit. Each word is 0xAABBGGRR.
struct Frame {
    std::span<const uint32_t> pixels;
    sys::Size size;
    bool valid() const;
};
struct Layout {
    sys::Rect destination;
    sys::Size target;
    bool linear;
    uint8_t brightness;
};
Layout layout(sys::Size source, sys::Size output, const TsOptions &options);
// The GPU side of a frame for a host that sizes its own output: fit, filter and brightness from the
// options.
sys::Presentation presentation(const TsOptions &options);
// What the game is asked to draw: how much wider than 4 by 3 the horizontal view is and the
// vertical field of view in degrees, zero for the original. Hor plus, so a wider output shows more
// to the sides at the same height.
struct ViewRequest {
    float aspect_scale;
    int fov;
    bool operator==(const ViewRequest &) const = default;
};
// The label of the first changed option the host cannot apply, as "<label> is unavailable", empty
// when all apply. Widescreen, field of view and frame rate unlock apply on desktop and native hosts
// alike.
std::string unavailable_option(const TsOptions &next, const TsOptions &previous, int version,
                               bool native);
ViewRequest view_request(sys::Size output, const TsOptions &options);
// How far the picture being presented sits between the current and the next tick, in [0, 1]. One
// outside an unlocked idle present. A host that draws interpolated state reads it for each present.
double interpolation_alpha();
// The camera view matrix (16 floats, row major, the layout the guest look at writes) blended
// between the last two guest ticks at interpolation_alpha. A teleport or camera cut draws the
// current view. False before the first tick.
bool interpolated_view(float out[16]);
sys::Display display_request(sys::Size automatic, const TsOptions &options);
// The gameplay frame cap from the options, over the timing module's pacer.
class FramePacer {
    sys::Pacer pacer;

  public:
    bool due(uint64_t now_ns, const TsOptions &options);
};
class FpsCounter {
    uint64_t window_start_ns = 0;
    uint64_t last_ns = 0;
    uint32_t frames = 0;
    uint32_t displayed = 0;

  public:
    uint32_t sample(uint64_t now_ns);
    void reset();
};
enum class Overlay { None, Menu, Fps };
Overlay overlay(bool menu, bool fps, bool in_gameplay = true);
OptionsKey menu_key_from_native(uint16_t pressed_buttons, int prev_lx, int prev_ly, int lx, int ly);
bool capture(const char *path, Frame frame);
uint64_t captured();
void submit(uint64_t vsync, Frame frame);

#if defined(TS_WITH_SDL) || defined(_WIN32) || defined(__ANDROID__)
using ReturnToParent = std::function<void()>;
struct Host {
    OptionsContext (*context)();
    void (*exclude_time)(uint64_t);
    int version;
    bool (*slots)(bool, bool);
    void (*on_open)();
    ReturnToParent (*options_page)(OptionsContext) = nullptr;
    bool (*in_gameplay)() = nullptr;
    // Hands the game its view: the horizontal widening and the field of view of ViewRequest.
    void (*view)(float aspect_scale, int fov) = nullptr;
};
void configure(Host host);
void present(Frame frame);
#endif
#ifdef TS_WITH_SDL
void pump_input();
#endif
} // namespace dfs::renderer
