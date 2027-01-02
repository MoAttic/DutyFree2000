// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
/**
 * The options menu model. It builds the rows of each page and asks the settings store to apply
 * each change at once, so nothing is ever pending. The field table below is the one
 * list of every runtime switch, so the menu, the cvars and the diagnostics all read it.
 */
#include "client/in_public.h"
#include "motech/ui.h"
#include "sys/sys_diagnostics.h"
#include "sys/sys_time.h"
#include "ui/ui_audio.h"
#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

/** Where the menu was opened from, which decides its backdrop and which rows are editable. */
enum class OptionsContext { Unavailable, Main, Pause };
/** The kind of host the menu runs on. Mobile builds run full screen always, so the Display Mode row
 *  with Windowed and Fullscreen stays hidden. */
enum class OptionsPlatform { Desktop, Mobile };
/** The platform this binary was built for. */
constexpr OptionsPlatform host_options_platform() {
#ifdef __ANDROID__
    return OptionsPlatform::Mobile;
#else
    return OptionsPlatform::Desktop;
#endif
}
/** Maps a bound key or button code to the menu action it triggers. */
OptionsKey options_action(int code);
/** The values of the Frame Limit setting: Auto, a numeric cap in Hz, or Unlimited just above the
 *  highest number, so that the values rise in menu order. */
inline constexpr int kFrameLimitAuto = 0;
inline constexpr int kFrameLimitUnlimited = static_cast<int>(MOTECH_FRAME_LIMIT_HZ_RANGE) + 1;
/** The corpse fade that never fades a corpse, so they pile up, and the longest timed one. */
inline constexpr int kCorpseNeverFades = -1, kCorpseFadeMax = 86400;
/** The cursor styles are counted from zero. This choice after them leaves the cursor of the system.
 */
inline constexpr int kCursorNone = 2;
/** Turns a Frame Limit setting into the MoTech choice. */
MoTechFrameLimit frame_limit_of(int value);
/** Turns a MoTech choice into the Frame Limit setting. */
int frame_limit_value(MoTechFrameLimit limit);
/** The base version of the European game, whose console runs at the PAL rate. */
inline constexpr int kPalBaseVersion = 2;
/** The field rates of the two consoles, in hertz. */
inline constexpr uint32_t kNtscConsoleHz = 60, kPalConsoleHz = 50;
/** The active monitor as the host detected it. */
struct MonitorModes {
    std::vector<MoTechDisplayMode> modes;
    /** The refresh rate in millihertz, zero when the host does not report one. */
    uint32_t current_mhz = 0;
};
/** The Frame Limit values the menu offers on a monitor, rising from Auto to Unlimited. */
std::vector<int> frame_limit_stops(const MonitorModes &monitor, int base_version);
/** The Resolution values the menu offers on a monitor, rising from Auto. */
std::vector<int> resolution_stops(const MonitorModes &monitor);
/** Every player setting and developer switch as plain values. The cvars of the engine hold them. */
struct TsOptions : InputOptions {
    int display_mode{}, resolution{}, render_scale{};
    /** A MoTechSyncMode value. */
    int sync{};
    /** See kFrameLimitAuto and kFrameLimitUnlimited. */
    int frame_limit{};
    int brightness{}, filter{}, msaa{}, fov{}, widescreen{}, hud{}, fps{};
    /** A cursor style of dfs::sys::menu_cursor, or kCursorNone. */
    int cursor{};
    /** A MoTechLightBackend value, and whether characters cast real shadows. */
    int lighting_mode{}, shadows{};
    /** A MoTechCrtMode value and a MoTechOledCareMode value. Each filter has its own switch. */
    int crt{}, oled_care{};
    /** The percent of each dimension the HUD keeps clear on every side. */
    int hud_safe_zone{};
    /** Whether kills turn into ragdolls, and the seconds a corpse lies: kCorpseNeverFades keeps
     *  it and 0 fades it as the console does. */
    int ragdoll{}, corpse_fade{};
    /** Recentres the view while walking. */
    int auto_lookahead{};
    /** A MoTechOrientation value. A PC starts at 0 degrees and Android at landscape. */
    int orientation{};
    int skip_intro{}, base_version{}, language{}, mod_pack{}, memory_card_1{}, memory_card_2{},
        enhanced_menus{}, cheats{}, unlocks{};
    int diag_realtime{}, diag_headless{}, diag_telemetry_fields{}, diag_capture_every{},
        diag_capture_max{};
    int diag_gs_display_log{}, diag_cd_log{}, diag_rpc_log{}, diag_sound_log{}, diag_pad_debug{};
    int diag_audio_stats{}, diag_vu1_interpret_only{};
    int diag_checkpoint_limit{}, diag_native_promote{};
    /** Shows the Developer tab. */
    int diag_developer{};
    /** The scancode of the key that opens and closes the console, zero for none. */
    int console_key = binding::Grave;
    /** The seed of the run in decimal digits, 0 for a new one each time. */
    std::string rng_seed = "0";
    std::string diag_capture_dir, diag_gs_log, diag_call_trace, diag_audio_dump;
    std::string diag_vu1_capture_dir, diag_region, diag_pad_profile, diag_memory_card_dir;
    std::string diag_oracle_functions, diag_oracle_record;
    TsOptions();
    bool operator==(const TsOptions &) const = default;
};

