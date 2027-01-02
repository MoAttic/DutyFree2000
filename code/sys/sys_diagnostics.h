// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <string>
namespace dfs::sys {
/** Diagnostics settings read once at boot from the canonical options. */
struct Diagnostics {
    bool realtime = true;  /**< Guest clock follows the wall clock. False runs the work clock. */
    bool headless = false; /**< No window and no host audio. */
    uint32_t telemetry_fields = 0; /**< Fields to run before the telemetry report ends the run. */
    std::string capture_dir;       /**< Frame capture folder, empty for none. */
    uint32_t capture_every = 0;    /**< Fields between captures. */
    uint32_t capture_max = 0;      /**< Captures before the run ends. */
    std::string gs_log, call_trace, audio_dump; /**< Log sinks, empty for none. */
    /** The list of guest functions the oracle records and the file it writes. Both or neither. */
    std::string oracle_functions, oracle_record;
    bool gs_display_log = false, cd_log = false, rpc_log = false, sound_log = false,
         pad_debug = false, audio_stats = false;
    bool vu1_interpret_only = false;
    std::string vu1_capture_dir, region, pad_profile, memory_card_dir;
    uint64_t checkpoint_limit = 0; /**< Zero runs without a limit. */
    bool native_promote = true;
};
/** The diagnostics the canonical options loaded. Fails fast before load. */
const Diagnostics &diagnostics();
/** Installs the loaded diagnostics once at boot. A second call fails fast. */
void set_diagnostics(Diagnostics value);
/** Reads one host fact from the process environment, such as HOME or DISPLAY. Null when unset. */
const char *host_env(const char *name);
#ifdef _WIN32
/** Reads one host fact from the wide process environment. Null when unset. */
const wchar_t *host_env_wide(const wchar_t *name);
#endif
} // namespace dfs::sys
