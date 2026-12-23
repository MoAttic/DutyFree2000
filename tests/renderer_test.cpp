// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_public.h"
#include "renderer/r_ui.h"
#include "sys/sys_soft_canvas.h"
#include "ui/ui_public.h"
#include <cassert>
#include <cstring>
#include <fstream>
#include <utility>
#include <vector>

using namespace dfs::renderer;

static void test_soft_canvas_and_native_menu_keys() {
    std::vector<uint32_t> fb(16 * 16, 0xff204060u);
    dfs::sys::SoftCanvas canvas;
    canvas.bind(fb.data(), {16, 16});
    // The software fallback rasterizes the same native quads the GPU draws. An untextured opaque
    // red quad:
    dfs::sys::OverlayFrame frame;
    frame.design = {16, 16};
    dfs::sys::OverlayRun fills;
    dfs::sys::OverlayQuad red;
    red.x = 2, red.y = 2, red.width = 6, red.height = 6;
    red.color[0] = 1, red.color[1] = 0, red.color[2] = 0, red.color[3] = 1;
    fills.quads.push_back(red);
    frame.runs.push_back(fills);
    assert(canvas.draw_overlay(frame) == 1);
    assert(fb[0] == 0xff204060u);
    assert(fb[2 * 16 + 2] == 0xff0000ffu && fb[7 * 16 + 7] == 0xff0000ffu);
    assert(fb[8 * 16 + 8] == 0xff204060u);

    // Alpha blend 50% green onto opaque red.
    frame.runs[0].quads = {{2, 2, 1, 1, 0, 0, 0, 0, {0, 1, 0, 0.5f}}};
    canvas.draw_overlay(frame);
    const uint32_t blended = fb[2 * 16 + 2];
    assert((blended & 255u) < 140 && ((blended >> 8) & 255u) > 120);

    // A textured quad samples its texels and a tint multiplies them. The texel with no alpha leaves
    // the pixel.
    const uint32_t font_pixels[4] = {0xffffffffu, 0x00ffffffu, 0xffffffffu, 0xffffffffu};
    dfs::sys::OverlayRun glyphs;
    glyphs.key = 1;
    glyphs.texture_size = {2, 2};
    glyphs.texels = font_pixels;
    glyphs.quads = {{0, 0, 2, 2, 0, 0, 1, 1, {0.5f, 0.25f, 1.f, 1.f}}};
    frame.runs = {glyphs};
    canvas.draw_overlay(frame);
    assert(fb[0] == 0xffff4080u && fb[1] == 0xff204060u);

    // Brightness scaling.
    uint32_t px = 0xff6432c8u;
    dfs::sys::SoftCanvas::apply_brightness(&px, 1, 50);
    assert((px & 255u) == 100 && ((px >> 8) & 255u) == 25 && ((px >> 16) & 255u) == 50);

    // NativeInput edge mapping for Android and Windows menu navigation.
    assert(menu_key_from_native(1u << 4, 128, 128, 128, 128) == OptionsKey::Up);
    assert(menu_key_from_native(1u << 6, 128, 128, 128, 128) == OptionsKey::Down);
    assert(menu_key_from_native(1u << 7, 128, 128, 128, 128) == OptionsKey::Left);
    assert(menu_key_from_native(1u << 5, 128, 128, 128, 128) == OptionsKey::Right);
    assert(menu_key_from_native(1u << 14, 128, 128, 128, 128) == OptionsKey::Confirm);
    assert(menu_key_from_native(1u << 13, 128, 128, 128, 128) == OptionsKey::Back);
    assert(menu_key_from_native(0, 128, 128, 128, 30) == OptionsKey::Up);
    assert(menu_key_from_native(0, 128, 30, 128, 20) == OptionsKey::None);
}

/** A frame that shows the rectangle of a target at a guest size. */
static Frame frame_of(dfs::sys::GpuTarget target, dfs::sys::Rect source, dfs::sys::Size size) {
    Frame frame{};
    frame.display.target = target;
    frame.display.source = source;
    frame.size = size;
    return frame;
}

// A frame is a named target with a positive source and a positive guest size. A native target above
// 2048 by 2048, such as 1440p or a 200 percent render scale, is a valid frame.
static void test_frame_has_no_fixed_size_cap() {
    assert(frame_of(1, {0, 0, 2560, 1440}, {2560, 1440}).valid());
    assert(frame_of(1, {0, 0, 16, 4096}, {16, 4096}).valid());
    assert(frame_of(1, {0, 0, 1 << 30, 1 << 30}, {1 << 30, 1 << 30}).valid());
    assert(!frame_of(dfs::sys::kNoGpuName, {0, 0, 2560, 1440}, {2560, 1440}).valid());
    assert(!frame_of(1, {0, 0, -2560, -1440}, {2560, 1440}).valid());
    assert(!frame_of(1, {0, 0, 0, 1440}, {2560, 1440}).valid());
    assert(!frame_of(1, {0, 0, 2560, 1440}, {-2560, -1440}).valid());
    assert(!frame_of(1, {0, 0, 2560, 1440}, {0, 1440}).valid());
}

