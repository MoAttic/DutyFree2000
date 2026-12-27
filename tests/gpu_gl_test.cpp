// SPDX-License-Identifier: GPL-3.0-or-later
// The GL device the game makes, against a faked GL backend: what the backend is handed, who
// destroys the device and what a refusal says. No window, driver or GPU.
#include "dfs_check.h"
#include "sys/sys_gpu.h"
#include <cassert>
#include <cstring>
#include <stdexcept>
#include <string>

using namespace dfs;

namespace {
/** What the backend was asked and what it answers. */
struct FakeBackend {
    int status = MOTECH_OK;
    const char *reason = "";
    int creates = 0, destroys = 0;
    void *self = nullptr;
    uint32_t profile = 0;
};
FakeBackend g_backend;
int g_device_tag = 0;
const MoTechGpuApi g_api{};

MoTechGpuGl *device_of_the_fake() {
    return reinterpret_cast<MoTechGpuGl *>(&g_device_tag);
}

MoTechGlHost host_with(void *self) {
    MoTechGlHost host{};
    host.table = MOTECH_TABLE_HEADER(MoTechGlHost);
    host.self = self;
    host.profile = MOTECH_GL_CORE_33;
    return host;
}
} // namespace

extern "C" {
int motech_gpu_gl_create(const MoTechGlHost *host, MoTechGpuGl **out, char *error,
                         size_t error_bytes) {
    ++g_backend.creates;
    g_backend.self = host->self;
    g_backend.profile = host->profile;
    if (g_backend.status == MOTECH_OK) {
        *out = device_of_the_fake();
    } else {
        std::snprintf(error, error_bytes, "%s", g_backend.reason);
    }
    return g_backend.status;
}
void motech_gpu_gl_destroy(MoTechGpuGl *gl) {
    assert(gl == device_of_the_fake());
    ++g_backend.destroys;
}
const MoTechGpuApi *motech_gpu_gl_api(const MoTechGpuGl *gl) {
    assert(gl == device_of_the_fake());
    return &g_api;
}
}

namespace {
void hands_the_host_to_the_backend() {
    g_backend = {};
    int window = 0;
    const sys::GlDevice gl = sys::create_gl_device(host_with(&window));
    CHECK(g_backend.creates == 1 && g_backend.self == &window);
    CHECK(g_backend.profile == MOTECH_GL_CORE_33);
    CHECK(gl.get() == device_of_the_fake());
}

void destroys_the_device_once_on_release() {
    g_backend = {};
    {
        const sys::GlDevice gl = sys::create_gl_device(host_with(nullptr));
        CHECK(g_backend.destroys == 0);
    }
    CHECK(g_backend.destroys == 1);
}

void throws_the_reason_of_a_refusal() {
    g_backend = {};
    g_backend.status = MOTECH_ERR_UNSUPPORTED;
    g_backend.reason = "glBlitFramebuffer is missing";
    std::string said;
    try {
        (void)sys::create_gl_device(host_with(nullptr));
    } catch (const std::runtime_error &error) {
        said = error.what();
    }
    CHECK(said == "No OpenGL device: glBlitFramebuffer is missing");
    CHECK(g_backend.destroys == 0);
}
} // namespace

int main() {
    test_begin();
    hands_the_host_to_the_backend();
    destroys_the_device_once_on_release();
    throws_the_reason_of_a_refusal();
    return test_finish();
}
