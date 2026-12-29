// SPDX-License-Identifier: GPL-3.0-or-later
// The mouse cursors of the menus: made up model files in the layout of the disc, and the sheets
// that the software device draws of made up models.
#include "cursor_fixture.h"
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/soft_gpu.h"
#include "renderer/r_cursor.h"
#include <algorithm>
#include <cstdlib>
#include <stdexcept>

using namespace dfs;
using namespace dfs::renderer;

namespace {
using test::Bytes;
using test::model_file;

const MoTechGpuApi *g_device = nullptr;
void serve() {
    (void)sys::gpu_service(*g_device);
}

template <class Work> bool refuses(Work &&work) {
    try {
        work();
    } catch (const std::runtime_error &) {
        return true;
    }
    return false;
}

void models_are_read_from_the_disc_layout() {
    const Bytes file = model_file({{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}, {0, 2, 0}},
                                   {{5, 5, 5}, {6, 5, 5}, {5, 6, 5}}});
    const auto model = df::level::read_model(file);
    CHECK(model.size() == 4 && model[0].part == 1);
    // The v of a texture from its bottom, and 128 for a full color.
    const auto &corner = model[0].corners[1];
    CHECK(corner.place[0] == 1.0f && corner.place[1] == 0.0f && corner.uv[1] == 0.75f);
    CHECK(corner.tint[0] == 1.0f && corner.tint[1] == 0.5f && corner.tint[2] == 1.0f);
    // The second triangle of a strip winds the other way.
    CHECK(model[1].corners[1].place == (std::array<float, 3>{1, 1, 0}));
    const auto piece = df::level::second_piece(model, 1);
    CHECK(piece.size() == 1 && piece[0].corners[0].place[2] == 5.0f);
    CHECK(refuses([&] { (void)df::level::second_piece(piece, 1); }));
    for (size_t size = 0; size < file.size(); size += 4) {
        const Bytes torn(file.begin(), file.begin() + static_cast<std::ptrdiff_t>(size));
        CHECK(refuses([&] { (void)df::level::read_model(torn); }));
    }
}

void models_come_back_from_their_open_files() {
    const auto model = test::made_shard().triangles;
    const auto text = df::level::write_obj(model);
    const auto back = df::level::read_obj(text);
    CHECK(back.size() == model.size());
    for (size_t i = 0; i < std::min(back.size(), model.size()); ++i) {
        for (size_t c = 0; c < 3; ++c) {
            const auto &a = model[i].corners[c], &b = back[i].corners[c];
            CHECK(a.place == b.place && a.uv == b.uv && a.tint == b.tint);
        }
    }
    // An editor may write faces with four corners, normals, no color and counts from the end.
    const auto edited = df::level::read_obj(
        "o Shard\r\nv 0 0 0\nv 1 0 0\nv 1 1 0\nv 0 1 0\nvt 0.5 1\nvn 0 0 1\ns off\n"
        "f 1/1/1 2//1 -2 4\n");
    CHECK(edited.size() == 2 && edited[0].corners[0].uv[0] == 0.5f);
    CHECK(edited[1].corners[1].place[1] == 1.0f && edited[1].corners[1].tint[2] == 1.0f);
    for (const char *bad : {"", "v 0 0\n", "v 0 0 0\nf 1 1 2\n", "v 0 0 0\nf 1 0 1\n", "f x y z\n",
                            "v 0 0 0\nv 1 0 0\nf 1 2\n", "v 0 0 0\nf 1 1 1\n"}) {
        CHECK(refuses([&] { (void)df::level::read_obj(bad); }));
    }
}

uint32_t alpha_at(const sys::MenuImage &sheet, int x, int y) {
    return sheet.texels[size_t(y) * size_t(sheet.width) + size_t(x)] >> 24;
}

/** What every sheet holds: the tip where the pointer is, nothing up and left of it, a glow over a
 *  button only, and the same picture in every size. */
void check_sheet(const sys::MenuImage &sheet) {
    CHECK(sheet.width == 256 && sheet.height == 224);
    CHECK(alpha_at(sheet, 4, 4) == 0 && alpha_at(sheet, 10, 10) > 200);
    CHECK(alpha_at(sheet, 126, 2) == 0 && alpha_at(sheet, 2, 126) == 0);
    int glow = 0, solid = 0, solid_small = 0;
    for (int i = 0; i < 128 * 128; ++i) {
        const uint32_t rest = alpha_at(sheet, i % 128, i / 128);
        glow += rest == 0 && alpha_at(sheet, 128 + i % 128, i / 128) > 0 ? 1 : 0;
        solid += rest > 128 ? 1 : 0;
    }
    for (int i = 0; i < 32 * 32; ++i) {
        solid_small += alpha_at(sheet, i % 32, 192 + i / 32) > 128 ? 1 : 0;
    }
    CHECK(glow > 500 && solid > 4000);
    CHECK(std::abs(solid_small * 16 - solid) < solid / 10);
}

