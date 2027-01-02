// SPDX-License-Identifier: GPL-3.0-or-later
#include "client/in_public.h"
#include "r_gs_gpu.h"
#include "r_lighting.h"
#include "r_public.h"
#include "r_rooms.h"
#include "r_ui.h"
#include "sys/sys_backdrop.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_frame.h"
#include "sys/sys_interp.h"
#include "sys/sys_presenter.h"
#include "sys/sys_report.h"
#include "sys/sys_tap.h"
#include "ui/options_store.h"
#include "ui/ui_public.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace dfs::renderer {
namespace {
/** The brightness option runs from 0 to this value, and the shader factor from 0 to 255. */
constexpr int kBrightnessMax = 100;
constexpr int kByteMax = 255;
/** The time left clear of the next tick when an extra present is scheduled, in nanoseconds. */
constexpr uint64_t kIdleGuardNs = 500000;
/** The resting value of a stick axis. */
constexpr int kStickCenter = 128;
/** The filter option value that asks for linear sampling. */
constexpr int kFilterLinear = 1;

/** The pad state the native menu keeps between frames to find edges. */
struct PadMemory {
    uint16_t prev_buttons = 0;
    uint16_t suppress_buttons = 0;
    int prev_lx = kStickCenter;
    int prev_ly = kStickCenter;
};

/** Everything the present loop keeps between frames, in one place. */
struct Session {
    Host host{};
    std::shared_ptr<Engine> engine;
    std::unique_ptr<OptionsStore> store;
    std::unique_ptr<OptionsMenu> menu;
    std::unique_ptr<SupportScreen> support;    /**< The support screen until it opens. */
    std::unique_ptr<SupportScreen> support_up; /**< The support screen while it is up. */
    TsOptions defaults;
    FramePacer pacer;
    bool opened = false;
    bool display_changed = false;
    bool told_no_cap = false; /**< The player heard that the display gives no refresh rate. */
    sys::Size automatic{};
    sys::Size held_size{};
    sys::GpuDisplay held_display{};
    uint64_t held_at_ns{}; /**< When the held frame was shown. */
    /** The held frame shows the camera tick of the frame before it, whose way to the next view was
     *  gone already, so it stays at the end of it. */
    bool held_again = false;
    sys::Cadence cadence; /**< What its extra presents keep. */
    PadMemory pad;
    int wallpaper_fields{};         /**< The fields the backdrop stays without a new wallpaper. */
    sys::CloudPhase wallpaper_at{}; /**< Where the waves stood at the last wallpaper. */
    RoomPath rooms;                 /**< The rooms drawn in place of the guest. */
    bool marks = false;             /**< The guest draws of this tick are marked. */
};

/** A wallpaper page draws every few fields at most, so the backdrop outlasts a gap this long. */
constexpr int kWallpaperHoldFields = 6;
constexpr uint64_t kNsPerMs = 1000000ULL;

/** The one session of the process. */
Session &session() {
    static Session instance;
    return instance;
}

/** Says which options menu the guest allows now. */
OptionsContext menu_context(const Session &s) {
    return s.host.context ? s.host.context() : OptionsContext::Main;
}

/** Says whether the guest is in a level. */
bool in_gameplay(const Session &s) {
    return s.host.in_gameplay ? s.host.in_gameplay() : false;
}

/** Says whether the options menu is showing. */
bool menu_open(const Session &s) {
    return s.menu && s.menu->open();
}

/** Reads the options in force, or the defaults before the store exists. */
const TsOptions &effective(const Session &s) {
    return s.store ? s.store->effective() : s.defaults;
}

/** Turns the brightness option into the shader factor. */
uint8_t brightness_byte(const TsOptions &options) {
    const int brightness = std::clamp(options.brightness, 0, kBrightnessMax);
    return static_cast<uint8_t>(kByteMax * brightness / kBrightnessMax);
}

/** Tells whether an option works on every host. */
bool works_everywhere(int TsOptions::*member) {
    const bool view = member == &TsOptions::widescreen || member == &TsOptions::fov ||
                      member == &TsOptions::frame_limit;
    const bool picture = member == &TsOptions::brightness || member == &TsOptions::render_scale;
    const bool overlay = member == &TsOptions::diag_developer || member == &TsOptions::hud;
    const bool filters = member == &TsOptions::crt || member == &TsOptions::oled_care;
    const bool screen = member == &TsOptions::hud_safe_zone || filters;
    const bool bodies = member == &TsOptions::ragdoll || member == &TsOptions::corpse_fade;
    const bool lit = member == &TsOptions::lighting_mode || member == &TsOptions::shadows;
    const bool drawn = view || picture || lit;
    const bool added = screen || bodies;
    return drawn || overlay || added;
}

/** Tells whether an option belongs to a setting that both host kinds share. */
bool is_shared_option(const OptionsField &field, const TsOptions &next, int version) {
    const auto member = field.member;
    const bool pad_page =
        field.page == Page::Gamepad || field.page == Page::Sticks || field.page == Page::Gyro;
    const bool mouse_page = field.page == Page::Mouse || field.page == Page::Motion;
    const bool shared_page = field.page == Page::Players || pad_page || mouse_page;
    const bool cards = member == &TsOptions::memory_card_1 || member == &TsOptions::memory_card_2;
    const bool play = member == &TsOptions::walk_mode || member == &TsOptions::fps ||
                      member == &TsOptions::cursor;
    const bool shared_member = cards || play;
    const bool own_version = member == &TsOptions::base_version && next.base_version == version;
    return shared_page || shared_member || own_version;
}

/** Tells whether a desktop host can apply an option. */
bool desktop_applies(const OptionsField &field, const TsOptions &next) {
    const auto member = field.member;
    const bool screen = member == &TsOptions::display_mode || member == &TsOptions::resolution;
    const bool shown = member == &TsOptions::sync || member == &TsOptions::orientation;
    const bool filtered = member == &TsOptions::filter && next.filter != 0;
    return screen || shown || filtered;
}

/** Tells whether a native host can apply an option. */
bool native_applies(int TsOptions::*member) {
    return member == &TsOptions::filter || member == &TsOptions::orientation;
}

/** Tells whether a host of the given kind can apply a changed option. */
bool option_available(const OptionsField &field, const TsOptions &next, int version, bool native) {
    if (works_everywhere(field.member) || is_shared_option(field, next, version)) {
        return true;
    }
    return native ? native_applies(field.member) : desktop_applies(field, next);
}

/** The place of the picture being presented: its interpolation alpha and the share of its field. */
std::atomic<double> g_alpha{1.0}, g_share{1.0};
} // namespace

