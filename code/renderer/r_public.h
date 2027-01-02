// SPDX-License-Identifier: GPL-3.0-or-later
/** The public face of the renderer: frame submission, the present loop, layout from the options and
 *  the interpolation clock. One present loop serves every host through the sys Presenter. */
#pragma once
#include "sys/sys_gpu.h"
#include "sys/sys_interp.h"
#include "sys/sys_motech.h"
#include "sys/sys_public.h"
#include "sys/sys_time.h"
#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>

struct TsOptions;
enum class OptionsContext;
enum class OptionsKey;
enum class MenuCue;
class SupportScreen;

namespace dfs {
class Engine;
}

namespace dfs::renderer {
/** A finished guest frame: the display the GS bridge named on the GPU and the size the guest drew
 *  it at, in guest pixels before the Render Scale. */
struct Frame {
    sys::GpuDisplay display;
    sys::Size size;
    /** Says whether the display names a target and its source and the size hold pixels. */
    bool valid() const;
};
/** Where a frame lands in an output: the placed area, the filter and the brightness byte. */
struct Layout {
    sys::Rect destination;
    bool linear;
    uint8_t brightness;
};
/** Works out the placement of a source frame in an output from the options. */
Layout layout(sys::Size source, sys::Size output, const TsOptions &options);
/** Gives the GPU side of a frame for a host that sizes its own output: fit, filter and brightness
 *  from the options. */
sys::Presentation presentation(const TsOptions &options);
/** Gives the scale the options ask for the GPU targets. The automatic Render Scale gives a display
 *  of so many GS rows as many target rows as its picture has in the output. An output or a display
 *  without rows keeps the scale of the guest. */
sys::Scale target_scale(const TsOptions &options, sys::Size output, int rows);
/** What the game is asked to draw: how much wider than 4 by 3 the horizontal view is and the
 *  vertical field of view in degrees, zero for the original. Hor plus, so a wider output shows more
 *  to the sides at the same height. */
struct ViewRequest {
    float aspect_scale;
    int fov;
    bool operator==(const ViewRequest &) const = default;
};
/** Gives the size the menu and the frame counter are laid out in. The device maps the overlay onto
 *  the placed picture, so its design is that picture and nothing in it is stretched. */
sys::Size overlay_design(sys::Size output, const TsOptions &options);
/** Finds the label of the first changed option the host cannot apply, as "<label> is unavailable",
 *  empty when all apply. Widescreen, field of view and the Frame Limit apply on desktop and
 * native hosts alike. Lighting and Shadows pass here, and the level in play decides them. */
std::string unavailable_option(const TsOptions &next, const TsOptions &previous, int version,
                               bool native);
/** Works out the view the game is asked to draw for an output. */
ViewRequest view_request(sys::Size output, const TsOptions &options);
/** Tells how far the picture being presented sits between the current and the next tick, in [0, 1].
 *  One outside an extra idle present. A host that draws interpolated state reads it for each
 *  present. */
double interpolation_alpha();
/** Holds the place of one present while it is drawn: its interpolation_alpha, and the share of the
 *  running field that has passed. Both are one again after it. */
class PictureAlpha {
  public:
    explicit PictureAlpha(double alpha) : PictureAlpha(sys::PicturePlace{alpha, alpha}) {}
    explicit PictureAlpha(const sys::PicturePlace &place);
    ~PictureAlpha();
    PictureAlpha(const PictureAlpha &) = delete;
    PictureAlpha &operator=(const PictureAlpha &) = delete;
};
/** Writes the view (16 floats, row major, the layout the guest look at writes) that something drawn
 *  at a camera tick has in the picture being presented. It lies at interpolation_alpha on the way
 * to the view of the next tick, which the next picture of the guest shows, so nothing jumps there.
 * It stays put before a teleport or a camera cut. In a running level the host then turns it by what
 * the mouse did since. False for a tick the live camera does not keep. */
bool interpolated_view(uint64_t tick, float (&out)[sys::kMatrixFloats]);
/** Turns the Resolution, Display Mode and Sync options into a window request. */
sys::Display display_request(sys::Size automatic, const TsOptions &options);
/** The cap in millihertz that Sync and Frame Limit give on a display, or nothing when MoTech
 *  refuses the choice, as Auto does on a display that reports no refresh rate. */
std::optional<uint32_t> frame_cap_mhz(const TsOptions &options, uint32_t display_mhz);
/** The gameplay frame cap from the options, over the timing module's pacer. */
class FramePacer {
    sys::Pacer pacer;

  public:
    /** Tells whether the field at now_ns is shown under the cap the options ask for on a display.
     *  A display with no cap shows every field. */
    bool due(uint64_t now_ns, const TsOptions &options, uint32_t display_mhz);
};
/** Measures swapped frames per second over half second windows for the frame counter. */
class FpsCounter {
    uint64_t window_start_ns = 0;
    uint64_t last_ns = 0;
    uint64_t window_start_presented = 0;
    uint32_t displayed = 0;

    /** Starts a new counting window at now_ns, when presented displays had been swapped. */
    void restart_window(uint64_t now_ns, uint64_t presented);

