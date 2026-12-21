// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "qcommon/com_public.h"
#include "ui/ui_public.h"

std::string options_to_json(const TsOptions &options);
bool options_from_json(const std::string &text, TsOptions &options);

class OptionsStore : public OptionsSettings {
  public:
    // root is the user mods directory, <root>/user/mods.
    static std::optional<dfs::ModPack> select_mod(const std::filesystem::path &root,
                                                  const char *name);
    using Apply = std::function<std::string(const TsOptions &, const TsOptions &)>;
    using Restore = std::function<void(const TsOptions &)>;
    struct Observed {
        int width, height, mode;
        bool vsync;
    };
    // root holds the user bucket. Settings are written to <root>/user/settings.json.
    explicit OptionsStore(std::filesystem::path root, Apply apply = {}, Restore restore = {});
    std::string load(TsOptions defaults = {});
    std::string request(const TsOptions &requested) override;
    void observe(Observed observed) {
        observed_ = observed;
    }
    Observed observed() const {
        return observed_;
    }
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