/** Places a frame in an output: the fit, the filter and the brightness. The Render Scale sizes the
 *  GPU targets of the bridge and never the placement, so the source size plays no part. */
Layout layout(sys::Size, sys::Size output, const TsOptions &options) {
    return {sys::fit_output(output, options.widescreen != 0), options.filter == kFilterLinear,
            brightness_byte(options)};
}

/** The quarter turns of the picture that Screen Orientation asks for. */
static uint32_t turns_of(const TsOptions &options) {
    uint32_t turns = 0;
    if (motech_orientation_turns(static_cast<MoTechOrientation>(options.orientation), &turns) !=
        MOTECH_OK) {
        throw std::logic_error("The Screen Orientation holds a bad value");
    }
    return turns;
}

/** Turns the picture as Screen Orientation says, and on Android asks the activity for it. */
static std::string apply_orientation(const TsOptions &options) {
#ifdef __ANDROID__
    int32_t request = 0;
    if (motech_orientation_android_request(static_cast<MoTechOrientation>(options.orientation),
                                           &request) != MOTECH_OK ||
        !sys::android_request_orientation(request)) {
        return "Screen Orientation is unavailable";
    }
#endif
    sys::set_screen_turns(turns_of(options));
    return {};
}

/** Reduces the options to what the GPU needs to put a frame on screen. */
sys::Presentation presentation(const TsOptions &options) {
    sys::Presentation result{options.widescreen != 0, options.filter == kFilterLinear,
                             brightness_byte(options), static_cast<uint32_t>(options.crt),
                             static_cast<uint32_t>(options.oled_care)};
    result.turns = turns_of(options);
    return result;
}

/** The overlay covers the placed picture pixel for pixel. */
sys::Size overlay_design(sys::Size output, const TsOptions &options) {
    const sys::Rect placed = sys::fit_output(output, options.widescreen != 0);
    return {placed.w, placed.h};
}

/** Works out the scale of the GPU targets: the percent of the option, or one target row for each
 * row the picture has in the output. Without a GPU the automatic scale is the frame at its size. */
sys::Scale target_scale(const TsOptions &options, sys::Size output, int rows) {
    if (options.render_scale != sys::kRenderScaleAutomatic) {
        return sys::percent_scale(std::max(options.render_scale, sys::kRenderScaleMinPercent));
    }
    if (sys::kSoftwareVideo) {
        return sys::Scale{};
    }
    const int placed = sys::fit_output(output, options.widescreen != 0).h;
    return placed > 0 && rows > 0 ? sys::Scale{placed, rows} : sys::Scale{};
}

/** Walks the changed options and names the first one the host kind cannot apply. */
std::string unavailable_option(const TsOptions &next, const TsOptions &previous, int version,
                               bool native) {
    for (const auto &field : options_fields()) {
        if (next.*field.member == previous.*field.member) {
            continue;
        }
        if (!option_available(field, next, version, native)) {
            return std::string(field.label) + " is unavailable";
        }
    }
    return {};
}

/** Works out the widening and field of view the game is asked for in an output. */
ViewRequest view_request(sys::Size output, const TsOptions &options) {
    return {sys::view_aspect_scale(output, options.widescreen != 0), std::max(options.fov, 0)};
}

/** Turns the display options into a window request from the Resolution value. VRR swaps with
 *  VSync, and its Auto cap stays under the refresh so the display follows the picture. */
sys::Display display_request(sys::Size automatic, const TsOptions &options) {
    return {sys::display_mode_size(options.resolution, automatic), options.display_mode,
            options.sync != MOTECH_SYNC_OFF};
}

/** See the header: the MoTech cap of the two options. */
std::optional<uint32_t> frame_cap_mhz(const TsOptions &options, uint32_t display_mhz) {
    uint32_t cap = 0;
    if (motech_frame_limit_cap(static_cast<MoTechSyncMode>(options.sync),
                               frame_limit_of(options.frame_limit), display_mhz,
                               &cap) != MOTECH_OK) {
        return std::nullopt;
    }
    return cap;
}

/** Asks the pacer whether this field is shown under the cap the options give. */
bool FramePacer::due(uint64_t now_ns, const TsOptions &options, uint32_t display_mhz) {
    return pacer.due(now_ns, frame_cap_mhz(options, display_mhz).value_or(0));
}

