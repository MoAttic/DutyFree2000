// SPDX-License-Identifier: GPL-3.0-or-later
// A build without the profiler holds nothing of it. The session of a build with it is in
// profile_session_test.
#include "sys/sys_telemetry.h"
#include <cassert>
#include <cstdio>
#include <cstring>

#if !MOTECH_PROFILE
#define TEXT_OF(...) #__VA_ARGS__
#define EXPANDED(...) TEXT_OF(__VA_ARGS__)
#endif

int main() {
#if !MOTECH_PROFILE
    // The macros are empty, and an argument that would not compile proves that none is evaluated.
    assert(!std::strcmp(EXPANDED(MOTECH_PROFILE_BEGIN(zone, "Host Field", 1, 1)), "((void)0)"));
    assert(!std::strcmp(EXPANDED(MOTECH_PROFILE_STACK(nullptr)), "((void)0)"));
    MOTECH_PROFILE_COUNT(MOTECH_PROFILE_DRAWS, no_such_name++);
#endif
    std::printf("profiler ok\n");
    return 0;
}
