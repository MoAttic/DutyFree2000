// SPDX-License-Identifier: GPL-3.0-or-later
// The shared check macro and the CPU budget every unit test runs under.
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string_view>
#if !defined(_WIN32)
#include <signal.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#endif
/**
 * Every unit test has a hard budget of 100 ms of CPU time on an optimized build. A build under the
 * address sanitizer and a build without optimization run the same code several times slower, which
 * a shared CI runner stretches further, so their budget grows by the same factor.
 */
inline constexpr int64_t kBudgetUs = 100000;
inline constexpr int64_t kSlowBuildFactor = 5;
#if defined(__SANITIZE_ADDRESS__) || !defined(__OPTIMIZE__)
inline constexpr bool kSlowBuild = true;
#elif defined(__has_feature)
#if __has_feature(address_sanitizer)
inline constexpr bool kSlowBuild = true;
#else
inline constexpr bool kSlowBuild = false;
#endif
#else
inline constexpr bool kSlowBuild = false;
#endif
inline constexpr int64_t kTestBudgetUs = kSlowBuild ? kBudgetUs * kSlowBuildFactor : kBudgetUs;
inline int g_test_failures = 0;
#define CHECK(cond)                                                                                \
    do {                                                                                           \
        if (!(cond)) {                                                                             \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond);          \
            ++g_test_failures;                                                                     \
        }                                                                                          \
    } while (0)
/** Converts a processor time to milliseconds, in a type that printf knows on every host. */
inline long long cpu_ms(std::clock_t ticks) {
    return static_cast<long long>(ticks) * 1000 / static_cast<long long>(CLOCKS_PER_SEC);
}
/** Lifts the CPU budget for a run that a harness test drives, such as one that saves images. */
inline void test_disarm() {
#if !defined(_WIN32)
    itimerval off{{0, 0}, {0, 0}};
    setitimer(ITIMER_PROF, &off, nullptr);
#endif
}
/**
 * Runs a heavy test as numbered cases, and this process runs one share of them. The command line
 * picks the share as an index and a count. A case runs when its position modulo the count equals
 * the index, so CTest runs the shares as separate unit tests that each fit the budget.
 */
class CaseGroup {
  public:
    /**
     * Reads the share from the command line. A third word, heavy, picks the long cases instead,
     * which run whole in a harness test with no CPU budget.
     */
    CaseGroup(int argc, char **argv) {
        if (argc >= 3) {
            index_ = std::atoi(argv[1]);
            count_ = std::atoi(argv[2]);
        }
        heavy_ = argc >= 4 && std::string_view(argv[3]) == "heavy";
        if (count_ < 1 || index_ < 0 || index_ >= count_) {
            std::fprintf(stderr, "case group %d of %d is not valid\n", index_, count_);
            std::exit(2);
        }
        if (heavy_)
            test_disarm();
    }
    /** Runs a case of the unit share and reports the CPU time it took. */
    template <class Case> void run(const char *name, Case &&body) {
        step(name, false, body);
    }
    /** Runs a long case, which only the harness share runs. */
    template <class Case> void run_heavy(const char *name, Case &&body) {
        step(name, true, body);
    }

  private:
    template <class Case> void step(const char *name, bool heavy, Case &body) {
        if (heavy != heavy_ || position_++ % count_ != index_)
            return;
        const std::clock_t start = std::clock();
        body();
        std::fprintf(stderr, "case %s %lld ms\n", name, cpu_ms(std::clock() - start));
    }

    int index_ = 0, count_ = 1, position_ = 0;
    bool heavy_ = false;
};
/** Arms the CPU budget. Call first in main. A test past the budget exits with status 3. */
inline void test_begin() {
#if !defined(_WIN32)
    struct sigaction action{};
    action.sa_handler = [](int) {
        static const char msg[] = "test budget of 100 ms exceeded\n";
        (void)!write(STDERR_FILENO, msg, sizeof msg - 1);
        _exit(3);
    };
    sigaction(SIGPROF, &action, nullptr);
    itimerval timer{{0, 0}, {0, kTestBudgetUs}};
    setitimer(ITIMER_PROF, &timer, nullptr);
#endif
}
/** Reports and returns the process status. Call last in main. */
inline int test_finish() {
    std::fprintf(stderr, "test cpu %lld ms\n", cpu_ms(std::clock()));
    if (g_test_failures)
        std::fprintf(stderr, "%d check(s) failed\n", g_test_failures);
    return g_test_failures ? 1 : 0;
}
