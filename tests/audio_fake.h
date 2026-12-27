// SPDX-License-Identifier: GPL-3.0-or-later
/** A fake output backend, and menu settings over a real audio table that uses it. */
#pragma once
#include "ui/ui_options.h"
#include <cassert>
#include <cstring>
#include <string>
#include <vector>

/** The output of a machine with named devices. It records what it was asked to do. */
struct FakeOutput {
    std::vector<std::string> devices{"default", "Speakers"};
    std::string device = "default";
    MoTechAudioOutputConfig config{"default", MOTECH_SPEAKERS_AUTO, false,
                                   MOTECH_AUDIO_LATENCY_BALANCED};
    int applies = 0;
    /** The status every apply answers. */
    int refuse = MOTECH_OK;
    bool muted = false;

    /** The fake behind a backend pointer. */
    static FakeOutput &of(void *self) {
        return *static_cast<FakeOutput *>(self);
    }

    /** The backend table of this fake. */
    MoTechAudioOutputApi api() {
        return {this,
                [](void *self) { return of(self).devices.size(); },
                [](void *self, size_t at) { return of(self).devices.at(at).c_str(); },
                [](void *self, size_t at) { return of(self).devices.at(at).c_str(); },
                [](void *) {
                    return uint32_t((1u << MOTECH_SPEAKERS_AUTO) | (1u << MOTECH_SPEAKERS_STEREO));
                },
                [](void *self, const MoTechAudioOutputConfig *next) {
                    FakeOutput &out = of(self);
                    if (out.refuse != MOTECH_OK) {
                        return out.refuse;
                    }
                    ++out.applies;
                    out.device = next->device;
                    out.config = *next;
                    out.config.device = out.device.c_str();
                    return int(MOTECH_OK);
                },
                [](void *self, bool on) {
                    of(self).muted = on;
                    return int(MOTECH_OK);
                }};
    }
};

/** The one fake output of a test program, and the host an options store takes. */
inline FakeOutput &fake_output() {
    static FakeOutput out;
    return out;
}

/** The host of the one fake output. */
inline AudioHost fake_audio() {
    static const MoTechAudioOutputApi api = fake_output().api();
    return {&api, fake_output().config};
}

/** Menu settings whose audio options are a real table over their own cvars. */
struct AudioSettings : OptionsSettings {
    /** Owns one cvar registry. */
    struct Registry {
        MoTechCvarRegistry *cvars = motech_cvar_registry_create();
        /** Starts an empty registry. */
        Registry() = default;
        Registry(const Registry &) = delete;
        Registry &operator=(const Registry &) = delete;
        /** Frees the registry after the table. */
        ~Registry() {
            motech_cvar_registry_destroy(cvars);
        }
    };
    Registry registry;
    GameAudio table{registry.cvars, fake_audio(), true, [](const std::string &) {}};
    int audio_changes = 0;
    /** The monitor the Video page lists. */
    MonitorModes screen;

    /** Serves the menu from the fake monitor. */
    MonitorModes monitor() const override {
        return screen;
    }

    /** Serves the menu from the real table. */
    const GameAudio &audio() const override {
        return table;
    }
    /** Serves the menu from the real table. */
    std::string change_audio(const char *id, int direction) override {
        ++audio_changes;
        return table.nudge(id, direction);
    }
    /** Serves the menu from the real table. */
    std::string reset_audio() override {
        return table.reset();
    }
    /** Serves the menu from the real table. */
    void focus_audio(bool focused) override {
        assert(table.focus(focused).empty());
    }
    /** The value the Sound page shows for a row. */
    std::string shown(size_t row) const {
        return table.rows().at(row).value;
    }
};
