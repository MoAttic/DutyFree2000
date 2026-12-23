// SPDX-License-Identifier: GPL-3.0-or-later
// The profile file store on the real disk: missing, nested, binary and refused paths.
#include "qcommon/com_public.h"
#include <cassert>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>

int main() {
    using namespace dfs;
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
    return 0;
}
