// SPDX-License-Identifier: GPL-3.0-or-later
// Native quads and meshes on the GPU. The registry holds the draw by id, the guest packet names
// it, and the bridge records it into the target the context draws into, in packet order. The
// design space of a quad maps onto the scissor span, and a mesh goes to the device in clip space.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <cmath>

namespace dfs::renderer::bridge {
namespace {
/** The guest units a color channel and the alpha take for one draw. A textured draw modulates, so
 *  its color is the quad color as it is. Its alpha multiplies a texel byte that counts to 255, so
 *  it is brought down to the unit where 128 is one. An untextured draw writes the color as bytes.
 */
struct Units {
    float rgb, alpha;
};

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
    return v;
}

/** Builds the pipeline a material and a target give a native draw. */
MoTechGpuPipeline native_pipeline(const MaterialDef &material, const GsTarget &gt,
                                  sys::Rect scissor, const MoTechGpuSampler *sampler,
                                  MoTechGpuSpace space) {
    MoTechGpuPipeline p = base_pipeline(space, scissor);
    Unsupported ignored;
    p.color_mask = color_mask(gt, ignored);
    if (material.blend != Blend::Opaque) {
        p.blend.enabled = 1;
        p.blend.source = MOTECH_GPU_FACTOR_SOURCE_ALPHA;
        p.blend.destination = material.blend == Blend::Alpha
                                  ? MOTECH_GPU_FACTOR_ONE_MINUS_SOURCE_ALPHA
                                  : MOTECH_GPU_FACTOR_ONE;
        p.alpha_test = 1;
        p.alpha_compare = MOTECH_GPU_COMPARE_GREATER;
        p.color_mask &= ~kMaskAlpha;
    }
    if (space == MOTECH_GPU_SPACE_CLIP && material.depth_test) {
        p.depth_test = 1;
        p.depth_compare = MOTECH_GPU_COMPARE_GREATER_EQUAL;
    }
    p.depth_write = material.depth_write && !gt.zmsk;
    if (sampler) {
        p.textured = 1;
        p.sampler = *sampler;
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

/** How a clip space vertex lands inside the scissor span of the target. */
struct SpanMap {
    float ax, bx, ay, by;
};

/** Works out the map from the clip volume to the scissor span, in GS pixels of the target. */
SpanMap span_map(const GsTarget &gt, float target_w, float target_h) {
    const float span_w = float(gt.sx1 - gt.sx0 + 1), span_h = float(gt.sy1 - gt.sy0 + 1);
    return {span_w / target_w, (2.0f * float(gt.sx0) + span_w) / target_w - 1.0f, span_h / target_h,
            1.0f - (2.0f * float(gt.sy0) + span_h) / target_h};
}

/** How a clipped polygon becomes triangles: the culling, the span map and the color units. */
struct PolygonFrame {
    Cull cull;
    SpanMap map;
    Units units;
};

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
                                  c->p[2],
                                  c->p[kLast],
                                  c->u,
                                  c->v,
                                  c->color};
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
        const VertexSpec spec{x * f.scale, y * f.scale, 1.0f, 1.0f, u * iw, v * ih, q.color};
        return make_vertex(spec, f.units);
    };
    const MoTechGpuVertex tl = at(lo_x, lo_y, u0, v0), tr = at(hi_x, lo_y, u1, v0);
    const MoTechGpuVertex bl = at(lo_x, hi_y, u0, v1), br = at(hi_x, hi_y, u1, v1);
    out.insert(out.end(), {tl, tr, bl, tr, br, bl});
}
} // namespace

/** Records the quads of a native draw as triangles in target space. */
void Bridge::native_quads(TargetRec &rec, const NativeJob &job) {
    const GsTarget &gt = job.target;
    const MaterialDef &material = job.material;
    const MoTechGpuSampler *sampler = job.sampler;
    const Texture *tex = sampler ? texture(material.texture) : nullptr;
    const QuadFrame frame{job.draw, gt, tex, scale_.factor(),
                          units_for(tex != nullptr, material.blend)};
    vertices_.clear();
    vertices_.reserve(job.draw.quads.size() * kQuadVertices);
    for (const Quad &q : job.draw.quads) {
        append_quad(q, frame, vertices_);
    }
    if (vertices_.empty()) {
        return;
    }
    const MoTechGpuPipeline pipeline =
        native_pipeline(material, gt, scissor_rect(gt, scale_), sampler, MOTECH_GPU_SPACE_TARGET);
    begin_pass(rec);
    const uint32_t first = add_vertices(vertices_);
    add_draw(pipeline, first, uint32_t(vertices_.size()));
}

