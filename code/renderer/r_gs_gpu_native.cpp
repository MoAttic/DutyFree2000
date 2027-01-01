// SPDX-License-Identifier: GPL-3.0-or-later
// Native quads and meshes on the GPU. The registry holds the draw by id, the guest packet names
// it, and the bridge records it into the target the context draws into, in packet order. The
// design space of a quad maps onto the scissor span, and a mesh goes to the device in clip space.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <cmath>
#include <numeric>

namespace dfs::renderer::bridge {
namespace {
/** The vertices of the two triangles of one quad. */
constexpr size_t kQuadVertices = 6;
/** The smallest clip w a vertex keeps, so the divide stays finite. */
constexpr float kMinClipW = 1e-6f;
/** The side of a matrix, and the length of a clip position and of an RGBA color. */
constexpr int kDim = 4;
/** The index of the w of a clip position and of the alpha of a color. */
constexpr int kLast = kDim - 1;
/** The corners of a triangle. */
constexpr int kCorners = 3;
/** The cells of a matrix. */
constexpr int kMatrixCells = kDim * kDim;
/** The first cell of the z row of a row major matrix, and of its translation row. */
constexpr int kZRow = 2 * kDim;
constexpr int kTranslationRow = (kDim - 1) * kDim;
/** The vertices a triangle holds while the near plane and the w plane clip it. */
constexpr int kClipCapacity = 2 * kDim;
/** The planes a mesh triangle is clipped against, the near plane first and the w plane second. */
constexpr int kNearPlane = 0, kWPlane = 1;

/** Where a device vertex sits, where it samples, and the color it takes. */
struct VertexSpec {
    float x, y, z, w, s, t;
    const float *color;
    float u2, v2;
};

/** Picks the units of a draw. */
Units units_for(bool textured, Blend blend) {
    if (textured) {
        return {1.0f, kUnitByte / kMaxByte};
    }
    return {kMaxByte / kUnitByte, blend == Blend::Opaque ? kMaxByte / kUnitByte : 1.0f};
}

/** Builds one device vertex from a position, a texture coordinate and a quad or mesh color. */
MoTechGpuVertex make_vertex(const VertexSpec &spec, const Units &units) {
    MoTechGpuVertex v{};
    v.x = spec.x;
    v.y = spec.y;
    v.z = spec.z;
    v.w = spec.w;
    v.s = spec.s;
    v.t = spec.t;
    v.q = 1.0f;
    v.r = spec.color[0] * units.rgb;
    v.g = spec.color[1] * units.rgb;
    v.b = spec.color[2] * units.rgb;
    v.a = spec.color[kLast] * units.alpha;
    v.u2 = spec.u2;
    v.v2 = spec.v2;
    return v;
}

/** Builds the pipeline a material and a target give a native draw. */
MoTechGpuPipeline native_pipeline(const NativeJob &job, sys::Rect scissor, MoTechGpuSpace space) {
    const MaterialDef &material = job.material;
    const GsTarget &gt = job.target;
    MoTechGpuPipeline p = base_pipeline(space, scissor);
    Unsupported ignored;
    p.color_mask = color_mask(gt, ignored);
    if (material.blend != Blend::Opaque) {
        p.blend.enabled = 1;
        const bool whole = material.blend == Blend::Add && material.cutout;
        p.blend.source = whole ? MOTECH_GPU_FACTOR_ONE : MOTECH_GPU_FACTOR_SOURCE_ALPHA;
        p.blend.destination = material.blend == Blend::Alpha
                                  ? MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA
                                  : MOTECH_GPU_FACTOR_ONE;
        p.alpha_test = 1;
        p.alpha_compare = MOTECH_GPU_COMPARE_GREATER;
        p.color_mask &= ~kMaskAlpha;
    } else if (material.cutout) {
        p.alpha_test = 1;
        p.alpha_compare = MOTECH_GPU_COMPARE_GREATER;
    }
    if (space == MOTECH_GPU_SPACE_CLIP && material.depth_test) {
        p.depth_test = 1;
        p.depth_compare = MOTECH_GPU_COMPARE_GREATER_EQUAL;
    }
    p.depth_write = material.depth_write && !gt.zmsk;
    if (job.samplers.texture) {
        p.textured = 1;
        p.sampler = *job.samplers.texture;
    }
    if (job.samplers.lightmap) {
        p.lightmapped = 1;
        p.lightmap = *job.samplers.lightmap;
    }
    return p;
}

/** Multiplies two row major matrices of row vectors. */
void multiply(const float *a, const float *b, float *out) {
    for (int row = 0; row < kDim; ++row) {
        for (int col = 0; col < kDim; ++col) {
            float sum = 0;
            for (int k = 0; k < kDim; ++k) {
                sum += a[row * kDim + k] * b[k * kDim + col];
            }
            out[row * kDim + col] = sum;
        }
    }
}

/** A mesh vertex after the matrices: clip position and its attributes. */
struct ClipVertex {
    float p[kDim];
    float u, v, color[kDim];
    float u2, v2;
};

/** Moves a vertex into clip space. */
ClipVertex to_clip(const float *m, const Vertex &v) {
    ClipVertex c{};
    for (int j = 0; j < kDim; ++j) {
        c.p[j] = v.x * m[j] + v.y * m[kDim + j] + v.z * m[kZRow + j] + m[kTranslationRow + j];
    }
    c.u = v.u;
    c.v = v.v;
    c.color[0] = v.r;
    c.color[1] = v.g;
    c.color[2] = v.b;
    c.color[kLast] = v.a;
    c.u2 = v.u2;
    c.v2 = v.v2;
    return c;
}

/** Blends two clip vertices at a fraction along the edge. */
ClipVertex mix_clip(const ClipVertex &a, const ClipVertex &b, float t) {
    ClipVertex c{};
    for (int i = 0; i < kDim; ++i) {
        c.p[i] = a.p[i] + (b.p[i] - a.p[i]) * t;
        c.color[i] = a.color[i] + (b.color[i] - a.color[i]) * t;
    }
    c.u = a.u + (b.u - a.u) * t;
    c.v = a.v + (b.v - a.v) * t;
    c.u2 = a.u2 + (b.u2 - a.u2) * t;
    c.v2 = a.v2 + (b.v2 - a.v2) * t;
    return c;
}

/** Reads how far a vertex is inside a plane. Plane zero is the near plane and one keeps w
 *  positive. */
float plane_distance(int plane, const ClipVertex &c) {
    return plane == kNearPlane ? c.p[2] : c.p[kLast] - kMinClipW;
}

/** Clips a polygon against one plane, Sutherland Hodgman. The output holds at most n plus one. */
int clip_plane(int plane, const ClipVertex *in, int n, ClipVertex *out) {
    int count = 0;
    for (int i = 0; i < n; ++i) {
        const ClipVertex &a = in[i], &b = in[(i + 1) % n];
        const float da = plane_distance(plane, a), db = plane_distance(plane, b);
        if (da >= 0) {
            out[count++] = a;
        }
        if ((da >= 0) != (db >= 0)) {
            out[count++] = mix_clip(a, b, da / (da - db));
        }
    }
    return count;
}

/** Says whether a triangle in clip space faces the viewer, counter clockwise with y up. */
bool faces_front(const ClipVertex &a, const ClipVertex &b, const ClipVertex &c, bool &degenerate) {
    const float ax = a.p[0] / a.p[kLast], ay = a.p[1] / a.p[kLast];
    const float area = (b.p[0] / b.p[kLast] - ax) * (c.p[1] / c.p[kLast] - ay) -
                       (c.p[0] / c.p[kLast] - ax) * (b.p[1] / b.p[kLast] - ay);
    degenerate = !std::isfinite(area) || area == 0;
    return area > 0;
}

/** Works out the map from the clip volume to the scissor span, in GS pixels of the target. */
SpanMap span_map(const GsTarget &gt, float target_w, float target_h) {
    const float span_w = float(gt.sx1 - gt.sx0 + 1), span_h = float(gt.sy1 - gt.sy0 + 1);
    return {span_w / target_w, (2.0f * float(gt.sx0) + span_w) / target_w - 1.0f, span_h / target_h,
            1.0f - (2.0f * float(gt.sy0) + span_h) / target_h};
}

/** The map that stores what the guest stores for the same point, in a depth buffer of a format. The
 *  device stores 1 - z / w. */
DepthMap depth_map(const std::optional<GuestDepth> &guest, int zpsm) {
    if (!guest) {
        return {};
    }
    const float largest = float(depth_max(zpsm));
    return {1.0f - guest->near_z / largest, guest->span / largest};
}

/** Appends the triangles of a clipped polygon of n corners, culled by the material. */
void emit_polygon(const ClipVertex *poly, int n, const PolygonFrame &frame,
                  std::vector<MoTechGpuVertex> &out) {
    const SpanMap &map = frame.map;
    for (int k = 1; k + 1 < n; ++k) {
        const ClipVertex *tri[kCorners] = {&poly[0], &poly[k], &poly[k + 1]};
        bool degenerate = false;
        const bool front = faces_front(*tri[0], *tri[1], *tri[2], degenerate);
        const bool culled_back = frame.cull == Cull::Back && !front;
        const bool culled_front = frame.cull == Cull::Front && front;
        const bool culled = culled_back || culled_front;
        if (degenerate || culled) {
            continue;
        }
        for (const ClipVertex *c : tri) {
            const VertexSpec spec{map.ax * c->p[0] + map.bx * c->p[kLast],
                                  map.ay * c->p[1] + map.by * c->p[kLast],
                                  frame.depth.w_share * c->p[kLast] + frame.depth.z_share * c->p[2],
                                  c->p[kLast],
                                  c->u,
                                  c->v,
                                  c->color,
                                  c->u2,
                                  c->v2};
            out.push_back(make_vertex(spec, frame.units));
        }
    }
}

/** What a quad needs besides itself to become triangles. */
struct QuadFrame {
    const NativeDraw &native;
    const GsTarget &target;
    const Texture *texture;
    float scale;
    Units units;
};

/** Places one quad of the design space on the scissor span and appends its two triangles in target
 *  pixels. A quad with no area adds nothing. */
void append_quad(const Quad &q, const QuadFrame &f, std::vector<MoTechGpuVertex> &out) {
    const GsTarget &gt = f.target;
    const float span_w = float(gt.sx1 - gt.sx0 + 1), span_h = float(gt.sy1 - gt.sy0 + 1);
    const float sx = span_w / f.native.ref_width, sy = span_h / f.native.ref_height;
    const float fx0 = float(gt.sx0) + q.x * sx, fy0 = float(gt.sy0) + q.y * sy;
    const float fx1 = fx0 + q.width * sx, fy1 = fy0 + q.height * sy;
    const float lo_x = std::min(fx0, fx1), hi_x = std::max(fx0, fx1);
    const float lo_y = std::min(fy0, fy1), hi_y = std::max(fy0, fy1);
    if (!(hi_x > lo_x) || !(hi_y > lo_y)) {
        return;
    }
    const Texture *tex = f.texture;
    const float texture_w = tex ? float(tex->width) : 0.0f;
    const float texture_h = tex ? float(tex->height) : 0.0f;
    const float src_w = q.src_width != 0 ? q.src_width : texture_w;
    const float src_h = q.src_height != 0 ? q.src_height : texture_h;
    const bool flip_x = q.width < 0, flip_y = q.height < 0;
    const float u0 = q.src_x + (flip_x ? src_w : 0.0f);
    const float u1 = q.src_x + (flip_x ? 0.0f : src_w);
    const float v0 = q.src_y + (flip_y ? src_h : 0.0f);
    const float v1 = q.src_y + (flip_y ? 0.0f : src_h);
    const float iw = tex ? 1.0f / float(tex->width) : 0.0f;
    const float ih = tex ? 1.0f / float(tex->height) : 0.0f;
    auto at = [&](float x, float y, float u, float v) {
        const VertexSpec spec{x * f.scale, y * f.scale, 1.0f, 1.0f, u * iw,
                              v * ih,      q.color,     0.0f, 0.0f};
        return make_vertex(spec, f.units);
    };
    const MoTechGpuVertex tl = at(lo_x, lo_y, u0, v0), tr = at(hi_x, lo_y, u1, v0);
    const MoTechGpuVertex bl = at(lo_x, hi_y, u0, v1), br = at(hi_x, hi_y, u1, v1);
    out.insert(out.end(), {tl, tr, bl, tr, br, bl});
}
} // namespace

/** See the header: the span of the scissor, raised for the other field. */
SpanMap field_map(const GsTarget &gt, float target_w, float target_h, bool lowered) {
    SpanMap map = span_map(gt, target_w, target_h);
    if (gt.half_row && !lowered) {
        map.by += 1.0f / target_h;
    }
    return map;
}

/** Records the quads of a native draw as triangles in target space. */
void Bridge::native_quads(TargetRec &rec, const NativeJob &job, const NativeDraw &nd) {
    const GsTarget &gt = job.target;
    const MaterialDef &material = job.material;
    const Texture *tex = job.samplers.texture ? texture(material.texture) : nullptr;
    const QuadFrame frame{nd, gt, tex, scale_.factor(), units_for(tex != nullptr, material.blend)};
    vertices_.clear();
    vertices_.reserve(nd.quads.size() * kQuadVertices);
    for (const Quad &q : nd.quads) {
        append_quad(q, frame, vertices_);
    }
    if (vertices_.empty()) {
        return;
    }
    const MoTechGpuPipeline pipeline =
        native_pipeline(job, scissor_rect(gt, scale_), MOTECH_GPU_SPACE_TARGET);
    begin_pass(rec);
    const uint32_t first = add_vertices(vertices_);
    add_draw(pipeline, first, uint32_t(vertices_.size()));
}

namespace {
/** Corner i of a mesh, in index order when it has indices, in the tint of the draw. */
Vertex mesh_vertex(const MeshDraw &md, const Mesh &geometry, size_t i) {
    const size_t at = geometry.indices.empty() ? i : geometry.indices[i];
    Vertex v = geometry.vertices[at];
    v.r *= md.tint[0];
    v.g *= md.tint[1];
    v.b *= md.tint[2];
    v.a *= md.tint[kLast];
    return v;
}
} // namespace

/** See the header: near plane first, then the w plane, then the culling. */
void append_mesh(const MeshDraw &draw, const Mesh &geometry, const float *view_projection,
                 const PolygonFrame &frame, std::vector<MoTechGpuVertex> &out) {
    float matrix[kMatrixCells];
    multiply(draw.model, view_projection, matrix);
    const size_t whole =
        geometry.indices.empty() ? geometry.vertices.size() : geometry.indices.size();
    const size_t end = draw.index_count == 0 ? whole : size_t{draw.first_index} + draw.index_count;
    auto vertex = [&](size_t i) { return mesh_vertex(draw, geometry, i); };
    for (size_t i = draw.first_index; i + kCorners - 1 < end; i += kCorners) {
        ClipVertex a[kClipCapacity] = {to_clip(matrix, vertex(i)), to_clip(matrix, vertex(i + 1)),
                                       to_clip(matrix, vertex(i + 2))};
        ClipVertex b[kClipCapacity];
        int n = clip_plane(kNearPlane, a, kCorners, b);
        if (n >= kCorners) {
            n = clip_plane(kWPlane, b, n, a);
        }
        if (n >= kCorners) {
            emit_polygon(a, n, frame, out);
        }
    }
}

/** See the header. */
std::pair<uint32_t, uint32_t> index_range(const MeshDraw &draw, const Mesh &geometry) {
    if (draw.index_count != 0) {
        return {draw.first_index, draw.index_count};
    }
    const size_t all =
        geometry.indices.empty() ? geometry.vertices.size() : geometry.indices.size();
    return {0, uint32_t(all)};
}

/** See the header. A column of the row vector matrix is one clip component. */
MoTechGpuPlacement placement_of(const MeshDraw &draw, const float *view_projection,
                                const PolygonFrame &frame, uint32_t mesh) {
    float m[kMatrixCells];
    multiply(draw.model, view_projection, m);
    MoTechGpuPlacement out{};
    out.mesh = mesh;
    for (size_t cell = 0; cell < kMatrixCells; cell += kDim) {
        const float *from = m + cell;
        float *to = out.to_clip + cell;
        const float w = from[kLast];
        to[0] = frame.map.ax * from[0] + frame.map.bx * w;
        to[1] = frame.map.ay * from[1] + frame.map.by * w;
        to[2] = frame.depth.z_share * from[2] + frame.depth.w_share * w;
        to[kLast] = w;
    }
    for (int channel = 0; channel < kLast; ++channel) {
        out.color[channel] = draw.tint[size_t(channel)] * frame.units.rgb;
    }
    out.color[kLast] = draw.tint[kLast] * frame.units.alpha;
    return out;
}

/** See the header. */
bool placeable(const MoTechGpuPlacement &placement) {
    const auto finite = [](float value) { return std::isfinite(value); };
    return std::all_of(std::begin(placement.to_clip), std::end(placement.to_clip), finite) &&
           std::all_of(std::begin(placement.color), std::end(placement.color), finite);
}

/** Uploads a mesh the first time a resident draw names it. */
uint32_t Bridge::mesh_of(MeshHandle handle, const Mesh &geometry) {
    const auto [at, added] = mesh_names_.try_emplace(handle, MOTECH_GPU_NO_NAME);
    if (!added) {
        return at->second;
    }
    std::vector<MoTechGpuVertex> points;
    points.reserve(geometry.vertices.size());
    constexpr Units kAsRegistered{1.0f, 1.0f};
    for (const Vertex &v : geometry.vertices) {
        const float color[kDim] = {v.r, v.g, v.b, v.a};
        points.push_back(
            make_vertex({v.x, v.y, v.z, 1.0f, v.u, v.v, color, v.u2, v.v2}, kAsRegistered));
    }
    std::vector<uint32_t> indices = geometry.indices;
    if (indices.empty()) {
        indices.resize(points.size());
        std::iota(indices.begin(), indices.end(), 0u);
    }
    at->second = next_name_++;
    list_.create_mesh(at->second, points, indices);
    return at->second;
}

/** Adds the draw of a resident mesh to the open pass. No vertex of it is streamed. A matrix that is
 *  not finite draws nothing, as for a mesh that is placed here. */
void Bridge::add_resident(const MoTechGpuPipeline &pipeline, const MeshSource &source,
                          const PolygonFrame &frame, const Mesh &geometry) {
    const MeshDraw &md = source.draw();
    const auto placement = std::make_shared<const MoTechGpuPlacement>(
        placement_of(md, md.view_projection, frame, mesh_of(md.mesh, geometry)));
    if (!placeable(*placement)) {
        return;
    }
    const auto [first, count] = index_range(md, geometry);
    MoTechGpuPipeline placed = pipeline;
    placed.placement = placement.get();
    add_draw(placed, first, count);
    pass_.placements.push_back(placement);
    pass_.residents.push_back({placement.get(), &geometry, source, frame});
}

/** Records a native mesh in clip space, clipped at the near plane and culled by the material, or a
 *  resident one by its placement. It is a world draw, so the 2D draws over it are placed as over
 *  one of the guest, and the depth it writes is the depth the guest reads. A mesh that knows its
 *  tick is noted for a later view, even when this one does not see it. */
void Bridge::native_mesh(TargetRec &rec, const NativeJob &job, const MeshSource &source,
                         const Mesh &geometry) {
    const MeshDraw &md = source.draw();
    const GsTarget &gt = job.target;
    const MaterialDef &material = job.material;
    const SpanMap map = field_map(gt, float(rec.key.width) * float(kPixelsPerFbw), float(rec.rows),
                                  fields_ && scale_.above(kWovenScale));
    const PolygonFrame frame{md.cull, map, depth_map(md.guest_depth, gt.zpsm),
                             units_for(job.samplers.texture.has_value(), material.blend)};
    vertices_.clear();
    if (!md.resident) {
        append_mesh(md, geometry, md.view_projection, frame, vertices_);
    }
    const bool drawn = md.resident || !vertices_.empty();
    if (!drawn && !md.tick_view) {
        return;
    }
    const MoTechGpuPipeline pipeline =
        native_pipeline(job, scissor_rect(gt, scale_), MOTECH_GPU_SPACE_CLIP);
    begin_pass(rec);
    rec.world_until = field_ + kWorldFields;
    if (md.tick_view) {
        if (!replaces(pipeline)) {
            settle(); // as add_draw does, so the place of the mesh is final
        }
        note_mesh({source, frame, pipeline, drawn});
    }
    if (!drawn) {
        return;
    }
    if (md.resident) {
        add_resident(pipeline, source, frame, geometry);
    } else {
        const uint32_t first = add_vertices(vertices_);
        add_draw(pipeline, first, uint32_t(vertices_.size()));
    }
    if (pipeline.depth_test || pipeline.depth_write) {
        rec.depth_base = gt.zbp;
        rec.depth_psm = gt.zpsm;
        if (pipeline.depth_write) {
            rec.depth_tick = ++depth_clock_;
        }
    }
}

/** Uploads the textures of a material and names how each is sampled. */
NativeSamplers Bridge::samplers_of(const MaterialDef &material) {
    const auto sampled = [this](TextureHandle handle, bool linear) {
        std::array<TextureHandle, kMaxLevels> levels;
        levels.fill(kNoTexture);
        levels[0] = handle;
        MoTechGpuSampler sampler = base_sampler(texture_of(levels, 1).name);
        sampler.linear = linear;
        return sampler;
    };
    const auto wrap_of = [](Wrap wrap) {
        return wrap == Wrap::Repeat ? MOTECH_GPU_WRAP_REPEAT : MOTECH_GPU_WRAP_CLAMP;
    };
    NativeSamplers out;
    if (material.texture != kNoTexture) {
        out.texture = sampled(material.texture, material.filter == Filter::Linear);
        out.texture->wrap_u = wrap_of(material.wrap);
        out.texture->wrap_v = wrap_of(material.wrap_v.value_or(material.wrap));
    }
    if (material.lightmap != kNoTexture) {
        out.lightmap = sampled(material.lightmap, true);
        out.lightmap->wrap_u = out.lightmap->wrap_v = MOTECH_GPU_WRAP_CLAMP;
        out.lightmap->alpha_from_texture = 0;
    }
    return out;
}

/** Records the draw of a registered id into the current target. A released id draws nothing. */
void Bridge::native(uint64_t id, const GsTarget &gt) {
    const std::shared_ptr<const NativeDraw> nd = renderer::share_draw(id);
    if (!nd) {
        return;
    }
    if (nd->kind == DrawKind::Mark) {
        world_ = nd->world ? nd : nullptr;
        return;
    }
    sync();
    TargetRec &rec = target(gt, gt.sx1 + 1, gt.sy1 + 1);
    const sys::Rect scissor = scissor_rect(gt, scale_);
    if (scissor.w <= 0 || scissor.h <= 0) {
        return;
    }
    ++counters.native_draws;
    ++rec.version;
    if (nd->kind == DrawKind::Quads) {
        if (const MaterialDef *material = renderer::material(nd->material)) {
            const NativeSamplers samplers = samplers_of(*material);
            native_quads(rec, {gt, *material, samplers}, *nd);
        }
        return;
    }
    for (size_t i = 0; i < nd->meshes.size(); ++i) {
        const MeshDraw &md = nd->meshes[i];
        const MaterialDef *material = renderer::material(md.material);
        const Mesh *geometry = renderer::mesh(md.mesh);
        if (material && geometry) {
            const NativeSamplers samplers = samplers_of(*material);
            native_mesh(rec, {gt, *material, samplers}, {nd, i}, *geometry);
        }
    }
}
} // namespace dfs::renderer::bridge