/** One numeric or choice setting with its page, key, label and legal range. */
struct OptionsField {
    Page page;
    const char *key, *label;
    int TsOptions::*member;
    int initial, min, max, step;
    std::vector<const char *> choices;
    /** The setting has no highest value a player could step over, so the menu stops at both ends.
     */
    bool endless = false;
    /** The menu shows a bar beside the number. */
    bool slider = false;
    /** The only values the setting takes, rising from min to max, for one whose values are not
     *  evenly spaced. It is empty for a setting that moves by step. */
    std::vector<int> stops = {};
};
/** One text setting that the menu cannot edit. The console and the settings file set it. */
struct OptionsText {
    const char *key;
    std::string TsOptions::*member;
};
/** The table of numeric and choice settings, in menu order. */
const std::vector<OptionsField> &options_fields();
/** The table of text settings: the run seed, and the paths and profile names of the developer
 *  switches. */
const std::vector<OptionsText> &options_texts();
/** The names of the bindable actions in binding order. */
const std::array<const char *, kBindableActions> &options_actions();
/** Converts the staged developer switches into the diagnostics the kernel and shims read. */
dfs::sys::Diagnostics diagnostics_of(const TsOptions &options);

/** The question a zoombox asks over the page. */
enum class OptionsBox { None, Reset, Picture };
/** The sounds of the menu by their number in the sound table of the game: the cursor moves, a tab
 *  flips, a page opens or a question is answered, then a value changes, then a page closes or a
 *  press is refused. Unlock is the sound of the unlock notice, which the support screen swipes in
 *  with. */
enum class MenuCue { Move = 140, Change = 141, Back = 142, Unlock = 145 };
/** How long a new picture waits for an answer before the old one returns, in seconds. */
constexpr double kPictureSeconds = 15.0;
/** The longest a tab flip, a page change or the opening of the menu takes, in seconds. */
constexpr double kOptionsPageSeconds = 0.05;
/** How long a zoombox takes to grow, in seconds. It leaves as fast as a page does. */
constexpr double kOptionsBoxSeconds = 0.166666667;

/** The store the menu reads the effective options from and sends confirmed changes to. */
struct OptionsSettings {
    virtual const TsOptions &effective() const = 0;
    virtual std::string request(const TsOptions &) = 0;
    /** The modes of the active monitor, which the Display page lists. */
    virtual MonitorModes monitor() const = 0;
    /** The audio options, which the Volume and Output pages list. */
    virtual const GameAudio &audio() const = 0;
    /** Moves an audio option one press and saves it. Returns an error text, empty on success. */
    virtual std::string change_audio(const char *id, int direction) = 0;
    /** Puts the volumes and switches back to the defaults and saves them. */
    virtual std::string reset_audio() = 0;
    /** Tells the audio options that the window gained or lost focus. */
    virtual void focus_audio(bool focused) = 0;
    virtual ~OptionsSettings() = default;
};

