// SPDX-License-Identifier: GPL-3.0-or-later
/** The GPU seam of the host adapter. The device itself is a MoTech GPU table. What stays here is
 * what needs threads: lists that own the pixels and draws MoTech borrows, the queue between the
 *  recording thread and the thread that owns the window, and the show of one display. */
#pragma once
#include "sys_overlay.h"
#include "sys_public.h"
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

extern "C" {
#include <motech/gpu.h>
}

namespace dfs::sys {
/** Turns a rectangle of the game into one of the device. */
constexpr MoTechGpuRect gpu_rect(Rect r) {
    return {r.x, r.y, r.w, r.h};
}

/** One unit of device work that owns everything its commands point at, so it can cross threads.
 *  A move keeps every pointer, and a copy would not, so a list only moves. A cleared list keeps the
 *  storage it grew, so one that is filled the same way again allocates nothing. */
class GpuList {
  public:
    GpuList() = default;
    GpuList(GpuList &&) noexcept = default;
    GpuList &operator=(GpuList &&) noexcept = default;
    GpuList(const GpuList &) = delete;
    GpuList &operator=(const GpuList &) = delete;
    ~GpuList() = default;

    /** Drops every command and keeps the storage, except the pixels of texture uploads. */
    void clear();
    /** Makes a target of a size, with a depth plane when asked. */
    void create_target(uint32_t name, Size size, bool with_depth);
    /** Resizes a target and keeps what the sizes share. */
    void resize_target(uint32_t name, Size size);
    /** Drops a target. */
    void destroy_target(uint32_t name);
    /** Makes a texture of a number of levels. */
    void create_texture(uint32_t name, Size size, uint32_t levels);
    /** Drops a texture. */
    void destroy_texture(uint32_t name);
    /** Fills a whole level of a texture, 0xAABBGGRR from the top row. */
    void upload_texture(uint32_t name, uint32_t level, Size size, std::vector<uint32_t> pixels);
    /** Stretches a grid of pixels over a rectangle of a target. The list copies the pixels. */
    void upload_target(uint32_t name, Rect rect, Size grid, std::span<const uint32_t> pixels);
    /** Copies a rectangle of a target to the top left of a texture. */
    void copy_target(uint32_t target, uint32_t texture, Rect rect);
    /** Fills a color target with a rectangle of the depth plane of another one, stretched over
     *  it, as motech_gpu_depth_color gives the colors. */
    void show_depth(uint32_t color, uint32_t depth, Rect rect);
    /** Makes a static mesh of a triangle list. The list copies the vertices and the indices. */
    void create_mesh(uint32_t name, std::span<const MoTechGpuVertex> vertices,
                     std::span<const uint32_t> indices);
    /** Drops a static mesh. */
    void destroy_mesh(uint32_t name);
    /** Adds a pass with a copy of its draws and of their placements. The draws of the command
     *  itself are not read. */
    void pass(MoTechGpuPassCommand pass, std::span<const MoTechGpuDraw> draws);
    /** Adds a readback. The caller owns its pixels until the readback is done. */
    void readback(const MoTechGpuReadback &readback);
    /** Adds vertices and returns the index of the first. */
    uint32_t add_vertices(std::span<const MoTechGpuVertex> vertices);

    /** Says whether the list has no command. */
    bool empty() const {
        return commands_.empty();
    }
    /** The commands in order. */
    std::span<const MoTechGpuCommand> commands() const {
        return commands_;
    }
    /** The list as a device takes it, valid until the list changes. */
    MoTechGpuList table() const;

  private:
    MoTechGpuCommand &add(MoTechGpuCommandKind kind);

