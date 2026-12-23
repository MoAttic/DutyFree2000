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

/** Picks the units of a draw. */
Units units_for(bool textured, Blend blend) {
    if (textured) {
        return {1.0f, kUnitByte / kMaxByte};
    }
    return {kMaxByte / kUnitByte, blend == Blend::Opaque ? kMaxByte / kUnitByte : 1.0f};
}

/** Builds one device vertex from a position, a texture coordinate and a quad or mesh color. */
sys::GpuVertex make_vertex(float x, float y, float z, float w, float s, float t, const float *color,
                           const Units &units) {
    sys::GpuVertex v{};
    v.x = x;
    v.y = y;
    v.z = z;
    v.w = w;
    v.s = s;
    v.t = t;
    v.q = 1.0f;
    v.r = color[0] * units.rgb;
    v.g = color[1] * units.rgb;
    v.b = color[2] * units.rgb;
    v.a = color[3] * units.alpha;
    return v;
}

/** Builds the pipeline a material and a target give a native draw. */
sys::GpuPipeline native_pipeline(const MaterialDef &material, const GsTarget &gt, sys::Rect scissor,
                                 const sys::GpuSampler *sampler, sys::GpuSpace space) {
    sys::GpuPipeline p;
    p.space = space;
    p.scissor = scissor;
    Unsupported ignored;
    p.mask = color_mask(gt, ignored);
    if (material.blend != Blend::Opaque) {
        p.blend.enabled = true;
        p.blend.source = sys::GpuBlendFactor::SourceAlpha;
        p.blend.destination = material.blend == Blend::Alpha
                                  ? sys::GpuBlendFactor::OneMinusSourceAlpha
                                  : sys::GpuBlendFactor::One;
        p.alpha_test = {true, sys::GpuCompare::Greater, 0.0f};
        p.mask.a = false;
    }
    const bool mesh = space == sys::GpuSpace::Clip;
    p.depth.test = mesh && material.depth_test;
    p.depth.compare = p.depth.test ? sys::GpuCompare::GreaterEqual : sys::GpuCompare::Always;
    p.depth.write = material.depth_write && !gt.zmsk;
    p.textured = sampler != nullptr;
    if (sampler) {
        p.sampler = *sampler;
    }
    return p;
}

/** Multiplies two row major matrices of row vectors. */
void multiply(const float *a, const float *b, float *out) {
    for (int row = 0; row < 4; ++row) {
        for (int col = 0; col < 4; ++col) {
            float sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += a[row * 4 + k] * b[k * 4 + col];
            }
            out[row * 4 + col] = sum;
        }
    }
}

/** A mesh vertex after the matrices: clip position and its attributes. */
struct ClipVertex {
    float p[4];
    float u, v, color[4];
};

/** Moves a vertex into clip space. */
ClipVertex to_clip(const float *m, const Vertex &v) {
    ClipVertex c{};
    for (int j = 0; j < 4; ++j) {
        c.p[j] = v.x * m[j] + v.y * m[4 + j] + v.z * m[8 + j] + m[12 + j];
    }
    c.u = v.u;
    c.v = v.v;
    c.color[0] = v.r;
    c.color[1] = v.g;
    c.color[2] = v.b;
    c.color[3] = v.a;
    return c;
}

