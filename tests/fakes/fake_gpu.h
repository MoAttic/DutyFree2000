// SPDX-License-Identifier: GPL-3.0-or-later
// A recording GPU device for unit tests. It keeps what a list held and stores no picture.
#pragma once
#include <map>
#include <optional>
#include <stdexcept>
#include <vector>

extern "C" {
#include <motech/gpu.h>
}

namespace dfs::test {
/** One draw of a recorded pass with the vertices it indexes. */
struct RecordedDraw {
    uint32_t target = MOTECH_GPU_NO_NAME;
    MoTechGpuPipeline pipeline{};
    std::vector<MoTechGpuVertex> vertices;
};

/** One command with copies of what it borrowed. The pointers inside `as` are gone. */
struct RecordedCommand {
    uint32_t kind = 0;
    decltype(MoTechGpuCommand::as) as{};
    std::vector<uint32_t> pixels;
    std::vector<RecordedDraw> draws;
};

/** One show with copies of its overlay. */
struct RecordedShow {
    MoTechGpuShow show{};
    std::vector<MoTechGpuOverlayRun> runs;
    std::vector<std::vector<MoTechGpuOverlayQuad>> quads;
    std::vector<std::vector<MoTechGpuOverlayVertex>> vertices;
    std::vector<std::vector<uint32_t>> indices;
};

/** A device that remembers every command and show. Its size limit is an input, so a test can prove
 *  the refusal without a GPU. */
class FakeGpu {
  public:
    /** Starts a device whose targets and textures may be at most max_side pixels on a side. */
    explicit FakeGpu(int max_side = 16384) : max_side_(max_side) {
        api_ = {
            MOTECH_TABLE_HEADER(MoTechGpuApi), this, replay, show, limits, gpu_time, forget, error};
    }
    FakeGpu(const FakeGpu &) = delete;
    FakeGpu &operator=(const FakeGpu &) = delete;

    /** The table that drives this device. */
    const MoTechGpuApi &api() const {
        return api_;
    }
    /** What every readback returns, repeated over its pixels. Zeros without an answer. */
    void answer(std::vector<uint32_t> pixels) {
        answer_ = std::move(pixels);
    }
    /** Makes every list fail from now on, as a driver that lost its context does. */
    void break_down() {
        broken_ = true;
    }
    /** Every command replayed so far, in order. */
    const std::vector<RecordedCommand> &commands() const {
        return commands_;
    }
    /** The commands of one kind, in order. */
    std::vector<RecordedCommand> of(MoTechGpuCommandKind kind) const {
        std::vector<RecordedCommand> out;
        for (const RecordedCommand &c : commands_) {
            if (c.kind == uint32_t(kind)) {
                out.push_back(c);
            }
        }
        return out;
    }
    /** The draws of every pass, in order. */
    std::vector<RecordedDraw> draws() const {
        std::vector<RecordedDraw> out;
        for (const RecordedCommand &c : commands_) {
            out.insert(out.end(), c.draws.begin(), c.draws.end());
        }
        return out;
    }
    /** Every show so far, in order. */
    const std::vector<RecordedShow> &shows() const {
        return shows_;
    }
    /** How many lists were replayed. */
    size_t replays() const {
        return replays_;
    }
    /** The width and height of a target or texture now. Throws for an unknown name. */
    MoTechGpuRect size_of(uint32_t name) const {
        return sizes_.at(name);
    }
    /** Forgets what was recorded. The objects stay. */
    void clear() {
        commands_.clear();
        shows_.clear();
        replays_ = 0;
    }

  private:
    static FakeGpu &of_self(void *self) {
        return *static_cast<FakeGpu *>(self);
    }
    static int replay(void *self, const MoTechGpuList *list) {
        FakeGpu &gpu = of_self(self);
        for (size_t i = 0; i < list->command_count; ++i) {
            const int status = gpu.broken_ ? MOTECH_ERR_IO : gpu.keep(list->commands[i], *list);
            if (status != MOTECH_OK) {
                for (; i < list->command_count; ++i) {
                    const MoTechGpuCommand &c = list->commands[i];
                    if (c.kind == MOTECH_GPU_READBACK) {
                        c.as.readback.done(c.as.readback.user, status);
                    }
                }
                return status;
            }
        }
        ++gpu.replays_;
        return MOTECH_OK;
    }
    /** Records one command, refusing an object past the size limit. */
    int keep(const MoTechGpuCommand &c, const MoTechGpuList &list) {
        RecordedCommand kept;
        kept.kind = c.kind;
        kept.as = c.as;
        if (c.kind == MOTECH_GPU_CREATE_TARGET || c.kind == MOTECH_GPU_RESIZE_TARGET) {
            const auto &t = c.as.target;
            if (t.width > max_side_ || t.height > max_side_) {
                return MOTECH_ERR_FULL;
            }
            sizes_[t.target] = {0, 0, t.width, t.height};
        } else if (c.kind == MOTECH_GPU_CREATE_TEXTURE) {
            const auto &t = c.as.texture;
            if (t.width > max_side_ || t.height > max_side_) {
                return MOTECH_ERR_FULL;
            }
            sizes_[t.texture] = {0, 0, t.width, t.height};
        } else if (c.kind == MOTECH_GPU_UPLOAD_TEXTURE || c.kind == MOTECH_GPU_UPLOAD_TARGET) {
            kept.pixels.assign(c.as.upload.pixels, c.as.upload.pixels + c.as.upload.pixel_count);
        } else if (c.kind == MOTECH_GPU_PASS) {
            for (size_t i = 0; i < c.as.pass.draw_count; ++i) {
                const MoTechGpuDraw &d = c.as.pass.draws[i];
                const MoTechGpuVertex *first = list.vertices + d.first_vertex;
                kept.draws.push_back(
                    {c.as.pass.color, d.pipeline, {first, first + d.vertex_count}});
            }
        } else if (c.kind == MOTECH_GPU_READBACK) {
            for (size_t i = 0; i < c.as.readback.pixel_count; ++i) {
                c.as.readback.pixels[i] = answer_.empty() ? 0 : answer_[i % answer_.size()];
            }
            c.as.readback.done(c.as.readback.user, MOTECH_OK);
        }
        commands_.push_back(std::move(kept));
        return MOTECH_OK;
    }
    static int show(void *self, const MoTechGpuShow *show) {
        RecordedShow kept;
        kept.show = *show;
        for (size_t i = 0; i < show->overlay_count; ++i) {
            const MoTechGpuOverlayRun &run = show->overlay[i];
            kept.runs.push_back(run);
            kept.quads.emplace_back(run.quads, run.quads + run.quad_count);
            kept.vertices.emplace_back(run.vertices, run.vertices + run.vertex_count);
            kept.indices.emplace_back(run.indices, run.indices + run.index_count);
        }
        of_self(self).shows_.push_back(std::move(kept));
        return MOTECH_OK;
    }
    static int limits(void *self, MoTechGpuLimits *out) {
        out->surface_side = out->output_side = of_self(self).max_side_;
        return MOTECH_OK;
    }
    static int gpu_time(void *, uint64_t *) {
        return MOTECH_ERR_UNSUPPORTED;
    }
    static void forget(void *) {}
    static const char *error(void *) {
        return "the fake refused";
    }

    int max_side_;
    bool broken_ = false;
    MoTechGpuApi api_{};
    std::vector<uint32_t> answer_;
    std::vector<RecordedCommand> commands_;
    std::vector<RecordedShow> shows_;
    std::map<uint32_t, MoTechGpuRect> sizes_;
    size_t replays_ = 0;
};
} // namespace dfs::test