/** Reads the interpolation alpha of the picture being presented. */
double interpolation_alpha() {
    return g_alpha.load(std::memory_order_relaxed);
}

/** See the header: places the picture that is drawn next. */
PictureAlpha::PictureAlpha(const sys::PicturePlace &place) {
    g_alpha.store(place.alpha, std::memory_order_relaxed);
    g_share.store(place.share, std::memory_order_relaxed);
}

/** See the header: the present is over. */
PictureAlpha::~PictureAlpha() {
    g_alpha.store(1.0, std::memory_order_relaxed);
    g_share.store(1.0, std::memory_order_relaxed);
}

/** See the header: the way from the view of a tick to the next, and the mouse since. */
bool interpolated_view(uint64_t tick, float (&out)[sys::kMatrixFloats]) {
    const sys::PicturePlace place{interpolation_alpha(), g_share.load(std::memory_order_relaxed)};
    if (sys::live_camera().view_from(tick, place.alpha, out) == sys::NextView::Unknown) {
        return false;
    }
    const Session &s = session();
    // In a paused level the mouse turns nothing.
    if (s.host.late_look && in_gameplay(s)) {
        s.host.late_look(tick, place, out);
    }
    return true;
}

namespace {
/** Reads the output of the presenter. Until a frame has shown it is the open window, and before
 *  that a 16 by 9 stand in. */
sys::Size known_output() {
    sys::Size output = sys::presenter().output();
#ifdef TS_WITH_SDL
    const bool unseen = output.w <= 0 || output.h <= 0;
    if (unseen && sys::window_open()) {
        output = sys::display().size;
    }
#endif
    return output.w > 0 && output.h > 0 ? output : sys::kAssumedOutput;
}

/** Hands the game the view the options and output ask for. */
void apply_view(const Session &s, sys::Size output, const TsOptions &options) {
    if (!s.host.view) {
        return;
    }
    const auto view = view_request(output, options);
    s.host.view(view.aspect_scale, view.fov);
}

/** Shapes what the game draws to an output: the widening of the world and the 2D layout. */
void shape_picture(const Session &s, sys::Size output, const TsOptions &options) {
    apply_view(s, output, options);
    const float widened = sys::view_aspect_scale(output, options.widescreen != 0);
    gs_gpu_set_layout(gs_2d_squeeze(widened), options.hud == 0,
                      static_cast<float>(options.hud_safe_zone));
}

/** How the overlay is sized and styled for a host: its design space, prompt family and cursor. */
struct OverlayView {
    sys::Size design;
    MoTechPromptFamily family;
    std::optional<DrawnCursor> cursor;
};

#ifdef TS_WITH_SDL
/** True on a host that sizes its own window and reads input through the event pump. */
constexpr bool kNativeHost = false;

/** Tells the store what the window looks like now so the options reflect it. */
void observe(Session &s) {
    if (!s.store) {
        return;
    }
    auto [size, mode, vsync] = sys::display();
    s.store->observe({size.w, size.h, mode, vsync});
}

/** Says whether the window is already open. */
bool host_display_open(const Session &) {
    return sys::window_open();
}

/** Opens the window sized from the first frame. */
void host_open_display(Session &s, Frame) {
    s.automatic = sys::kAutomaticWindow;
    sys::open_window(s.automatic);
}

/** Applies the resolution, display mode and Sync changes to the window. */
std::string apply_display(const Session &s, const TsOptions &next, const TsOptions &previous) {
    const auto request = display_request(s.automatic, next);
    const bool turned = next.orientation != previous.orientation;
    if (turned) {
        if (auto error = apply_orientation(next); !error.empty()) {
            return error;
        }
    }
    if (turned || next.resolution != previous.resolution ||
        next.display_mode != previous.display_mode) {
        auto error = sys::set_mode(request.size, request.mode, next.resolution != 0);
        if (!error.empty()) {
            return error;
        }
    }
    if (next.sync != previous.sync && !sys::set_vsync(request.vsync)) {
        return "Sync is unavailable";
    }
    return {};
}

/** Checks and applies the display options of a change, saving the window so it can be undone. */
std::string host_apply_display(Session &s, const TsOptions &next, const TsOptions &previous) {
    const bool resized =
        next.display_mode != previous.display_mode || next.resolution != previous.resolution;
    const bool redrawn = next.sync != previous.sync || next.orientation != previous.orientation;
    if (resized || redrawn) {
        sys::save_display();
        s.display_changed = true;
    }
    auto error = apply_display(s, next, previous);
    observe(s);
    return error;
}

/** Puts the window back after a refused change. */
void host_restore_display(Session &s) {
    if (s.display_changed) {
        sys::restore_display();
    }
}

/** Ties the options menu to the event pump and shows the window state in the options. */
void host_options_ready(Session &s) {
    ui::attach(*s.menu, *s.store, s.engine->console());
    // build_overlay draws the console from here on, so its key may open it.
    s.engine->register_console_renderer();
    observe(s);
}

/** Tells the options about the window after a restore. */
void host_options_restored(Session &s) {
    observe(s);
}

/** Pumps the window events so the pad and the menus stay current. */
void host_pump_input(Session &s, OptionsContext context) {
    if (!s.engine) {
        throw std::logic_error("The input opened without an engine");
    }
    ui::pump(context, in_gameplay(s), [&s] { s.engine->pump_input(); });
}

/** Reads the devices for the picture that is drawn next. The engine takes what they did with the
 *  next pump. */
void host_listen(const Session &s) {
    ui::listen(menu_context(s));
}

/** Starts a menu session with nothing to reset. */
void host_menu_begin(Session &) {}

/** Waits for one menu event, which also paces the loop. */
void host_menu_step(Session &, OptionsContext context, const sys::NativeInput &) {
    ui::wait(context);
}

/** Waits for one event of the support screen, which also paces the loop. */
void host_support_step(Session &, SupportScreen &screen, sys::Size, const sys::NativeInput &) {
    ui::wait(screen);
}

/** Needs no pause because the event wait paces the loop. */
void host_menu_pace(uint64_t) {}

/** Keeps the keys that closed the menu from reaching the game. */
void host_menu_end(Session &s) {
    ui::suppress();
    observe(s);
}

/** Takes no pad from the report because the pad layer read the events itself. */
void host_gameplay_input(Session &, const sys::NativeInput &) {}

/** Picks the overlay design for the window, which covers the whole output, with the mouse cursor
 *  while a menu shows. */
OverlayView host_overlay_view(const Session &, sys::Size, sys::Size output, OptionsMenu *menu) {
    std::optional<DrawnCursor> cursor;
    if (menu && menu->open()) {
        cursor = ui::cursor(menu_layout(menu->part(), menu->selected(), output.w, output.h));
    }
    return {output, ui::family(), cursor};
}

#else
/** True on a host that takes a fixed output and reads the pad from the presenter. */
constexpr bool kNativeHost = true;
/** The pad buttons and axes the guest reads. */
constexpr unsigned kPadButtons = 16;
constexpr unsigned kPadAxes = 4;
/** The positions of the left stick in the axes of a native input report. */
constexpr size_t kLeftStickX = 2;
constexpr size_t kLeftStickY = 3;

/** Native hosts have the display from the start. */
bool host_display_open(const Session &s) {
    return s.opened;
}

/** The native window comes from the activity, so there is nothing to open. */
void host_open_display(Session &, Frame) {}

/** The one display option of the native window is its orientation. */
std::string host_apply_display(Session &, const TsOptions &next, const TsOptions &previous) {
    return next.orientation == previous.orientation ? std::string{} : apply_orientation(next);
}

/** The native window is never changed, so there is nothing to restore. */
void host_restore_display(Session &) {}

/** Mounts the saved memory cards, as the native host has no pad layer to do it. */
void host_options_ready(Session &s) {
    const auto &active = s.store->effective();
    if (s.host.slots)
        s.host.slots(active.memory_card_1, active.memory_card_2);
}

/** Has nothing to tell the options after a restore. */
void host_options_restored(Session &) {}

/** The activity reports its input with each present, so there is nothing to read before one. */
void host_listen(const Session &) {}

/** Releases every pad button and stick so a held game input cannot leak into the menu. */
void host_menu_begin(Session &) {
    for (unsigned i = 0; i < kPadButtons; ++i)
        pad_host_button(i, false);
    for (unsigned i = 0; i < kPadAxes; ++i)
        pad_host_axis(i, kStickCenter);
}

/** Turns the pad report of the last frame into a menu key and steps the menu. */
void host_menu_step(Session &s, OptionsContext, const sys::NativeInput &input) {
    PadMemory &pad = s.pad;
    const uint16_t pressed = static_cast<uint16_t>(input.buttons & ~pad.prev_buttons);
    const auto key = menu_key_from_native(pressed, pad.prev_lx, pad.prev_ly,
                                          input.axes[kLeftStickX], input.axes[kLeftStickY]);
    pad.prev_buttons = input.buttons;
    pad.prev_lx = input.axes[kLeftStickX];
    pad.prev_ly = input.axes[kLeftStickY];
    if (key != OptionsKey::None)
        s.menu->step(key);
}

/** Hands the touches that waited to the support screen, which is drawn in a design of the frame
 *  size inside the placed picture. */
void take_support_taps(const Session &s, SupportScreen &screen, sys::Size design) {
    const sys::Rect placed = sys::fit_output(known_output(), presentation(effective(s)).widescreen);
    const MenuLayout layout = support_layout(design.w, design.h);
    sys::Event event;
    // A touch is a place on the glass, and the picture may be turned on it.
    const uint32_t turns = sys::screen_turns();
    const sys::Size glass = sys::turned_size(known_output(), turns);
    while (sys::tap_box().take(event)) {
        MoTechOrientationPoint place{};
        if (motech_orientation_point(
                turns, {static_cast<float>(glass.w), static_cast<float>(glass.h)},
                {static_cast<float>(event.x), static_cast<float>(event.y)}, &place) != MOTECH_OK) {
            throw std::logic_error("No such place on the turned picture");
        }
        const auto at = support_placed_point(placed, design, place.x, place.y);
        screen.touch(static_cast<uint64_t>(event.code), support_phase(event.type), at, layout);
    }
}

/** Turns the pad report of the last frame into a key of the support screen and takes its taps. */
void host_support_step(Session &s, SupportScreen &screen, sys::Size design,
                       const sys::NativeInput &input) {
    take_support_taps(s, screen, design);
    PadMemory &pad = s.pad;
    const uint16_t pressed = static_cast<uint16_t>(input.buttons & ~pad.prev_buttons);
    const auto key = menu_key_from_native(pressed, pad.prev_lx, pad.prev_ly,
                                          input.axes[kLeftStickX], input.axes[kLeftStickY]);
    pad.prev_buttons = input.buttons;
    pad.prev_lx = input.axes[kLeftStickX];
    pad.prev_ly = input.axes[kLeftStickY];
    if (key != OptionsKey::None)
        screen.step(key);
}

/** Holds the menu to one guest field per frame. */
void host_menu_pace(uint64_t frame_start_ns) {
    sys::sleep_for(sys::menu_wait_ns(frame_start_ns, sys::monotonic_ns(), sys::kNtscFieldNs));
}

/** Keeps the buttons held at close from reaching the game until they are released. */
void host_menu_end(Session &s) {
    s.pad.suppress_buttons = s.pad.prev_buttons;
}

/** Feeds the pad report of a frame to the guest, hiding buttons held since the menu closed. */
void host_gameplay_input(Session &s, const sys::NativeInput &input) {
    PadMemory &pad = s.pad;
    pad.prev_buttons = input.buttons;
    pad.prev_lx = input.axes[kLeftStickX];
    pad.prev_ly = input.axes[kLeftStickY];
    pad.suppress_buttons = static_cast<uint16_t>(pad.suppress_buttons & input.buttons);
    const auto effective_buttons = static_cast<uint16_t>(input.buttons & ~pad.suppress_buttons);
    for (unsigned i = 0; i < kPadButtons; ++i)
        pad_host_button(i, (effective_buttons & (1u << i)) != 0);
    for (unsigned i = 0; i < kPadAxes; ++i)
        pad_host_axis(i, input.axes[i]);
}

/** Picks the overlay design for the frame, which rides over the placed frame, with PlayStation
 *  prompts and no cursor. */
OverlayView host_overlay_view(const Session &, sys::Size frame_size, sys::Size, OptionsMenu *) {
    return {frame_size, MOTECH_PROMPT_PLAYSTATION, std::nullopt};
}

#endif

/** Reads the files of the data folder that holds the lighting. */
LightFiles light_files(const std::filesystem::path &folder) {
    return [folder](const std::string &name) -> std::optional<std::string> {
        std::string bytes;
        if (sys::read_file(folder / name, bytes) != sys::Read::ok) {
            return std::nullopt;
        }
        return bytes;
    };
}

/** Holds a change of Lighting or Shadows against the lighting data of the level in play. */
std::string apply_lighting(const Session &s, const TsOptions &next, const TsOptions &previous) {
    if (next.lighting_mode == previous.lighting_mode && next.shadows == previous.shadows) {
        return {};
    }
    const auto site = s.host.light_site ? s.host.light_site() : std::nullopt;
    if (!site) {
        return "Lighting is unavailable";
    }
    return lighting_refusal({next.lighting_mode, next.shadows != 0},
                            {previous.lighting_mode, previous.shadows != 0}, site->level,
                            light_files(site->folder), site->networked);
}

/** Holds a change of the cursor style against the pictures there are. */
std::string apply_cursor(const TsOptions &next, const TsOptions &previous) {
    const bool same = next.cursor == previous.cursor;
    if (same || next.cursor == kCursorNone || sys::menu_cursor(next.cursor) != nullptr) {
        return {};
    }
    return "This cursor has no pictures yet";
}

/** Mounts the memory cards a change asks for and returns the error text when a slot will not open.
 * The next present takes the Render Scale over. */
std::string apply_shared_options(const Session &s, const TsOptions &next,
                                 const TsOptions &previous) {
    const bool cards_changed = next.memory_card_1 != previous.memory_card_1 ||
                               next.memory_card_2 != previous.memory_card_2;
    if (cards_changed) {
        if (!s.host.slots || !s.host.slots(next.memory_card_1, next.memory_card_2)) {
            return "Cannot open memory card slot 2";
        }
    }
    const bool bodies_changed =
        next.ragdoll != previous.ragdoll || next.corpse_fade != previous.corpse_fade;
    if (bodies_changed) {
        if (!s.host.bodies) {
            return "Ragdolls are unavailable";
        }
        return s.host.bodies(next.ragdoll != 0, next.corpse_fade);
    }
    return {};
}

/** Says whether the run has no window, so no display option has anything to apply to. */
bool headless() {
    return sys::diagnostics().headless;
}

/** The apply callback of the options store: checks the change against the host and applies it. */
std::string apply_options(const TsOptions &next, const TsOptions &previous) {
    Session &s = session();
    s.display_changed = false;
    if (auto error = unavailable_option(next, previous, s.host.version, kNativeHost);
        !error.empty()) {
        return error;
    }
    if (auto error = apply_lighting(s, next, previous); !error.empty()) {
        return error;
    }
    if (auto error = apply_cursor(next, previous); !error.empty()) {
        return error;
    }
    if (!headless()) {
        if (auto error = host_apply_display(s, next, previous); !error.empty()) {
            return error;
        }
    }
    return apply_shared_options(s, next, previous);
}

/** The restore callback of the options store: undoes a refused change. */
void restore_options(const TsOptions &previous) {
    Session &s = session();
    if (!headless()) {
        host_restore_display(s);
        if (const auto error = apply_orientation(previous); !error.empty()) {
            dfs_write_text(stderr, "Screen Orientation was not restored: %s\n", error.c_str());
        }
    }
    if (s.host.slots) {
        s.host.slots(previous.memory_card_1, previous.memory_card_2);
    }
    if (s.host.bodies) {
        // The old choice was in force, so a refusal here can only repeat the one being undone.
        (void)s.host.bodies(previous.ragdoll != 0, previous.corpse_fade);
    }
    if (!headless()) {
        host_options_restored(s);
    }
}

/** Makes the options store over the engine, for a window and for a headless run alike. */
void make_store(Session &s) {
    if (!s.engine) {
        throw std::logic_error("The renderer opened without an engine");
    }
    s.store = std::make_unique<OptionsStore>(s.engine,
                                             AudioHost{&sys::audio_output(), sys::audio_opened()},
                                             apply_options, restore_options);
}

/** Puts the saved options in force and returns why the load was refused, empty when it was not. */
std::string load_options(Session &s) {
    TsOptions defaults;
    defaults.base_version = s.host.version;
    // The run already drew from its seed, so the reload must not pass through another one.
    defaults.rng_seed = s.store->effective().rng_seed;
    return s.store->load(defaults);
}

/** Loads the options from the engine and builds the menu over them. */
void init_options(Session &s) {
    make_store(s);
    s.menu = std::make_unique<OptionsMenu>(*s.store);
    s.menu->play = s.host.menu_sound;
    s.menu->error(load_options(s));
    host_options_ready(s);
}

/** Hands the display to the presenter and adds the GPU time of the present to the field
 *  telemetry, which stays unmarked when the device has no timer. */
sys::NativeInput show(const sys::GpuDisplay &display, const sys::Presentation &placement,
                      const sys::OverlayFrame *overlay_frame) {
    sys::Presenter &host = sys::presenter();
    const sys::NativeInput input = host.present(display, placement, overlay_frame);
    auto &telemetry = sys::telemetry_counters();
    if (const auto gpu_ns = host.last_gpu_ns(); telemetry.on && gpu_ns) {
        telemetry.gpu_ns += *gpu_ns;
        telemetry.gpu_timer = true;
    }
    return input;
}

/** The smoke the screen needs: under the options of the main menu, around a wallpaper page, and
 *  beside every other menu of a picture turned on its side. Upright, that picture is taller than it
 *  is wide, so a menu fills only a column of the window. */
sys::Backdrop backdrop_for(const Session &s, const OptionsMenu *shown, bool gameplay,
                           sys::Size output) {
    const bool column = sys::screen_turns() % 2 != 0 && output.h > output.w;
    const sys::Backdrop beside = column ? sys::Backdrop::Around : sys::Backdrop::None;
    if (shown) {
        return shown->context() == OptionsContext::Main ? sys::Backdrop::Alone : beside;
    }
    if (gameplay) {
        return sys::Backdrop::None;
    }
    return s.wallpaper_fields > 0 ? sys::Backdrop::Behind : beside;
}

/** Draws one frame through the presenter with the overlay the screen needs, and returns what the
 *  host reported. */
sys::NativeInput render_frame(Session &s, const sys::GpuDisplay &display, sys::Size size,
                              const TsOptions &options, OptionsMenu *menu) {
    const sys::Size output = known_output();
    // Read at every present, so a resized window has its shape and scale at the next field.
    shape_picture(s, output, options);
    gs_gpu_set_scale(target_scale(options, output, display.rows));
    const bool draw_menu = menu && menu->visible();
    OptionsMenu *shown = draw_menu ? menu : nullptr;
    const SupportScreen *support = s.support_up.get();
    const bool gameplay = in_gameplay(s);
    auto placement = presentation(options);
    // The support screen lies on the clouds alone, so the title of the guest does not show.
    placement.backdrop = support ? sys::Backdrop::Alone : backdrop_for(s, shown, gameplay, output);
    if (placement.backdrop != sys::Backdrop::None) {
        // A wallpaper page brings the phase of the guest. A menu without one has none, so the
        // waves run on the host clock at the speed of the front end.
        const int lines =
            s.host.version == kPalBaseVersion ? sys::kPalFieldLines : sys::kNtscFieldLines;
        placement.clouds_at = placement.backdrop == sys::Backdrop::Behind
                                  ? s.wallpaper_at
                                  : sys::phase_at(sys::monotonic_ns() / kNsPerMs, lines);
        placement.clouds = s.host.menu_clouds ? s.host.menu_clouds() : nullptr;
    }
    // The display stays on the GPU and brightness is a shader factor. A menu or counter rides
    // along as native quads, which the presenter draws over the placed display, so no pixel is
    // composed on the CPU.
    const bool console_up = s.engine && s.engine->console_open();
    if (overlay(draw_menu || support, options.fps, gameplay) == Overlay::None && !console_up) {
        return show(display, placement, nullptr);
    }
    const auto view = host_overlay_view(s, size, overlay_design(output, options), shown);
    const auto quads = build_overlay(shown, {options.fps != 0, gameplay, view.design, view.family,
                                             view.cursor, sys::presenter().presented(),
                                             static_cast<float>(options.hud_safe_zone), support,
                                             console_up ? s.engine->console() : nullptr});
    return show(display, placement, &quads);
}

/** Runs the options menu until it has left the screen, drawing the held frame behind it. */
void run_menu(Session &s, Frame frame, OptionsContext current, const ReturnToParent &back) {
    const uint64_t start = sys::monotonic_ns();
    host_menu_begin(s);
    uint64_t last = start;
    while (s.menu->visible()) {
        const uint64_t frame_start = sys::monotonic_ns();
        s.menu->advance(static_cast<double>(frame_start - last) /
                        static_cast<double>(sys::kNsPerSecond));
        last = frame_start;
        const auto input = render_frame(s, frame.display, frame.size, effective(s), s.menu.get());
        host_menu_step(s, current, input);
        if (s.menu->visible()) {
            host_menu_pace(frame_start);
        }
    }
    back();
    if (s.host.exclude_time) {
        s.host.exclude_time(sys::monotonic_ns() - start);
    }
    host_menu_end(s);
    s.pacer = {};
}

/** Runs the support screen from its swipe in to its swipe out. The guest stands still under it,
 *  so the title has not begun to widen when it leaves. */
void run_support(Session &s, Frame frame) {
    s.support_up = std::move(s.support);
    SupportScreen *const screen = s.support_up.get();
    screen->play = s.host.menu_sound;
    const uint64_t start = sys::monotonic_ns();
    host_menu_begin(s);
    screen->begin();
    // Touches are kept from here to the end of the screen and at no other time.
    sys::tap_box().open(true);
    uint64_t last = sys::monotonic_ns();
    while (!screen->done()) {
        const uint64_t frame_start = sys::monotonic_ns();
        screen->advance(static_cast<double>(frame_start - last) /
                        static_cast<double>(sys::kNsPerSecond));
        last = frame_start;
        const auto input = render_frame(s, frame.display, frame.size, effective(s), nullptr);
        host_support_step(s, *screen, frame.size, input);
        if (!screen->done()) {
            host_menu_pace(frame_start);
        }
    }
    sys::tap_box().open(false);
    if (s.host.exclude_time) {
        s.host.exclude_time(sys::monotonic_ns() - start);
    }
    host_menu_end(s);
    s.support_up.reset();
    s.pacer = {};
}

/** Keeps the display for the idle presents. */
void remember_held(Session &s, Frame frame) {
    const uint64_t tick = frame.display.view_tick;
    s.held_again = tick != 0 && tick == s.held_display.view_tick;
    s.held_display = frame.display;
    s.held_size = frame.size;
    s.held_at_ns = s.cadence.slot_ns = sys::monotonic_ns();
}

/** The held display with its meshes drawn again for the view of this present, or as it is when
 *  nothing in it moves. In a running level the view holds the mouse as it is now. */
sys::GpuDisplay turned_display(const Session &s) {
    sys::GpuDisplay display = s.held_display;
    if (display.view_tick != 0) {
        if (in_gameplay(s)) {
            host_listen(s);
        }
        (void)gs_gpu_redraw(display, interpolated_view);
    }
    return display;
}

/** The guest idle: draws the held frame again up to the frame cap until the next field. */
void idle_present(uint64_t until_ns) {
    Session &s = session();
    if (!s.store || menu_open(s) || s.held_size.w <= 0) {
        return;
    }
    const auto &options = s.store->effective();
    const auto cap = frame_cap_mhz(options, sys::display_refresh_mhz());
    if (!cap) {
        return;
    }
    const uint64_t tick = s.host.version == kPalBaseVersion ? sys::kPalFieldNs : sys::kNtscFieldNs;
    const sys::IdleSchedule plan{until_ns, s.held_at_ns, tick, *cap, kIdleGuardNs};
    // A picture is made only for a turn of the presenter, so none waits behind another.
    const uint64_t end_ns = std::min(until_ns, s.held_at_ns + tick - kIdleGuardNs);
    sys::present_between(
        plan, s.cadence,
        [until_ns, end_ns](uint64_t wake_ns) {
            sys::sleep_until(wake_ns);
            const uint64_t turn_ns = sys::presenter().await_turn(end_ns);
            return turn_ns < end_ns ? turn_ns : until_ns;
        },
        [&](double alpha) {
            const PictureAlpha placed(sys::PicturePlace{s.held_again ? 1.0 : alpha, alpha});
            (void)render_frame(s, turned_display(s), s.held_size, options, nullptr);
            return sys::monotonic_ns();
        });
}

/** Opens the display and the options once. The guest clock and the frame telemetry skip this, as
 *  they skip the menu, so it owes no fields and is no hitch. */
void open_session(Session &s, Frame frame) {
    const uint64_t opened_at = sys::monotonic_ns();
    s.opened = true;
    host_open_display(s, frame);
    init_options(s);
    shape_picture(s, known_output(), effective(s));
    sys::set_idle_hook(idle_present);
    if (s.host.on_open) {
        s.host.on_open();
    }
    if (s.host.exclude_time) {
        s.host.exclude_time(sys::monotonic_ns() - opened_at);
    }
}

/** Puts the saved options in force on a run with no window, which never presents and so never opens
 *  a session. It opens no window and no menu. Like that open, the load is no guest time. */
void open_headless_options(Session &s) {
    const uint64_t opened_at = sys::monotonic_ns();
    make_store(s);
    if (const auto refusal = load_options(s); !refusal.empty()) {
        dfs_write_text(stderr, "%s\n", refusal.c_str());
    }
    if (s.host.exclude_time) {
        s.host.exclude_time(sys::monotonic_ns() - opened_at);
    }
}
} // namespace