    std::vector<MoTechGpuCommand> commands_;
    std::vector<MoTechGpuVertex> vertices_;
    /** The pixels of texture uploads, which are large and rare, so they are freed by a clear. */
    std::vector<std::vector<uint32_t>> texels_;
    /** The pixels of target uploads and the draws of passes, one buffer each, and the buffers a
     *  clear took back. The last one back is the first one of the list, so each is used alike. */
    std::vector<std::vector<uint32_t>> pixels_, spare_pixels_;
    std::vector<std::vector<MoTechGpuDraw>> draws_, spare_draws_;
    /** The placements of the draws of each pass, which the draws point into. */
    std::vector<std::vector<MoTechGpuPlacement>> placements_, spare_placements_;
    /** The vertices and indices of new meshes, which are rare, so they are freed by a clear. */
    std::vector<std::vector<MoTechGpuVertex>> mesh_vertices_;
    std::vector<std::vector<uint32_t>> mesh_indices_;
};

/** What a present shows: the target rectangle in target pixels, and a second target of the other
 *  field with the row parity of this one when the guest draws fields. */
struct GpuDisplay {
    uint32_t target = MOTECH_GPU_NO_NAME;
    Rect source{};
    uint32_t other_field = MOTECH_GPU_NO_NAME;
    int parity = 0;
    uint64_t field = 0;
    int target_width = 0; /**< The width the target had, which only the Render Scale changes. */
    int rows = 0;         /**< The GS rows the source shows, whatever the Render Scale. */
    /** The newest camera tick of the meshes in it that can be drawn again, zero for none. */
    uint64_t view_tick = 0;
};

/** The largest side of a target every OpenGL ES 3.0 device takes. It stands in until a device has
 *  told its own. */
inline constexpr int kGpuAssumedSide = 2048;
/** Takes over the largest side of a target the device allows. gpu_service calls it too. */
void gpu_note_limits(const MoTechGpuApi &device);
/** The largest side of a target the device of the process allows. Any thread. */
int gpu_surface_side();

/** Takes an empty list to record into, with the storage of a replayed one when the queue has one.
 *  Any thread. */
GpuList gpu_take_list();
/** Queues a list from any thread. The device thread replays queued lists in order and keeps the
 *  storage of a few of them for gpu_take_list. */
void gpu_enqueue(GpuList list);
/** Counts the lists ever queued. Any thread. */
uint64_t gpu_enqueued();
/** Replays the queued lists on the device, up to the list that brought the count of gpu_enqueued to
 *  upto. Device thread only. Returns how many lists ran, and fails fast with the words of the
 *  device when it refuses one. */
size_t gpu_service(const MoTechGpuApi &device, uint64_t upto = UINT64_MAX);
/** How a reader waits for its pixels. Sleep is for a thread the device does not run on. Serve also
 *  runs the wait hook, for the thread of the host, which may be the one the device runs on. */
enum class GpuWait { Sleep, Serve };
/** Queues a readback and blocks until it was served. Fails fast when the device refuses it. */
std::vector<uint32_t> gpu_readback(uint32_t target, Rect rect, GpuWait wait = GpuWait::Sleep);
/** Counts the lists queued and not yet replayed, for the telemetry and the tests. */
size_t gpu_pending();
/** Says whether the replayed lists left a target of the name on the device. Any thread. */
bool gpu_has_target(uint32_t name);
/** Says whether a replayed list drew or uploaded into the target since it was made. Any thread. */
bool gpu_target_drawn(uint32_t name);

/** True when two samplers read one texture alike, field by field. */
bool gpu_same_sampler(const MoTechGpuSampler &a, const MoTechGpuSampler &b);
/** True when two pipelines draw alike, so the GL backend joins neighbors with adjoining vertices
 *  into one call. It compares what the backend compares, and an untextured sampler is not read. */
bool gpu_same_pipeline(const MoTechGpuPipeline &a, const MoTechGpuPipeline &b);
/** Counts the GL calls the draws of one pass take: a draw shares the call of the one before when
 *  their pipelines are alike and its vertices follow. Order never changes, so blending and depth
 *  writes come out as recorded. */
size_t gpu_call_count(std::span<const MoTechGpuDraw> draws);

/** Running totals of the work handed to the device since the process started. */
struct GpuCounters {
    uint64_t passes = 0;        /**< Passes replayed. */
    uint64_t draw_calls = 0;    /**< GL draw calls of the passes and the shows. */
    uint64_t vertices = 0;      /**< Vertices of those calls. */
    uint64_t state_changes = 0; /**< Calls whose pipeline differs from the call before. */
};
/** Reads the totals. Any thread. */
GpuCounters gpu_counters();

/** Shows a display in an output, placed, filtered and dimmed by the presentation, with the overlay
 *  over it. Device thread only. An output without pixels shows nothing. A display from before a
 *  change of the Render Scale is shown at the scale its target has now. */
void gpu_show(const MoTechGpuApi &device, const GpuDisplay &display, Size output,
              Presentation placement, const OverlayFrame *overlay);
/** Reads the GPU time of the last finished show, none while there is none. */
std::optional<uint64_t> gpu_time(const MoTechGpuApi &device);

/** Destroys a GL device while its context is still current. */
struct GlDeviceDelete {
    void operator()(MoTechGpuGl *gl) const {
        motech_gpu_gl_destroy(gl);
    }
};
using GlDevice = std::unique_ptr<MoTechGpuGl, GlDeviceDelete>;
/** Creates the GL device in the current context, failing fast with the reason of MoTech. */
GlDevice create_gl_device(const MoTechGlHost &host);

/** The hook the GS queue calls while its producer waits. A headless run installs it, where the
 *  waiting thread is the device thread. A window has a presenter thread and needs none. */
void set_gpu_wait_hook(void (*hook)());
/** Runs the wait hook when one is installed. The GS queue calls it while its producer waits. */
void gpu_run_wait_hook();
/** Installs the function that runs after every enqueue on the enqueuing thread, so a device thread
 *  that sleeps wakes for new work. Null removes it. */
void set_gpu_enqueue_hook(void (*hook)());
} // namespace dfs::sys