  public:
    /** Reads the presenter's count of swapped displays at now_ns and returns the rate to show, zero
     *  while there is none yet. Calling it more often than the screen swaps does not raise it. */
    uint32_t sample(uint64_t now_ns, uint64_t presented);
    /** Forgets the counting window and the shown rate. */
    void reset();
};
/** What the overlay layer draws over a frame. */
enum class Overlay { None, Menu, Fps };
/** Decides the overlay: the menu when it is open, else the frame counter in gameplay. */
Overlay overlay(bool menu, bool fps, bool in_gameplay = true);
/** Turns a pad edge into a menu key: pressed buttons and sticks that crossed a threshold. */
OptionsKey menu_key_from_native(uint16_t pressed_buttons, int prev_lx, int prev_ly, int lx, int ly);
/** Reads the display of a frame back from the GPU and writes it as a PNG file. Returns false when
 *  it cannot. */
bool capture(const char *path, Frame frame);
/** Counts the frames capture has written. */
uint64_t captured();
/** Opens the presenter of a headless run and the hook that serves the device while the raster
 *  thread waits for a read. Call before the first guest field. */
void open_headless();
/** Takes a finished guest frame at a vsync for capture and for the window. True when this frame
 *  was the last capture the run asked for. It is not shown, and the caller ends the run. */
bool submit(uint64_t vsync, Frame frame);

/** The function the options menu runs when it closes to hand control back to its parent. */
using ReturnToParent = std::function<void()>;
/** The level in play and the data folder that holds the lighting. */
struct LightSite {
    std::optional<uint32_t> level; /**< Nothing in the menus, at boot and while loading. */
    std::filesystem::path folder;
    bool networked = false; /**< A networked match, which draws Authentic lighting. */
};
/** The red, green and blue channels of the color of a room. */
inline constexpr int kRoomColorChannels = 3;
/** The share of each colour channel that the animated light of a room leaves in this tick. */
struct RoomColor {
    uint32_t room;
    float scale[kRoomColorChannels];
    std::array<float, kRoomColorChannels + 1> painted; /**< As RoomScale has it. */
};
/** Starts a tick of the guest and says whether the host draws the rooms of the level in play. */
bool rooms_take();
/** Takes the camera, as MeshDraw takes it, and the room colors of the view drawn next. */
void rooms_view(const float (&view_projection)[sys::kMatrixFloats],
                std::span<const RoomColor> colors);
/** The native draw of one pass of one room, zero for none. */
uint64_t rooms_draw(uint32_t room, uint32_t pass);
/** Marks what the guest draws from here on as the world seen by its newest camera tick: the camera
 * as MeshDraw takes it and the planes of its projection. A present between two ticks then moves it
 * with the rooms. Returns the name of the mark, which no process counts, zero while rooms_take did
 * not start the tick of a local game. */
uint64_t world_begins(const float (&view_projection)[sys::kMatrixFloats], float near_plane,
                      float far_plane);
/** Marks what the guest draws from here on as still on the screen, as the weapon, the screen
 * effects and the HUD are. Zero as for world_begins. */
uint64_t world_rests();
/** The callbacks the present loop needs from the program that owns the guest. */
struct Host {
    OptionsContext (*context)();    /**< Which options menu the guest allows now. */
    void (*exclude_time)(uint64_t); /**< Tells the guest clock to skip host work. */
    int version;                    /**< The base game version, 2 for PAL. */
    bool (*slots)(bool, bool);      /**< Mounts the two memory card slots. */
    void (*on_open)();              /**< Runs once after the display and options exist. */
    ReturnToParent (*options_page)(OptionsContext) = nullptr; /**< Opens the menu page asked for. */
    bool (*in_gameplay)() = nullptr; /**< Says whether the guest is in a level. */
    /** Hands the game its view: the horizontal widening and the field of view of ViewRequest. */
    void (*view)(float aspect_scale, int fov) = nullptr;
    /** Turns the ragdolls on or off and sets the corpse fade in seconds, at once. Returns why it
     *  cannot, empty when done. */
    std::string (*bodies)(bool ragdoll, int corpse_fade) = nullptr;
    /** Says where the lighting of the level in play is. Nothing when the program cannot tell, and
     *  then Lighting stays Authentic. */
    std::optional<LightSite> (*light_site)() = nullptr;
    /** Where the waves of the menu wallpaper stand, when the guest drew one since the last call. */
    std::optional<sys::CloudPhase> (*menu_wallpaper)() = nullptr;
    /** The two cloud layers of the disc, or null when no disc holds them. The layers stay for the
     *  whole run. */
    const sys::CloudPair *(*menu_clouds)() = nullptr;
    /** Turns the view that a picture shows of a camera tick by what the mouse did and that view
     * does not hold yet. */
    void (*late_look)(uint64_t tick, const sys::PicturePlace &place,
                      float (&view)[sys::kMatrixFloats]) = nullptr;
    /** Plays a sound of the menu while the game stands still. */
    void (*menu_sound)(MenuCue) = nullptr;
    /** Says whether the options menu that was asked for waits for the match without the menu of the
     *  game. The picture on screen stays until it opens. */
    bool (*menu_waits)() = nullptr;
};
/** Hands over the support screen of this boot. It opens once, at the first picture of the menu
 *  wallpaper outside a level, and holds the guest until it has left. Call before the first
 *  present. */
void offer_support(std::unique_ptr<SupportScreen> screen);
/** Installs the host callbacks. Call before the first present. */
void configure(Host host);
/** Lends the engine whose cvars hold the options. Call before the first present. */
void use_engine(std::shared_ptr<Engine> engine);
/** Shows one guest frame: opens the display on the first call, runs the options menu when it is
 *  open, paces the gameplay frame cap and hands the frame to the presenter. */
void present(Frame frame);
#ifdef TS_WITH_SDL
/** Pumps the window events once so the pad and the menus stay current. Call it between two ticks.
 *  The game hears the events at the top of the next one. */
void pump_input();
/** Says whether the first frame has opened the window, from when on it has events to pump. */
bool display_open();
#endif
} // namespace dfs::renderer