bool rooms_take() {
    Session &s = session();
    // Lighting is read here first, so a headless run opens its options no later than this.
    if (!s.store && headless()) {
        open_headless_options(s);
    }
    const auto site = s.host.light_site ? s.host.light_site() : std::nullopt;
    // A mark goes through guest memory, which every machine of a match holds alike.
    s.marks = s.store && site && !site->networked;
    if (!s.store || !site || site->networked) {
        return false;
    }
    const auto &options = s.store->effective();
    std::string why;
    // With no level in play there are no rooms to take, and the path only releases its old draws.
    const bool taken = s.rooms.take({options.lighting_mode, options.shadows != 0}, site->level,
                                    light_files(site->folder), why);
    if (!why.empty() && s.engine) {
        const std::string told = why + ". The game draws its own rooms.";
        s.engine->print(told);
        // A headless run has no console to read, and its captures must not pass for the chosen
        // mode.
        if (headless()) {
            dfs_write_text(stderr, "%s\n", told.c_str());
        }
    }
    return taken;
}

void rooms_view(const float (&view_projection)[sys::kMatrixFloats],
                std::span<const RoomColor> colors) {
    std::vector<RoomScale> rooms;
    rooms.reserve(colors.size());
    for (const RoomColor &color : colors) {
        rooms.push_back(
            {color.room, {color.scale[0], color.scale[1], color.scale[2]}, color.painted});
    }
    session().rooms.view(view_projection, sys::live_camera().newest(), std::move(rooms));
}