/** Records a native mesh in clip space, clipped at the near plane and culled by the material. */
void Bridge::native_mesh(TargetRec &rec, const NativeJob &job, const Mesh &geometry) {
    const GsTarget &gt = job.target;
    const MaterialDef &material = job.material;
    const MoTechGpuSampler *sampler = job.sampler;
    const NativeDraw &nd = job.draw;
    float matrix[kMatrixCells];
    multiply(nd.mesh.model, nd.mesh.view_projection, matrix);
    const PolygonFrame frame{
        nd.mesh.cull, span_map(gt, float(rec.key.width) * float(kPixelsPerFbw), float(rec.rows)),
        units_for(sampler != nullptr, material.blend)};
    const size_t count =
        geometry.indices.empty() ? geometry.vertices.size() : geometry.indices.size();
    auto vertex = [&](size_t i) {
        const size_t at = geometry.indices.empty() ? i : geometry.indices[i];
        Vertex v = geometry.vertices[at];
        if (!nd.mesh.colors.empty()) {
            v.r = nd.mesh.colors[at][0];
            v.g = nd.mesh.colors[at][1];
            v.b = nd.mesh.colors[at][2];
        }
        return v;
    };
    vertices_.clear();
    for (size_t i = 0; i + kCorners - 1 < count; i += kCorners) {
        ClipVertex a[kClipCapacity] = {to_clip(matrix, vertex(i)), to_clip(matrix, vertex(i + 1)),
                                       to_clip(matrix, vertex(i + 2))};
        ClipVertex b[kClipCapacity];
        int n = clip_plane(kNearPlane, a, kCorners, b);
        if (n >= kCorners) {
            n = clip_plane(kWPlane, b, n, a);
        }
        if (n >= kCorners) {
            emit_polygon(a, n, frame, vertices_);
        }
    }
    if (vertices_.empty()) {
        return;
    }
    const MoTechGpuPipeline pipeline =
        native_pipeline(material, gt, scissor_rect(gt, scale_), sampler, MOTECH_GPU_SPACE_CLIP);
    begin_pass(rec);
    const uint32_t first = add_vertices(vertices_);
    add_draw(pipeline, first, uint32_t(vertices_.size()));
}

/** Records the draw of a registered id into the current target. A released id draws nothing. */
void Bridge::native(uint64_t id, const GsTarget &gt) {
    const NativeDraw *nd = renderer::draw(id);
    const MaterialDef *material = nd ? renderer::material(nd->material) : nullptr;
    const bool is_mesh = nd && nd->kind == DrawKind::Mesh;
    const Mesh *geometry = is_mesh ? renderer::mesh(nd->mesh.mesh) : nullptr;
    const bool meshless = is_mesh && !geometry;
    if (!nd || !material || meshless) {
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
    MoTechGpuSampler sampler{};
    const MoTechGpuSampler *use = nullptr;
    if (material->texture != kNoTexture) {
        std::array<TextureHandle, kMaxLevels> levels;
        levels.fill(kNoTexture);
        levels[0] = material->texture;
        sampler = base_sampler(texture_of(levels, 1).name);
        sampler.linear = material->filter == Filter::Linear;
        sampler.wrap_u = sampler.wrap_v =
            material->wrap == Wrap::Repeat ? MOTECH_GPU_WRAP_REPEAT : MOTECH_GPU_WRAP_CLAMP;
        use = &sampler;
    }
    const NativeJob job{gt, *nd, *material, use};
    if (is_mesh) {
        native_mesh(rec, job, *geometry);
    } else {
        native_quads(rec, job);
    }
}
} // namespace dfs::renderer::bridge
