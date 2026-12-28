// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui_audio.h"
#include "client/snd_public.h"
#include "sys/sys_menu_art.h"
#include <array>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace {
/** A full volume bar, in percent. */
constexpr float kPercent = 100.0f;
/** The value of a switch that is on, and of a volume at its default. */
constexpr float kOn = 1.0f;

/** One row of the Sound tab: the option and the name the game gives it. */
struct Entry {
    const char *id;
    const char *label;
};
/** The options of the Sound tab in menu order. */
constexpr std::array<Entry, 11> kPage = {{{kMusicSwitchCvar, "Music"},
                                          {MOTECH_CVAR_S_MUSICVOLUME, "Music volume"},
                                          {kSoundSwitchCvar, "Sound"},
                                          {MOTECH_CVAR_S_SFXVOLUME, "Sound volume"},
                                          {MOTECH_CVAR_S_VOICEVOLUME, "Voice volume"},
                                          {MOTECH_CVAR_S_VOLUME, "Master volume"},
                                          {MOTECH_CVAR_S_DEVICE, "Output device"},
                                          {MOTECH_CVAR_S_SPEAKERS, "Speakers"},
                                          {MOTECH_CVAR_S_SPATIAL, "Spatial audio"},
                                          {MOTECH_CVAR_S_MUTEUNFOCUSED, "Mute in background"},
                                          {MOTECH_CVAR_S_LATENCY, "Buffer"}}};

/** The name the game shows for an option. */
const char *label_of(std::string_view id) {
    for (const Entry &entry : kPage) {
        if (id == entry.id) {
            return entry.label;
        }
    }
    throw std::logic_error("The Sound tab has no option " + std::string(id));
}

/** The error of a change of an option, empty when the status is none. */
std::string error_text(const char *id, int status) {
    if (status == MOTECH_OK) {
        return {};
    }
    return std::string(label_of(id)) + " cannot change: " + motech_status_name(status);
}
/** A cvar that the table declared. Throws when the registry has none of the name. */
const MoTechCvar &declared(const MoTechCvarRegistry *cvars, const char *name) {
    const MoTechCvar *cvar = motech_cvar_find(cvars, name);
    if (cvar == nullptr) {
        throw std::logic_error(std::string("No audio cvar is named ") + name);
    }
    return *cvar;
}
} // namespace

GameAudio::GameAudio(MoTechCvarRegistry *cvars, const AudioHost &host, bool focused, Report report)
    : cvars_(cvars), report_(std::move(report)), music_{cvars, kMusicSwitchCvar},
      sound_{cvars, kSoundSwitchCvar} {
    audio_declare_cvars(cvars);
    const MoTechAudioOptionsDesc desc{cvars, host.output, host.opened, focused,
                                      false, refused,     this};
    MoTechAudioOptions *table = nullptr;
    if (const int status = motech_audio_options_create(&desc, &table); status != MOTECH_OK) {
        throw std::runtime_error(std::string("Cannot create the audio options: ") +
                                 motech_status_name(status));
    }
    table_.reset(table);
    add_switch(music_);
    add_switch(sound_);
    if (motech_audio_options_load(table_.get()) < 0) {
        throw std::logic_error("Cannot load the audio options");
    }
}

/** Registers one switch of the game. */
void GameAudio::add_switch(Switch &entry) {
    MoTechAudioOptionDesc desc{};
    desc.id = entry.cvar;
    desc.label = label_of(entry.cvar);
    desc.cvar = entry.cvar;
    desc.kind = MOTECH_AUDIO_OPTION_TOGGLE;
    desc.user = &entry;
    desc.toggle.get = [](void *user) {
        const auto &self = *static_cast<const Switch *>(user);
        return declared(self.cvars, self.cvar).value != 0.0f;
    };
    desc.toggle.set = [](void *user, bool on) {
        const auto &self = *static_cast<const Switch *>(user);
        return motech_cvar_set(self.cvars, self.cvar, on ? "1" : "0");
    };
    if (const int status = motech_audio_options_register(table_.get(), &desc);
        status != MOTECH_OK) {
        throw std::logic_error(error_text(entry.cvar, status));
    }
}

/** Hears a value that could not go live. The saved name of an absent device stays in its cvar, and
 *  its row says so, so that one is no error. */
void GameAudio::refused(void *user, const char *id, const char *text, int status) {
    auto &self = *static_cast<GameAudio *>(user);
    if (std::strcmp(id, MOTECH_CVAR_S_DEVICE) == 0 && status == MOTECH_ERR_NOT_FOUND) {
        return;
    }
    self.refusal_ = error_text(id, status) + " (" + text + ")";
    self.report_(self.refusal_);
}

