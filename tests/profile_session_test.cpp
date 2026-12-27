// SPDX-License-Identifier: GPL-3.0-or-later
// The profile session of a run against a faked MoTech profiler: what it is created with, when it is
// bound and closed, and what is refused. No profiler thread, clock or wait.
#include "dfs_check.h"
#include "fakes/fake_disk.h"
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

/** A fresh fake profiler and an empty fake disk. */
struct Rig {
    Rig() {
        g_fake = {};
        dfs::test::fake_disk().clear();
    }
    std::filesystem::path path() const {
        return "/home/player";
    }
};

void a_session_is_created_for_the_game_and_commit() {
    const Rig rig;
    const dfs::sys::ProfileSession session(rig.path(), "0123abc", 16683333);
    assert(g_fake.product == "dutyfree2000" && g_fake.commit == "0123abc");
    assert(g_fake.budget_ns == 16683333 && g_fake.threads == 32 && g_fake.trace_frames == 120);
    assert(!g_fake.mapped);
}

void a_session_writes_into_a_folder_of_its_own() {
    const Rig rig;
    const dfs::sys::ProfileSession session(rig.path(), "0123abc", 1);
    assert(g_fake.out_dir == session.folder().string());
    assert(session.folder().parent_path() == rig.path());
    assert(dfs::test::fake_disk().folders.contains(session.folder().string()));
}

void the_function_map_beside_the_program_is_passed_on() {
    const Rig rig;
    dfs::test::fake_disk().put("/app/dutyfree2000.map", "map");
    const dfs::sys::ProfileSession session(rig.path(), "0123abc", 1);
    assert(g_fake.mapped);
}

void a_folder_that_cannot_be_made_is_refused() {
    const Rig rig;
    dfs::test::fake_disk().put(rig.path(), "a file");
    assert(refused(rig.path()) && g_fake.creates == 0);
}

void a_session_binds_the_profiler_once() {
    const Rig rig;
    const dfs::sys::ProfileSession session(rig.path(), "0123abc", 1);
    assert(g_fake.creates == 1 && g_fake.binds == 1 && g_fake.closes == 0);
}

void a_close_unbinds_and_closes_once() {
    const Rig rig;
    const dfs::sys::ProfileSession session(rig.path(), "0123abc", 1);
    assert(dfs::sys::close_profile());
    assert(dfs::sys::close_profile()); // nothing runs any more
    assert(g_fake.unbinds == 1 && g_fake.closes == 1);
}

void the_end_of_a_session_closes_it() {
    const Rig rig;
    {
        const dfs::sys::ProfileSession session(rig.path(), "0123abc", 1);
    }
    assert(g_fake.unbinds == 1 && g_fake.closes == 1);
}

void a_failed_unbind_is_reported() {
    const Rig rig;
    g_fake.unbind_status = MOTECH_ERR_NOT_FOUND;
    const dfs::sys::ProfileSession session(rig.path(), "0123abc", 1);
    assert(!dfs::sys::close_profile());
}

void a_profiler_that_is_not_made_is_never_bound() {
    const Rig rig;
    g_fake.create_status = MOTECH_ERR_IO;
    assert(refused(rig.path()));
    assert(g_fake.binds == 0 && g_fake.closes == 0);
}

void a_profiler_that_is_not_bound_is_closed() {
    const Rig rig;
    g_fake.bind_status = MOTECH_ERR_EXISTS;
    assert(refused(rig.path()));
    assert(g_fake.closes == 1);
}

void no_user_folder_is_refused() {
    const Rig rig;
    assert(refused({}) && g_fake.creates == 0);
}
} // namespace

int main() {
    test_begin();
    a_session_is_created_for_the_game_and_commit();
    a_session_writes_into_a_folder_of_its_own();
    the_function_map_beside_the_program_is_passed_on();
    a_folder_that_cannot_be_made_is_refused();
    a_session_binds_the_profiler_once();
    a_close_unbinds_and_closes_once();
    the_end_of_a_session_closes_it();
    a_failed_unbind_is_reported();
    a_profiler_that_is_not_made_is_never_bound();
    a_profiler_that_is_not_bound_is_closed();
    no_user_folder_is_refused();
    return test_finish();
}
