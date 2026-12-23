// SPDX-License-Identifier: GPL-3.0-or-later
// The diagnostics come from the canonical options in settings.json and from nowhere else. This
// test is pure. It reads no disk and no environment.
#include "dfs_check.h"
#include "sys/sys_diagnostics.h"
#include "ui/options_store.h"
#include <cassert>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
template <class Action> bool fails_fast(Action action) {
    try {
        action();
    } catch (const std::logic_error &) {
        return true;
    }
    return false;
}

void rows_are_plain() {
    size_t count = 0;
    for (const auto &field : options_fields()) {
        if (field.page != Page::Diagnostics)
            continue;
        ++count;
        assert(std::strncmp(field.key, "diag_", 5) == 0);
        assert(field.label && field.label[0] && !std::strchr(field.label, '_'));
    }
    assert(count == 16);
    for (const auto &text : options_texts())
        assert(std::strncmp(text.key, "diag_", 5) == 0);
}

void defaults_match_the_contract() {
    const auto diag = diagnostics_of(TsOptions{});
    assert(diag.realtime && !diag.headless && diag.native_promote);
    assert(diag.telemetry_fields == 0 && diag.checkpoint_limit == 0 && !diag.rng_pinned);
    assert(diag.capture_dir.empty() && diag.capture_every == 60 && diag.capture_max == 40);
    assert(!diag.gs_display_log && !diag.cd_log && !diag.rpc_log && !diag.sound_log);
    assert(!diag.pad_debug && !diag.audio_stats && !diag.vu1_interpret_only);
}

void json_carries_every_switch() {
    TsOptions options;
    options.diag_headless = 1;
    options.diag_realtime = 0;
    options.diag_telemetry_fields = 1800;
    options.diag_rng_seed = 7;
    options.diag_rng_pinned = 1;
    options.diag_checkpoint_limit = 5000000;
    options.diag_native_promote = 0;
    options.diag_capture_dir = "frames";
    options.diag_region = "eu";
    options.diag_pad_profile = "0:10:start";
    const auto text = options_to_json(options);
    assert(text.find("\"diag_headless\": 1") != std::string::npos);
    assert(text.find("\"diag_capture_dir\": \"frames\"") != std::string::npos);
    TsOptions loaded;
    assert(options_from_json(text, loaded) && loaded == options);
    const auto diag = diagnostics_of(loaded);
    assert(diag.headless && !diag.realtime && diag.telemetry_fields == 1800);
    assert(diag.rng_pinned && diag.rng_seed == 7 && diag.checkpoint_limit == 5000000);
    assert(!diag.native_promote && diag.capture_dir == "frames" && diag.region == "eu");
    assert(diag.pad_profile == "0:10:start");
}

void bad_values_are_refused() {
    TsOptions options;
    assert(!options_from_json("{\"diag_headless\": 2}", options));
    assert(!options_from_json("{\"diag_realtime\": true}", options));
    assert(!options_from_json("{\"diag_capture_dir\": 5}", options));
    assert(!options_from_json("{\"diag_region\": \"jp\"}", options));
    assert(!options_from_json("{\"diag_telemetry_fields\": -1}", options));
    assert(options == TsOptions{});
}

void install_once() {
    assert(fails_fast([] { (void)dfs::sys::diagnostics(); }));
    dfs::sys::Diagnostics value;
    value.headless = true;
    dfs::sys::set_diagnostics(value);
    assert(dfs::sys::diagnostics().headless);
    assert(fails_fast([&] { dfs::sys::set_diagnostics(value); }));
}
} // namespace

static int test_main() {
    rows_are_plain();
    defaults_match_the_contract();
    json_carries_every_switch();
    bad_values_are_refused();
    install_once();
    std::cout << "diagnostics_test: passed\n";
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