/** The solid green texels of the largest cursor in a column: 0 at rest, 1 over a button. */
int green(const sys::MenuImage &sheet, int column) {
    int found = 0;
    for (int i = 0; i < 128 * 128; ++i) {
        const uint32_t value =
            sheet.texels[size_t(i / 128) * size_t(sheet.width) + size_t(column * 128 + i % 128)];
        const uint32_t r = value & 255u, g = value >> 8 & 255u;
        found += value >> 24 > 200 && g > r + 80 ? 1 : 0;
    }
    return found;
}

void the_brick_is_drawn() {
    const auto sheet = render_cursor(paint_brick(test::made_brick()), 1);
    check_sheet(sheet);
    // Over a button the rim is green, and at rest nothing is.
    CHECK(green(sheet, 0) == 0 && green(sheet, 1) > 100);
}

void the_crystal_is_drawn() {
    const auto sheet = render_cursor(paint_crystal(test::made_shard()), 1);
    check_sheet(sheet);
    // It lets a little of what is below it through, and it is violet.
    const uint32_t middle = sheet.texels[size_t{60} * 256 + 60];
    CHECK(middle >> 24 > 225 && middle >> 24 < 250);
    CHECK((middle >> 16 & 255u) > (middle >> 8 & 255u));
    // Over a button it has a wide green rim, and what lies around that is dark.
    const int brick = green(render_cursor(paint_brick(test::made_brick()), 1), 1);
    CHECK(green(sheet, 0) == 0 && green(sheet, 1) > brick * 3 / 2);
    int dark = 0, bright = 0;
    for (int i = 0; i < 128 * 128; ++i) {
        const int x = i % 128, y = i / 128;
        if (alpha_at(sheet, x, y) == 0 && alpha_at(sheet, 128 + x, y) > 100) {
            const uint32_t value = sheet.texels[size_t(y) * 256 + size_t(128 + x)];
            const bool is_dark = (value & 255u) < 64 && (value >> 8 & 255u) < 64;
            (is_dark ? dark : bright) += 1;
        }
    }
    CHECK(dark > 100 && bright < dark / 10);
}

/** Every mesh and texture reaches the device once, and nothing stays there. */
void the_device_does_the_drawing() {
    test::FakeGpu fake;
    g_device = &fake.api();
    (void)render_cursor(paint_brick(test::made_brick()));
    serve();
    CHECK(fake.of(MOTECH_GPU_UPLOAD_TEXTURE).size() == 4);
    CHECK(fake.of(MOTECH_GPU_UPLOAD_TARGET).empty());
    CHECK(fake.of(MOTECH_GPU_READBACK).size() == 1);
    CHECK(fake.of(MOTECH_GPU_CREATE_TARGET)[0].as.target.width == 128 * kCursorSamples);
    for (const auto &[made, dropped] :
         {std::pair{MOTECH_GPU_CREATE_TARGET, MOTECH_GPU_DESTROY_TARGET},
          std::pair{MOTECH_GPU_CREATE_TEXTURE, MOTECH_GPU_DESTROY_TEXTURE}}) {
        CHECK(fake.of(made).size() == fake.of(dropped).size());
    }
    // A texture of the disc that is too narrow is refused before the device hears of it.
    auto narrow = test::made_brick();
    narrow.textures[1] = test::dotted(16, 16, ~0u, ~0u);
    CHECK(refuses([&] { (void)paint_brick(narrow); }));
    CHECK(refuses([&] { (void)paint_brick({{}, test::made_brick().textures}); }));
}
} // namespace

int main(int argc, char **argv) {
    test_begin();
    CaseGroup cases(argc, argv);
    test::SoftGpu soft;
    g_device = &soft.api();
    sys::set_gpu_enqueue_hook(serve);
    cases.run("files", [] {
        models_are_read_from_the_disc_layout();
        models_come_back_from_their_open_files();
    });
    cases.run("brick", the_brick_is_drawn);
    cases.run("crystal", the_crystal_is_drawn);
    cases.run("device", the_device_does_the_drawing);
    sys::set_gpu_enqueue_hook(nullptr);
    return test_finish();
}
