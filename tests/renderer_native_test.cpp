// SPDX-License-Identifier: GPL-3.0-or-later
// The native renderer seam: content keyed textures, equal materials once, owned quad draws by id,
// no fixed counts.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include <cassert>
#include <cstdio>
#include <map>
#include <vector>

using namespace dfs::renderer;

namespace {
/** The device every enqueue serves at once, as the device thread would. */
dfs::sys::GpuDevice *g_device = nullptr;
void serve() {
    if (g_device) {
        (void)dfs::sys::gpu_service(*g_device);
    }
}
} // namespace

static int test_main() {
    registry_clear();
    std::vector<uint32_t> red(4 * 2, 0xff0000ffu), blue(4 * 2, 0xffff0000u);
    const auto a = register_texture(4, 2, red);
    const auto b = register_texture(4, 2, blue);
    assert(a != kNoTexture && b != kNoTexture && a != b);
    // The same content registers once, a new size with the same texels does not.
    assert(register_texture(4, 2, red) == a);
    assert(register_texture(2, 4, red) != a);
    assert(register_texture(0, 2, red) == kNoTexture && register_texture(4, 3, red) == kNoTexture);
    const Texture *t = texture(a);
    assert(t && t->width == 4 && t->height == 2 && t->texels == red);
    assert(!texture(12345));

    // No fixed count: far more textures than any old table size, each pointer stable as storage
    // grows.
    const Texture *first = texture(a);
    for (uint32_t i = 0; i < 5000; ++i) {
        const uint32_t texel = i;
        assert(register_texture(1, 1, {&texel, 1}) != kNoTexture);
    }
    assert(texture_count() == 5003 && texture(a) == first);

    MaterialDef def;
    def.texture = a;
    const auto m = register_material(def);
    assert(m != kNoMaterial && register_material(def) == m);
    def.blend = Blend::Alpha;
    const auto m2 = register_material(def);
    assert(m2 != m && material(m2)->blend == Blend::Alpha);
    def.texture = 999999;
    assert(register_material(def) == kNoMaterial);
    MaterialDef flat;
    assert(register_material(flat) != kNoMaterial);

    Quad q;
    q.width = q.height = 8;
    const std::vector<Quad> quads(3, q);
    const uint64_t mark = next_draw_id();
    const uint64_t d1 = submit_quads(quads, m, 320, 240);
    const uint64_t d2 = submit_quads(quads, m2, 320, 240);
    assert(d1 == mark && d2 == d1 + 1);
    assert(draw(d1)->quads.size() == 3 && draw(d2)->material == m2 && draw(d1)->ref_width == 320);
    assert(submit_quads({}, m, 320, 240) == 0 && submit_quads(quads, 777777, 320, 240) == 0);
    assert(submit_quads(quads, m, 0, 240) == 0);
    for (int i = 0; i < 10000; ++i)
        assert(submit_quads(quads, m, 320, 240));
    assert(draw_count() == 10002);
    release_draws_before(d2);
    assert(!draw(d1) && draw(d2) && draw_count() == 10001);
    release_draws_before(next_draw_id());
    assert(draw_count() == 0 && !draw(d2));
    const uint64_t later = submit_quads(quads, m, 320, 240);
    assert(later > d2 && draw(later));

    // A native draw lands on the GPU as two triangles per quad, in a pass of the target it draws
    // into, with its texture uploaded once.
    {
        dfs::test::FakeGpuDevice fake(4096);
        g_device = &fake;
        dfs::sys::set_gpu_enqueue_hook(serve);
        gs_gpu_reset();
        GsTarget screen{};
        screen.zpsm = 0x30;
        screen.fbw = 5;
        screen.sx1 = 319;
        screen.sy1 = 239;
        gs_gpu_native_draw(later, screen, GsPixelState{});
        assert(gs_gpu_counters().native_draws == 1);
        dfs::sys::GpuDisplay shown;
        assert(gs_gpu_present(GsDisplay{0, 5, 0, 0, 0, 320, 240, false, 0}, shown));
        std::map<dfs::sys::GpuCommand::Kind, int> kinds;
        const dfs::sys::GpuCommand *pass = nullptr;
        for (const auto &c : fake.commands()) {
            ++kinds[c.kind];
            pass = c.kind == dfs::sys::GpuCommand::Kind::Pass ? &c : pass;
        }
        using Kind = dfs::sys::GpuCommand::Kind;
        assert(kinds[Kind::CreateTarget] == 1 && kinds[Kind::CreateTexture] == 1);
        assert(kinds[Kind::UploadTexture] == 1 && kinds[Kind::Pass] == 1);
        assert(pass && pass->pass.draws.size() == 1 && pass->pass.draws[0].vertex_count == 18);
        assert(pass->pass.draws[0].pipeline.textured && pass->pass.color == shown.target);
        assert(fake.size_of(shown.target).w == 320 && fake.size_of(shown.target).h == 240);
        // A released id records nothing.
        release_draws_before(next_draw_id());
        gs_gpu_native_draw(later, screen, GsPixelState{});
        assert(gs_gpu_counters().native_draws == 1);
        gs_gpu_reset();
        dfs::sys::set_gpu_enqueue_hook(nullptr);
        g_device = nullptr;
    }
    // A clear is a new epoch, so a cache keyed on epoch and handle never matches an old handle.
    const uint64_t epoch = registry_epoch();
    registry_clear();
    assert(registry_epoch() == epoch + 1);
    assert(texture_count() == 0 && material_count() == 0 && draw_count() == 0 && !texture(a));
    assert(submit_quads(quads, m, 320, 240) == 0);
    std::printf("renderer native ok\n");
    return 0;
}

int main() {
    test_begin();
    const int status = test_main();
    return test_finish() != 0 ? 1 : status;
}
