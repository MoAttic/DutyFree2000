// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_gpu.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

namespace dfs::sys {
namespace {
/** How long a reader that serves the device waits before it runs the wait hook again. */
constexpr auto kServePause = std::chrono::milliseconds(2);
/** The bytes of the reason a GL device was not made. */
constexpr size_t kReasonBytes = 1024;

/** The lists waiting for the device thread, and the two hooks the host installed. */
struct GpuQueue {
    std::mutex lock;
    std::mutex service; /**< Held from taking the lists to the end of their replay. */
    std::deque<GpuList> lists;
    std::map<uint32_t, Size> targets; /**< What the replayed lists made. Under the service lock. */
    std::atomic<size_t> pending{0};
    std::atomic<int> surface_side{kGpuAssumedSide};
    std::atomic<void (*)()> wait_hook{nullptr};
    std::atomic<void (*)()> enqueue_hook{nullptr};
};

/** The one queue of the process. */
GpuQueue &queue() {
    static GpuQueue instance;
    return instance;
}

/** Fails fast with the words of the device when it returned a failure. */
void require(const MoTechGpuApi &device, int status, const char *step) {
    if (status != MOTECH_OK) {
        throw std::runtime_error(std::string("The GPU device failed to ") + step + ": " +
                                 device.error(device.self));
    }
}

/** Keeps the sizes of the targets a replayed list left on the device. */
void note_targets(std::map<uint32_t, Size> &targets, const GpuList &list) {
    for (const MoTechGpuCommand &c : list.commands()) {
        const MoTechGpuTargetCommand &t = c.as.target;
        if (c.kind == MOTECH_GPU_CREATE_TARGET || c.kind == MOTECH_GPU_RESIZE_TARGET) {
            targets[t.target] = {t.width, t.height};
        } else if (c.kind == MOTECH_GPU_DESTROY_TARGET) {
            targets.erase(t.target);
        }
    }
}

/** Scales the source of a display that was recorded before its target changed scale. The widths of
 *  both scales are rounded, so the result is kept inside the target. */
Rect source_now(const GpuDisplay &display, const std::map<uint32_t, Size> &targets) {
    const Rect r = display.source;
    const auto found = targets.find(display.target);
    if (found == targets.end() || display.target_width <= 0 ||
        found->second.w == display.target_width) {
        return r;
    }
    const Size now = found->second;
    const auto scale = [&](int v) { return int(int64_t(v) * now.w / display.target_width); };
    const int x = std::min(scale(r.x), now.w - 1), y = std::min(scale(r.y), now.h - 1);
    return {x, y, std::clamp(scale(r.w), 1, now.w - x), std::clamp(scale(r.h), 1, now.h - y)};
}

/** Points the runs of an overlay at the quads the frame owns. */
std::vector<MoTechGpuOverlayRun> overlay_runs(const OverlayFrame *frame) {
    std::vector<MoTechGpuOverlayRun> runs;
    if (!frame) {
        return runs;
    }
    runs.reserve(frame->runs.size());
    for (const OverlayRun &run : frame->runs) {
        if (run.quads.empty()) {
            continue;
        }
        MoTechGpuOverlayRun out{};
        out.key = run.key;
        out.texture_width = run.texture_size.w;
        out.texture_height = run.texture_size.h;
        out.texels = run.texels;
        out.linear = run.linear ? 1 : 0;
        out.field_spread = run.field_spread;
        out.quads = run.quads.data();
        out.quad_count = run.quads.size();
        runs.push_back(out);
    }
    return runs;
}

/** A thread that waits for its readback. */
struct Waiting {
    std::mutex lock;
    std::condition_variable ready;
    bool done = false;
    int status = MOTECH_OK;
};

/** Wakes the thread that waits for a readback. */
void readback_done(void *user, int status) {
    auto &waiting = *static_cast<Waiting *>(user);
    const std::lock_guard guard(waiting.lock);
    waiting.done = true;
    waiting.status = status;
    // Woken under the lock, since the waiting thread owns this object and drops it when it goes on.
    waiting.ready.notify_all();
}
} // namespace

/** Appends a zeroed command of a kind. */
MoTechGpuCommand &GpuList::add(MoTechGpuCommandKind kind) {
    MoTechGpuCommand command{};
    command.kind = kind;
    commands_.push_back(command);
    return commands_.back();
}

/** Keeps pixels alive with the list and returns where they are. */
const uint32_t *GpuList::keep(std::vector<uint32_t> pixels) {
    pixels_.push_back(std::move(pixels));
    return pixels_.back().data();
}

/** Records a new target. */
void GpuList::create_target(uint32_t name, Size size, bool with_depth) {
    add(MOTECH_GPU_CREATE_TARGET).as.target = {name, size.w, size.h, with_depth ? 1u : 0u};
}

/** Records a new size of a target. */
void GpuList::resize_target(uint32_t name, Size size) {
    add(MOTECH_GPU_RESIZE_TARGET).as.target = {name, size.w, size.h, 0};
}

/** Records the end of a target. */
void GpuList::destroy_target(uint32_t name) {
    add(MOTECH_GPU_DESTROY_TARGET).as.target = {name, 0, 0, 0};
}

/** Records a new texture. */
void GpuList::create_texture(uint32_t name, Size size, uint32_t levels) {
    add(MOTECH_GPU_CREATE_TEXTURE).as.texture = {name, size.w, size.h, levels};
}

/** Records the end of a texture. */
void GpuList::destroy_texture(uint32_t name) {
    add(MOTECH_GPU_DESTROY_TEXTURE).as.texture = {name, 0, 0, 0};
}

/** Records the pixels of one level. */
void GpuList::upload_texture(uint32_t name, uint32_t level, Size size,
                             std::vector<uint32_t> pixels) {
    MoTechGpuUploadCommand upload{};
    upload.name = name;
    upload.level = level;
    upload.rect = {0, 0, size.w, size.h};
    upload.pixel_count = pixels.size();
    upload.pixels = keep(std::move(pixels));
    add(MOTECH_GPU_UPLOAD_TEXTURE).as.upload = upload;
}

/** Records pixels of a target. */
void GpuList::upload_target(uint32_t name, Rect rect, Size grid, std::vector<uint32_t> pixels) {
    MoTechGpuUploadCommand upload{};
    upload.name = name;
    upload.rect = gpu_rect(rect);
    upload.grid_width = grid.w;
    upload.grid_height = grid.h;
    upload.pixel_count = pixels.size();
    upload.pixels = keep(std::move(pixels));
    add(MOTECH_GPU_UPLOAD_TARGET).as.upload = upload;
}

/** Records a copy on the GPU. */
void GpuList::copy_target(uint32_t target, uint32_t texture, Rect rect) {
    add(MOTECH_GPU_COPY_TARGET).as.copy = {target, texture, gpu_rect(rect)};
}

/** Records a pass and keeps its draws. */
void GpuList::pass(MoTechGpuPassCommand pass, std::vector<MoTechGpuDraw> draws) {
    draws_.push_back(std::move(draws));
    pass.draws = draws_.back().data();
    pass.draw_count = draws_.back().size();
    add(MOTECH_GPU_PASS).as.pass = pass;
}

/** Records a readback. */
void GpuList::readback(const MoTechGpuReadback &readback) {
    add(MOTECH_GPU_READBACK).as.readback = readback;
}

/** Appends vertices that the draws of later passes index. */
uint32_t GpuList::add_vertices(std::span<const MoTechGpuVertex> vertices) {
    const auto first = uint32_t(vertices_.size());
    vertices_.insert(vertices_.end(), vertices.begin(), vertices.end());
    return first;
}

/** Borrows the commands and vertices for one replay. */
MoTechGpuList GpuList::table() const {
    MoTechGpuList list = {MOTECH_TABLE_HEADER(MoTechGpuList), nullptr, 0, nullptr, 0};
    list.commands = commands_.data();
    list.command_count = commands_.size();
    list.vertices = vertices_.data();
    list.vertex_count = vertices_.size();
    return list;
}

/** Appends the list in order and wakes the device thread through the enqueue hook. */
void gpu_enqueue(GpuList list) {
    auto &q = queue();
    {
        const std::lock_guard guard(q.lock);
        q.lists.push_back(std::move(list));
        q.pending.fetch_add(1, std::memory_order_acq_rel);
    }
    if (auto *hook = q.enqueue_hook.load(std::memory_order_acquire)) {
        hook();
    }
}

/** Asks the device for its limits and keeps the one of the targets. */
void gpu_note_limits(const MoTechGpuApi &device) {
    MoTechGpuLimits limits{};
    limits.table = MOTECH_TABLE_HEADER(MoTechGpuLimits);
    require(device, device.limits(device.self, &limits), "tell its limits");
    queue().surface_side.store(limits.surface_side, std::memory_order_release);
}

/** Reads the limit of the last device that told one. */
int gpu_surface_side() {
    return queue().surface_side.load(std::memory_order_acquire);
}

/** Takes every queued list and replays them in order on the device. The presenter and the wait hook
 *  of a producer both serve the queue, so one servicer at a time takes and replays, and no list
 *  runs before the lists ahead of it. */
size_t gpu_service(const MoTechGpuApi &device) {
    gpu_note_limits(device);
    auto &q = queue();
    const std::lock_guard serving(q.service);
    std::deque<GpuList> work;
    {
        const std::lock_guard guard(q.lock);
        work.swap(q.lists);
    }
    size_t ran = 0;
    for (const GpuList &list : work) {
        const MoTechGpuList table = list.table();
        require(device, device.replay(device.self, &table), "replay a list");
        note_targets(q.targets, list);
        q.pending.fetch_sub(1, std::memory_order_acq_rel);
        ++ran;
    }
    return ran;
}

/** Records a readback command and sleeps until the device thread filled it. */
std::vector<uint32_t> gpu_readback(uint32_t target, Rect rect, GpuWait wait) {
    if (target == MOTECH_GPU_NO_NAME || rect.w <= 0 || rect.h <= 0) {
        throw std::invalid_argument("Readback names no target or no pixels");
    }
    std::vector<uint32_t> pixels(size_t(rect.w) * size_t(rect.h));
    Waiting waiting;
    GpuList list;
    list.readback({target, gpu_rect(rect), pixels.data(), pixels.size(), readback_done, &waiting});
    gpu_enqueue(std::move(list));
    std::unique_lock guard(waiting.lock);
    while (wait == GpuWait::Serve && !waiting.done) {
        guard.unlock();
        gpu_run_wait_hook();
        guard.lock();
        waiting.ready.wait_for(guard, kServePause, [&] { return waiting.done; });
    }
    waiting.ready.wait(guard, [&] { return waiting.done; });
    if (waiting.status != MOTECH_OK) {
        throw std::runtime_error("The GPU device could not read a target back");
    }
    return pixels;
}

/** Reads how many lists wait for the device. */
size_t gpu_pending() {
    return queue().pending.load(std::memory_order_acquire);
}

/** Fills the show of a display and hands it to the device. */
void gpu_show(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
              Presentation placement, const OverlayFrame *overlay) {
    if (output.w < 1 || output.h < 1) {
        return;
    }
    const std::vector<MoTechGpuOverlayRun> runs = overlay_runs(overlay);
    MoTechGpuShow show{};
    show.table = MOTECH_TABLE_HEADER(MoTechGpuShow);
    show.target = display.target;
    show.other_field = display.other_field;
    {
        auto &q = queue();
        const std::lock_guard serving(q.service);
        show.source = gpu_rect(source_now(display, q.targets));
    }
    show.parity = uint32_t(display.parity & 1);
    show.dest = gpu_rect(fit_output(output, placement.widescreen));
    show.linear = placement.linear ? 1 : 0;
    show.brightness = float(placement.brightness) / float(kBrightnessFull);
    if (!runs.empty()) {
        show.design_width = overlay->design.w;
        show.design_height = overlay->design.h;
        show.overlay = runs.data();
        show.overlay_count = runs.size();
    }
    require(device, device.show(device.self, &show), "show a display");
}

/** Reads the timer of the device. */
std::optional<uint64_t> gpu_time(const MoTechGpuApi &device) {
    uint64_t ns = 0;
    return device.gpu_time(device.self, &ns) == MOTECH_OK ? std::optional(ns) : std::nullopt;
}

/** Makes the GL device or throws the reason. */
GlDevice create_gl_device(const MoTechGlHost &host) {
    std::array<char, kReasonBytes> reason{};
    MoTechGpuGl *gl = nullptr;
    if (motech_gpu_gl_create(&host, &gl, reason.data(), reason.size()) != MOTECH_OK) {
        throw std::runtime_error(std::string("No OpenGL device: ") + reason.data());
    }
    return GlDevice(gl);
}

/** Stores the hook the GS queue runs while its producer waits. */
void set_gpu_wait_hook(void (*hook)()) {
    queue().wait_hook.store(hook, std::memory_order_release);
}

/** Runs the wait hook, which is how a waiting producer services the device. */
void gpu_run_wait_hook() {
    if (auto *hook = queue().wait_hook.load(std::memory_order_acquire)) {
        hook();
    }
}

/** Stores the hook that wakes a sleeping device thread after an enqueue. */
void set_gpu_enqueue_hook(void (*hook)()) {
    queue().enqueue_hook.store(hook, std::memory_order_release);
}
} // namespace dfs::sys