/** The text of a choice row and the count of its entries. */
std::string GameAudio::choice_text(const MoTechAudioOptionDesc &desc, size_t &count) const {
    count = desc.choice.count(desc.user);
    if (std::strcmp(desc.id, MOTECH_CVAR_S_DEVICE) == 0) {
        const char *saved = declared(cvars_, MOTECH_CVAR_S_DEVICE).string;
        bool listed = false;
        for (size_t i = 0; i < count; ++i) {
            listed = listed || std::strcmp(desc.choice.key(desc.user, i), saved) == 0;
        }
        if (!listed) {
            return std::string(saved) + ", not connected";
        }
    }
    const size_t at = desc.choice.get(desc.user);
    return at < count ? desc.choice.label(desc.user, at) : "";
}

/** The longest label a choice row can show. */
std::string GameAudio::widest_choice(const MoTechAudioOptionDesc &desc) {
    std::string widest;
    for (size_t i = 0; i < desc.choice.count(desc.user); ++i) {
        const std::string label = desc.choice.label(desc.user, i);
        const auto width = [](const std::string &text) {
            return dfs::sys::menu_text_width(dfs::sys::MenuFace::Large, text);
        };
        if (width(label) > width(widest)) {
            widest = label;
        }
    }
    return widest;
}

/** True while a switch of the game is off. */
bool GameAudio::off(const Switch &entry) const {
    return declared(cvars_, entry.cvar).value == 0.0f;
}

/** Why the game holds a row fixed now, empty when it does not. */
const char *GameAudio::fixed_reason(std::string_view id) const {
    if (id == MOTECH_CVAR_S_MUSICVOLUME && off(music_)) {
        return "Turn Music on";
    }
    if (id == MOTECH_CVAR_S_SFXVOLUME && off(sound_)) {
        return "Turn Sound on";
    }
    return id == MOTECH_CVAR_S_VOICEVOLUME ? "Speech is mixed with effects. Use Sound volume" : "";
}

/** Builds the row of one option. */
AudioRow GameAudio::row(const char *id) const {
    const MoTechAudioOptionDesc *desc = motech_audio_options_find(table_.get(), id);
    if (desc == nullptr) {
        throw std::logic_error(std::string("The audio table has no option ") + id);
    }
    AudioRow out{id, label_of(id), {}, true, "", -1, {}};
    if (desc->kind == MOTECH_AUDIO_OPTION_SLIDER) {
        out.level = static_cast<int>(std::lround(desc->slider.get(desc->user) * kPercent));
        out.value = std::to_string(out.level);
        out.widest = std::to_string(static_cast<int>(kPercent));
    } else if (desc->kind == MOTECH_AUDIO_OPTION_TOGGLE) {
        out.value = desc->toggle.get(desc->user) ? "On" : "Off";
        out.widest = "Off";
    } else {
        size_t count = 0;
        out.value = choice_text(*desc, count);
        out.widest = widest_choice(*desc);
        if (count < 2) {
            out.why = "There is nothing else to choose";
        }
    }
    if (const char *why = fixed_reason(id); *why != '\0') {
        out.why = why;
    }
    out.enabled = *out.why == '\0';
    return out;
}

std::vector<AudioRow> GameAudio::rows() const {
    std::vector<AudioRow> out;
    out.reserve(kPage.size());
    for (const Entry &entry : kPage) {
        out.push_back(row(entry.id));
    }
    return out;
}

std::string GameAudio::nudge(const char *id, int direction) {
    return error_text(id, motech_audio_options_nudge(table_.get(), id, direction));
}

std::string GameAudio::reset() {
    std::string error;
    for (const char *id : kAudioCvars) {
        if (auto failed = error_text(id, motech_audio_options_set(table_.get(), id, kOn));
            !failed.empty()) {
            error = std::move(failed);
        }
    }
    return error;
}

std::string GameAudio::focus(bool focused) {
    return error_text(MOTECH_CVAR_S_MUTEUNFOCUSED,
                      motech_audio_options_set_focus(table_.get(), focused));
}

bool GameAudio::owns(const char *cvar) const {
    for (size_t i = 0; i < motech_audio_options_count(table_.get()); ++i) {
        const MoTechAudioOptionDesc *desc = motech_audio_options_at(table_.get(), i);
        // MoTech marks the field nullable, which the NDK compiler keeps through the test. A plain
        // local drops the mark.
        const char *saved = desc != nullptr ? desc->cvar : nullptr;
        if (saved != nullptr && std::strcmp(saved, cvar) == 0) {
            return true;
        }
    }
    return false;
}