namespace {
/** A device that answers every readback with the pixels it holds, as the device thread would. */
class PixelDevice final : public dfs::sys::GpuDevice {
  public:
    explicit PixelDevice(std::vector<uint32_t> pixels) : pixels_(std::move(pixels)) {}
    void replay(dfs::sys::GpuCommandList &list) override {
        for (const auto &command : list.commands) {
            if (command.kind != dfs::sys::GpuCommand::Kind::Readback || !command.readback) {
                continue;
            }
            std::lock_guard lock(command.readback->lock);
            command.readback->pixels = pixels_;
            command.readback->done = true;
            command.readback->ready.notify_all();
        }
    }
    void show(const dfs::sys::GpuDisplay &, dfs::sys::Rect, dfs::sys::Presentation,
              const dfs::sys::OverlayFrame *) override {}
    int max_size() const override {
        return 4096;
    }
    std::optional<uint64_t> last_gpu_ns() const override {
        return std::nullopt;
    }

  private:
    std::vector<uint32_t> pixels_;
};

PixelDevice *g_pixel_device = nullptr;
/** Serves a queued list at once, as the device thread would. */
void serve_pixels() {
    if (g_pixel_device) {
        (void)dfs::sys::gpu_service(*g_pixel_device);
    }
}
} // namespace

