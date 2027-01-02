// SPDX-License-Identifier: GPL-3.0-or-later
#include "options_store.h"
#include "client/snd_public.h"
#include "sys/sys_controls.h"
#include "sys/sys_display_modes.h"
#include "sys/sys_public.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace {
/** The error of a settings file that will not write. */
constexpr const char *kCannotSave = "Cannot save config.cfg";

/** One option as a cvar: its name, the text of its value and the reader of that text. The reader
 *  answers false and changes nothing for a text outside the legal values. */
struct Slot {
    std::string name;
    std::function<std::string(const TsOptions &)> encode;
    std::function<bool(TsOptions &, const char *)> decode;
};

/** Writes whole numbers with one space between them. */
template <class List> std::string join(const List &values) {
    std::string out;
    for (const auto value : values) {
        out += (out.empty() ? "" : " ") + std::to_string(int(value));
    }
    return out;
}

/** Reads as many whole numbers as a list holds, one space apart, each from low to high. */
template <class List> bool split(std::string_view text, List &out, int low, int high) {
    List parsed = out;
    const char *at = text.data();
    const char *const end = at + text.size();
    for (auto it = parsed.begin(); it != parsed.end(); ++it) {
        if (it != parsed.begin()) {
            if (at == end || *at != ' ') {
                return false;
            }
            ++at;
        }
        int number = 0;
        const auto [next, error] = std::from_chars(at, end, number);
        if (error != std::errc() || number < low || number > high) {
            return false;
        }
        *it = static_cast<typename List::value_type>(number);
        at = next;
    }
    if (at != end) {
        return false;
    }
    out = parsed;
    return true;
}

/** Reads one number for each seat, for any number of seats from one on. */
template <class T> bool split_seats(std::string_view text, std::vector<T> &out, int low, int high) {
    std::vector<T> seats(static_cast<size_t>(std::ranges::count(text, ' ')) + 1);
    if (!split(text, seats, low, high)) {
        return false;
    }
    out = std::move(seats);
    return true;
}

/** Tells whether a value inside the range of a field is one the menu can reach. */
bool offers(const OptionsField &field, int value) {
    if (!field.stops.empty()) {
        return std::binary_search(field.stops.begin(), field.stops.end(), value);
    }
    return (int64_t(value) - field.min) % field.step == 0;
}

/** Describes the Sync setting in the text MoTech saves. */
Slot sync_slot(const OptionsField &field) {
    return {field.key,
            [](const TsOptions &options) {
                return std::string(motech_sync_mode_key(static_cast<MoTechSyncMode>(options.sync)));
            },
            [](TsOptions &options, const char *text) {
                MoTechSyncMode mode{};
                if (motech_sync_mode_parse(text, &mode) != MOTECH_OK) {
                    return false;
                }
                options.sync = mode;
                return true;
            }};
}

/** Describes the Screen Orientation setting in the words MoTech saves. */
Slot orientation_slot(const OptionsField &field) {
    return {field.key,
            [](const TsOptions &options) {
                const auto value = static_cast<MoTechOrientation>(options.orientation);
                const char *key = motech_orientation_key(value);
                if (!key) {
                    throw std::logic_error("The Screen Orientation holds a bad value");
                }
                return std::string(key);
            },
            [](TsOptions &options, const char *text) {
                MoTechOrientation value{};
                if (motech_orientation_parse(text, &value) != MOTECH_OK) {
                    return false;
                }
                options.orientation = static_cast<int>(value);
                return true;
            }};
}

/** Describes the Frame Limit setting in the text MoTech saves, which takes any numeric cap in its
 *  range, listed by the menu or not. */
Slot frame_limit_slot(const OptionsField &field) {
    return {field.key,
            [](const TsOptions &options) {
                char text[MOTECH_FRAME_LIMIT_TEXT_MAX] = {};
                if (motech_frame_limit_key(frame_limit_of(options.frame_limit), text,
                                           sizeof(text)) != MOTECH_OK) {
                    throw std::logic_error("The Frame Limit holds a bad value");
                }
                return std::string(text);
            },
            [](TsOptions &options, const char *text) {
                MoTechFrameLimit limit{};
                if (motech_frame_limit_parse(text, &limit) != MOTECH_OK) {
                    return false;
                }
                options.frame_limit = frame_limit_value(limit);
                return true;
            }};
}

/** Describes the Corpse fade setting, which takes any number of seconds, listed or not. */
Slot corpse_fade_slot(const OptionsField &field) {
    return {field.key, [](const TsOptions &options) { return std::to_string(options.corpse_fade); },
            [](TsOptions &options, const char *text) {
                std::array<int, 1> number{};
                if (!split(text, number, kCorpseNeverFades, kCorpseFadeMax)) {
                    return false;
                }
                options.corpse_fade = number[0];
                return true;
            }};
}

