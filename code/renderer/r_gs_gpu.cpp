// SPDX-License-Identifier: GPL-3.0-or-later
// The GS GPU bridge: the target table, the texture cache and the recorder that turns decoded GS
// primitives into lists for the device thread. Raster thread only, except the scale.
#include "r_gs_gpu_bridge.h"
#include "sys/sys_motech.h"
#include "sys/sys_report.h"
#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace dfs::renderer {
namespace bridge {
namespace {
/** The value of ZTST that always passes. */
constexpr int kZtstAlways = 1;
/** The two fields of a frame, the parity bit that picks one. */
constexpr int kParityMask = 1;

/** Reads whether a draw is a flat sprite that passes everything, the shape of a buffer clear. */
bool flat_shape(const GsDraw &draw) {
    const GsPixelState &s = draw.state;
    const bool plain = draw.kind == GsPrimitive::Sprite && !draw.texture.enabled && !s.abe;
    const bool passes = !s.zte || s.ztst == kZtstAlways;
    return plain && !s.ate && passes;
}

/** Says whether the sprite starts at or before the corner of the scissor. */
bool sprite_from_corner(const GsDraw &draw) {
    const GsVertex &a = draw.vertices[0], &b = draw.vertices[1];
    const GsTarget &t = draw.target;
    const bool corner_scissor = t.sx0 == 0 && t.sy0 == 0;
    return corner_scissor && std::min(a.x, b.x) <= float(t.sx0) &&
           std::min(a.y, b.y) <= float(t.sy0);
}

/** The columns and rows a draw reaches from the corner, which the scissor clips. A target grows to
 *  this and no further, so a scissor wider than the pixels drawn never claims the pages around. */
struct Extent {
    int columns, rows;
};

/** Reads the extent of a draw: the far edge of its vertices inside the scissor, at least one. */
Extent drawn_extent(const GsDraw &draw) {
    float far_x = 0, far_y = 0;
    for (int i = 0; i < draw.vertex_count; ++i) {
        far_x = std::max(far_x, draw.vertices[i].x);
        far_y = std::max(far_y, draw.vertices[i].y);
    }
    const bool stroke = draw.kind == GsPrimitive::Point || draw.kind == GsPrimitive::Line;
    const int pad = stroke ? 1 : 0;
    const float limit = float(kGsSpanPixels);
    const GsTarget &t = draw.target;
    return {std::clamp(int(std::ceil(std::min(far_x, limit))) + pad, 1, t.sx1 + 1),
            std::clamp(int(std::ceil(std::min(far_y, limit))) + pad, 1, t.sy1 + 1)};
}

/** Reads the texture format as a storage class, false for formats a target cannot hold. */
bool storage_of_texture(int psm, Storage &out) {
    if (psm == kPsmCt32 || psm == kPsmCt24) {
        out = Storage::Full;
        return true;
    }
    if (psm == kPsmCt16 || psm == kPsmCt16S) {
        out = Storage::Half;
        return true;
    }
    return false;
}

/** Counts the unsupported features of one draw. */
void count_lost(GsGpuCounters &counters, const Unsupported &lost) {
    counters.unsupported_blend += lost.blend ? 1 : 0;
    counters.unsupported_mask += lost.mask ? 1 : 0;
    counters.unsupported_date += lost.date ? 1 : 0;
    counters.unsupported_pabe += lost.pabe ? 1 : 0;
    counters.unsupported_colclamp += lost.colclamp ? 1 : 0;
}

/** Counts the primitive kinds. */
void count_kind(GsGpuCounters &counters, GsPrimitive kind) {
    ++counters.draws;
    switch (kind) {
    case GsPrimitive::Sprite:
        ++counters.sprites;
        break;
    case GsPrimitive::Triangle:
        ++counters.triangles;
        break;
    case GsPrimitive::Point:
    case GsPrimitive::Line:
        ++counters.points_lines;
        break;
    }
}

/** Fills in the target pixels under the centers of a run of GS pixels, counted from the start of
 *  its span. */
void centers_of(sys::Scale scale, int gs, int count, Span span, std::vector<size_t> &out) {
    out.clear();
    out.reserve(size_t(count));
    for (int i = 0; i < count; ++i) {
        const int64_t at = scale.center(gs + i) - span.first;
        out.push_back(size_t(std::clamp<int64_t>(at, 0, span.count - 1)));
    }
}

/** Fills in the GS pixels of a run that own the target pixels of its span, counted from the start
 *  of the run. */
void owners_of(sys::Scale scale, int gs, int count, Span span, std::vector<size_t> &out) {
    out.clear();
    out.reserve(size_t(span.count));
    for (int i = 0; i < span.count; ++i) {
        const int64_t at = scale.owner(span.first + i) - gs;
        out.push_back(size_t(std::clamp<int64_t>(at, 0, count - 1)));
    }
}

/** Says whether the even stretch of the device puts each GS pixel of a run under its own center. */
bool stretch_keeps(const std::vector<size_t> &centers, Span span) {
    for (size_t i = 0; i < centers.size(); ++i) {
        if (centers[i] * centers.size() / size_t(span.count) != i) {
            return false;
        }
    }
    return true;
}

/** Fills in the pixels at the crossings of columns and rows out of a picture of a width. */
void pick(std::span<const uint32_t> pixels, size_t width, const std::vector<size_t> &columns,
          const std::vector<size_t> &rows, std::vector<uint32_t> &out) {
    out.clear();
    out.reserve(columns.size() * rows.size());
    for (const size_t row : rows) {
        for (const size_t column : columns) {
            out.push_back(pixels[row * width + column]);
        }
    }
}

/** True when two keys plan the same pipelines. */
bool same_key(const PlanKey &a, const PlanKey &b) {
    const bool target = a.fpsm == b.fpsm && a.fbmask == b.fbmask && a.zmsk == b.zmsk;
    const bool origin = a.scissor.x == b.scissor.x && a.scissor.y == b.scissor.y;
    const bool extent = a.scissor.w == b.scissor.w && a.scissor.h == b.scissor.h;
    const bool scissor = origin && extent;
    const bool texture = a.textured == b.textured && sys::gpu_same_sampler(a.sampler, b.sampler);
    const bool buffers = target && scissor && texture;
    return buffers && a.strongest == b.strongest && a.state == b.state;
}

/** The half of a GS row by which the second field of a frame is drawn higher. */
constexpr float kFieldShift = 0.5f;

/** Moves a draw of the lifted field down, so both fields show the same rows. */
GsDraw lowered(const GsDraw &draw) {
    GsDraw out = draw;
    for (GsVertex &v : out.vertices) {
        v.y += kFieldShift;
    }
    return out;
}
} // namespace

/** Wants the scale of the guest until someone asks for another. */
Bridge::Bridge() : wanted_scale(pack_scale({})) {}

/** The one bridge of the process. */
Bridge &instance() {
    static Bridge bridge;
    return bridge;
}

/** Moves the waiting second halves behind the draws recorded so far. */
void Bridge::settle() {
    pass_.draws.insert(pass_.draws.end(), pass_.second.begin(), pass_.second.end());
    pass_.second.clear();
}

/** Closes the open pass into the list. A pass that does nothing is dropped. */
void Bridge::flush_pass() {
    settle();
    const bool holds_work = !pass_.draws.empty() || pass_.color || pass_.depth;
    if (pass_.target != MOTECH_GPU_NO_NAME && holds_work) {
        MoTechGpuPassCommand pass{};
        pass.color = pass_.target;
        pass.depth = pass_.target;
        pass.clears_color = pass_.color ? 1 : 0;
        pass.clear_color = pass_.color.value_or(0);
        pass.clears_depth = pass_.depth ? 1 : 0;
        pass.clear_depth = pass_.depth.value_or(0.0f);
        place_flat_draws();
        keep_pass(pass);
        coalesce(pass_.draws, pass_.vertices, room_);
        const TargetRec *rec = named(pass_.target);
        const bool viewed = rec && rec->depth_view != MOTECH_GPU_NO_NAME;
        if (viewed) {
            stage_resident_depth();
        }
        place_vertices(pass_.vertices, list_);
        list_.pass(pass, room_.draws);
        if (viewed) {
            record_depth_pass(*rec, pass_.depth);
        }
        ++counters.passes;
    }
    pass_.target = MOTECH_GPU_NO_NAME;
    pass_.color.reset();
    pass_.depth.reset();
    pass_.draws.clear();
    pass_.vertices.clear();
    pass_.flat.clear();
    pass_.boxes.clear();
    pass_.meshes.clear();
    pass_.worlds.clear();
    pass_.placements.clear();
    pass_.residents.clear();
}

/** Stages the depth draws of the ordered pass. The depth ramp takes the depth of each vertex, which
 *  the placement of a resident draw leaves to the device, so the ramp alone gets the triangles of
 *  such a draw worked out here and recorded for as long as the staging runs. */
void Bridge::stage_resident_depth() {
    const std::vector<MoTechGpuDraw> ordered = room_.draws;
    const size_t recorded = pass_.vertices.size();
    for (MoTechGpuDraw &draw : room_.draws) {
        if (!draw.pipeline.placement) {
            continue;
        }
        const ResidentDraw &resident = *std::find_if(
            pass_.residents.begin(), pass_.residents.end(),
            [&draw](const ResidentDraw &r) { return r.placement == draw.pipeline.placement; });
        const MeshDraw &md = resident.source.draw();
        draw.pipeline.placement = nullptr;
        draw.first_vertex = uint32_t(pass_.vertices.size());
        append_mesh(md, *resident.geometry, md.view_projection, resident.frame, pass_.vertices);
        draw.vertex_count = uint32_t(pass_.vertices.size()) - draw.first_vertex;
    }
    stage_depth_draws();
    pass_.vertices.resize(recorded);
    room_.draws = ordered;
}

/** The picture of the shown display in a target, in its pixels. */
FlatFrame Bridge::flat_frame(const TargetRec &rec) const {
    const float factor = scale_.factor();
    const bool over_world = rec.world_until > field_;
    const bool corners = anchor_sides.load(std::memory_order_acquire);
    const float width = float(shown_size_.w) * factor;
    const float height = float(std::min(shown_size_.h, rec.rows)) * factor;
    // Only the HUD over a world moves into the safe zone. Squeezed into the middle it is already
    // clear of the sides.
    const float share = over_world ? safe_share.load(std::memory_order_acquire) : 0.0f;
    const bool centred = squeeze.load(std::memory_order_acquire) < 1.0f && !corners;
    return {width,         height, factor, over_world && corners, centred ? 0.0f : width * share,
            height * share};
}

/** Marks a target that a world draw went into, and keeps a 2D draw of a display sized buffer for
 *  placing. A copy of a buffer covers what it was taken from, and an untextured fill that reaches
 *  two edges clears or fades the screen, so both stay as they are. */
void Bridge::note_layout(TargetRec &rec, const GsDraw &draw, const FlatDraw &flat) {
    if (world_space(draw)) {
        rec.world_until = field_ + kWorldFields;
        return;
    }
    const bool copy = draw.texture.enabled && draw.texture.levels[0] == kNoTexture;
    const bool stretched = squeeze.load(std::memory_order_acquire) < 1.0f;
    const bool display_sized = rec.key.width == shown_fbw_;
    const bool inset = safe_share.load(std::memory_order_acquire) > 0.0f;
    const bool moves = stretched || inset;
    const bool placeable = moves && display_sized;
    if (!placeable || copy || !screen_space(draw)) {
        return;
    }
    const std::span<const MoTechGpuVertex> added =
        std::span(pass_.vertices).subspan(flat.first, flat.end - flat.first);
    FlatBox box{added[0].x, added[0].y, added[0].x, added[0].y};
    for (const MoTechGpuVertex &v : added) {
        box = {std::min(box.x0, v.x), std::min(box.y0, v.y), std::max(box.x1, v.x),
               std::max(box.y1, v.y)};
    }
    const FlatFrame frame = flat_frame(rec);
    const bool spans = covers_width(box, frame) || covers_height(box, frame);
    if (!flat.textured && spans) {
        return;
    }
    pass_.flat.push_back(flat);
    pass_.boxes.push_back(box);
}

/** Compresses the 2D draws of the pass around the anchors of their elements. */
void Bridge::place_flat_draws() {
    const float kept = squeeze.load(std::memory_order_acquire);
    const TargetRec *rec = named(pass_.target);
    const bool inset = safe_share.load(std::memory_order_acquire) > 0.0f;
    const bool stays = kept >= 1.0f && !inset;
    if (stays || pass_.flat.empty() || !rec) {
        return;
    }
    const FlatFrame frame = flat_frame(*rec);
    const bool over_world = rec->world_until > field_;
    if (over_world) {
        drop_overlays(pass_.vertices, frame, pass_.flat, pass_.boxes, flat_room_);
    }
    place_flat(pass_.boxes, frame, flat_room_);
    const std::span<const FlatPlace> places = flat_room_.places;
    for (size_t i = 0; i < places.size(); ++i) {
        const FlatPlace &place = places[i];
        for (uint32_t v = pass_.flat[i].first; v < pass_.flat[i].end; ++v) {
            pass_.vertices[v].x =
                place.anchor + (pass_.vertices[v].x - place.anchor) * kept + place.shift_x;
            pass_.vertices[v].y += place.shift_y;
        }
    }
    squeeze_scissors(places, kept, frame);
    if (!over_world && kept < 1.0f) {
        add_bars(places, kept, frame);
    }
}

/** Moves the scissor of a placed draw with it. A scissor over the whole width or height stays in
 *  that direction, since it cuts nothing the guest did not cut. */
void Bridge::squeeze_scissors(std::span<const FlatPlace> places, float kept,
                              const FlatFrame &frame) {
    for (MoTechGpuDraw &draw : pass_.draws) {
        const auto past = std::upper_bound(
            pass_.flat.begin(), pass_.flat.end(), draw.first_vertex,
            [](uint32_t vertex, const FlatDraw &flat) { return vertex < flat.first; });
        const bool outside =
            past == pass_.flat.begin() || draw.first_vertex >= std::prev(past)->end;
        if (draw.pipeline.placement || outside) {
            continue;
        }
        auto &scissor = draw.pipeline.scissor;
        const FlatPlace &place = places[size_t(std::prev(past) - pass_.flat.begin())];
        if (scissor.y > 0 || float(scissor.y + scissor.height) < frame.height) {
            scissor.y += int(std::lround(place.shift_y));
        }
        if (scissor.x <= 0 && float(scissor.x + scissor.width) >= frame.width) {
            continue;
        }
        const float anchor = place.anchor;
        const float left = anchor + (float(scissor.x) - anchor) * kept + place.shift_x;
        const float right =
            anchor + (float(scissor.x + scissor.width) - anchor) * kept + place.shift_x;
        scissor.x = int(std::lround(left));
        scissor.width = int(std::lround(right)) - scissor.x;
    }
}

/** Paints the two sides black under a textured backdrop that no longer covers them. */
void Bridge::add_bars(std::span<const FlatPlace> places, float kept, const FlatFrame &frame) {
    size_t at = pass_.draws.size();
    for (size_t i = 0; i < places.size(); ++i) {
        if (places[i].backdrop && pass_.flat[i].textured) {
            at = std::min(at, pass_.flat[i].at);
        }
    }
    if (at == pass_.draws.size()) {
        return;
    }
    const float side = frame.width * (1.0f - kept) * 0.5f;
    const sys::Rect all{0, 0, int(std::ceil(frame.width)), int(std::ceil(frame.height))};
    const MoTechGpuPipeline pipeline = base_pipeline(MOTECH_GPU_SPACE_TARGET, all);
    for (const float x : {0.0f, frame.width - side}) {
        vertices_.clear();
        for (const auto &[s, t] : {std::pair{0.0f, 0.0f},
                                   {1.0f, 0.0f},
                                   {0.0f, 1.0f},
                                   {1.0f, 0.0f},
                                   {1.0f, 1.0f},
                                   {0.0f, 1.0f}}) {
            MoTechGpuVertex v{};
            v.x = x + s * side;
            v.y = t * frame.height;
            v.w = v.q = v.a = 1.0f;
            vertices_.push_back(v);
        }
        const auto count = uint32_t(vertices_.size());
        const MoTechGpuDraw bar{pipeline, add_vertices(vertices_), count};
        pass_.draws.insert(pass_.draws.begin() + std::ptrdiff_t(at), bar);
    }
}

/** Appends the vertices of the ordered draws to a list and points the draws at them. Draws that
 *  shared vertices still share them. */
void Bridge::place_vertices(std::span<const MoTechGpuVertex> staged, sys::GpuList &list) {
    constexpr uint32_t kUnplaced = UINT32_MAX;
    room_.placed.assign(staged.size(), kUnplaced);
    for (MoTechGpuDraw &draw : room_.draws) {
        if (draw.pipeline.placement) {
            continue; // its range counts in the indices of its mesh
        }
        uint32_t &placed = room_.placed[draw.first_vertex];
        if (placed == kUnplaced) {
            placed = list.add_vertices(staged.subspan(draw.first_vertex, draw.vertex_count));
        }
        draw.first_vertex = placed;
    }
}

/** Closes the open pass and hands the recorded list to the device queue. */
void Bridge::flush_list() {
    flush_pass();
    if (list_.empty()) {
        return;
    }
    sys::gpu_enqueue(std::move(list_));
    list_ = sys::gpu_take_list();
    ++counters.lists;
}

/** Opens a pass on the target when another one or none is open. */
void Bridge::begin_pass(TargetRec &rec) {
    if (pass_.target == rec.name) {
        return;
    }
    flush_pass();
    pass_.target = rec.name;
}

/** Clears the color, the depth or both at the start of a pass on the target. */
void Bridge::clear(TargetRec &rec, std::optional<uint32_t> color, std::optional<float> depth) {
    begin_pass(rec);
    const bool color_again = color && pass_.color;
    const bool depth_again = depth && pass_.depth;
    const bool late = !pass_.draws.empty() || color_again || depth_again;
    if (late) {
        flush_pass();
        begin_pass(rec);
    }
    if (color) {
        pass_.color = color;
    }
    if (depth) {
        pass_.depth = depth;
        rec.depth_tick = ++depth_clock_;
    }
    ++counters.clears;
    ++rec.version;
}

/** Appends vertices to the open pass. */
uint32_t Bridge::add_vertices(std::span<const MoTechGpuVertex> vertices) {
    const auto first = uint32_t(pass_.vertices.size());
    pass_.vertices.insert(pass_.vertices.end(), vertices.begin(), vertices.end());
    return first;
}

/** Adds a draw of recorded vertices to the open pass. The second halves of the draws before it go
 *  first, unless this draw covers what lies under it. */
void Bridge::add_draw(const MoTechGpuPipeline &pipeline, uint32_t first, uint32_t count) {
    if (!pass_.second.empty() && !replaces(pipeline)) {
        settle();
    }
    pass_.draws.push_back({pipeline, first, count});
}

/** Gives the target the rows it needs, creating it or growing it. The two fields on the screen grow
 *  together in one list, since the device weaves only fields of one size and a display may be shown
 *  again between two lists. */
void Bridge::ensure_rows(TargetRec &rec, int rows) {
    reserve(int(rec.key.width) * kPixelsPerFbw, rows);
    grow(rec, rows);
    if (rec.name != shown_[0] && rec.name != shown_[1]) {
        return;
    }
    TargetRec *other = named(rec.name == shown_[0] ? shown_[1] : shown_[0]);
    if (other && other->key.width == rec.key.width) {
        grow(*other, rec.rows);
    }
}

/** Makes a target of the rows, or gives one that has fewer the rows. */
void Bridge::grow(TargetRec &rec, int rows) {
    rows = std::min(rows, kGsSpanPixels);
    if (rows <= rec.rows) {
        return;
    }
    rec.rows = rows;
    rec.size = gs_target_size(rec.key.width, rows, scale_);
    flush_pass();
    rec.recording.stop(); // its passes were placed in the old size
    if (rec.name == MOTECH_GPU_NO_NAME) {
        rec.name = next_name_++;
        list_.create_target(rec.name, rec.size, true);
    } else {
        list_.resize_target(rec.name, rec.size);
        resize_depth_view(rec, false);
    }
}

/** Finds the live target of a name, null when there is none. */
TargetRec *Bridge::named(uint32_t name) {
    for (auto &entry : targets_) {
        if (name != MOTECH_GPU_NO_NAME && entry.second.name == name) {
            return &entry.second;
        }
    }
    return nullptr;
}

/** Finds the target the context draws into, creating it on first use and growing it to the columns
 *  and rows a draw, a read or a display reaches. */
TargetRec &Bridge::target(const GsTarget &gt, int columns, int rows) {
    if (gt.fbw == 0) {
        throw std::invalid_argument("FRAME names a buffer with no width");
    }
    const TargetKey key{gt.fbp, gt.fbw, storage_of(gt.fpsm)};
    auto [it, inserted] = targets_.try_emplace(key);
    TargetRec &rec = it->second;
    if (inserted) {
        rec.key = key;
        rec.psm = gt.fpsm;
    }
    rec.columns = std::max(rec.columns, columns);
    ensure_rows(rec, std::max(rows, 1));
    if (inserted) {
        if (const auto waiting = pending_.find(key); waiting != pending_.end()) {
            clear(rec, waiting->second.color, waiting->second.depth);
            pending_.erase(waiting);
        }
    }
    return rec;
}

/** Brings the cache to the registry epoch and every target to the scale. */
void Bridge::sync() {
    if (const uint64_t epoch = registry_epoch(); epoch != epoch_) {
        drop_textures();
        epoch_ = epoch;
    }
    apply_scale();
}

/** Brings every target to the scale asked for, or to the largest one the device can hold them at.
 *  One scale serves all of them, since a target is copied into another and two make one frame. */
void Bridge::apply_scale() {
    const sys::Scale wanted = unpack_scale(wanted_scale.load(std::memory_order_acquire));
    const sys::Scale fitting = sys::fit_scale(wanted, reserved_, sys::gpu_surface_side());
    if (fitting == scale_) {
        return;
    }
    flush_pass();
    scale_ = fitting;
    for (auto &entry : targets_) {
        TargetRec &rec = entry.second;
        if (rec.name == MOTECH_GPU_NO_NAME) {
            continue; // it is being made, and grow gives it its size
        }
        const sys::Size before = rec.size;
        rec.size = gs_target_size(rec.key.width, rec.rows, scale_);
        if (before.w != rec.size.w || before.h != rec.size.h) {
            stretch(rec, before);
        }
    }
}

/** Resizes a target and stretches its picture along, since the guest may never draw it again. The
 *  device alone would leave the old pixels in the corner. The depth starts over at the farthest. */
void Bridge::stretch(TargetRec &rec, sys::Size before) {
    rec.recording.stop(); // its passes were placed in the old size
    const uint32_t old = next_name_++;
    list_.create_texture(old, before, 1);
    list_.copy_target(rec.name, old, {0, 0, before.w, before.h});
    list_.resize_target(rec.name, rec.size);
    MoTechGpuPipeline pipeline = base_pipeline(MOTECH_GPU_SPACE_TARGET, {0, 0, 0, 0});
    pipeline.one = 1.0f; // every byte is copied as it is, the alpha too
    pipeline.textured = 1;
    pipeline.sampler = base_sampler(old);
    pipeline.sampler.wrap_u = pipeline.sampler.wrap_v = MOTECH_GPU_WRAP_CLAMP;
    vertices_.clear();
    for (const auto &[s, t] : {std::pair{0.0f, 0.0f},
                               {1.0f, 0.0f},
                               {0.0f, 1.0f},
                               {1.0f, 0.0f},
                               {1.0f, 1.0f},
                               {0.0f, 1.0f}}) {
        MoTechGpuVertex v{};
        v.x = s * float(rec.size.w);
        v.y = t * float(rec.size.h);
        v.s = s;
        v.t = t;
        v.w = v.q = v.r = v.g = v.b = v.a = 1.0f;
        vertices_.push_back(v);
    }
    MoTechGpuPassCommand pass{};
    pass.color = pass.depth = rec.name;
    pass.clears_depth = 1;
    const auto count = uint32_t(vertices_.size());
    const MoTechGpuDraw corners{pipeline, list_.add_vertices(vertices_), count};
    list_.pass(pass, {&corners, 1});
    list_.destroy_texture(old);
    resize_depth_view(rec, true);
    ++rec.version;
}

/** Notes the GS size of a target or a copy before it is made, and lowers the scale when the device
 *  could not hold it. */
void Bridge::reserve(int columns, int rows) {
    reserved_ = {std::max(reserved_.w, columns),
                 std::max(reserved_.h, std::min(rows, kGsSpanPixels))};
    apply_scale();
}

/** Destroys every cached texture on the device. */
void Bridge::drop_textures() {
    flush_pass();
    forget_kept();
    pass_room_.clear(); // the next level may need far less
    for (const auto &entry : textures_) {
        list_.destroy_texture(entry.second.name);
    }
    textures_.clear();
    texture_total_ = 0;
    for (const auto &entry : mesh_names_) {
        list_.destroy_mesh(entry.second);
    }
    mesh_names_.clear();
}

/** Drops the least recently used textures until the new bytes fit the budget. */
void Bridge::evict_for(uint64_t bytes) {
    while (!textures_.empty() && texture_total_ + bytes > kTextureBudgetBytes) {
        auto oldest =
            std::min_element(textures_.begin(), textures_.end(), [](const auto &a, const auto &b) {
                return a.second.used < b.second.used;
            });
        flush_pass();
        forget_kept();
        list_.destroy_texture(oldest->second.name);
        texture_total_ -= oldest->second.bytes;
        textures_.erase(oldest);
    }
}

/** Uploads the levels of a registered texture the first time a draw names them. */
const TextureRec &Bridge::texture_of(const std::array<TextureHandle, kMaxLevels> &levels,
                                     size_t count) {
    constexpr uint32_t kAlphaShift = 24;
    const TextureKey key{epoch_, levels};
    if (auto it = textures_.find(key); it != textures_.end()) {
        it->second.used = ++texture_tick_;
        return it->second;
    }
    std::array<const Texture *, kMaxLevels> found{};
    uint64_t bytes = 0;
    for (size_t i = 0; i < count; ++i) {
        const Texture *level = texture(levels[i]);
        if (!level) {
            throw std::invalid_argument("A draw names a texture the registry does not hold");
        }
        found[i] = level;
        bytes += uint64_t(level->texels.size()) * sizeof(uint32_t);
    }
    evict_for(bytes);
    TextureRec rec;
    rec.name = next_name_++;
    rec.bytes = bytes;
    rec.used = ++texture_tick_;
    list_.create_texture(rec.name, {int(found[0]->width), int(found[0]->height)}, uint32_t(count));
    for (size_t i = 0; i < count; ++i) {
        list_.upload_texture(rec.name, uint32_t(i), {int(found[i]->width), int(found[i]->height)},
                             found[i]->texels);
        for (const uint32_t texel : found[i]->texels) {
            rec.alpha = std::max(rec.alpha, texel >> kAlphaShift);
        }
    }
    ++counters.texture_uploads;
    counters.texture_bytes += bytes;
    texture_total_ += bytes;
    return textures_.emplace(key, rec).first->second;
}

/** Finds the target whose pages hold the block, with the rows between its base and the block. */
TargetRec *Bridge::owner(uint32_t bp, int &row_offset) {
    for (auto &entry : targets_) {
        TargetRec &rec = entry.second;
        const uint32_t blocks = row_blocks(rec.key.storage, rec.key.width);
        if (bp >= rec.key.base && bp < rec.key.base + blocks * uint32_t(rec.rows)) {
            row_offset = int((bp - rec.key.base) / blocks);
            return &rec;
        }
    }
    return nullptr;
}

/** Gives a draw a texture view of a target region, copying only when the target changed. The view
 *  has the size of the whole region, since its coordinates run over all of it. A texture is a power
 *  of two wide, so it can reach past the target, and that part stays empty. */
uint32_t Bridge::copy_of(TargetRec &source, sys::Size region, float &uv_scale) {
    const sys::Size wanted{int(std::max<int64_t>(scale_.edge(region.w), 1)),
                           int(std::max<int64_t>(scale_.edge(region.h), 1))};
    CopyRec &copy = copies_[source.name];
    const bool resized = copy.size.w != wanted.w || copy.size.h != wanted.h;
    if (copy.name != MOTECH_GPU_NO_NAME && resized) {
        flush_pass();
        forget_kept();
        list_.destroy_texture(copy.name);
        copy = {};
    }
    if (copy.name == MOTECH_GPU_NO_NAME) {
        flush_pass();
        copy.name = next_name_++;
        copy.size = wanted;
        list_.create_texture(copy.name, wanted, 1);
    }
    if (!copy.fresh || copy.version != source.version) {
        flush_pass();
        list_.copy_target(
            source.name, copy.name,
            {0, 0, std::min(wanted.w, source.size.w), std::min(wanted.h, source.size.h)});
        copy.version = source.version;
        copy.fresh = true;
        ++counters.target_copies;
    }
    uv_scale = scale_.factor();
    return copy.name;
}

/** Names the texture of a draw for the device: a cached lift with its largest alpha byte, or a copy
 *  of the target the pages belong to. False when the draw goes untextured. */
bool Bridge::resolve_texture(const GsDraw &draw, MoTechGpuSampler &sampler, uint32_t &alpha) {
    const GsTexture &t = draw.texture;
    if (!t.enabled) {
        return false;
    }
    if (t.levels[0] != kNoTexture) {
        std::array<TextureHandle, kMaxLevels> levels;
        levels.fill(kNoTexture);
        size_t count = 0;
        const size_t wanted = std::min(size_t(std::max(t.max_level, 0)) + 1, kMaxLevels);
        while (count < wanted && t.levels[count] != kNoTexture) {
            levels[count] = t.levels[count];
            ++count;
        }
        const TextureRec &lift = texture_of(levels, count);
        alpha = lift.alpha;
        sampler = make_sampler(t, lift.name, 1.0f);
        return true;
    }
    int offset = 0;
    TargetRec *source = owner(t.tbp, offset);
    Storage storage = Storage::Full;
    bool aliased = !source || offset != 0 || source->key.base != t.tbp;
    aliased = aliased || source->key.width != t.tbw || !storage_of_texture(t.psm, storage);
    if (aliased || storage != source->key.storage) {
        ++counters.unsupported_texture;
        return false;
    }
    // The texture may reach below the rows drawn so far. Those rows hold what the guest never drew.
    reserve(t.width, t.height);
    ensure_rows(*source, t.height);
    float uv_scale = 1.0f;
    const uint32_t name = copy_of(*source, {t.width, t.height}, uv_scale);
    sampler = make_sampler(t, name, uv_scale);
    return true;
}

/** Handles a draw into pages a tracked depth buffer owns: a full flat sprite clears the depth,
 *  anything else is counted and dropped. */
bool Bridge::alias_draw(const GsDraw &draw) {
    for (auto &entry : targets_) {
        TargetRec &rec = entry.second;
        if (!rec.depth_base || *rec.depth_base != draw.target.fbp ||
            rec.key.base == draw.target.fbp) {
            continue;
        }
        const Extent reach = drawn_extent(draw);
        const bool whole =
            sprite_from_corner(draw) && reach.columns >= rec.columns && reach.rows >= rec.rows;
        if (flat_shape(draw) && whole) {
            const float depth =
                float(pack_color(draw.vertices[1])) / float(depth_max(rec.depth_psm));
            clear(rec, std::nullopt, std::min(depth, 1.0f));
            return true;
        }
        // Any other draw reuses the depth pages as a color buffer. That ends the depth, which the
        // guest could not read back through the depth test, so the owner forgets it and the draw
        // goes on into a target of its own.
        rec.depth_base.reset();
    }
    return false;
}

/** Turns a full flat sprite into a clear of the target, and of its depth when it writes depth. */
bool Bridge::flat_clear(const GsDraw &draw) {
    const std::optional<PendingClear> value = clear_of(draw);
    if (!value) {
        return false;
    }
    const GsTarget &t = draw.target;
    const TargetKey key{t.fbp, t.fbw, storage_of(t.fpsm)};
    const auto found = targets_.find(key);
    const Extent reach = drawn_extent(draw);
    if (found == targets_.end()) {
        const uint64_t blocks = uint64_t(row_blocks(key.storage, key.width)) * uint64_t(reach.rows);
        if (blocks >= kVramBlocks) {
            // A clear of all of local memory is a wipe, not a picture. A target of that size would
            // claim every page, so the wipe waits for the first draw, read or display of the
            // buffer and then runs over the rows that one needs.
            PendingClear &waiting = pending_[key];
            waiting.color = value->color ? value->color : waiting.color;
            waiting.depth = value->depth ? value->depth : waiting.depth;
            return true;
        }
    } else if (reach.columns < found->second.columns || reach.rows < found->second.rows) {
        return false;
    }
    TargetRec &rec = target(t, reach.columns, reach.rows);
    clear(rec, value->color, value->depth);
    return true;
}

/** Reads the clear a flat sprite makes of the pixels from the corner to its far edge: the color,
 *  and the depth when it writes depth. Empty for any other draw. */
std::optional<PendingClear> Bridge::clear_of(const GsDraw &draw) const {
    const GsTarget &t = draw.target;
    if (!flat_shape(draw) || t.fbmask != 0 || !sprite_from_corner(draw)) {
        return std::nullopt;
    }
    PendingClear value;
    value.color = pack_color(draw.vertices[1]);
    if (!t.zmsk) {
        value.depth = std::min(float(draw.vertices[1].z) / float(depth_max(t.zpsm)), 1.0f);
    }
    return value;
}

/** Adds the draws of a plan to the open pass: the main one with the other half of a bright one,
 * then the fragments that fail the alpha test. */
void Bridge::record(const GsDraw &draw, const PipelinePlan &plan) {
    constexpr float kHalf = 0.5f;
    vertices_.clear();
    append_vertices(draw, scale_, vertices_);
    const auto count = uint32_t(vertices_.size());
    FlatDraw flat{uint32_t(pass_.vertices.size()), 0, 0, plan.main.textured != 0};
    const uint32_t whole = plan.failing || !plan.half_alpha ? add_vertices(vertices_) : 0;
    uint32_t first = whole;
    if (plan.half_alpha) {
        for (MoTechGpuVertex &v : vertices_) {
            v.a *= kHalf;
        }
        first = add_vertices(vertices_);
    }
    flat.end = uint32_t(pass_.vertices.size());
    const bool copy = draw.texture.enabled && draw.texture.levels[0] == kNoTexture;
    if (world_ && !copy) {
        note_world(draw.target, flat.first);
    }
    add_draw(plan.main, first, count);
    flat.at = pass_.draws.size() - 1;
    note_layout(*named(pass_.target), draw, flat);
    if (plan.second) {
        ++counters.bright;
        pass_.second.push_back({*plan.second, first, count});
        if (!replaces(plan.main)) {
            settle();
        }
    }
    if (plan.failing) {
        add_draw(*plan.failing, whole, count);
    }
}

/** Gives the plan of a draw, from the cache when nothing it reads changed. */
const CachedPlan &Bridge::plan_of(const GsDraw &draw, sys::Rect scissor,
                                  const MoTechGpuSampler *sampler, float strongest) {
    const PlanKey key{draw.state,
                      draw.target.fpsm,
                      draw.target.fbmask,
                      draw.target.zmsk,
                      scissor,
                      sampler != nullptr,
                      sampler ? *sampler : MoTechGpuSampler{},
                      strongest};
    for (const CachedPlan &entry : plans_) {
        if (entry.used && same_key(entry.key, key)) {
            ++counters.plan_hits;
            return entry;
        }
    }
    Unsupported lost;
    const PipelinePlan plan = plan_pipeline(draw, scissor, sampler, strongest, lost);
    CachedPlan &slot = plans_[next_plan_];
    next_plan_ = (next_plan_ + 1) % plans_.size();
    slot = {key, plan, lost, true};
    ++counters.plan_misses;
    return slot;
}

/** Records one primitive. */
void Bridge::draw(const GsDraw &draw) {
    sync();
    const sys::Rect drawn = scissor_rect(draw.target, {});
    if (drawn.w <= 0 || drawn.h <= 0) {
        return;
    }
    count_kind(counters, draw.kind);
    if (alias_draw(draw)) {
        return;
    }
    if (flat_clear(draw)) {
        return;
    }
    const Extent reach = drawn_extent(draw);
    TargetRec &rec = target(draw.target, reach.columns, reach.rows);
    MoTechGpuSampler sampler{};
    uint32_t alpha = 0;
    const bool textured = resolve_texture(draw, sampler, alpha);
    // The scale is final here, since the target and the texture have their sizes.
    const sys::Rect scissor = scissor_rect(draw.target, scale_);
    if (scissor.w > 0 && scissor.h > 0) {
        const CachedPlan &cached = plan_of(draw, scissor, textured ? &sampler : nullptr,
                                           strongest_alpha(draw, textured, alpha));
        count_lost(counters, cached.lost);
        begin_pass(rec);
        const bool lifted = fields_ && draw.target.half_row && scale_.above(kWovenScale);
        record(lifted ? lowered(draw) : draw, cached.plan);
    }
    ++rec.version;
    if (draw.state.zte) {
        rec.depth_base = draw.target.zbp;
        rec.depth_psm = draw.target.zpsm;
        if (!draw.target.zmsk) {
            rec.depth_tick = ++depth_clock_;
        }
    }
}

/** Says whether a live target owns pages the range touches. */
bool Bridge::covers(int psm, uint32_t bp, uint32_t bw, sys::Size size) const {
    Storage storage = Storage::Full;
    (void)storage_of_texture(psm, storage);
    const uint64_t end = uint64_t(bp) + uint64_t(row_blocks(storage, bw)) * uint64_t(size.h);
    for (const auto &entry : targets_) {
        const TargetRec &rec = entry.second;
        const uint64_t blocks = row_blocks(rec.key.storage, rec.key.width);
        const uint64_t last = uint64_t(rec.key.base) + blocks * uint64_t(rec.rows);
        if (uint64_t(bp) < last && end > rec.key.base) {
            return true;
        }
    }
    return false;
}

/** Uploads guest pixels that a transfer wrote into target pages, stretched to the scale of the
 *  target. The device stretches evenly. At some scales that would move a pixel off its own center,
 *  so the bridge then places every pixel itself, and a read gives back what was written. A transfer
 * past the end of a row lands in pages the target does not show, so it is counted as an alias. */
void Bridge::written(int, uint32_t bp, uint32_t bw, sys::Rect rect,
                     std::span<const uint32_t> rgba) {
    int offset = 0;
    TargetRec *rec = owner(bp, offset);
    if (!rec) {
        return;
    }
    if (rect.w <= 0 || rect.h <= 0 || rgba.size() < size_t(rect.w) * size_t(rect.h)) {
        throw std::invalid_argument("A target upload names no pixels");
    }
    const int top = rect.y + offset;
    const bool misplaced = bw != rec->key.width || rect.x < 0 || top < 0;
    const bool too_wide = rect.x + rect.w > int(rec->key.width) * kPixelsPerFbw;
    if (misplaced || too_wide || top + rect.h > kGsSpanPixels) {
        ++counters.unsupported_alias;
        return;
    }
    ensure_rows(*rec, top + rect.h);
    const Span across = span_of(scale_, rect.x, rect.w, rec->size.w);
    const Span down = span_of(scale_, top, rect.h, rec->size.h);
    const sys::Rect placed{across.first, down.first, across.count, down.count};
    flush_pass();
    rec->recording.stop(); // a redraw would lose these pixels
    centers_of(scale_, rect.x, rect.w, across, columns_);
    centers_of(scale_, top, rect.h, down, rows_);
    if (stretch_keeps(columns_, across) && stretch_keeps(rows_, down)) {
        list_.upload_target(rec->name, placed, {rect.w, rect.h},
                            rgba.first(size_t(rect.w) * size_t(rect.h)));
    } else {
        owners_of(scale_, rect.x, rect.w, across, columns_);
        owners_of(scale_, top, rect.h, down, rows_);
        pick(rgba, size_t(rect.w), columns_, rows_, placed_);
        list_.upload_target(rec->name, placed, {placed.w, placed.h}, placed_);
    }
    ++rec->version;
    ++counters.target_uploads;
}

/** Reads target pages back for the guest, blocking until the device thread served the command. */
std::vector<uint32_t> Bridge::needed(int, uint32_t bp, uint32_t bw, sys::Rect rect) {
    int offset = 0;
    TargetRec *rec = owner(bp, offset);
    if (!rec) {
        return {};
    }
    if (rect.w <= 0 || rect.h <= 0) {
        throw std::invalid_argument("A target readback names no pixels");
    }
    const int top = rect.y + offset;
    // A guest read at another width or past the rows the GPU holds is an alias the target cannot
    // answer. It is counted, and local memory keeps what it has.
    const bool misplaced = bw != rec->key.width || rect.x < 0 || top < 0;
    const bool too_wide = rect.x + rect.w > int(rec->key.width) * kPixelsPerFbw;
    if (misplaced || too_wide || top + rect.h > rec->rows) {
        ++counters.unsupported_alias;
        return {};
    }
    const Span across = span_of(scale_, rect.x, rect.w, rec->size.w);
    const Span down = span_of(scale_, top, rect.h, rec->size.h);
    flush_list();
    std::vector<uint32_t> pixels =
        sys::gpu_readback(rec->name, {across.first, down.first, across.count, down.count});
    ++counters.readbacks;
    if (scale_.num == scale_.den) {
        return pixels;
    }
    centers_of(scale_, rect.x, rect.w, across, columns_);
    centers_of(scale_, top, rect.h, down, rows_);
    std::vector<uint32_t> guest; // the caller keeps it
    pick(pixels, size_t(across.count), columns_, rows_, guest);
    return guest;
}

/** Ends the field: names the display target and hands the recorded list to the device queue. */
bool Bridge::present(const GsDisplay &display, sys::GpuDisplay &out) {
    const bool placed = display.x >= 0 && display.y >= 0 && display.width > 0;
    const bool sized =
        display.height > 0 && display.width <= kGsSpanPixels && display.height <= kGsSpanPixels;
    const bool in_span = placed && sized && display.fbw > 0;
    if (!in_span) {
        return false;
    }
    sync();
    const GsTarget shown{display.psm,
                         kPsmZ32,
                         display.fbp,
                         display.fbw,
                         0,
                         0,
                         true,
                         0,
                         display.x + display.width - 1,
                         0,
                         display.y + display.height - 1};
    TargetRec &rec = target(shown, shown.sx1 + 1, shown.sy1 + 1);
    fields_ = display.fields;
    out = {};
    out.target = rec.name;
    out.rows = display.height;
    out.source = display_source(display, scale_);
    // A display wider than its buffer reads on into the next row. The target ends there.
    out.source.x = std::min(out.source.x, rec.size.w - 1);
    out.source.w = std::min(out.source.w, rec.size.w - out.source.x);
    out.source.y = std::min(out.source.y, rec.size.h - 1);
    out.source.h = std::min(out.source.h, rec.size.h - out.source.y);
    out.target_width = rec.size.w;
    out.parity = display.parity & kParityMask;
    out.field = ++field_;
    const uint32_t other = shown_[size_t(out.parity ^ 1)];
    const bool woven = display.fields && !scale_.above(kWovenScale);
    out.other_field = woven ? pair_fields(rec, other) : MOTECH_GPU_NO_NAME;
    shown_[size_t(out.parity)] = rec.name;
    age_retired();
    flush_list();
    out.view_tick = keep_frame(out, rec);
    shown_fbw_ = display.fbw;
    shown_size_ = {display.x + display.width, display.y + display.height};
    return true;
}

/** Gives the target of the other field the size of this one and returns its name. No name for a
 *  target that is this one, that is gone or that has other rows of pixels. */
uint32_t Bridge::pair_fields(TargetRec &rec, uint32_t other) {
    TargetRec *found = named(other);
    if (!found || found == &rec || found->key.width != rec.key.width) {
        return MOTECH_GPU_NO_NAME;
    }
    const int rows = std::max(rec.rows, found->rows);
    grow(rec, rows);
    grow(*found, rows);
    return other;
}

/** Destroys every object on the device and forgets the counters. */
void Bridge::reset() {
    drop_textures();
    for (const auto &entry : copies_) {
        list_.destroy_texture(entry.second.name);
    }
    copies_.clear();
    for (const auto &entry : targets_) {
        if (entry.second.depth_view != MOTECH_GPU_NO_NAME) {
            list_.destroy_target(entry.second.depth_view);
        }
        const uint32_t name = entry.second.name;
        if (name == shown_[0] || name == shown_[1]) {
            // A field named this target and may still wait for the host to show it, so the target
            // outlives the reset by a few fields.
            retired_.push_back({name, kRetiredPresents});
            continue;
        }
        list_.destroy_target(name);
    }
    targets_.clear();
    for (RedrawTarget &redrawn : redrawn_) {
        if (redrawn.name != MOTECH_GPU_NO_NAME) {
            retired_.push_back({redrawn.name, kRetiredPresents});
        }
        redrawn = {};
    }
    pending_.clear();
    world_.reset();
    drop_depth_objects();
    flush_list();
    counters = {};
    plans_ = {};
    next_plan_ = 0;
    shown_ = {};
    shown_fbw_ = 0;
    shown_size_ = {0, 0};
    reserved_ = {0, 0};
    fields_ = false;
}

/** Counts one field against every target a reset retired and destroys the ones that are due. */
void Bridge::age_retired() {
    for (RetiredTarget &retired : retired_) {
        --retired.presents;
        if (retired.presents == 0) {
            list_.destroy_target(retired.name);
        }
    }
    std::erase_if(retired_, [](const RetiredTarget &r) { return r.presents == 0; });
}
} // namespace bridge