static int test_main() {
    test_soft_canvas_and_native_menu_keys();
    test_frame_has_no_fixed_size_cap();
    TsOptions options;
    const dfs::sys::Size source{640, 448};
    auto display = display_request(source, options);
    assert(display.size.w == 640 && display.size.h == 448 && !display.vsync);
    auto plan = layout(source, {800, 600}, options);
    assert(plan.destination.w == 800 && plan.destination.h == 600);
    assert(!plan.linear && plan.brightness == 255);
    options.resolution = 3;
    options.display_mode = 2;
    options.vsync = 1;
    display = display_request(source, options);
    assert(display.size.w == 1920 && display.size.h == 1080 && display.mode == 2 && display.vsync);
    options.widescreen = 1;
    options.render_scale = 150;
    options.brightness = 50;
    options.filter = 1;
    plan = layout(source, {800, 600}, options);
    assert(plan.destination.y == 75 && plan.destination.h == 450 && plan.destination.w == 800);
    assert(plan.linear && plan.brightness == 127);
    // The Render Scale sizes the GPU targets: 150 percent of a 640 by 448 frame.
    assert(gs_target_size(10, 448, 150).w == 960 && gs_target_size(10, 448, 150).h == 672);
    auto wide = layout(source, {2560, 1080}, options).destination;
    assert(wide.x == 0 && wide.y == 0 && wide.w == 2560 && wide.h == 1080);
    auto beyond = layout(source, {16384, 4096}, options).destination;
    assert(beyond.x == (16384 - 14563) / 2 && beyond.w == 14563 && beyond.h == 4096);

    // Out-of-range resolution, brightness, and zero/negative output sizes stay clamped.
    TsOptions extreme;
    extreme.resolution = 99;
    assert(display_request(source, extreme).size.w == 1920);
    extreme.resolution = -5;
    assert(display_request(source, extreme).size.w == 640);
    extreme.brightness = 150;
    assert(layout(source, {800, 600}, extreme).brightness == 255);
    extreme.brightness = -20;
    assert(layout(source, {800, 600}, extreme).brightness == 0);
    auto minimized = layout(source, {-10, 0}, extreme);
    assert(minimized.destination.w == 0 && minimized.destination.h == 0);
    assert(overlay(true, true, true) == Overlay::Menu &&
           overlay(true, false, true) == Overlay::Menu);
    assert(overlay(true, true, false) == Overlay::Menu &&
           overlay(true, false, false) == Overlay::Menu);
    assert(overlay(false, true, true) == Overlay::Fps &&
           overlay(false, false, true) == Overlay::None);
    assert(overlay(false, true, false) == Overlay::None &&
           overlay(false, false, false) == Overlay::None);

    // Canonical TimeSplitters font loader (Q8 QPM + P4CK + ELF Font/FontChar table).
    std::string qpm_hdr = "Q8\n8 8\n255 v 256\n";
    std::vector<uint8_t> qpm(qpm_hdr.begin(), qpm_hdr.end());
    for (int i = 0; i < 256; ++i) {
        const uint8_t v = i == 1 ? 255 : 0;
        qpm.insert(qpm.end(), {v, v, v, v});
    }
    qpm.insert(qpm.end(), 64, 1);
    std::vector<uint8_t> pak(12, 0);
    std::memcpy(pak.data(), "P4CK", 4);
    const uint32_t entry_off = 12;
    pak.insert(pak.end(), qpm.begin(), qpm.end());
    const uint32_t dir_off = uint32_t(pak.size());
    std::vector<uint8_t> rec(60, 0);
    const std::string entry_name = "textures/misc/font07.qpm";
    std::memcpy(rec.data(), entry_name.data(), entry_name.size());
    auto put32 = [](uint8_t *p, uint32_t v) {
        p[0] = v & 255u;
        p[1] = (v >> 8) & 255u;
        p[2] = (v >> 16) & 255u;
        p[3] = (v >> 24) & 255u;
    };
    auto put16 = [](uint8_t *p, uint16_t v) {
        p[0] = v & 255u;
        p[1] = (v >> 8) & 255u;
    };
    put32(rec.data() + 48, entry_off);
    put32(rec.data() + 52, uint32_t(qpm.size()));
    put32(rec.data() + 56, 0);
    pak.insert(pak.end(), rec.begin(), rec.end());
    put32(pak.data() + 4, dir_off);
    put32(pak.data() + 8, 60);
    std::vector<uint8_t> extracted;
    auto pak_read = [&](uint64_t off, void *dst, size_t len) {
        if (off + len > pak.size())
            return false;
        std::memcpy(dst, pak.data() + off, len);
        return true;
    };
    assert(dfs::ui::extract_p4ck_entry(pak_read, pak.size(), entry_name, extracted) &&
           extracted == qpm);

    std::vector<uint8_t> ram(0x2000, 0);
    const uint32_t fonts_va = 0x100, entries_va = 0x400;
    put32(ram.data() + fonts_va + 24 + 0, entries_va);
    put32(ram.data() + fonts_va + 24 + 12, 12);
    for (int i = 0; i < 96; ++i) {
        uint8_t *g = ram.data() + entries_va + i * 10;
        put16(g + 0, 1);
        put16(g + 2, 1);
        put16(g + 4, 6);
        put16(g + 6, 6);
        g[8] = 1;
    }
    dfs::ui::GameFont loaded;
    const dfs::ui::GuestFontTables tables{ram.data(), ram.size(), fonts_va};
    assert(dfs::ui::load_game_font_from_ram(tables, 1, extracted, loaded));
    assert(loaded.width == 8 && loaded.height == 8 && loaded.glyphs['0' - 32].w == 6 &&
           loaded.glyphs['0' - 32].h == 6);
    dfs::ui::set_game_font(std::move(loaded));
    assert(dfs::ui::game_font() != nullptr);
    {
        // The counter draws as native quads, and the software fallback puts them into a frame.
        registry_clear();
        NativeQuadSink sink({320, 240});
        MenuRenderer{sink}.fps_hud({320, 240}, 60);
        const auto ids = sink.submit();
        assert(!ids.empty());
        const auto overlay = overlay_frame(ids, {320, 240});
        std::vector<uint32_t> hud_fb(320 * 240, 0xff101010u);
        assert(composite_soft(overlay, hud_fb.data(), {320, 240}) > 0);
        bool drew_hud = false;
        for (uint32_t px : hud_fb)
            if (px != 0xff101010u) {
                drew_hud = true;
                break;
            }
        assert(drew_hud);
        registry_clear();
    }
    dfs::ui::clear_game_font();

    // Smoothed FPS counter averages across a 500 ms window and ignores single-frame spikes and
    // pauses.
    FpsCounter counter;
    constexpr uint64_t tick60 = 16666667ULL;
    assert(counter.sample(1000000000ULL) == 0);
    uint32_t rate = 0;
    for (uint64_t i = 1; i <= 30; ++i)
        rate = counter.sample(1000000000ULL + i * tick60);
    assert(rate == 60);
    // A single 2 ms burst followed by 33 ms frames must not spike to 450 FPS.
    uint64_t t = 1000000000ULL + 30 * tick60;
    t += 2000000ULL;
    assert(counter.sample(t) == 60);
    for (int i = 0; i < 16; ++i) {
        t += 33333333ULL;
        rate = counter.sample(t);
    }
    assert(rate >= 29 && rate <= 34);
    // Pause gap over 1 s resets the window without reporting 1 FPS.
    t += 3000000000ULL;
    assert(counter.sample(t) == rate);
    counter.reset();
    assert(counter.sample(t + tick60) == 0);

    // A capture reads the display back from the device, so the device here holds the two pixels.
    PixelDevice device({0xff0000ff, 0xffff0000});
    g_pixel_device = &device;
    dfs::sys::set_gpu_enqueue_hook(serve_pixels);
    const char *path = "renderer-test.png";
    assert(!capture(path, frame_of(dfs::sys::kNoGpuName, {0, 0, 2, 1}, {2, 1})));
    assert(!capture(path, frame_of(1, {0, 0, 0, 2}, {2, 1})));
    assert(captured() == 0 && capture(path, frame_of(1, {0, 0, 2, 1}, {2, 1})) && captured() == 1);
    dfs::sys::set_gpu_enqueue_hook(nullptr);
    g_pixel_device = nullptr;
    std::ifstream file(path, std::ios::binary);
    std::vector<unsigned char> bytes(std::istreambuf_iterator<char>{file}, {});
    assert(bytes.size() > 54 && bytes[0] == 137 && bytes[19] == 2 && bytes[23] == 1);
    // The first stored deflate block starts with filter zero, then red and blue.
    assert(bytes[48] == 0 && bytes[49] == 255 && !bytes[50] && !bytes[51]);
    assert(!bytes[52] && !bytes[53] && bytes[54] == 255);
    std::filesystem::remove(path);
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
