// tests/dfs_check.h
#pragma once
#include <cstdio>
#include <cstdlib>
#include <signal.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
/** Every unit test has a hard budget of 100 ms of CPU time. */
inline constexpr long kTestBudgetUs = 100000;
inline int g_test_failures = 0;
#define CHECK(cond)                                                                            \
    do {                                                                                       \
        if (!(cond)) {                                                                         \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);     \
            ++g_test_failures;                                                                 \
        }                                                                                      \
    } while (0)
/** Arms the CPU budget. Call first in main. A test past the budget exits with status 3. */
inline void test_begin() {
    struct sigaction action {};
    action.sa_handler = [](int) {
        static const char msg[] = "test budget of 100 ms exceeded\n";
        (void)!write(STDERR_FILENO, msg, sizeof msg - 1);
        _exit(3);
    };
    sigaction(SIGPROF, &action, nullptr);
    itimerval timer{{0, 0}, {0, kTestBudgetUs}};
    setitimer(ITIMER_PROF, &timer, nullptr);
}
/** Reports and returns the process status. Call last in main. */
inline int test_finish() {
    if (g_test_failures)
        std::fprintf(stderr, "%d check(s) failed\n", g_test_failures);
    return g_test_failures ? 1 : 0;
}
