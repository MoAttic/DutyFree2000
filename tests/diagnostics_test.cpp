// SPDX-License-Identifier: GPL-3.0-or-later
// The diagnostics come from the cvars of the engine and its config.cfg and from nowhere else.
#include "audio_fake.h"
#include "dfs_check.h"
#include "sys/sys_diagnostics.h"
#include "ui/options_store.h"
#include <cassert>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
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
        if (field.page != Page::Developer)
            continue;
        ++count;
        assert(std::strncmp(field.key, "diag_", 5) == 0);
        assert(field.label && field.label[0] && !std::strchr(field.label, '_'));
    }
    assert(count == 15);
    for (const auto &text : options_texts())
        assert(std::strncmp(text.key, "diag_", 5) == 0 || text.member == &TsOptions::rng_seed);
}

void defaults_match_the_contract() {
    const auto diag = diagnostics_of(TsOptions{});
    assert(diag.realtime && !diag.headless && diag.native_promote);
    assert(diag.telemetry_fields == 0 && diag.checkpoint_limit == 0);
    assert(diag.capture_dir.empty() && diag.capture_every == 60 && diag.capture_max == 40);
    assert(!diag.gs_display_log && !diag.cd_log && !diag.rpc_log && !diag.sound_log);
    assert(!diag.pad_debug && !diag.audio_stats && !diag.vu1_interpret_only);
}

void config_carries_every_switch(const std::filesystem::path &user) {
    TsOptions options;
    options.diag_headless = 1;
    options.diag_realtime = 0;
    options.diag_telemetry_fields = 1800;
    options.rng_seed = "18446744073709551615";
    options.diag_checkpoint_limit = 5000000;
    options.diag_native_promote = 0;
    options.diag_capture_dir = "frames";
    options.diag_region = "eu";
    options.diag_pad_profile = "0:10:start";
    OptionsStore saver(std::make_shared<dfs::Engine>(user), fake_audio());
    assert(saver.request(options).empty());
    std::ifstream file(user / "config.cfg");
    const std::string text(std::istreambuf_iterator<char>(file), {});
    assert(text.find("seta diag_headless \"1\"") != std::string::npos);
    assert(text.find("seta diag_capture_dir \"frames\"") != std::string::npos);
    OptionsStore reader(std::make_shared<dfs::Engine>(user), fake_audio());
    assert(reader.load().empty());
    const TsOptions &loaded = reader.effective();
    assert(loaded == options);
    const auto diag = diagnostics_of(loaded);
    assert(diag.headless && !diag.realtime && diag.telemetry_fields == 1800);
    assert(diag.checkpoint_limit == 5000000);
    assert(!diag.native_promote && diag.capture_dir == "frames" && diag.region == "eu");
    assert(diag.pad_profile == "0:10:start");
}

void bad_values_are_refused(const std::filesystem::path &user) {
    auto engine = std::make_shared<dfs::Engine>(user);
    OptionsStore store(engine, fake_audio());
    for (const char *bad : {"diag_headless 2", "diag_realtime true", "diag_region jp",
                            "g_rngSeed -1", "diag_telemetry_fields -1", "diag_telemetry_fields 5"})
        assert(!engine->exec(bad));
    TsOptions options;
    options.diag_capture_dir = "a\"b";
    assert(store.request(options) == "Invalid settings value");
    assert(store.effective() == TsOptions{});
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

static int test_main(const std::filesystem::path &scratch) {
    rows_are_plain();
    defaults_match_the_contract();
    std::filesystem::remove_all(scratch);
    config_carries_every_switch(scratch);
    bad_values_are_refused(scratch);
    std::filesystem::remove_all(scratch);
    install_once();
    std::cout << "diagnostics_test: passed\n";
    return 0;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    test_begin();
    const int status = test_main(std::filesystem::path(argv[1]) / "diagnostics-user");
    return test_finish() != 0 ? 1 : status;
}