/** Hands the scale to the raster thread, which takes it over at its next draw. */
void gs_gpu_set_scale(sys::Scale scale) {
    if (scale.num <= 0 || scale.den <= 0) {
        throw std::out_of_range("A Render Scale is above zero");
    }
    // In lowest terms, so two ways to write one scale never resize a target.
    const int common = std::gcd(scale.num, scale.den);
    scale = {scale.num / common, scale.den / common};
    bridge::instance().wanted_scale.store(bridge::pack_scale(scale), std::memory_order_release);
}

/** Hands the 2D placing to the raster thread, which takes it over at its next pass. */
void gs_gpu_set_layout(float squeeze, bool corners, float safe_percent) {
    if (!(squeeze > 0.0f && squeeze <= 1.0f)) {
        throw std::out_of_range("A 2D draw keeps some of its width and no more than all of it");
    }
    bridge::instance().squeeze.store(squeeze, std::memory_order_release);
    MoTechNormInsets insets{};
    if (motech_viewport_safe_insets(safe_percent, &insets) != MOTECH_OK) {
        throw std::out_of_range("A safe zone is from 0 to 15 percent");
    }
    bridge::instance().anchor_sides.store(corners, std::memory_order_release);
    bridge::instance().safe_share.store(insets.left, std::memory_order_release);
}