/** The saved text of a Resolution value: "auto" or the width, an x and the height. */
std::string resolution_key(int value) {
    if (value == dfs::sys::kResolutionAuto) {
        return "auto";
    }
    const auto size = dfs::sys::resolution_size(value);
    return std::to_string(size.w) + "x" + std::to_string(size.h);
}

/** Describes the Resolution setting, which takes any size, listed by the monitor or not. */
Slot resolution_slot(const OptionsField &field) {
    return {field.key, [](const TsOptions &options) { return resolution_key(options.resolution); },
            [](TsOptions &options, const char *text) {
                if (std::string_view(text) == "auto") {
                    options.resolution = dfs::sys::kResolutionAuto;
                    return true;
                }
                const char *const end = text + std::strlen(text);
                dfs::sys::Size size{};
                const auto wide = std::from_chars(text, end, size.w);
                if (wide.ec != std::errc() || wide.ptr == end || *wide.ptr != 'x') {
                    return false;
                }
                const auto tall = std::from_chars(wide.ptr + 1, end, size.h);
                const bool wide_fits = size.w > 0 && size.w <= dfs::sys::kResolutionWidthMax;
                const bool tall_fits = size.h > 0 && size.h <= dfs::sys::kResolutionHeightMax;
                const bool read = tall.ec == std::errc() && tall.ptr == end;
                if (!read || !wide_fits || !tall_fits) {
                    return false;
                }
                const int value = dfs::sys::resolution_value(size);
                if (resolution_key(value) != text) {
                    return false;
                }
                options.resolution = value;
                return true;
            }};
}

/** Describes a numeric or choice field of the menu table. */
Slot field_slot(const OptionsField &field) {
    return {field.key,
            [&field](const TsOptions &options) { return std::to_string(options.*field.member); },
            [&field](TsOptions &options, const char *text) {
                std::array<int, 1> number{};
                if (!split(text, number, field.min, field.max) || !offers(field, number[0])) {
                    return false;
                }
                options.*field.member = number[0];
                return true;
            }};
}

/** Accepts a text that the settings file can hold and that its setting allows. */
bool valid_text(const OptionsText &entry, const std::string &text) {
    if (entry.member == &TsOptions::rng_seed) {
        uint64_t seed = 0;
        return motech_rng_parse_seed(text.c_str(), &seed) == MOTECH_OK;
    }
    if (entry.member == &TsOptions::diag_region) {
        return text.empty() || text == "us" || text == "eu";
    }
    return text.find_first_of("\"\r\n") == text.npos;
}

/** Describes a text setting. */
Slot text_slot(const OptionsText &entry) {
    return {entry.key, [&entry](const TsOptions &options) { return options.*entry.member; },
            [&entry](TsOptions &options, const char *text) {
                if (!valid_text(entry, text)) {
                    return false;
                }
                options.*entry.member = text;
                return true;
            }};
}

/** Describes the two input codes of one action in one scheme, such as bind_key_start. */
Slot binding_slot(size_t scheme, size_t action) {
    std::string name = scheme == 0 ? "bind_key_" : "bind_pad_";
    for (const char *c = options_actions()[action]; *c != '\0'; ++c) {
        name += static_cast<char>(*c >= 'A' && *c <= 'Z' ? *c - 'A' + 'a' : *c);
    }
    return {std::move(name),
            [=](const TsOptions &options) { return join(options.bindings[scheme][action]); },
            [=](TsOptions &options, const char *text) {
                return split(text, options.bindings[scheme][action], 0, TsOptions::default_binding);
            }};
}

/** Describes the key of the console as a keyboard scancode, zero for none. */
Slot console_key_slot() {
    return {"bind_key_console",
            [](const TsOptions &options) { return std::to_string(options.console_key); },
            [](TsOptions &options, const char *text) {
                std::array<int, 1> number{};
                if (!split(text, number, 0, binding::mouse - 1)) {
                    return false;
                }
                options.console_key = number[0];
                return true;
            }};
}

