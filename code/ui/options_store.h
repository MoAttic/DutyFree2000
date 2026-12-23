// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "qcommon/com_public.h"
#include "ui/ui_public.h"

/** Writes the options as the text of settings.json. */
std::string options_to_json(const TsOptions &options);
/** Reads the text of settings.json into options. False when the text is not valid settings. */
bool options_from_json(const std::string &text, TsOptions &options);

/** Keeps the effective options, loads them from the user bucket and saves each accepted change. */
class OptionsStore : public OptionsSettings {
  public:
    /** Finds the named mod pack under the user mods directory, or nothing. root is <user>/mods. */
    static std::optional<dfs::ModPack> select_mod(const std::filesystem::path &root,
                                                  const char *name);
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
    /** Opens the store on a user bucket. Settings are written to <root>/user/settings.json. */
    explicit OptionsStore(std::filesystem::path root, Apply apply = {}, Restore restore = {});
    /** Loads the saved options over the defaults and returns an error text, empty on success. */
    std::string load(TsOptions defaults = {});
    /** Applies and saves a requested change and returns an error text, empty on success. */
    std::string request(const TsOptions &requested) override;
    /** Records what the host reported. */
    void observe(Observed observed) {
        observed_ = observed;
    }
    /** What the host last reported. */
    Observed observed() const {
        return observed_;
    }
    /** The options in force. */
    const TsOptions &effective() const override {
        return effective_;
    }

  private:
    dfs::Files files_;
    Apply apply_;
    Restore restore_;
    TsOptions effective_;
    Observed observed_{};
};