/** The options menu: its tabs, their pages, the zoombox, the motion and the binding capture. */
class OptionsMenu : public PointerMenu {
  public:
    explicit OptionsMenu(OptionsSettings &store, OptionsPlatform platform = host_options_platform())
        : store_(store), platform_(platform) {}
    OptionsPlatform platform() const {
        return platform_;
    }
    bool open() const {
        return open_;
    }
    /** Whether anything of the menu is on screen: open, or still on its way out. */
    bool visible() const {
        return open_ || stack_.count > 0;
    }
    OptionsContext context() const {
        return context_;
    }
    /** The page of settings, or the tab while none is open. */
    Page page() const {
        return path_.back().page;
    }
    /** What stands on the page, which stays behind a zoombox. */
    MenuPart page_part() const {
        return path_.size() > 1 ? MenuPart::Page : MenuPart::Tab;
    }
    /** What takes the input. */
    MenuPart part() const {
        return boxed() ? MenuPart::Box : page_part();
    }
    /** The row in focus: of the zoombox while one is up, else of the page. */
    size_t selected() const {
        return boxed() ? answer_ : path_.back().selection;
    }
    /** The row in focus on the page, which stays behind a zoombox. */
    size_t page_selected() const {
        return path_.back().selection;
    }
    OptionsBox box() const {
        return box_;
    }
    bool boxed() const {
        return box_ != OptionsBox::None;
    }
    /** The name of the tab. */
    std::string title() const;
    /** The question of the zoombox, with the seconds left where it counts down. */
    std::string question() const;
    /** The text of the help line: the last refusal, else why the row in focus is locked, else its
     *  value when the row has no room for it. */
    std::string help();
    /** The rows of the zoombox while one is up, else of the page. */
    std::vector<OptionsRow> rows() override;
    /** The rows of the page, which stay behind a zoombox. */
    std::vector<OptionsRow> page_rows();
    const std::string &error() const {
        return error_;
    }
    void error(std::string text) {
        error_ = std::move(text);
    }
    bool capturing() const {
        return capture_;
    }
    /** The scheme whose inputs the waiting capture takes. The console key is a keyboard one. */
    int binding_scheme() const {
        return console_capture_ ? 0 : scheme_;
    }
    void capture(int code);
    void devices(std::vector<std::string> devices) {
        devices_ = std::move(devices);
    }
    std::function<std::string(int, int)> vibrate;
    /** Plays a sound of the game. */
    std::function<void(MenuCue)> play;
    void step(OptionsKey key) override;
    void focus(size_t row) override;
    void open(OptionsContext context);
    void close();
    /** Moves the transitions and the countdown on by an elapsed time in seconds. */
    void advance(double seconds);
    /** How much of the page in focus is shown, 0 to 1. */
    float shown() const;
    /** How far the menu itself has opened, 0 to 1, which fades the pause scrim in. */
    float opened() const;
    /** How far the zoombox has grown, 0 to 1. It falls back to 0 after an answer. */
    float grown() const {
        return static_cast<float>(zoom_.progress);
    }
    /** The time the menu has been open, in seconds, which drives the flash of the focus. */
    double clock() const {
        return clock_;
    }

  private:
    struct Location {
        Page page;
        size_t selection = 0;
    };
    struct Row : OptionsRow {
        std::function<void(int)> action;
    };
    /** How a row behaves: whether it answers input and whether the left and right keys adjust it,
     *  and why not. */
    struct RowFlags {
        constexpr RowFlags(bool enabled_ = true, bool adjustable_ = false, const char *why_ = "")
            : enabled(enabled_), adjustable(adjustable_), why(why_) {}
        bool enabled;
        bool adjustable;
        const char *why;
    };
    static void add(std::vector<Row> &rows, std::string label, std::string value,
                    std::function<void(int)> action, RowFlags flags = {});
    std::vector<Row> build_rows();
    void step_back();
    void step_rows(OptionsKey key);
    void bind(int code);
    void bind_console(int code);
    void add_console_rows(std::vector<Row> &rows, const TsOptions &options);
    void answer(bool yes);
    void ask(OptionsBox box);
    void enter(Page child);
    void leave();
    void flip(int direction);
    void sound(MenuCue cue) const;
    void push_page(Page next);
    void select(size_t row);
    void activate(OptionsKey key, const Row &entry);
    void change(const TsOptions &next);
    void restore_picture();
    void reset_enhanced();
    const char *blocked_reason(const OptionsField &field) const;
    void add_links(std::vector<Row> &rows);
    void add_field_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_field_row(std::vector<Row> &rows, const OptionsField &field, const TsOptions &options,
                       const MonitorModes &monitor);
    void add_audio_rows(std::vector<Row> &rows);
    void add_player_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_port_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_fixed_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_gamepad_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_binding_rows(std::vector<Row> &rows, const TsOptions &options);
    int assigned_device(const TsOptions &options, int player) const;
    std::string device_name(int device) const;
    OptionsSettings &store_;
    OptionsPlatform platform_;
    bool open_ = false, capture_ = false;
    /** Whether the waiting capture is for the console key. */
    bool console_capture_ = false;
    OptionsContext context_ = OptionsContext::Unavailable;
    OptionsBox box_ = OptionsBox::None;
    size_t answer_ = 0;
    /** The display mode and resolution that return when a new picture is not kept. */
    int prior_mode_ = 0, prior_resolution_ = 0;
    double countdown_ = 0.0, clock_ = 0.0;
    MoTechUiStack stack_{};
    MoTechUiPage zoom_{};
    /** How far the tab in focus has flipped in. */
    MoTechUiTransition flip_{};
    std::vector<Location> path_{{Page::Video}};
    std::vector<std::string> devices_;
    int player_ = 0, scheme_ = 0, action_ = 0, slot_ = 0;
    std::string error_;
};
