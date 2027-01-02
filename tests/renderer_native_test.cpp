// SPDX-License-Identifier: GPL-3.0-or-later
// The native renderer seam: content keyed textures, equal materials once, owned quad draws by id,
// no fixed counts.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "renderer/r_gs_gpu.h"
#include "renderer/r_native.h"
#include <cassert>
#include <cstdio>
#include <utility>
#include <vector>

using namespace dfs::renderer;

namespace {
/** The device every enqueue serves at once, as the device thread would. */
dfs::test::FakeGpu *g_device = nullptr;
void serve() {
    if (g_device) {
        (void)dfs::sys::gpu_service(g_device->api());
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

    assert(texture_count() == 3);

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
    assert(draw_count() == 2);
    release_draws_before(d2, DrawKind::Quads);
    assert(!draw(d1) && draw(d2) && draw_count() == 1);
    release_draws_before(next_draw_id(), DrawKind::Quads);
    assert(draw_count() == 0 && !draw(d2));
    const uint64_t later = submit_quads(quads, m, 320, 240);
    assert(later > d2 && draw(later));

    // A native draw lands on the GPU as two triangles per quad, in a pass of the target it draws
    // into, with its texture uploaded once.
    {
        dfs::test::FakeGpu fake(4096);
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
        assert(fake.of(MOTECH_GPU_CREATE_TARGET).size() == 1);
        assert(fake.of(MOTECH_GPU_CREATE_TEXTURE).size() == 1);
        assert(fake.of(MOTECH_GPU_UPLOAD_TEXTURE).size() == 1);
        const auto passes = fake.of(MOTECH_GPU_PASS);
        assert(passes.size() == 1 && passes[0].draws.size() == 1);
        assert(passes[0].draws[0].vertices.size() == 18 && passes[0].draws[0].pipeline.textured);
        assert(passes[0].as.pass.color == shown.target);
        assert(fake.size_of(shown.target).width == 320 && fake.size_of(shown.target).height == 240);
        // A released id records nothing.
        release_draws_before(next_draw_id(), DrawKind::Quads);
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

/** No fixed count: far more textures and draws than any old table size, each pointer stable as
 *  storage grows. */
static void no_fixed_counts() {
    registry_clear();
    const std::vector<uint32_t> red(4 * 2, 0xff0000ffu);
    const auto a = register_texture(4, 2, red);
    const Texture *first = texture(a);
    for (uint32_t i = 0; i < 5000; ++i) {
        const uint32_t texel = i;
        assert(register_texture(1, 1, {&texel, 1}) != kNoTexture);
    }
    assert(texture_count() == 5001 && texture(a) == first);
    MaterialDef def;
    def.texture = a;
    const auto m = register_material(def);
    Quad q;
    q.width = q.height = 8;
    const std::vector<Quad> quads(3, q);
    const uint64_t oldest = submit_quads(quads, m, 320, 240);
    for (int i = 0; i < 10000; ++i)
        assert(submit_quads(quads, m, 320, 240));
    assert(draw_count() == 10001);
    release_draws_before(oldest + 1, DrawKind::Quads);
    assert(!draw(oldest) && draw_count() == 10000);
    registry_clear();
}

/** Odd sizes: a texture registers at any size that matches its texel count, and the design space of
 *  a draw is any size with area. A size that does not match registers nothing. */
static void odd_sizes() {
    registry_clear();
    Quad q;
    q.width = q.height = 8;
    const std::vector<Quad> quads(3, q);
    const std::vector<uint32_t> wide(1337u * 777u, 0xff804020u);
    const auto big = register_texture(1337, 777, wide);
    assert(big != kNoTexture && texture(big)->width == 1337 && texture(big)->height == 777);
    assert(register_texture(1337, 777, wide) == big && register_texture(777, 1337, wide) != big);
    assert(register_texture(419, 1999, wide) == kNoTexture);
    assert(register_texture(20000, 10984, wide) == kNoTexture);
    MaterialDef sized;
    sized.texture = big;
    const auto sized_material = register_material(sized);
    assert(sized_material != kNoMaterial);
    const std::pair<float, float> spaces[] = {{1337, 777}, {419, 1999}, {20000, 10984}, {984, 37}};
    for (const auto &space : spaces) {
        const uint64_t id = submit_quads(quads, sized_material, space.first, space.second);
        assert(id != 0 && draw(id)->ref_width == space.first &&
               draw(id)->ref_height == space.second);
    }
    assert(submit_quads(quads, sized_material, 20000, 0) == 0);
    registry_clear();
}

/** A paused menu keeps the last marks of a match while it submits quads every frame. The quads are
 *  still freed frame by frame and the mark stays. */
static void a_held_mark_outlives_the_quads_after_it() {
    registry_clear();
    const auto m = register_material(MaterialDef{});
    Quad q;
    q.width = q.height = 8;
    const std::vector<Quad> quads(3, q);
    const uint64_t held = submit_mark(std::nullopt);
    constexpr int kFrames = 5000, kRuns = 8;
    for (int frame = 0; frame < kFrames; ++frame) {
        const uint64_t mark = next_draw_id();
        for (int run = 0; run < kRuns; ++run) {
            assert(submit_quads(quads, m, 320, 240));
        }
        release_draws_before(mark, DrawKind::Quads);
    }
    assert(draw(held) && draw_count() == 1 + kRuns);
    release_draws_before(next_draw_id(), DrawKind::Mark);
    assert(!draw(held) && draw_count() == kRuns);
    registry_clear();
}

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    int status = 0;
    cases.run("renderer_native", [&] { status = test_main(); });
    cases.run_heavy("no_fixed_counts", no_fixed_counts);
    cases.run_heavy("odd_sizes", odd_sizes);
    cases.run("a_held_mark_outlives_the_quads_after_it", a_held_mark_outlives_the_quads_after_it);
    return test_finish() != 0 ? 1 : status;
}