/** Blends two clip vertices at a fraction along the edge. */
ClipVertex mix_clip(const ClipVertex &a, const ClipVertex &b, float t) {
    ClipVertex c{};
    for (int i = 0; i < 4; ++i) {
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
    return plane == 0 ? c.p[2] : c.p[3] - kMinClipW;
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
    const float ax = a.p[0] / a.p[3], ay = a.p[1] / a.p[3];
    const float area = (b.p[0] / b.p[3] - ax) * (c.p[1] / c.p[3] - ay) -
                       (c.p[0] / c.p[3] - ax) * (b.p[1] / b.p[3] - ay);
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

/** Appends the triangles of a clipped polygon, culled by the material. */
void emit_polygon(const ClipVertex *poly, int n, Cull cull, const SpanMap &map, const Units &units,
                  std::vector<sys::GpuVertex> &out) {
    for (int k = 1; k + 1 < n; ++k) {
        const ClipVertex *tri[3] = {&poly[0], &poly[k], &poly[k + 1]};
        bool degenerate = false;
        const bool front = faces_front(*tri[0], *tri[1], *tri[2], degenerate);
        if (degenerate || (cull == Cull::Back && !front) || (cull == Cull::Front && front)) {
            continue;
        }
        for (const ClipVertex *c : tri) {
            out.push_back(make_vertex(map.ax * c->p[0] + map.bx * c->p[3],
                                      map.ay * c->p[1] + map.by * c->p[3], c->p[2], c->p[3], c->u,
                                      c->v, c->color, units));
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
void append_quad(const Quad &q, const QuadFrame &f, std::vector<sys::GpuVertex> &out) {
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
    const float src_w = q.src_width != 0 ? q.src_width : tex ? float(tex->width) : 0.0f;
    const float src_h = q.src_height != 0 ? q.src_height : tex ? float(tex->height) : 0.0f;
    const bool flip_x = q.width < 0, flip_y = q.height < 0;
    const float u0 = q.src_x + (flip_x ? src_w : 0.0f), u1 = q.src_x + (flip_x ? 0.0f : src_w);
    const float v0 = q.src_y + (flip_y ? src_h : 0.0f), v1 = q.src_y + (flip_y ? 0.0f : src_h);
    const float iw = tex ? 1.0f / float(tex->width) : 0.0f;
    const float ih = tex ? 1.0f / float(tex->height) : 0.0f;
    auto at = [&](float x, float y, float u, float v) {
        return make_vertex(x * f.scale, y * f.scale, 1.0f, 1.0f, u * iw, v * ih, q.color, f.units);
    };
    const sys::GpuVertex tl = at(lo_x, lo_y, u0, v0), tr = at(hi_x, lo_y, u1, v0);
    const sys::GpuVertex bl = at(lo_x, hi_y, u0, v1), br = at(hi_x, hi_y, u1, v1);
    out.insert(out.end(), {tl, tr, bl, tr, br, bl});
}
} // namespace

/** Records the quads of a native draw as triangles in target space. */
void Bridge::native_quads(TargetRec &rec, const GsTarget &gt, const NativeDraw &nd,
                          const MaterialDef &material, const sys::GpuSampler *sampler) {
    const Texture *tex = sampler ? texture(material.texture) : nullptr;
    const QuadFrame frame{nd, gt, tex, float(applied_percent_) / float(kPercent),
                          units_for(tex != nullptr, material.blend)};
    std::vector<sys::GpuVertex> vertices;
    vertices.reserve(nd.quads.size() * kQuadVertices);
    for (const Quad &q : nd.quads) {
        append_quad(q, frame, vertices);
    }
    if (vertices.empty()) {
        return;
    }
    const sys::GpuPipeline pipeline = native_pipeline(
        material, gt, scissor_rect(gt, applied_percent_), sampler, sys::GpuSpace::Target);
    const uint32_t first = add_vertices(vertices);
    begin_pass(rec);
    add_draw(pipeline, first, uint32_t(vertices.size()));
}

/** Records a native mesh in clip space, clipped at the near plane and culled by the material. */
void Bridge::native_mesh(TargetRec &rec, const GsTarget &gt, const NativeDraw &nd,
                         const MaterialDef &material, const Mesh &geometry,
                         const sys::GpuSampler *sampler) {
    float matrix[16];
    multiply(nd.mesh.model, nd.mesh.view_projection, matrix);
    const Units units = units_for(sampler != nullptr, material.blend);
    const SpanMap map = span_map(gt, float(rec.key.width) * float(kPixelsPerFbw), float(rec.rows));
    const size_t count =
        geometry.indices.empty() ? geometry.vertices.size() : geometry.indices.size();
    auto vertex = [&](size_t i) -> const Vertex & {
        return geometry.vertices[geometry.indices.empty() ? i : geometry.indices[i]];
    };
    std::vector<sys::GpuVertex> vertices;
    for (size_t i = 0; i + 2 < count; i += 3) {
        ClipVertex a[8] = {to_clip(matrix, vertex(i)), to_clip(matrix, vertex(i + 1)),
                           to_clip(matrix, vertex(i + 2))};
        ClipVertex b[8];
        int n = clip_plane(0, a, 3, b);
        if (n >= 3) {
            n = clip_plane(1, b, n, a);
        }
        if (n >= 3) {
            emit_polygon(a, n, nd.mesh.cull, map, units, vertices);
        }
    }
    if (vertices.empty()) {
        return;
    }
    const sys::GpuPipeline pipeline = native_pipeline(
        material, gt, scissor_rect(gt, applied_percent_), sampler, sys::GpuSpace::Clip);
    const uint32_t first = add_vertices(vertices);
    begin_pass(rec);
    add_draw(pipeline, first, uint32_t(vertices.size()));
}

/** Records the draw of a registered id into the current target. A released id draws nothing. */
void Bridge::native(uint64_t id, const GsTarget &gt) {
    const NativeDraw *nd = renderer::draw(id);
    const MaterialDef *material = nd ? renderer::material(nd->material) : nullptr;
    const bool is_mesh = nd && nd->kind == DrawKind::Mesh;
    const Mesh *geometry = is_mesh ? renderer::mesh(nd->mesh.mesh) : nullptr;
    if (!nd || !material || (is_mesh && !geometry)) {
        return;
    }
    sync();
    const sys::Rect scissor = scissor_rect(gt, applied_percent_);
    if (scissor.w <= 0 || scissor.h <= 0) {
        return;
    }
    TargetRec &rec = target(gt);
    ++counters.native_draws;
    ++rec.version;
    sys::GpuSampler sampler;
    const sys::GpuSampler *use = nullptr;
    if (material->texture != kNoTexture) {
        std::array<TextureHandle, kMaxLevels> levels;
        levels.fill(kNoTexture);
        levels[0] = material->texture;
        sampler.texture = texture_of(levels, 1);
        sampler.linear = material->filter == Filter::Linear;
        sampler.wrap_u = sampler.wrap_v =
            material->wrap == Wrap::Repeat ? sys::GpuWrap::Repeat : sys::GpuWrap::Clamp;
        sampler.function = sys::GpuTexFunction::Modulate;
        use = &sampler;
    }
    if (is_mesh) {
        native_mesh(rec, gt, *nd, *material, *geometry, use);
    } else {
        native_quads(rec, gt, *nd, *material, use);
    }
}
} // namespace dfs::renderer::bridge
