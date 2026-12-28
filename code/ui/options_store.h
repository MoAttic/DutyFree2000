// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "qcommon/com_public.h"
#include "ui/ui_public.h"
#include <memory>

/** The options as cvars of the engine. Every option is one saved cvar, and this store turns them
 *  into the plain values that the menu and the host read. A console command that changes one
 *  applies at once, the same way as a change in the menu. */
class OptionsStore : public OptionsSettings {
  public:
    /** Finds the named mod pack under the user mods directory. An empty name selects none, and a
     *  bad pack throws. root is <user>/mods. */
    static std::optional<dfs::ModPack> select_mod(const std::filesystem::path &root,
                                                  const std::string &name);
    /** Applies new options over the previous ones to the host. Returns a refusal, empty if taken.
     */
    using Apply = std::function<std::string(const TsOptions &, const TsOptions &)>;
    /** Puts the host back to the previous options after a refusal or a failed save. */
    using Restore = std::function<void(const TsOptions &)>;
    /** What the host reported after the last apply: output size, mode and sync. */
    struct Observed {
        int width, height, mode;
        bool vsync;
    };
    /** Declares every option on the engine and follows its changes. Apply and restore come as a
     *  pair or not at all. */
    OptionsStore(std::shared_ptr<dfs::Engine> engine, const AudioHost &host, Apply apply = {},
                 Restore restore = {});
    /** Stops following the engine. */
    ~OptionsStore() override;
    OptionsStore(const OptionsStore &) = delete;
    OptionsStore &operator=(const OptionsStore &) = delete;
    /** Runs the settings file over the defaults and returns an error text, empty on success. */
    std::string load(const TsOptions &defaults = {});
    /** Applies and saves a requested change and returns an error text, empty on success. */
    std::string request(const TsOptions &requested) override;
    /** The modes of the display that holds the window. */
    MonitorModes monitor() const override;
    /** Records what the host reported. */
    void observe(Observed observed) {
        observed_ = observed;
    }
    /** The audio options over the cvars of the engine. */
    const GameAudio &audio() const override {
        return *audio_;
    }
    /** Moves an audio option one press and saves it. */
    std::string change_audio(const char *id, int direction) override;
    /** Puts the volumes and switches back and saves them. */
    std::string reset_audio() override;
    /** Tells the audio options that the window gained or lost focus. */
    void focus_audio(bool focused) override;
    /** What the host last reported. */
    Observed observed() const {
        return observed_;
    }
    /** The options in force. */
    const TsOptions &effective() const override {
        return effective_;
    }

  private:
    static void changed(void *user, const MoTechCvar *cvar, const char *old_value);
    void take_live_change();
    bool publish(const TsOptions &options);
    std::string apply(const TsOptions &next);
    std::string commit(const TsOptions &next);
    std::string take_saved_lighting(TsOptions &next, const TsOptions &defaults);
    void open_audio();
    void reset_audio_cvars();
    std::string save_audio(std::string error);

    std::shared_ptr<dfs::Engine> engine_;
    Apply apply_;
    Restore restore_;
    TsOptions effective_;
    AudioHost host_;
    /** Watches cvars of the engine, so it goes before the engine does. */
    std::unique_ptr<GameAudio> audio_;
    bool focused_ = true;
    Observed observed_{};
    bool busy_ = false;
};