/** Builds the slot of every option. */
std::vector<Slot> build_slots() {
    std::vector<Slot> all;
    for (const auto &field : options_fields()) {
        if (field.member == &TsOptions::sync) {
            all.push_back(sync_slot(field));
        } else if (field.member == &TsOptions::frame_limit) {
            all.push_back(frame_limit_slot(field));
        } else if (field.member == &TsOptions::orientation) {
            all.push_back(orientation_slot(field));
        } else if (field.member == &TsOptions::resolution) {
            all.push_back(resolution_slot(field));
        } else if (field.member == &TsOptions::corpse_fade) {
            all.push_back(corpse_fade_slot(field));
        } else {
            all.push_back(field_slot(field));
        }
    }
    for (const auto &entry : options_texts()) {
        all.push_back(text_slot(entry));
    }
    all.push_back({"devices", [](const TsOptions &options) { return join(options.devices); },
                   [](TsOptions &options, const char *text) {
                       return split_seats(text, options.devices, -1,
                                          std::numeric_limits<int>::max());
                   }});
    all.push_back({"plugged", [](const TsOptions &options) { return join(options.plugged); },
                   [](TsOptions &options, const char *text) {
                       return split_seats(text, options.plugged, 0, 1);
                   }});
    for (size_t scheme = 0; scheme < TsOptions{}.bindings.size(); ++scheme) {
        for (size_t action = 0; action < options_actions().size(); ++action) {
            all.push_back(binding_slot(scheme, action));
        }
    }
    all.push_back(console_key_slot());
    return all;
}

/** Lists the slot of every option once. */
const std::vector<Slot> &slots() {
    static const std::vector<Slot> all = build_slots();
    return all;
}

/** Reads the options out of the cvars of an engine. */
TsOptions snapshot(const dfs::Engine &engine) {
    TsOptions options;
    for (const auto &slot : slots()) {
        if (!slot.decode(options, engine.get(slot.name))) {
            throw std::logic_error("The setting " + slot.name + " holds a bad value");
        }
    }
    return options;
}

/** Marks a change that the store makes itself, so it does not hear its own echo. */
class Busy {
    bool &flag_;
    const bool before_;

  public:
    /** Sets the mark. */
    explicit Busy(bool &flag) : flag_(flag), before_(std::exchange(flag, true)) {}
    /** Puts the mark back. */
    ~Busy() {
        flag_ = before_;
    }
    Busy(const Busy &) = delete;
    Busy &operator=(const Busy &) = delete;
};
} // namespace

OptionsStore::OptionsStore(std::shared_ptr<dfs::Engine> engine, const AudioHost &host, Apply apply,
                           Restore restore)
    : engine_(std::move(engine)), apply_(std::move(apply)), restore_(std::move(restore)),
      host_(host) {
    if (!engine_ || bool(apply_) != bool(restore_)) {
        throw std::invalid_argument("Options need an engine, and apply requires restore");
    }
    const TsOptions defaults;
    for (const auto &slot : slots()) {
        engine_->declare(slot.name, slot.encode(defaults), [&slot](const char *text) {
            TsOptions scratch;
            return slot.decode(scratch, text);
        });
    }
    effective_ = snapshot(*engine_);
    bind_console();
    g_auto_lookahead = effective_.auto_lookahead != 0;
    open_audio();
    engine_->observe(changed, this);
}

OptionsStore::~OptionsStore() {
    engine_->unobserve(changed, this);
}

/** Builds the audio options over the values the cvars hold now. */
void OptionsStore::open_audio() {
    audio_ = std::make_unique<GameAudio>(
        engine_->cvars(), host_, focused_,
        [engine = engine_.get()](const std::string &line) { engine->print(line); });
}

/** Saves after a change of an audio option, and keeps the first error. */
std::string OptionsStore::save_audio(std::string error) {
    if (!engine_->save() && error.empty()) {
        return kCannotSave;
    }
    return error;
}

std::string OptionsStore::change_audio(const char *id, int direction) {
    const Busy busy(busy_);
    auto error = audio_->nudge(id, direction);
    if (!error.empty()) {
        return error;
    }
    // The device opens anew with its own block, which the output ring then follows.
    audio_retune();
    return save_audio({});
}

std::string OptionsStore::reset_audio() {
    const Busy busy(busy_);
    return save_audio(audio_->reset());
}

void OptionsStore::focus_audio(bool focused) {
    focused_ = focused;
    if (const auto error = audio_->focus(focused); !error.empty()) {
        engine_->print(error);
    }
}

/** Hears every cvar change of the engine. A console change of an audio option is already live, so
 *  it only has to be saved. */
void OptionsStore::changed(void *user, const MoTechCvar *cvar, const char *) {
    auto &store = *static_cast<OptionsStore *>(user);
    if (store.busy_) {
        return;
    }
    if (!store.audio_->owns(cvar->name)) {
        store.take_live_change();
    } else if (!store.engine_->save()) {
        store.engine_->print(kCannotSave);
    }
}

/** Applies and saves a change that a console command made, or puts the old values back. */
void OptionsStore::take_live_change() {
    const Busy busy(busy_);
    // MoTech calls this from C, so no exception may leave it.
    try {
        const auto next = snapshot(*engine_);
        if (next == effective_) {
            return;
        }
        if (const auto refusal = commit(next); !refusal.empty()) {
            (void)publish(effective_);
            engine_->print(refusal);
        }
    } catch (const std::exception &error) {
        (void)publish(effective_);
        engine_->print(error.what());
    }
}

