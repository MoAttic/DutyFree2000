// SPDX-License-Identifier: GPL-3.0-or-later
// Visual parity of the soft GPU device against analytic pixels: every scene leaves the pixels its
// arithmetic says, within the parity bar. Also the parity measure itself, the target resize that
// keeps content, the readback round trip and the order of the queue in front of the device.
#include "dfs_check.h"
#include "fakes/fake_gpu.h"
#include "fakes/parity.h"
#include "sys/sys_gpu.h"
#include "sys/sys_gpu_soft.h"
#include <cstdio>
#include <memory>
#include <utility>

using namespace dfs;

namespace {
/** The side of the resized target and of the uploaded block. */
constexpr int kResizedSide = 24;
constexpr int kBlockSide = 4;
constexpr uint32_t kBlockPixels = kBlockSide * kBlockSide;
/** The step between the bytes of the uploaded block, so no two pixels match. */
constexpr uint32_t kBlockStep = 15;
/** The bytes a pixel of the parity self test differs by: one past the bar and one on it. */
constexpr uint32_t kPastBar = test::kParityChannelBar + 1;
constexpr uint32_t kOnBar = test::kParityChannelBar;

/** Every scene on the soft device must match its analytic image within the bar. */
void scenes_match_arithmetic() {
    for (test::ParityScene &scene : test::parity_scenes()) {
        sys::SoftGpuDevice device;
        const std::vector<uint32_t> expected = scene.expected;
        const char *name = scene.name;
        const std::vector<uint32_t> got = test::run_scene(device, std::move(scene));
        const test::Parity measured = test::parity(got, expected);
        if (!test::within_bar(measured)) {
            std::fprintf(stderr, "scene %s: max error %d, %.4f of pixels past the bar\n", name,
                         measured.max_error, measured.fraction_past);
        }
        CHECK(test::within_bar(measured));
    }
}

/** The parity measure counts a pixel past the bar and tolerates half a percent of them. */
void parity_measure() {
    const size_t pixels = size_t(test::kSceneSide) * size_t(test::kSceneSide);
    std::vector<uint32_t> a(pixels, test::kSceneBlack), b = a;
    CHECK(test::parity(a, b).max_error == 0 && test::within_bar(test::parity(a, b)));
    b[0] += kOnBar; // on the bar is equal
    CHECK(test::parity(a, b).max_error == test::kParityChannelBar);
    CHECK(test::parity(a, b).fraction_past == 0.0);
    b[0] = a[0] + kPastBar;
    CHECK(test::parity(a, b).fraction_past > 0.0 && test::within_bar(test::parity(a, b)));
    b[1] = a[1] + (kPastBar << test::kChannelBits); // a second pixel is past half a percent
    CHECK(!test::within_bar(test::parity(a, b)));
    b.pop_back();
    CHECK(!test::parity(a, b).same_size && !test::within_bar(test::parity(a, b)));
}

/** Builds a command of one kind on the scene target. */
sys::GpuCommand command(sys::GpuCommand::Kind kind) {
    sys::GpuCommand c;
    c.kind = kind;
    c.target = test::kSceneTarget;
    return c;
}

/** A resize keeps the old content in the area the sizes share. */
void resize_keeps_content() {
    constexpr uint32_t kRed = 0xFF0000FFu;
    sys::GpuCommandList list;
    sys::GpuCommand create = command(sys::GpuCommand::Kind::CreateTarget);
    create.size = {test::kSceneSide, test::kSceneSide};
    sys::GpuCommand clear = command(sys::GpuCommand::Kind::Pass);
    clear.pass.color = test::kSceneTarget;
    clear.pass.clear_color = kRed;
    sys::GpuCommand resize = command(sys::GpuCommand::Kind::ResizeTarget);
    resize.size = {kResizedSide, kResizedSide};
    list.commands = {create, clear, resize};
    sys::SoftGpuDevice device;
    device.replay(list);
    CHECK(device.target_size(test::kSceneTarget).w == kResizedSide);
    CHECK(device.target_size(test::kSceneTarget).h == kResizedSide);
    const auto pixels = device.target_pixels(test::kSceneTarget);
    bool kept = true;
    for (int y = 0; y < test::kSceneSide; ++y) {
        for (int x = 0; x < test::kSceneSide; ++x) {
            kept = kept && pixels[size_t(y) * size_t(kResizedSide) + size_t(x)] == kRed;
        }
    }
    CHECK(kept);
}

/** Guest pixels uploaded into a target read back unchanged at scale one. */
void upload_readback_round_trip() {
    sys::GpuCommandList list;
    sys::GpuCommand create = command(sys::GpuCommand::Kind::CreateTarget);
    create.size = {test::kSceneSide, test::kSceneSide};
    sys::GpuCommand upload = command(sys::GpuCommand::Kind::UploadTarget);
    upload.rect = {0, 0, kBlockSide, kBlockSide};
    for (uint32_t i = 0; i < kBlockPixels; ++i) {
        upload.texels.push_back(test::kSceneBlack | (i * kBlockStep));
    }
    auto readback = std::make_shared<sys::GpuReadback>();
    readback->rect = upload.rect;
    sys::GpuCommand read = command(sys::GpuCommand::Kind::Readback);
    read.rect = upload.rect;
    read.readback = readback;
    list.commands = {create, upload, read};
    sys::SoftGpuDevice device;
    device.replay(list);
    CHECK(readback->done && readback->pixels == upload.texels);
}

/** Lists leave the queue in the order they entered and every one reaches the device. */
void queue_order() {
    test::FakeGpuDevice fake(test::kSceneSide * 2);
    constexpr uint32_t kLists = 3;
    for (uint32_t i = 1; i <= kLists; ++i) {
        sys::GpuCommandList list;
        sys::GpuCommand create = command(sys::GpuCommand::Kind::CreateTarget);
        create.target = i;
        create.size = {int(i), int(i)};
        list.commands = {create};
        sys::gpu_enqueue(std::move(list));
    }
    CHECK(sys::gpu_pending() == kLists);
    CHECK(sys::gpu_service(fake) == kLists);
    CHECK(sys::gpu_pending() == 0 && fake.replays() == kLists);
    for (uint32_t i = 1; i <= kLists; ++i) {
        CHECK(fake.commands()[i - 1].target == i && fake.size_of(i).w == int(i));
    }
}
} // namespace

/** Runs every case inside the budget. */
int main() {
    test_begin();
    parity_measure();
    scenes_match_arithmetic();
    resize_keeps_content();
    upload_readback_round_trip();
    queue_order();
    return test_finish();
}
