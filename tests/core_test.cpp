// SPDX-License-Identifier: GPL-3.0-or-later
#include "dfs_check.h"
#include "qcommon/com_public.h"
#include "sys/sys_time.h"
#include <cassert>
#include <cstdlib>
#include <stdexcept>

static int test_main() {
    using namespace dfs;
    Engine engine{{}};
    engine.declare("volume", "5", [](const char *text) { return std::string_view(text) != "101"; });
    assert(engine.set("volume", "100") && !engine.set("volume", "101"));
    assert(std::string_view(engine.get("volume")) == "100");
    assert(!engine.set("unknown", "1"));
    // The console takes the same rule and tells a refusal and an unknown command apart from
    // success.
    assert(engine.exec("seta volume 30; echo ok") &&
           std::string_view(engine.get("volume")) == "30");
    assert(!engine.exec("seta volume 101") && !engine.exec("no_such_command 1"));
    assert(std::string_view(engine.get("volume")) == "30");

    char elf[] = "program", names[] = "names", disc[] = "disc";
    char *args[]{elf, names, disc, disc};
    assert(!parse_command({}) && !parse_command(args));
    auto launch = parse_command({args, 1});
    assert(launch && launch->elf == elf && launch->names.empty() && launch->disc.empty());
    assert(parse_command({args, 2})->names == names);
    assert(parse_command({args, 3})->disc == disc);
    // The console quotes each argument, so a separator inside a path stays text.
    char odd[] = "a dir; quit // x", quote[] = "a\"b";
    char *spaced[]{odd, quote};
    assert(parse_command({spaced, 1})->elf == odd && !parse_command(spaced));
    assert(sys::work_ns(2, 3, 4) == 147);
    auto start = sys::monotonic_ns();
    assert(sys::apply_low_end_env_hints() >= 0);
    assert(sys::run(1 << 20, [] { return 17; }) == 17);
    assert(sys::monotonic_ns() >= start);
    try {
        sys::run(1 << 20, []() -> int { throw std::runtime_error("test"); });
        assert(false);
    } catch (const std::runtime_error &) {
    }

    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
