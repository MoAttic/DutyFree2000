// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "sys/sys_public.h"
#include <cstdint>
#include <functional>
#include <span>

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
// The GPU side of a frame for a host that sizes its own output: fit, filter and brightness from the options.
sys::Presentation presentation(const TsOptions &options);
sys::Display display_request(sys::Size automatic, const TsOptions &options);
class FramePacer {
    uint64_t next_ns = 0;
    uint64_t last_ns = 0, field_ns = 0;
    int hz = 0, every = 0, counted = 0;
public:
    bool due(uint64_t now_ns, const TsOptions &options);
};
// Host time to wait after a menu frame that began at frame_start_ns so menu frames run one period apart.
uint64_t menu_wait_ns(uint64_t frame_start_ns, uint64_t now_ns, uint64_t period_ns);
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
};
void configure(Host host);
void present(Frame frame);
#endif
#ifdef TS_WITH_SDL
void pump_input();
#endif
}
