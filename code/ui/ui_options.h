// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
/**
 * The options menu model. It stages edits of the canonical options, builds the rows of each page
 * and asks the settings store to apply what the player confirms. The field table below is the one
 * list of every runtime switch, so the menu, the cvars and the diagnostics all read it.
 */
#include "client/in_public.h"
#include "sys/sys_diagnostics.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

/** Where the menu was opened from, which decides its style and which rows are editable. */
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
/** Every player setting and developer switch as plain values. The cvars of the engine hold them. */
struct TsOptions : InputOptions {
    int display_mode{}, resolution{}, render_scale{}, unlock{}, cap_policy{}, cap_hz{}, vsync{};
    int brightness{}, filter{}, msaa{}, fov{}, lighting{}, widescreen{}, hud{}, fps{}, cursor{};
    int master{}, music{}, sfx{};
    int skip_intro{}, base_version{}, language{}, mod_pack{}, memory_card_1{}, memory_card_2{},
        enhanced_menus{}, cheats{}, unlocks{};
    int diag_realtime{}, diag_headless{}, diag_telemetry_fields{}, diag_capture_every{},
        diag_capture_max{};
    int diag_gs_display_log{}, diag_cd_log{}, diag_rpc_log{}, diag_sound_log{}, diag_pad_debug{};
    int diag_audio_stats{}, diag_vu1_interpret_only{};
    int diag_checkpoint_limit{}, diag_native_promote{};
    /** The seed of the run in decimal digits, 0 for a new one each time. */
    std::string rng_seed = "0";
    std::string diag_capture_dir, diag_gs_log, diag_call_trace, diag_audio_dump;
    std::string diag_vu1_capture_dir, diag_region, diag_pad_profile, diag_memory_card_dir;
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
    /** The menu shows a percent and the cvar holds it as a fraction, such as 0.65. */
    bool fraction = false;
    /** The setting has no highest value a player could step over, so the menu stops at both ends.
     */
    bool endless = false;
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

/** The colours and layout of the panel for one context. */
struct OptionsStyle {
    uint32_t panel, accent;
    bool full_screen;
};
/** The store the menu reads the effective options from and sends confirmed changes to. */
struct OptionsSettings {
    virtual const TsOptions &effective() const = 0;
    virtual std::string request(const TsOptions &) = 0;
    virtual ~OptionsSettings() = default;
};

/** The staged options menu with its page path, selection and binding capture. */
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
    Page page() const {
        return path_.back().page;
    }
    size_t selected() const {
        return path_.back().selection;
    }
    OptionsStyle style() const;
    std::string title() const;
    std::vector<OptionsRow> rows() override;
    const TsOptions &staged() const {
        return staged_ ? *staged_ : store_.effective();
    }
    bool dirty() const {
        return staged_ && !(*staged_ == store_.effective());
    }
    const std::string &error() const {
        return error_;
    }
    void error(std::string text) {
        error_ = std::move(text);
    }
    bool take_quit();
    bool capturing() const {
        return capture_;
    }
    int binding_scheme() const {
        return scheme_;
    }
    void capture(int code);
    void devices(std::vector<std::string> devices) {
        devices_ = std::move(devices);
    }
    std::function<std::string(int, int)> vibrate;
    void step(OptionsKey key) override;
    void focus(size_t row) override;
    void open(OptionsContext context);
    void close();

  private:
    struct Location {
        Page page;
        size_t selection = 0;
    };
    struct Row : OptionsRow {
        std::function<void(int)> action;
    };
    std::vector<Row> build_rows();
    void step_back();
    void activate(OptionsKey key, const Row &entry);
    /** How a row behaves: whether it answers input and whether the left and right keys adjust it.
     */
    struct RowFlags {
        RowFlags(bool enabled_ = true, bool adjustable_ = false)
            : enabled(enabled_), adjustable(adjustable_) {}
        bool enabled;
        bool adjustable;
    };
    static void add(std::vector<Row> &rows, std::string label, std::string value,
                    std::function<void(int)> action, RowFlags flags = {});
    bool field_enabled(const OptionsField &field, const TsOptions &options) const;
    void add_navigation(std::vector<Row> &rows);
    void add_field_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_field_row(std::vector<Row> &rows, const OptionsField &field, const TsOptions &options);
    void add_enhanced_reset(std::vector<Row> &rows);
    void add_assign_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_gamepad_rows(std::vector<Row> &rows, const TsOptions &options);
    void add_binding_rows(std::vector<Row> &rows, const TsOptions &options);
    int assigned_device(const TsOptions &options, int player) const;
    std::string device_name(int device) const;
    void stage(const TsOptions &options);
    void leave();
    void resolve(bool apply);
    OptionsSettings &store_;
    OptionsPlatform platform_;
    std::optional<TsOptions> staged_;
    bool open_ = false, quit_ = false, capture_ = false, confirm_ = false;
    OptionsContext context_ = OptionsContext::Unavailable;
    std::vector<Location> path_{{Page::Root}};
    std::vector<std::string> devices_;
    int player_ = 0, scheme_ = 0, action_ = 0, slot_ = 0;
    std::string error_;
};