/** Puts the volumes and switches back to their defaults. */
void OptionsStore::reset_audio_cvars() {
    for (const char *name : kAudioCvars) {
        if (motech_cvar_reset(engine_->cvars(), name) != MOTECH_OK) {
            throw std::logic_error(std::string("Cannot reset ") + name);
        }
    }
}

/** Writes the options into the cvars. False when a cvar refuses its value. */
bool OptionsStore::publish(const TsOptions &options) {
    const Busy busy(busy_);
    return std::all_of(slots().begin(), slots().end(), [&](const Slot &slot) {
        return engine_->set(slot.name, slot.encode(options));
    });
}

/** Gives the engine the console key in force. */
void OptionsStore::bind_console() {
    const int key = effective_.console_key;
    engine_->bind_console_key(key == 0 ? std::nullopt : std::optional(binding::source_of(key)));
}

/** Applies options to the host, and restores the old state when the host refuses them. */
std::string OptionsStore::apply(const TsOptions &next) {
    if (!apply_) {
        return {};
    }
    auto refusal = apply_(next, effective_);
    if (!refusal.empty()) {
        restore_(effective_);
    }
    return refusal;
}

/** Applies options that the cvars already hold and saves them. */
std::string OptionsStore::commit(const TsOptions &next) {
    if (auto refusal = apply(next); !refusal.empty()) {
        return refusal;
    }
    if (!engine_->save()) {
        if (restore_) {
            restore_(effective_);
        }
        return kCannotSave;
    }
    effective_ = next;
    bind_console();
    g_auto_lookahead = effective_.auto_lookahead != 0;
    return {};
}

/** Holds the saved Lighting of a load against the host, which still draws the default one. A
 * refused choice goes back to the default in next and in the cvars, and the other settings stay. */
std::string OptionsStore::take_saved_lighting(TsOptions &next, const TsOptions &defaults) {
    effective_.lighting_mode = defaults.lighting_mode;
    effective_.shadows = defaults.shadows;
    std::string refusal;
    if (next.lighting_mode != defaults.lighting_mode) {
        TsOptions lit = effective_;
        lit.lighting_mode = next.lighting_mode;
        lit.shadows = next.shadows;
        refusal = apply(lit);
        if (!refusal.empty()) {
            next.lighting_mode = defaults.lighting_mode;
            next.shadows = defaults.shadows;
            (void)publish(next);
        }
    }
    effective_.lighting_mode = next.lighting_mode;
    effective_.shadows = next.shadows;
    return refusal;
}

std::string OptionsStore::load(const TsOptions &defaults) {
    const Busy busy(busy_);
    std::string refusal;
    // The table reads the cvars once the settings file ran, so the saved name of an absent device
    // survives. The volumes and switches start over from their defaults, as every setting does.
    audio_.reset();
    reset_audio_cvars();
    if (!publish(defaults)) {
        refusal = "Invalid settings value";
    } else {
        const auto loaded = engine_->load();
        if (loaded == dfs::ConfigLoad::Unreadable) {
            refusal = "Cannot read config.cfg";
        } else if (loaded == dfs::ConfigLoad::Invalid) {
            refusal = "Invalid config.cfg";
        }
    }
    open_audio();
    if (refusal.empty()) {
        refusal = audio_->refusal();
    }
    auto next = snapshot(*engine_);
    std::string unlit;
    if (refusal.empty()) {
        // A load meets a window that still shows the defaults, whatever the engine held before.
        // Every other setting is in force as it stands, so it does not count as a change.
        effective_ = next;
        effective_.display_mode = defaults.display_mode;
        effective_.resolution = defaults.resolution;
        effective_.sync = defaults.sync;
        effective_.orientation = defaults.orientation;
        unlit = take_saved_lighting(next, defaults);
        refusal = apply(next);
    }
    if (!refusal.empty()) {
        (void)publish(effective_);
    } else {
        effective_ = next;
    }
    bind_console();
    g_auto_lookahead = effective_.auto_lookahead != 0;
    return refusal.empty() ? unlit : refusal;
}

MonitorModes OptionsStore::monitor() const {
    return {dfs::sys::display_modes(), dfs::sys::display_refresh_mhz()};
}

std::string OptionsStore::request(const TsOptions &requested) {
    if (requested == effective_) {
        return {};
    }
    const Busy busy(busy_);
    auto refusal = publish(requested) ? commit(requested) : "Invalid settings value";
    if (!refusal.empty()) {
        (void)publish(effective_);
    }
    return refusal;
}
