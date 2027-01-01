// SPDX-License-Identifier: GPL-3.0-or-later
// The kept frame. While meshes that know the view of their tick are drawn, the bridge keeps the
// passes of each target from its last full clear. A present between two ticks draws the passes of
// the shown display again, into targets of its own, with those meshes seen from a later view. What
// the guest drew itself is drawn again as it was.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <iterator>
#include <utility>

namespace dfs::renderer::bridge {
/** The fields a recording goes on without a full clear, so a target that is never cleared again
 *  does not grow one for good. The bridge also records for this long after the last mesh. */
constexpr uint64_t kRecordedFields = 4;

/** The later views of the ticks a frame was drawn at. Each tick is asked for once, so everything of
 *  one tick moves alike. */
class LaterViews {
  public:
    /** Asks through a function that MUST outlive this. */
    explicit LaterViews(const LaterView &ask) : ask_(ask) {}

    /** Writes the view projection a mesh has in the later view. False when it stays as it was. */
    bool carry(const MeshDraw &mesh, float (&out)[sys::kMatrixFloats]) {
        return mesh.tick_view && carry(*mesh.tick_view, mesh.view_projection, out);
    }

    /** The step of the guest draws after a mark, none when they stay as they were. A frame has few
     *  marks and many draws, so the last answer is kept. */
    const WorldStep *step(const std::shared_ptr<const NativeDraw> &mark) {
        if (stepped_ != mark) {
            stepped_ = mark;
            float later[sys::kMatrixFloats];
            steps_ = mark->world &&
                     carry(mark->world->tick_view, mark->world->view_projection, later) &&
                     step_.set(*mark->world, later);
        }
        return steps_ ? &step_ : nullptr;
    }

    /** Says whether anything of a field moves. */
    bool turn(const KeptField &field) {
        float ignored[sys::kMatrixFloats];
        return std::any_of(field.passes.begin(), field.passes.end(), [&](const auto &pass) {
            return std::any_of(
                       pass->meshes.begin(), pass->meshes.end(),
                       [&](const PassMesh &mesh) { return carry(mesh.source.draw(), ignored); }) ||
                   std::any_of(pass->worlds.begin(), pass->worlds.end(),
                               [&](const WorldRun &run) { return step(run.mark) != nullptr; });
        });
    }

  private:
    /** Writes the view projection that one built on the view of a tick has in the later view. */
    bool carry(const sys::TickView &from, const float *view_projection,
               float (&out)[sys::kMatrixFloats]) {
        if (asked_ != from.tick) {
            asked_ = from.tick;
            known_ = ask_(from.tick, later_);
        }
        if (!known_ || std::equal(std::begin(later_), std::end(later_), std::begin(from.view))) {
            return false;
        }
        sys::carry_view_projection(view_projection, from.view, later_, out);
        return true;
    }