/** Records one primitive. */
void gs_gpu_draw(const GsDraw &draw) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    b.draw(draw);
}

/** Records a native draw. */
void gs_gpu_native_draw(uint64_t id, const GsTarget &target, const GsPixelState &) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    b.native(id, target);
}

/** Says whether a live target owns the pages. */
bool gs_gpu_target_covers(int psm, uint32_t bp, uint32_t bw, sys::Size size) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    return b.covers(psm, bp, bw, size);
}

/** Uploads pixels the guest wrote into target pages. */
void gs_gpu_vram_written(int psm, uint32_t bp, uint32_t bw, sys::Rect rect,
                         std::span<const uint32_t> rgba) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    b.written(psm, bp, bw, rect, rgba);
}

/** Reads target pages back for the guest. */
std::vector<uint32_t> gs_gpu_vram_needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    return b.needed(psm, bp, bw, rect);
}

/** Reads a depth buffer back for the guest. */
std::vector<uint16_t> gs_gpu_depth_needed(int psm, uint32_t bp, uint32_t bw, sys::Rect rect) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    return b.depth_needed(psm, bp, bw, rect);
}

/** Ends the field. */
bool gs_gpu_present(const GsDisplay &display, sys::GpuDisplay &out) {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    return b.present(display, out);
}

