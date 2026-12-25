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

    char digest[65];
    Com_SHA256(nullptr, 0, digest);
    assert(std::string_view(digest) ==
           "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    Com_SHA256("abc", 3, digest);
    assert(std::string_view(digest) ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    // 56 bytes, so the padding takes a second block.
    Com_SHA256("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, digest);
    assert(std::string_view(digest) ==
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    return 0;
}

/** The million byte vector of SHA-256. */
static void sha256_long_message() {
    char digest[65];
    std::string message(1000000, 'a');
    Com_SHA256(message.data(), message.size(), digest);
    assert(std::string_view(digest) ==
           "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    int status = 0;
    cases.run("core", [&] { status = test_main(); });
    cases.run_heavy("sha256_long_message", sha256_long_message);
    return test_finish() != 0 ? 1 : status;
}
