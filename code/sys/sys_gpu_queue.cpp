// SPDX-License-Identifier: GPL-3.0-or-later
#include "sys_backdrop.h"
#include "sys_benchmark.h"
#include "sys_display_filters.h"
#include "sys_gpu.h"
#include "sys_presenter.h"
#include "sys_report.h"
#include "sys_threads.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
extern "C" {
#include <motech/text.h>
}

namespace dfs::sys {
namespace {
/** How long a reader that serves the device waits before it runs the wait hook again. */
constexpr auto kServePause = std::chrono::milliseconds(2);
/** The bytes of the reason a GL device was not made. */
constexpr size_t kReasonBytes = 1024;

/** The replayed lists whose storage waits for the next recording. A recorder has one list open and
 *  the device a few in flight, and any past these are freed. */
constexpr size_t kSpareLists = 8;

/** Takes the buffer a clear gave back last, or a new one when none is left. */
template <class T> std::vector<T> reuse(std::vector<std::vector<T>> &spare) {
    if (spare.empty()) {
        return {};
    }
    std::vector<T> out = std::move(spare.back());
    spare.pop_back();
    return out;
}

/** Gives the buffers back, the last one first. */
template <class T>
void give_back(std::vector<std::vector<T>> &used, std::vector<std::vector<T>> &spare) {
    while (!used.empty()) {
        spare.push_back(std::move(used.back()));
        used.pop_back();
    }
}

/** What the replayed lists left of a target. */
struct Target {
    Size size;
    bool drawn = false; /**< A pass or an upload has written it. */
};

/** The lists waiting for the device thread, and the two hooks the host installed. */
struct GpuQueue {
    std::mutex lock;
    std::mutex service;         /**< Held from taking the lists to the end of their replay. */
    std::vector<GpuList> lists; /**< Oldest first. Under the lock. */
    std::vector<GpuList> spare; /**< Cleared lists. Under the lock. */
    std::vector<GpuList> work;  /**< The lists in replay. Under the service lock. */
    uint64_t enqueued = 0;      /**< Lists ever queued. Under the lock. */
    std::map<uint32_t, Target>
        targets; /**< What the replayed lists made. Under the service lock. */
    std::atomic<size_t> pending{0};
    std::atomic<int> surface_side{kGpuAssumedSide};
    std::atomic<void (*)()> wait_hook{nullptr};
    std::atomic<void (*)()> enqueue_hook{nullptr};
    std::atomic<uint64_t> passes{0}, draw_calls{0}, vertices{0}, state_changes{0};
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

/** Marks a live target as written. */
void note_write(std::map<uint32_t, Target> &targets, uint32_t name) {
    if (const auto found = targets.find(name); found != targets.end()) {
        found->second.drawn = true;
    }
}

/** Keeps the targets a replayed list left on the device, with their sizes and writes. */
void note_targets(std::map<uint32_t, Target> &targets, const GpuList &list) {
    for (const MoTechGpuCommand &c : list.commands()) {
        const MoTechGpuTargetCommand &t = c.as.target;
        switch (c.kind) {
        case MOTECH_GPU_CREATE_TARGET:
            targets[t.target] = {{t.width, t.height}};
            break;
        case MOTECH_GPU_RESIZE_TARGET:
            targets[t.target].size = {t.width, t.height};
            break;
        case MOTECH_GPU_DESTROY_TARGET:
            targets.erase(t.target);
            break;
        case MOTECH_GPU_PASS:
            note_write(targets, c.as.pass.color);
            break;
        case MOTECH_GPU_UPLOAD_TARGET:
            note_write(targets, c.as.upload.name);
            break;
        case MOTECH_GPU_SHOW_DEPTH:
            note_write(targets, c.as.depth.color);
            break;
        default:
            break;
        }
    }
}

/** True when a draw shares the GL call that ends at a vertex, begun by a draw. A draw of a static
 *  mesh is a call of its own. */
bool joins(const MoTechGpuDraw &call, uint32_t end, const MoTechGpuDraw &next) {
    const bool listed = !call.pipeline.placement && !next.pipeline.placement;
    return listed && next.first_vertex == end && gpu_same_pipeline(call.pipeline, next.pipeline);
}

/** The vertices of the strip that covers a target or the output. */
constexpr uint64_t kStripVertices = 4;

/** Adds the passes of a replayed list to the totals, with the calls the GL backend makes. Showing a
 *  depth plane is a pass of one strip. */
void count_list(GpuQueue &q, const GpuList &list) {
    const MoTechGpuPipeline *last = nullptr;
    for (const MoTechGpuCommand &c : list.commands()) {
        if (c.kind == MOTECH_GPU_SHOW_DEPTH) {
            q.passes.fetch_add(1, std::memory_order_relaxed);
            q.draw_calls.fetch_add(1, std::memory_order_relaxed);
            q.vertices.fetch_add(kStripVertices, std::memory_order_relaxed);
            q.state_changes.fetch_add(1, std::memory_order_relaxed);
            last = nullptr;
        }
        if (c.kind != MOTECH_GPU_PASS) {
            continue;
        }
        const std::span<const MoTechGpuDraw> draws(c.as.pass.draws, c.as.pass.draw_count);
        uint64_t vertices = 0, changes = 0;
        const MoTechGpuDraw *call = nullptr;
        uint32_t end = 0;
        for (const MoTechGpuDraw &draw : draws) {
            vertices += draw.vertex_count;
            if (!call || !joins(*call, end, draw)) {
                changes += uint64_t(!last || !gpu_same_pipeline(*last, draw.pipeline));
                call = &draw;
                last = &draw.pipeline;
            }
            end = draw.first_vertex + draw.vertex_count;
        }
        q.passes.fetch_add(1, std::memory_order_relaxed);
        q.draw_calls.fetch_add(gpu_call_count(draws), std::memory_order_relaxed);
        q.vertices.fetch_add(vertices, std::memory_order_relaxed);
        q.state_changes.fetch_add(changes, std::memory_order_relaxed);
    }
}

/** Adds the calls of one show: the display strip and one call for each overlay run. */
void count_show(GpuQueue &q, const MoTechGpuShow &show) {
    constexpr uint64_t kQuadVertices = 6;
    const bool strip = show.target != MOTECH_GPU_NO_NAME;
    uint64_t vertices = strip ? kStripVertices : 0;
    for (size_t i = 0; i < show.overlay_count; ++i) {
        vertices += show.overlay[i].quad_count * kQuadVertices + show.overlay[i].index_count;
    }
    q.draw_calls.fetch_add((strip ? 1u : 0u) + show.overlay_count, std::memory_order_relaxed);
    q.vertices.fetch_add(vertices, std::memory_order_relaxed);
}

/** Scales the source of a display that was recorded before its target changed scale. The widths of
 *  both scales are rounded, so the result is kept inside the target. */
Rect source_now(const GpuDisplay &display, const std::map<uint32_t, Target> &targets) {
    const Rect r = display.source;
    const auto found = targets.find(display.target);
    if (found == targets.end() || display.target_width <= 0 ||
        found->second.size.w == display.target_width) {
        return r;
    }
    const Size now = found->second.size;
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
        if (run.quads.empty() && run.indices.empty()) {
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
        out.blend = run.blend;
        out.repeat = run.repeat ? 1 : 0;
        out.vertices = run.vertices.data();
        out.vertex_count = run.vertices.size();
        out.indices = run.indices.data();
        out.index_count = run.indices.size();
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

/** Empties the list and takes its buffers back. */
void GpuList::clear() {
    commands_.clear();
    vertices_.clear();
    texels_.clear();
    give_back(pixels_, spare_pixels_);
    give_back(draws_, spare_draws_);
    give_back(placements_, spare_placements_);
    mesh_vertices_.clear();
    mesh_indices_.clear();
}

/** Records a new static mesh. */
void GpuList::create_mesh(uint32_t name, std::span<const MoTechGpuVertex> vertices,
                          std::span<const uint32_t> indices) {
    const auto &points = mesh_vertices_.emplace_back(vertices.begin(), vertices.end());
    const auto &corners = mesh_indices_.emplace_back(indices.begin(), indices.end());
    MoTechGpuMeshCommand mesh{};
    mesh.mesh = name;
    mesh.vertices = points.data();
    mesh.vertex_count = uint32_t(points.size());
    mesh.indices = corners.data();
    mesh.index_count = uint32_t(corners.size());
    add(MOTECH_GPU_CREATE_MESH).as.mesh = mesh;
}

/** Records the end of a static mesh. */
void GpuList::destroy_mesh(uint32_t name) {
    MoTechGpuMeshCommand mesh{};
    mesh.mesh = name;
    add(MOTECH_GPU_DESTROY_MESH).as.mesh = mesh;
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
    upload.pixels = texels_.emplace_back(std::move(pixels)).data();
    add(MOTECH_GPU_UPLOAD_TEXTURE).as.upload = upload;
}

/** Records pixels of a target. */
void GpuList::upload_target(uint32_t name, Rect rect, Size grid, std::span<const uint32_t> pixels) {
    std::vector<uint32_t> &kept = pixels_.emplace_back(reuse(spare_pixels_));
    kept.assign(pixels.begin(), pixels.end());
    MoTechGpuUploadCommand upload{};
    upload.name = name;
    upload.rect = gpu_rect(rect);
    upload.grid_width = grid.w;
    upload.grid_height = grid.h;
    upload.pixel_count = kept.size();
    upload.pixels = kept.data();
    add(MOTECH_GPU_UPLOAD_TARGET).as.upload = upload;
}

/** Records a copy on the GPU. */
void GpuList::copy_target(uint32_t target, uint32_t texture, Rect rect) {
    add(MOTECH_GPU_COPY_TARGET).as.copy = {target, texture, gpu_rect(rect)};
}

/** Records the show of a depth plane. */
void GpuList::show_depth(uint32_t color, uint32_t depth, Rect rect) {
    add(MOTECH_GPU_SHOW_DEPTH).as.depth = {color, depth, gpu_rect(rect)};
}

/** Records a pass and keeps its draws. */
void GpuList::pass(MoTechGpuPassCommand pass, std::span<const MoTechGpuDraw> draws) {
    std::vector<MoTechGpuDraw> &kept = draws_.emplace_back(reuse(spare_draws_));
    kept.assign(draws.begin(), draws.end());
    std::vector<MoTechGpuPlacement> &placed = placements_.emplace_back(reuse(spare_placements_));
    placed.clear();
    placed.reserve(kept.size()); // so no later one moves those that draws point at
    for (MoTechGpuDraw &draw : kept) {
        if (draw.pipeline.placement) {
            draw.pipeline.placement = &placed.emplace_back(*draw.pipeline.placement);
        }
    }
    pass.draws = kept.data();
    pass.draw_count = kept.size();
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

/** Hands out a cleared list, or a new one. */
GpuList gpu_take_list() {
    auto &q = queue();
    const std::lock_guard guard(q.lock);
    if (q.spare.empty()) {
        return {};
    }
    GpuList list = std::move(q.spare.back());
    q.spare.pop_back();
    return list;
}

/** Appends the list in order and wakes the device thread through the enqueue hook. */
void gpu_enqueue(GpuList list) {
    auto &q = queue();
    {
        const std::lock_guard guard(q.lock);
        q.lists.push_back(std::move(list));
        ++q.enqueued;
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

/** Reads the count under the lock. */
uint64_t gpu_enqueued() {
    auto &q = queue();
    const std::lock_guard guard(q.lock);
    return q.enqueued;
}

/** Takes the queued lists up to a count and replays them in order on the device. The presenter and
 * the wait hook of a producer both serve the queue, so one servicer at a time takes and replays,
 * and no list runs before the lists ahead of it. */
size_t gpu_service(const MoTechGpuApi &device, uint64_t upto) {
    gpu_note_limits(device);
    auto &q = queue();
    const std::lock_guard serving(q.service);
    q.work.clear(); // a replay that failed left its lists here
    {
        const std::lock_guard guard(q.lock);
        // The front list is the oldest, and its number follows from how many are behind it.
        size_t taken = 0;
        while (taken < q.lists.size() && q.enqueued - q.lists.size() + taken < upto) {
            q.work.push_back(std::move(q.lists[taken]));
            ++taken;
        }
        q.lists.erase(q.lists.begin(), q.lists.begin() + std::ptrdiff_t(taken));
    }
    size_t ran = 0;
    for (GpuList &list : q.work) {
        const MoTechGpuList table = list.table();
        require(device, device.replay(device.self, &table), "replay a list");
        note_targets(q.targets, list);
        count_list(q, list);
        list.clear();
        {
            const std::lock_guard guard(q.lock);
            if (q.spare.size() < kSpareLists) {
                q.spare.push_back(std::move(list));
            }
        }
        q.pending.fetch_sub(1, std::memory_order_acq_rel);
        ++ran;
    }
    q.work.clear();
    return ran;
}

/** Records a readback command and sleeps until the device thread filled it. */
std::vector<uint32_t> gpu_readback(uint32_t target, Rect rect, GpuWait wait) {
    if (target == MOTECH_GPU_NO_NAME || rect.w <= 0 || rect.h <= 0) {
        throw std::invalid_argument("Readback names no target or no pixels");
    }
    std::vector<uint32_t> pixels(size_t(rect.w) * size_t(rect.h));
    Waiting waiting;
    GpuList list = gpu_take_list();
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

namespace {
/** One show as its caller asked for it. */
struct ShowCall {
    const GpuDisplay &display;
    Size output;
    Presentation placement;
    const OverlayFrame *overlay;
    BackdropCache *backdrop; /**< Null when the caller keeps no backdrop. */
};

/** Fills the show of a display and hands it to the device. */
void show_call(const MoTechGpuApi &device, const ShowCall &call) {
    const auto &[display, output, placement, asked, backdrop] = call;
    const OverlayFrame *overlay = asked;
    if (output.w < 1 || output.h < 1) {
        return;
    }
    const bool smoky = placement.backdrop != Backdrop::None;
    if (smoky && !backdrop) {
        throw std::logic_error("A backdrop needs the cache of its device");
    }
    MoTechGpuShow show{};
    show.table = MOTECH_TABLE_HEADER(MoTechGpuShow);
    show.target = display.target;
    show.other_field = display.other_field;
    Rect source;
    {
        auto &q = queue();
        const std::lock_guard serving(q.service);
        source = source_now(display, q.targets);
    }
    show.source = gpu_rect(source);
    show.parity = uint32_t(display.parity & 1);
    show.turns = placement.turns;
    Rect dest = fit_output(output, placement.widescreen);
    OverlayFrame moved;
    if (smoky) {
        // The show clips to its destination, so the smoke is composed first and shown whole.
        GpuDisplay now = display;
        now.source = source;
        const Size size = backdrop->compose(device, now, output, placement);
        show.target = kBackdropTarget;
        show.other_field = MOTECH_GPU_NO_NAME;
        show.source = {0, 0, size.w, size.h};
        show.parity = 0;
        if (overlay) {
            moved = on_output(*overlay, dest, output);
            overlay = &moved;
        }
        dest = {0, 0, output.w, output.h};
    }
    const std::vector<MoTechGpuOverlayRun> runs = overlay_runs(overlay);
    show.dest = gpu_rect(dest);
    show.linear = placement.linear || smoky ? 1 : 0;
    show.brightness = float(placement.brightness) / float(kBrightnessFull);
    if (!runs.empty()) {
        show.design_width = overlay->design.w;
        show.design_height = overlay->design.h;
        show.overlay = runs.data();
        show.overlay_count = runs.size();
    }
    require(device, show_filtered(device, show, placement), "show a display");
    count_show(queue(), show);
}
} // namespace

void gpu_show(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
              Presentation placement, const OverlayFrame *overlay) {
    show_call(device, {display, output, placement, overlay, nullptr});
}

void BackdropCache::show(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
                         Presentation placement, const OverlayFrame *overlay) {
    show_call(device, {display, output, placement, overlay, this});
}

/** Looks the name up among the targets of the replayed lists. */
bool gpu_has_target(uint32_t name) {
    auto &q = queue();
    const std::lock_guard serving(q.service);
    return q.targets.contains(name);
}

/** Looks the writes of the target up. */
bool gpu_target_drawn(uint32_t name) {
    auto &q = queue();
    const std::lock_guard serving(q.service);
    const auto found = q.targets.find(name);
    return found != q.targets.end() && found->second.drawn;
}

/** Compares every field of two samplers. */
bool gpu_same_sampler(const MoTechGpuSampler &a, const MoTechGpuSampler &b) {
    const bool image =
        a.texture == b.texture && a.linear == b.linear && a.mip_linear == b.mip_linear;
    const bool mapping = a.wrap_u == b.wrap_u && a.wrap_v == b.wrap_v && a.function == b.function;
    const bool modes = image && mapping && a.alpha_from_texture == b.alpha_from_texture;
    const bool u_limits = a.min_u == b.min_u && a.max_u == b.max_u;
    const bool v_limits = a.min_v == b.min_v && a.max_v == b.max_v;
    const bool sampling = modes && u_limits && v_limits;
    return sampling && a.lod_bias == b.lod_bias && a.uv_scale == b.uv_scale;
}

namespace {
/** True when two blends combine alike. */
bool same_blend(const MoTechGpuBlend &a, const MoTechGpuBlend &b) {
    const bool combine = a.enabled == b.enabled && a.equation == b.equation && a.source == b.source;
    const bool weights = a.destination == b.destination && a.constant == b.constant &&
                         a.source_scale == b.source_scale;
    return combine && weights;
}

/** True when two pipelines run the same tests and write the same channels and pixels. */
bool same_tests(const MoTechGpuPipeline &a, const MoTechGpuPipeline &b) {
    const bool alpha_rule = a.alpha_test == b.alpha_test && a.alpha_compare == b.alpha_compare;
    const bool alpha =
        alpha_rule && a.alpha_reference == b.alpha_reference && a.force_alpha == b.force_alpha;
    const bool depth = a.depth_test == b.depth_test && a.depth_compare == b.depth_compare &&
                       a.depth_write == b.depth_write;
    const bool origin = a.scissor.x == b.scissor.x && a.scissor.y == b.scissor.y;
    const bool extent = a.scissor.width == b.scissor.width && a.scissor.height == b.scissor.height;
    const bool tests = alpha && depth && origin;
    const bool written = a.color_mask == b.color_mask && a.depth_color == b.depth_color;
    return tests && extent && written;
}
} // namespace

/** Compares two pipelines the way the GL backend does. */
bool gpu_same_pipeline(const MoTechGpuPipeline &a, const MoTechGpuPipeline &b) {
    const bool fog_rgb = a.fog_color[0] == b.fog_color[0] && a.fog_color[1] == b.fog_color[1] &&
                         a.fog_color[2] == b.fog_color[2];
    const bool fog = a.fog == b.fog && fog_rgb;
    const bool same_texels = !a.textured || gpu_same_sampler(a.sampler, b.sampler);
    const bool same_light = !a.lightmapped || gpu_same_sampler(a.lightmap, b.lightmap);
    const bool light = a.lightmapped == b.lightmapped && same_light;
    const bool texture = a.textured == b.textured && same_texels && light;
    const bool place = a.space == b.space && a.placement == b.placement;
    const bool state = place && a.one == b.one && fog;
    const bool tested = state && texture && same_tests(a, b);
    return tested && same_blend(a.blend, b.blend);
}

/** Walks the draws and counts the calls. A call without a vertex is not made. */
size_t gpu_call_count(std::span<const MoTechGpuDraw> draws) {
    size_t calls = 0;
    for (size_t i = 0; i < draws.size();) {
        const MoTechGpuDraw &first = draws[i];
        uint32_t count = first.vertex_count;
        for (++i; i < draws.size() && joins(first, first.first_vertex + count, draws[i]); ++i) {
            count += draws[i].vertex_count;
        }
        calls += size_t(count > 0);
    }
    return calls;
}

/** Reads the totals. */
GpuCounters gpu_counters() {
    const auto &q = queue();
    return {q.passes.load(std::memory_order_relaxed), q.draw_calls.load(std::memory_order_relaxed),
            q.vertices.load(std::memory_order_relaxed),
            q.state_changes.load(std::memory_order_relaxed)};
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

namespace {
/** The least time between two spike lines, so a run of slow frames does not flood the log. */
constexpr uint64_t kSpikeLogNs = 1'000'000'000;
constexpr double kNsPerMs = 1e6;
/** Room for a spike line and for its GPU time. */
constexpr size_t kSpikeLineBytes = 256;
constexpr size_t kSpikeGpuBytes = 32;

/** One frame on its way to the presenter thread. */
struct Frame {
    GpuDisplay display;
    Presentation placement{};
    OverlayFrame overlay;
    bool has_overlay = false;
    Size output{0, 0};
    uint64_t lists = 0;        /**< The lists queued when the frame was handed over. */
    uint64_t polled_ns = 0;    /**< The last input poll at the hand over, zero before one. */
    uint64_t submitted_ns = 0; /**< When the frame was handed over. */
    uint64_t taken_ns = 0;     /**< When the presenter thread took it. */
};
} // namespace

/** See the header: one spike line. */
std::string present_spike_line(const FrameRecord &record, uint64_t spikes) {
    std::array<char, kSpikeGpuBytes> gpu{"unavailable"};
    if (record.gpu_ns) {
        motech_text_message(gpu.data(), gpu.size(), "%.3f", double(*record.gpu_ns) / kNsPerMs);
    }
    std::array<char, kSpikeLineBytes> line{};
    motech_text_message(line.data(), line.size(),
                        "present: spike interval_ms=%.3f work_ms=%.3f gpu_ms=%s "
                        "draw_calls=%u vertices=%u state_changes=%u passes=%u spikes=%llu\n",
                        double(record.interval_ns) / kNsPerMs, double(record.work_ns) / kNsPerMs,
                        gpu.data(), record.draw_calls, record.vertices, record.state_changes,
                        record.passes, static_cast<unsigned long long>(spikes));
    return line.data();
}

/** What the presenter thread does in one round. */
struct Round {
    const std::function<void()> *call = nullptr;
    bool fresh = false;
    uint64_t lists = 0; /**< The count of lists to stop the replay at. */
};

/** Everything the two threads share, under one lock that nobody holds across device work. */
struct PresenterThread::Impl {
    mutable std::mutex lock;
    std::condition_variable wake, done, turn;
    Frame pending;
    uint64_t submitted = 0;
    const std::function<void()> *call = nullptr;
    bool ready = false, stopping = false;
    std::exception_ptr failed;
    uint64_t shown = 0;
    std::optional<uint64_t> gpu_ns;
    FrameRing ring;
    PresentPacer pacer;
    std::thread thread;

    /** Opens the device and serves it until the stop. */
    void run(const Open &open);
    /** Sleeps until there is work, and takes the pending frame once its time has come. Nothing when
     *  the thread is to stop. The guard holds the lock. */
    std::optional<Round> next_round(std::unique_lock<std::mutex> &guard, Frame &frame);
    /** Moves the pending frame into the one to show. The caller holds the lock. */
    void take(Frame &frame);
    /** Shows one frame and records its timing. */
    void show(PresentDevice &device, Frame &frame);

    uint64_t taken = 0;     /**< The frames taken or replaced. Presenter thread only. */
    uint64_t served = 0;    /**< The lists replayed. Presenter thread only. */
    BenchmarkRun benchmark; /**< The frames of a telemetry run. Presenter thread only. */
    GpuCounters counted{};  /**< The totals at the frame before. Presenter thread only. */
    uint64_t logged_at = 0; /**< When a spike was last printed. Presenter thread only. */
};

/** See the header. */
void PresenterThread::Impl::take(Frame &frame) {
    // The swap hands the quad storage back to the slot, so a steady overlay allocates
    // nothing.
    frame.display = pending.display;
    frame.placement = pending.placement;
    frame.output = pending.output;
    frame.lists = pending.lists;
    frame.polled_ns = pending.polled_ns;
    frame.submitted_ns = pending.submitted_ns;
    frame.taken_ns = monotonic_ns();
    frame.has_overlay = pending.has_overlay;
    frame.overlay.design = pending.overlay.design;
    frame.overlay.runs.swap(pending.overlay.runs);
}

/** See the header. */
std::optional<Round> PresenterThread::Impl::next_round(std::unique_lock<std::mutex> &guard,
                                                       Frame &frame) {
    while (!stopping) {
        const bool waiting = submitted != taken;
        // The lists of a frame were queued before the frame was handed over, so they run first.
        // Later ones may clear what it shows, so they wait until it is on screen. A frame can also
        // be handed over once the lock is open, so a round without one stops at the lists of now.
        const uint64_t lists = waiting ? pending.lists : gpu_enqueued();
        const uint64_t now = monotonic_ns();
        const uint64_t due = waiting ? pacer.take_at(now) : now;
        if (waiting && due <= now) {
            take(frame);
            taken = submitted;
            pacer.taken(now);
            turn.notify_all();
            return Round{call, true, lists};
        }
        if (call != nullptr || lists > served) {
            return Round{call, false, lists};
        }
        if (waiting) {
            wake.wait_for(guard, std::chrono::nanoseconds(due - now));
        } else {
            wake.wait(guard);
        }
    }
    return std::nullopt;
}

/** Serves the device: a call first, then the queued lists, then the newest frame. */
void PresenterThread::Impl::run(const Open &open) {
    const ThreadRole role(kPresenterRole);
    block_report_signal();
    std::unique_ptr<PresentDevice> device;
    try {
        device = open();
        gpu_note_limits(device->api());
    } catch (...) {
        const std::lock_guard guard(lock);
        failed = std::current_exception();
        ready = true;
        done.notify_all();
        return;
    }
    std::unique_lock guard(lock);
    ready = true;
    done.notify_all();
    Frame frame;
    while (const std::optional<Round> round = next_round(guard, frame)) {
        guard.unlock();
        if (round->call) {
            (*round->call)();
            guard.lock();
            call = nullptr;
            done.notify_all();
            guard.unlock();
        }
        (void)gpu_service(device->api(), round->lists);
        served = std::max(served, round->lists);
        if (round->fresh) {
            show(*device, frame);
        }
        guard.lock();
    }
    call = nullptr;
    done.notify_all();
}

/** Shows the frame unless it would be black: no list has drawn its target, or it names nothing.
 *  The last picture then stays on screen. */
void PresenterThread::Impl::show(PresentDevice &device, Frame &frame) {
    GpuDisplay &display = frame.display;
    const bool blank = display.target == MOTECH_GPU_NO_NAME ? !frame.has_overlay
                                                            : !gpu_target_drawn(display.target);
    if (blank) {
        const std::lock_guard guard(lock);
        pacer.skipped();
        turn.notify_all();
        return;
    }
    if (display.other_field != MOTECH_GPU_NO_NAME && !gpu_target_drawn(display.other_field)) {
        display.other_field = MOTECH_GPU_NO_NAME;
    }
    const uint64_t start = monotonic_ns();
    const uint64_t drawn = device.show(display, frame.output, frame.placement,
                                       frame.has_overlay ? &frame.overlay : nullptr);
    device.finish();
    const uint64_t swapped = monotonic_ns();
    const std::optional<uint64_t> gpu = gpu_time(device.api());
    if (telemetry_counters().on) {
        benchmark.frame(swapped, process_cpu_ns(), gpu);
    }
    const GpuCounters now = gpu_counters();
    FrameRecord record;
    record.at_ns = swapped;
    record.work_ns = drawn - start;
    if (frame.polled_ns != 0 && frame.polled_ns <= frame.submitted_ns) {
        record.input_age_ns = frame.submitted_ns - frame.polled_ns;
        record.total_ns = swapped - frame.polled_ns;
    }
    record.queue_ns = frame.taken_ns - frame.submitted_ns;
    record.replay_ns = start - frame.taken_ns;
    record.swap_ns = swapped - drawn;
    record.gpu_ns = gpu;
    record.draw_calls = uint32_t(now.draw_calls - counted.draw_calls);
    record.vertices = uint32_t(now.vertices - counted.vertices);
    record.state_changes = uint32_t(now.state_changes - counted.state_changes);
    record.passes = uint32_t(now.passes - counted.passes);
    counted = now;
    bool spike = false;
    uint64_t spikes = 0;
    {
        const std::lock_guard guard(lock);
        gpu_ns = gpu;
        ++shown;
        pacer.shown(drawn, swapped);
        turn.notify_all();
        spike = ring.push(record);
        record.interval_ns = ring.at(ring.size() - 1).interval_ns;
        spikes = ring.spikes();
    }
    if (spike && swapped - logged_at >= kSpikeLogNs) {
        logged_at = swapped;
        dfs_write_text(stderr, "%s", present_spike_line(record, spikes).c_str());
    }
}

/** Starts the thread and waits for the device. */
PresenterThread::PresenterThread(Open open) : impl_(std::make_unique<Impl>()) {
    Impl &p = *impl_;
    p.thread = std::thread([&p, make = std::move(open)] { p.run(make); });
    std::unique_lock guard(p.lock);
    p.done.wait(guard, [&] { return p.ready; });
    if (p.failed) {
        guard.unlock();
        p.thread.join();
        std::rethrow_exception(p.failed);
    }
}

/** Joins before the shared state goes. */
PresenterThread::~PresenterThread() {
    stop();
}

/** Puts the frame into the slot, over whatever nobody took. */
void PresenterThread::submit(const GpuDisplay &display, Size output, Presentation placement,
                             const OverlayFrame *overlay) {
    Impl &p = *impl_;
    {
        const std::lock_guard guard(p.lock);
        p.pending.display = display;
        p.pending.output = output;
        p.pending.lists = gpu_enqueued();
        p.pending.polled_ns = g_input_polled_ns.load(std::memory_order_relaxed);
        p.pending.submitted_ns = monotonic_ns();
        p.pacer.handed_over(p.pending.submitted_ns);
        p.pending.placement = placement;
        p.pending.has_overlay = overlay != nullptr;
        if (overlay) {
            // The quads are copied. The texels stay with the registry, which keeps them.
            p.pending.overlay = *overlay;
        }
        ++p.submitted;
    }
    p.wake.notify_one();
}

/** See the header. */
uint64_t await_present_turn(PresentPacer &pacer, std::unique_lock<std::mutex> &guard,
                            std::condition_variable &turn, const bool &ended, uint64_t until_ns) {
    const uint64_t asked = monotonic_ns();
    uint64_t now = asked;
    while (now < until_ns && !ended) {
        const std::optional<uint64_t> at = pacer.turn_at();
        if (at && *at <= now) {
            // A late wake up is part of what the picture costs, and the time before the question
            // is not.
            pacer.begin_turn(std::max(*at, asked));
            return now;
        }
        const uint64_t next = at ? std::min(*at, until_ns) : until_ns;
        turn.wait_for(guard, std::chrono::nanoseconds(next - now));
        now = monotonic_ns();
    }
    return std::max(now, until_ns);
}

/** Sets the period under the lock. */
void PresenterThread::pace(uint64_t period_ns) {
    const std::lock_guard guard(impl_->lock);
    impl_->pacer.set_period(period_ns);
}

/** Waits under the lock, which the wait opens. */
uint64_t PresenterThread::await_turn(uint64_t until_ns) {
    Impl &p = *impl_;
    std::unique_lock guard(p.lock);
    return await_present_turn(p.pacer, guard, p.turn, p.stopping, until_ns);
}

/** The lock closes the window between the thread looking for work and going to sleep. */
void PresenterThread::wake() {
    {
        const std::lock_guard guard(impl_->lock);
    }
    impl_->wake.notify_one();
}

/** Hands the call over and sleeps until it ran. */
void PresenterThread::call(const std::function<void()> &work) {
    Impl &p = *impl_;
    std::unique_lock guard(p.lock);
    p.done.wait(guard, [&] { return !p.call; });
    if (p.stopping) {
        throw std::logic_error("The presenter thread has stopped");
    }
    p.call = &work;
    p.wake.notify_one();
    p.done.wait(guard, [&] { return p.call != &work; });
}

/** Asks the thread to end and joins it. A second stop does nothing. */
void PresenterThread::stop() {
    Impl &p = *impl_;
    {
        const std::lock_guard guard(p.lock);
        p.stopping = true;
    }
    p.wake.notify_one();
    p.turn.notify_all();
    if (p.thread.joinable()) {
        p.thread.join();
        if (telemetry_counters().on) {
            p.ring.report(stderr);
            if (const auto result = p.benchmark.result(process_peak_ram_bytes())) {
                dfs_write_text(stderr, "%s", benchmark_line(*result).c_str());
            }
        }
    }
}

/** Reads the count under the lock. */
uint64_t PresenterThread::shown() const {
    const std::lock_guard guard(impl_->lock);
    return impl_->shown;
}

/** Reads the last GPU time under the lock. */
std::optional<uint64_t> PresenterThread::gpu_ns() const {
    const std::lock_guard guard(impl_->lock);
    return impl_->gpu_ns;
}

/** Copies the ring under the lock. */
FrameRing PresenterThread::frames() const {
    const std::lock_guard guard(impl_->lock);
    return impl_->ring;
}
} // namespace dfs::sys