/** Drops every target and texture. */
void gs_gpu_reset() {
    auto &b = bridge::instance();
    const std::lock_guard guard(b.lock);
    b.reset();
}

/** Reads the counters. */
const GsGpuCounters &gs_gpu_counters() {
    return bridge::instance().counters;
}

/** Prints the counters in the lines of the GS report. */
void gs_gpu_report(std::FILE *out) {
    const GsGpuCounters &c = bridge::instance().counters;
    using U = unsigned long long;
    dfs_write_text(out,
                   "gs gpu: draws %llu (sprites %llu, triangles %llu, lines %llu) native %llu "
                   "clears %llu passes %llu lists %llu redraws %llu\n",
                   U(c.draws), U(c.sprites), U(c.triangles), U(c.points_lines), U(c.native_draws),
                   U(c.clears), U(c.passes), U(c.lists), U(c.redraws));
    const sys::GpuCounters device = sys::gpu_counters();
    dfs_write_text(out,
                   "gs gpu: draw calls %llu vertices %llu state changes %llu plan hits %llu "
                   "plan misses %llu\n",
                   U(device.draw_calls), U(device.vertices), U(device.state_changes),
                   U(c.plan_hits), U(c.plan_misses));
    dfs_write_text(out,
                   "gs gpu: uploads %llu (%llu bytes) target uploads %llu copies %llu "
                   "readbacks %llu depth reads %llu bright %llu\n",
                   U(c.texture_uploads), U(c.texture_bytes), U(c.target_uploads),
                   U(c.target_copies), U(c.readbacks), U(c.depth_reads), U(c.bright));
    dfs_write_text(out,
                   "gs gpu: unsupported_blend=%llu unsupported_mask=%llu unsupported_date=%llu "
                   "unsupported_pabe=%llu unsupported_colclamp=%llu unsupported_alias=%llu "
                   "unsupported_texture=%llu\n",
                   U(c.unsupported_blend), U(c.unsupported_mask), U(c.unsupported_date),
                   U(c.unsupported_pabe), U(c.unsupported_colclamp), U(c.unsupported_alias),
                   U(c.unsupported_texture));
}
} // namespace dfs::renderer
