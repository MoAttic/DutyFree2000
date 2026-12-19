// SPDX-License-Identifier: GPL-3.0-or-later
#include "qcommon/com_public.h"
#include <cassert>
#include <cstdlib>
#include <stdexcept>

int main() {
    using namespace dfs;
    int value = 0;
    Cvar volume{"volume", 0, 100, 5};
    assert(volume.set(value, 100));
    assert(!volume.set(value, 101) && !volume.set(value, -5) && !volume.set(value, 7));
    assert(value == 100 && volume.set(value, 0));
    volume.step = 0;
    assert(!volume.set(value, 5));

    char elf[] = "program", names[] = "names", disc[] = "disc";
    char *args[]{elf, names, disc, disc};
    assert(!parse_command({}) && !parse_command(args));
    auto launch = parse_command({args, 1});
    assert(launch && launch->elf == elf && !launch->names && !launch->disc);
    assert(parse_command({args, 2})->names == names);
    assert(parse_command({args, 3})->disc == disc);
    assert(work_ns(2, 3, 4) == 147);
    auto start = sys::monotonic_ns();
    assert(sys::apply_low_end_env_hints() >= 0);
    assert(sys::run(1 << 20, [] { return 17; }) == 17);
    assert(sys::monotonic_ns() >= start);
    try {
        sys::run(1 << 20, []() -> int { throw std::runtime_error("test"); });
        assert(false);
    } catch (const std::runtime_error &) {
    }

    char dir[] = "profile.XXXXXX";
    assert(mkdtemp(dir));
    Files files(std::filesystem::path(dir) / "user");
    std::string out = "prior";
    assert(files.load("file", out) == sys::Read::missing && out == "prior");
    assert(!files.save("../outside", "x") && !files.save("", "x"));
    assert(files.load(".", out) == sys::Read::error);
    assert(files.save("file", std::string_view("a\0b", 3)));
    assert(files.load("file", out) == sys::Read::ok && out == std::string("a\0b", 3));
    assert(files.save("file", "") && files.load("file", out) == sys::Read::ok && out.empty());
    assert(!Files(dir).save("user", "cannot replace directory"));
    assert(!Files(std::filesystem::path(dir) / "user/file").save("nested", "x"));
    assert(std::filesystem::remove_all(dir) == 3);

    char digest[65];
    Com_SHA256(nullptr, 0, digest);
    assert(std::string_view(digest) ==
           "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    Com_SHA256("abc", 3, digest);
    assert(std::string_view(digest) ==
           "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    std::string message(1000000, 'a');
    Com_SHA256(message.data(), message.size(), digest);
    assert(std::string_view(digest) ==
           "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}