uint64_t rooms_draw(uint32_t room, uint32_t pass) {
    return session().rooms.draw(room, pass);
}

uint64_t world_begins(const float (&view_projection)[sys::kMatrixFloats], float near_plane,
                      float far_plane) {
    const auto seen = sys::live_camera().newest();
    if (!session().marks || !seen) {
        return 0;
    }
    WorldMark mark{*seen, {}, near_plane, far_plane};
    std::copy(std::begin(view_projection), std::end(view_projection),
              std::begin(mark.view_projection));
    return session().rooms.mark(mark);
}

uint64_t world_rests() {
    return session().marks ? session().rooms.mark(std::nullopt) : 0;
}

void offer_support(std::unique_ptr<SupportScreen> screen) {
    session().support = std::move(screen);
}

/** Installs the host callbacks. */
void configure(Host callbacks) {
    Session &s = session();
    s.host = callbacks;
    // The game draws its first field before there is a window, so it starts with the default shape.
    shape_picture(s, sys::kAssumedOutput, s.defaults);
}

/** Keeps the engine for the options, which open with the first frame. */
void use_engine(std::shared_ptr<Engine> engine) {
    session().engine = std::move(engine);
}

namespace {
/** Keeps where the waves of the wallpaper stand, and how long the backdrop still stays for it. */
void note_wallpaper(Session &s) {
    if (const auto at = s.host.menu_wallpaper ? s.host.menu_wallpaper() : std::nullopt) {
        s.wallpaper_at = *at;
        s.wallpaper_fields = kWallpaperHoldFields;
    } else if (s.wallpaper_fields > 0) {
        --s.wallpaper_fields;
    }
}

/** Tells the player once that Auto has no refresh rate to go by. */
void tell_no_cap(Session &s, const TsOptions &options, uint32_t display_mhz) {
    if (!s.told_no_cap && s.engine && !frame_cap_mhz(options, display_mhz)) {
        s.told_no_cap = true;
        s.engine->print("The display reports no refresh rate, so Auto shows each game frame once. "
                        "Set Frame Limit to a number for more.");
    }
}
} // namespace

