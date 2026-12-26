// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
/**
 * The audio options of the game. MoTech owns the table and its engine options. This adds the Music
 * and Sound switches, puts the rows in the order of the game and says why a row cannot change.
 */
#include "sys/sys_motech.h"
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

/** The output backend of the platform and how it is open now. */
struct AudioHost {
    const MoTechAudioOutputApi *output;
    MoTechAudioOutputConfig opened;
};

/** One row of the Sound page. */
struct AudioRow {
    /** The id of the option in the table. */
    const char *id;
    const char *label;
    std::string value;
    bool enabled;
    /** Why the row is disabled, empty while it is not. */
    const char *why;
    /** The bar of a slider in percent, minus one for a row without one. */
    int level;
    /** The longest value the row can show. */
    std::string widest;
};

/** The audio options table of the game, over the cvars of one engine. */
class GameAudio {
  public:
    /** Hears of an option that could not go live, as one line of text. */
    using Report = std::function<void(const std::string &)>;

    /** Declares the audio cvars, builds the table and puts the saved values live. Throws when
     *  MoTech refuses the table. The registry and the backend must outlive this. */
    GameAudio(MoTechCvarRegistry *cvars, const AudioHost &host, bool focused, Report report);
    GameAudio(const GameAudio &) = delete;
    GameAudio &operator=(const GameAudio &) = delete;

    /** The rows of the Sound page in menu order. */
    std::vector<AudioRow> rows() const;
    /** Moves an option one press. Returns an error text, empty on success. */
    std::string nudge(const char *id, int direction);
    /** Puts the volumes and the switches back to the defaults. The output settings stay. */
    std::string reset();
    /** Tells the table that the window gained or lost focus. Returns an error text. */
    std::string focus(bool focused);
    /** True when an option of the table is saved in the cvar of this name. */
    bool owns(const char *cvar) const;
    /** Why a saved value is not live, empty when every one is. An absent device is not one. */
    const std::string &refusal() const {
        return refusal_;
    }

  private:
    /** A switch of the game, which is the value of its cvar. */
    struct Switch {
        MoTechCvarRegistry *cvars;
        const char *cvar;
    };
    /** Frees the table. */
    struct TableDelete {
        /** Destroys the table and stops it watching the cvars. */
        void operator()(MoTechAudioOptions *table) const {
            motech_audio_options_destroy(table);
        }
    };
    static void refused(void *user, const char *id, const char *text, int status);
    void add_switch(Switch &entry);
    AudioRow row(const char *id) const;
    std::string choice_text(const MoTechAudioOptionDesc &desc, size_t &count) const;
    static std::string widest_choice(const MoTechAudioOptionDesc &desc);
    bool off(const Switch &entry) const;
    const char *fixed_reason(std::string_view id) const;

    MoTechCvarRegistry *cvars_;
    Report report_;
    Switch music_;
    Switch sound_;
    std::string refusal_;
    std::unique_ptr<MoTechAudioOptions, TableDelete> table_;
};
