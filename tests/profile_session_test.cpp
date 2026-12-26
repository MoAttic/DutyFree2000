// SPDX-License-Identifier: GPL-3.0-or-later
// The profile session of a run against a faked MoTech profiler: what it is created with, when it is
// bound and closed, and what is refused. No profiler thread, clock or wait.
#include "dfs_check.h"
#include "fakes/scratch_folder.h"
#include "sys/sys_telemetry.h"
#include <cassert>
#include <cstring>
#include <filesystem>
#include <stdexcept>
#include <string>
extern "C" {
#include <motech_profiler.h>
}

namespace {
/** What the session asked of the profiler and what the profiler answers. */
struct FakeProfiler {
    int creates = 0, binds = 0, unbinds = 0, closes = 0;
    int create_status = MOTECH_OK, bind_status = MOTECH_OK, unbind_status = MOTECH_OK;
    std::string product, commit, out_dir;
    uint64_t budget_ns = 0, trace_frames = 0;
    uint32_t threads = 0;
    bool mapped = false;
};
FakeProfiler g_fake;
int g_profiler_tag = 0;
const MoTechProfilerApi g_api{};
} // namespace

extern "C" {
int motech_profiler_create(const MoTechProfilerConfig *config, MoTechProfiler **out) {
    ++g_fake.creates;
    g_fake.product = config->product;
    g_fake.commit = config->commit;
    g_fake.out_dir = config->out_dir;
    g_fake.budget_ns = config->budget_ns;
    g_fake.threads = config->threads;
    g_fake.trace_frames = config->trace_frames;
    g_fake.mapped = config->function_map != nullptr;
    if (g_fake.create_status == MOTECH_OK) {
        *out = reinterpret_cast<MoTechProfiler *>(&g_profiler_tag);
    }
    return g_fake.create_status;
}
const MoTechProfilerApi *motech_profiler_api(const MoTechProfiler *) {
    return &g_api;
}
int motech_profiler_close(MoTechProfiler *) {
    ++g_fake.closes;
    return MOTECH_OK;
}
int motech_profile_bind(const MoTechProfilerApi *api) {
    assert(api == &g_api);
    ++g_fake.binds;
    return g_fake.bind_status;
}
int motech_profile_unbind(const MoTechProfilerApi *) {
    ++g_fake.unbinds;
    return g_fake.unbind_status;
}
}

namespace {
/** True when making a session over the folder throws. */
bool refused(const std::filesystem::path &folder) {
    try {
        const dfs::sys::ProfileSession session(folder, "0123abc", 1);
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

int test_main() {
    const dfs::test::ScratchFolder scratch("df-profile-session");
    {
        const dfs::sys::ProfileSession session(scratch.path(), "0123abc", 16683333);
        assert(g_fake.creates == 1 && g_fake.binds == 1 && g_fake.closes == 0);
        assert(g_fake.product == "dutyfree2000" && g_fake.commit == "0123abc");
        assert(g_fake.budget_ns == 16683333 && g_fake.threads == 32 && g_fake.trace_frames == 120);
        assert(!g_fake.mapped);
        assert(g_fake.out_dir == session.folder().string());
        assert(session.folder().parent_path() == scratch.path());
        assert(std::filesystem::is_directory(session.folder()));
        assert(dfs::sys::close_profile());
        assert(g_fake.unbinds == 1 && g_fake.closes == 1);
        assert(dfs::sys::close_profile()); // nothing runs any more
    }
    assert(g_fake.unbinds == 1 && g_fake.closes == 1);

    // The end of the session closes the profile, and a close that fails to unbind says so.
    {
        const dfs::sys::ProfileSession session(scratch.path(), "0123abc", 1);
    }
    assert(g_fake.unbinds == 2 && g_fake.closes == 2);
    g_fake.unbind_status = MOTECH_ERR_NOT_FOUND;
    {
        const dfs::sys::ProfileSession session(scratch.path(), "0123abc", 1);
        assert(!dfs::sys::close_profile());
    }
    g_fake.unbind_status = MOTECH_OK;

    // A profiler that is not made is never bound, and one that is not bound is closed at once.
    const int binds = g_fake.binds, closes = g_fake.closes;
    g_fake.create_status = MOTECH_ERR_IO;
    assert(refused(scratch.path()));
    assert(g_fake.binds == binds && g_fake.closes == closes);
    g_fake.create_status = MOTECH_OK;
    g_fake.bind_status = MOTECH_ERR_EXISTS;
    assert(refused(scratch.path()));
    assert(g_fake.closes == closes + 1);
    const int creates = g_fake.creates;
    assert(refused({}) && g_fake.creates == creates);
    return 0;
}
} // namespace

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