    const LaterView &ask_;
    std::optional<uint64_t> asked_;
    bool known_ = false;
    float later_[sys::kMatrixFloats]{};
    std::shared_ptr<const NativeDraw> stepped_;
    WorldStep step_;
    bool steps_ = false;
};

namespace {
/** The newest tick anything in a recording was drawn at, zero for none. */
uint64_t newest_tick(const Recording &recording) {
    uint64_t newest = 0;
    for (const auto &pass : recording.passes) {
        for (const PassMesh &mesh : pass->meshes) {
            const auto &view = mesh.source.draw().tick_view;
            newest = std::max(newest, view ? view->tick : 0);
        }
        for (const WorldRun &run : pass->worlds) {
            newest = std::max(newest, run.mark->world ? run.mark->world->tick_view.tick : 0);
        }
    }
    return newest;
}
} // namespace

/** Takes the smallest idle storage that holds the pass without growing. When none does, the largest
 *  idle one grows, so a field that repeats soon finds all of its storage. */
std::shared_ptr<const KeptPass> PassRoom::keep(const MoTechGpuPassCommand &command,
                                               const OpenPass &pass) {
    const auto fits = [&pass](const KeptPass &room) {
        const bool drawn = room.draws.capacity() >= pass.draws.size() &&
                           room.vertices.capacity() >= pass.vertices.size();
        return drawn && room.meshes.capacity() >= pass.meshes.size() &&
               room.worlds.capacity() >= pass.worlds.size();
    };
    std::shared_ptr<KeptPass> best;
    bool best_fits = false;
    for (const auto &idle : passes_) {
        // The room holds one share, and the best so far a second one.
        if (idle.use_count() > 1) {
            continue;
        }
        const bool fitting = fits(*idle);
        const bool larger = best && idle->vertices.capacity() > best->vertices.capacity();
        const bool better = fitting == best_fits ? larger != fitting : fitting;
        if (!best || better) {
            best = idle;
            best_fits = fitting;
        }
    }
    if (!best) {
        best = passes_.emplace_back(std::make_shared<KeptPass>());
    }
    best->command = command;
    best->draws = pass.draws;
    best->vertices = pass.vertices;
    best->meshes = pass.meshes;
    best->worlds = pass.worlds;
    best->placements = pass.placements;
    return best;
}

/** Empties what the idle passes share and keeps its storage. */
void PassRoom::let_go() {
    for (const auto &pass : passes_) {
        if (pass.use_count() == 1) {
            pass->meshes.clear();
            pass->worlds.clear();
        }
    }
}

/** Something that can turn is drawn, so the passes are kept from now on. */
void Bridge::turn_soon() {
    turning_until_ = field_ + kRecordedFields;
}

/** Notes a mesh of the open pass that can be drawn again. It takes the place of the next draw when
 *  it is drawn now. */
void Bridge::note_mesh(PassMesh mesh) {
    mesh.at = pass_.draws.size();
    pass_.meshes.push_back(std::move(mesh));
    turn_soon();
}

/** Keeps the pass that is being closed, its 2D draws placed and its draws in recorded order. A
 *  recording starts at a pass that clears both color and depth, since only from there on do the
 *  passes alone make the picture. */
void Bridge::keep_pass(const MoTechGpuPassCommand &pass) {
    TargetRec *rec = named(pass.color);
    if (!rec) {
        return;
    }
    Recording &recording = rec->recording;
    if (pass.clears_color && pass.clears_depth) {
        recording.start(field_);
    }
    const bool started = recording.since && *recording.since + kRecordedFields > field_;
    if (turning_until_ <= field_ || !started) {
        recording.stop();
        return;
    }
    recording.passes.push_back(pass_room_.keep(pass, pass_));
}

/** Keeps the recording of the field that is shown now, and the one of its other field. Returns the
 *  newest tick of its meshes, zero when nothing in it can turn. */
uint64_t Bridge::keep_frame(const sys::GpuDisplay &display, const TargetRec &rec) {
    KeptFrame &kept = kept_[size_t(display.field % kept_.size())];
    kept.clear();
    pass_room_.let_go();
    const uint64_t tick = newest_tick(rec.recording);
    if (tick == 0) {
        return 0;
    }
    kept.field = display.field;
    kept.shown.keep(rec.size, rec.recording);
    if (const TargetRec *other = named(display.other_field)) {
        kept.other.keep(other->size, other->recording);
    }
    return tick;
}

/** Drops every kept frame and recording, before an object they name leaves the device. */
void Bridge::forget_kept() {
    for (KeptFrame &kept : kept_) {
        kept.clear();
    }
    for (auto &entry : targets_) {
        entry.second.recording.stop();
    }
}

/** Adds a mesh of a kept pass to the draws, clipped for its later view, if any of it is in view. */
void Bridge::rebuild_mesh(const PassMesh &mesh, LaterViews &views) {
    const MeshDraw &draw = mesh.source.draw();
    const Mesh *geometry = renderer::mesh(draw.mesh);
    if (!geometry) {
        return;
    }
    float carried[sys::kMatrixFloats];
    const float *seen = views.carry(draw, carried) ? carried : draw.view_projection;
    if (draw.resident) {
        // The mesh was uploaded when the pass was recorded, and a texture drop forgets the pass.
        const auto &placement =
            redraw_placements_.emplace_back(std::make_shared<const MoTechGpuPlacement>(
                placement_of(draw, seen, mesh.frame, mesh_names_.at(draw.mesh))));
        if (!placeable(*placement)) {
            return;
        }
        const auto [at, count] = index_range(draw, *geometry);
        MoTechGpuPipeline placed = mesh.pipeline;
        placed.placement = placement.get();
        redraws_.push_back({placed, at, count});
        return;
    }
    const auto first = uint32_t(vertices_.size());
    append_mesh(draw, *geometry, seen, mesh.frame, vertices_);
    if (const uint32_t count = uint32_t(vertices_.size()) - first; count > 0) {
        redraws_.push_back({mesh.pipeline, first, count});
    }
}

/** Adds a recorded draw of the guest to the draws: the triangles of the world in the later view,
 * and any other as it was. */
void Bridge::rebuild_draw(const KeptPass &pass, const MoTechGpuDraw &draw, LaterViews &views) {
    const auto past =
        std::upper_bound(pass.worlds.begin(), pass.worlds.end(), draw.first_vertex,
                         [](uint32_t vertex, const WorldRun &run) { return vertex < run.first; });
    const bool in_world = !draw.pipeline.placement && past != pass.worlds.begin() &&
                          draw.first_vertex < std::prev(past)->end;
    const WorldStep *step = in_world ? views.step(std::prev(past)->mark) : nullptr;
    if (!step) {
        redraws_.push_back(draw);
        return;
    }
    constexpr uint32_t kCorners = 3;
    const auto first = uint32_t(vertices_.size());
    const auto triangles = std::span(pass.vertices).subspan(draw.first_vertex, draw.vertex_count);
    for (uint32_t i = 0; i + kCorners <= draw.vertex_count; i += kCorners) {
        append_world(triangles.subspan(i, kCorners), *std::prev(past), *step, vertices_);
    }
    if (const uint32_t count = uint32_t(vertices_.size()) - first; count > 0) {
        redraws_.push_back({draw.pipeline, first, count});
    }
}

/** Fills the draws of a kept pass again. The vertices of the pass come first, so a draw that stays
 *  keeps its place in them. */
void Bridge::rebuild(const KeptPass &pass, LaterViews &views) {
    vertices_.assign(pass.vertices.begin(), pass.vertices.end());
    redraws_.clear();
    redraw_placements_.clear();
    size_t next = 0; // the first recorded draw that is not in yet
    const auto keep_until = [&](size_t end) {
        for (; next < end; ++next) {
            rebuild_draw(pass, pass.draws[next], views);
        }
    };
    for (const PassMesh &mesh : pass.meshes) {
        keep_until(mesh.at);
        rebuild_mesh(mesh, views);
        next += mesh.drawn ? 1 : 0; // the mesh stands in for its recorded draw
    }
    keep_until(pass.draws.size());
}

/** Draws one kept field into a target of the bridge, which takes the size the field had. */
void Bridge::redraw_field(const KeptField &field, RedrawTarget &into, LaterViews &views,
                          sys::GpuList &list) {
    if (into.name == MOTECH_GPU_NO_NAME) {
        into.name = next_name_++;
        list.create_target(into.name, field.size, true);
    } else if (into.size.w != field.size.w || into.size.h != field.size.h) {
        list.resize_target(into.name, field.size);
    }
    into.size = field.size;
    for (const auto &pass : field.passes) {
        rebuild(*pass, views);
        coalesce(redraws_, vertices_, room_);
        place_vertices(vertices_, list);
        MoTechGpuPassCommand command = pass->command;
        command.color = command.depth = into.name;
        list.pass(command, room_.draws);
    }
}

/** Draws the kept frame of a display again and points the display at the result. The other field is
 *  a tick older, so it moves from its own view to the one after it. */
bool Bridge::redraw(sys::GpuDisplay &display, const LaterView &later) {
    const KeptFrame &kept = kept_[size_t(display.field % kept_.size())];
    const bool paired = display.other_field != MOTECH_GPU_NO_NAME;
    const bool held = kept.field == display.field && !kept.shown.passes.empty();
    const bool other_kept = !paired || !kept.other.passes.empty();
    const bool whole = held && other_kept;
    // A cleared registry gives the handles of the meshes to others.
    if (!whole || registry_epoch() != epoch_) {
        return false;
    }
    LaterViews views(later);
    if (!views.turn(kept.shown) && !(paired && views.turn(kept.other))) {
        return false;
    }
    sys::GpuList list = sys::gpu_take_list();
    redraw_field(kept.shown, redrawn_[0], views, list);
    display.target = redrawn_[0].name;
    if (paired) {
        redraw_field(kept.other, redrawn_[1], views, list);
        display.other_field = redrawn_[1].name;
    }
    sys::gpu_enqueue(std::move(list));
    ++counters.redraws;
    return true;
}
} // namespace dfs::renderer::bridge

namespace dfs::renderer {
/** Draws the frame of a display again. */
bool gs_gpu_redraw(sys::GpuDisplay &display, const LaterView &later) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    return b.redraw(display, later);
}
} // namespace dfs::renderer
