// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The one door from the C++ code to the MoTech C headers, which carry no linkage marker of their
// own, and the file table that MoTech reads and writes the host disk through. A file that needs
// another MoTech header includes it in an extern "C" block as well.
#include <filesystem>
#include <stddef.h>
#include <stdint.h>
#include <string>

extern "C" {
#include <motech/audio.h>
#include <motech/audio_options.h>
#include <motech/config.h>
#include <motech/console.h>
#include <motech/cvar.h>
#include <motech/engine.h>
#include <motech/font.h>
#include <motech/fs.h>
#include <motech/input.h>
#include <motech/light_style.h>
#include <motech/look.h>
#include <motech/mouse_to_stick.h>
#include <motech/oled_care.h>
#include <motech/pack.h>
#include <motech/participant.h>
#include <motech/plugin.h>
#include <motech/pointer.h>
#include <motech/prompt.h>
#include <motech/rng.h>
#include <motech/rollback.h>
#include <motech/seat.h>
#include <motech/sim.h>
#include <motech/state.h>
#include <motech/status.h>
#include <motech/tick_input.h>
#include <motech/ui.h>
#include <motech/viewport.h>
}

namespace dfs::sys {
/** Turns a host path into the UTF-8 text with forward slashes that MoTech takes. */
std::string motech_path(const std::filesystem::path &path);

/**
 * The MoTech file table over the host disk. A relative name resolves against the root, and an
 * absolute one is taken as it is. A link is reported as a link and never read or replaced.
 */
class HostFs {
  public:
    /** Opens the table on a folder, which does not have to exist yet. */
    explicit HostFs(std::filesystem::path root = {});
    HostFs(const HostFs &) = delete;
    HostFs &operator=(const HostFs &) = delete;
    /** The table to lend to MoTech. It lives as long as this object. */
    const MoTechFs *table() const {
        return &table_;
    }

  private:
    std::filesystem::path root_;
    MoTechFs table_;
};
} // namespace dfs::sys
