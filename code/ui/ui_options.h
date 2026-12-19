// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "client/in_public.h"
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

enum class OptionsContext { Unavailable, Main, Pause };
// Mobile builds run full screen always, so the Display Mode row with Windowed and Fullscreen stays
// hidden.
enum class OptionsPlatform { Desktop, Mobile };
constexpr OptionsPlatform host_options_platform() {
#ifdef __ANDROID__
    return OptionsPlatform::Mobile;
#else
    return OptionsPlatform::Desktop;
#endif
}
OptionsKey options_action(int code);
struct TsOptions : InputOptions {
    int display_mode, resolution, render_scale, unlock, cap_policy, cap_hz, vsync;
    int brightness, filter, msaa, fov, lighting, widescreen, hud, fps, cursor;
    int master, music, sfx;
    int skip_intro, base_version, language, mod_pack, memory_card_1, memory_card_2, enhanced_menus,
        cheats, unlocks;
    TsOptions();
    bool operator==(const TsOptions &) const = default;
};

struct OptionsField {
    Page page;
    const char *key, *label;
    int TsOptions::*member;
    int initial, min, max, step;
    std::vector<const char *> choices;
};
const std::vector<OptionsField> &options_fields();
const std::array<const char *, 16> &options_actions();

struct OptionsStyle {
    uint32_t panel, accent;
    bool full_screen;
};
struct OptionsSettings {
    virtual const TsOptions &effective() const = 0;
    virtual std::string request(const TsOptions &) = 0;
    virtual ~OptionsSettings() = default;
};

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