/** Shows a frame: the one loop of every host. It opens the display, opens or runs the menu, holds
 *  the frame cap and presents. It runs inside a tick, so it reads the devices for its picture and
 *  never pumps the input of the game. */
void present(Frame frame) {
    if (!frame.valid()) {
        return;
    }
    Session &s = session();
    if (!host_display_open(s)) {
        open_session(s, frame);
    }
    note_wallpaper(s);
    const auto current = menu_context(s);
    auto back = s.menu && s.host.options_page ? s.host.options_page(current) : ReturnToParent{};
    if (back) {
        s.menu->open(current);
    }
    const auto &options = effective(s);
    if (s.menu && s.menu->visible()) {
        run_menu(s, frame, current, back);
        return;
    }
    if (s.support && s.wallpaper_fields > 0 && !in_gameplay(s)) {
        run_support(s, frame);
        return;
    }
    if (s.host.menu_waits && s.host.menu_waits()) {
        s.held_size = {};
        return;
    }
    const uint32_t display_mhz = sys::display_refresh_mhz();
    tell_no_cap(s, options, display_mhz);
    if (!s.pacer.due(sys::monotonic_ns(), options, display_mhz)) {
        return;
    }
    remember_held(s, frame);
    // A new frame shows the view of its own tick, and one that repeats a tick the view after it.
    // Both hold the mouse as the extra pictures do, or the view would jump between them.
    const PictureAlpha placed(sys::PicturePlace{s.held_again ? 1.0 : 0.0, 0.0});
    host_gameplay_input(s, render_frame(s, turned_display(s), frame.size, options, nullptr));
}

#ifdef TS_WITH_SDL
/** Pumps the window events once. */
void pump_input() {
    Session &s = session();
    host_pump_input(s, menu_context(s));
}

/** Says whether present has opened the window and the options. */
bool display_open() {
    return session().opened;
}
#endif
} // namespace dfs::renderer
