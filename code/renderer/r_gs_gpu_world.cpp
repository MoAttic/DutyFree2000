// SPDX-License-Identifier: GPL-3.0-or-later
// What the guest itself draws of the world, seen from a later view. A mark in the packet stream
// says how the draws after it were seen. The depth of a guest vertex gives its distance, and with
// the projection that gives its clip position, which a matrix takes over to the later view.
#include "r_gs_gpu_bridge.h"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace dfs::renderer::bridge {
namespace {
constexpr int kSide = sys::kMatrixSide, kCells = sys::kMatrixFloats, kCorners = 3;
/** The indices of the depth and the w of a clip position. */
constexpr int kDepth = 2, kLast = 3;
/** The guest stores Z = 65535 - 65534 * z / w over a clip depth of 0 to w (windowGfx of window.c).
 */
constexpr double kNearUnits = 65535.0, kSpanUnits = 65534.0;
/** The corners a triangle has at most after one plane cut it. */
constexpr int kCutCorners = kCorners + 1;

/** A guest vertex in the clip space of the later view. Its texture coordinates are multiplied by
 *  the w it had, so they run evenly along an edge. */
struct Carried {
    double clip[kSide];
    MoTechGpuVertex v;
};

/** The cells of a row of a matrix with another one beside it. */
constexpr size_t kPairedCells = size_t{2} * kSide;
/** The square matrix and the unit matrix beside it, while one becomes the inverse of the other. */
using Rows = std::array<std::array<double, kPairedCells>, kSide>;

/** Clears a column of every row but its own. False for a matrix with no inverse. */
bool clear_column(Rows &rows, size_t col) {
    const auto larger = [col](const auto &a, const auto &b) {
        return std::abs(a[col]) < std::abs(b[col]);
    };
    std::swap(rows[col], *std::max_element(rows.begin() + std::ptrdiff_t(col), rows.end(), larger));
    const double pivot = rows[col][col];
    if (pivot == 0.0 || !std::isfinite(pivot)) {
        return false;
    }
    for (double &cell : rows[col]) {
        cell /= pivot;
    }
    for (size_t row = 0; row < rows.size(); ++row) {
        const double share = row == col ? 0.0 : rows[row][col];
        for (size_t i = 0; i < rows[row].size(); ++i) {
            rows[row][i] -= share * rows[col][i];
        }
    }
    return true;
}

/** Blends two carried vertices at a fraction along their edge. */
Carried mix(const Carried &a, const Carried &b, double t) {
    Carried out = a;
    for (int i = 0; i < kSide; ++i) {
        out.clip[i] += (b.clip[i] - a.clip[i]) * t;
    }
    for (const auto field :
         {&MoTechGpuVertex::s, &MoTechGpuVertex::t, &MoTechGpuVertex::q, &MoTechGpuVertex::r,
          &MoTechGpuVertex::g, &MoTechGpuVertex::b, &MoTechGpuVertex::a, &MoTechGpuVertex::fog}) {
        out.v.*field += (b.v.*field - a.v.*field) * float(t);
    }
    return out;
}

/** Puts a carried vertex back into target pixels and guest depth. */
MoTechGpuVertex place(const Carried &from, const WorldRun &run) {
    MoTechGpuVertex v = from.v;
    const double inverse = 1.0 / from.clip[kLast];
    v.x = float(from.clip[0] * inverse) * run.map.ax + run.map.bx;
    v.y = float(from.clip[1] * inverse) * run.map.ay + run.map.by;
    const double z = kNearUnits - kSpanUnits * from.clip[kDepth] * inverse;
    v.z = float(std::max(z, 0.0) / run.depth_units);
    v.s *= float(inverse);
    v.t *= float(inverse);
    v.q *= float(inverse);
    return v;
}
} // namespace

bool WorldStep::set(const WorldMark &mark, const float *view_projection) {
    Rows rows{};
    for (size_t row = 0; row < rows.size(); ++row) {
        std::copy_n(mark.view_projection + row * kSide, kSide, rows[row].begin());
        rows[row][kSide + row] = 1.0;
    }
    for (size_t col = 0; col < rows.size(); ++col) {
        if (!clear_column(rows, col)) {
            return false;
        }
    }
    for (int cell = 0; cell < kCells; ++cell) {
        double sum = 0.0;
        for (int k = 0; k < kSide; ++k) {
            sum += rows[size_t(cell / kSide)][size_t{kSide} + size_t(k)] *
                   double(view_projection[k * kSide + cell % kSide]);
        }
        matrix[cell] = sum;
    }
    const double depth = double(mark.far_plane) - double(mark.near_plane);
    scale = double(mark.far_plane) / depth;
    offset = -double(mark.near_plane) * double(mark.far_plane) / depth;
    return true;
}

void append_world(std::span<const MoTechGpuVertex> triangle, const WorldRun &run,
                  const WorldStep &step, std::vector<MoTechGpuVertex> &out) {
    Carried corners[kCorners];
    for (int i = 0; i < kCorners; ++i) {
        const MoTechGpuVertex &v = triangle[size_t(i)];
        const double units = double(v.z) * run.depth_units;
        if (units < 1.0 || units > kNearUnits) {
            out.insert(out.end(), triangle.begin(), triangle.end()); // no depth of a world vertex
            return;
        }
        const double share = (kNearUnits - units) / kSpanUnits;
        const double w = step.offset / (share - step.scale);
        const double from[kSide] = {double((v.x - run.map.bx) / run.map.ax) * w,
                                    double((v.y - run.map.by) / run.map.ay) * w, share * w, w};
        Carried &to = corners[i];
        to.v = v;
        for (int col = 0; col < kSide; ++col) {
            to.clip[col] = 0.0;
            for (int k = 0; k < kSide; ++k) {
                to.clip[col] += from[k] * step.matrix[k * kSide + col];
            }
        }
        to.v.s *= float(w);
        to.v.t *= float(w);
        to.v.q *= float(w);
    }
    // Past the near plane w is at least the near distance, so one cut keeps the divide finite.
    Carried cut[kCutCorners];
    int count = 0;
    for (int i = 0; i < kCorners; ++i) {
        const Carried &a = corners[i], &b = corners[(i + 1) % kCorners];
        const double da = a.clip[kDepth], db = b.clip[kDepth];
        if (da >= 0) {
            cut[count++] = a;
        }
        if ((da >= 0) != (db >= 0)) {
            cut[count++] = mix(a, b, da / (da - db));
        }
    }
    for (int i = 1; i + 1 < count; ++i) {
        out.insert(out.end(), {place(cut[0], run), place(cut[i], run), place(cut[i + 1], run)});
    }
}

/** Notes the vertices from an index on as a part of the world the mark describes. */
void Bridge::note_world(const GsTarget &gt, uint32_t first) {
    const TargetRec *rec = named(pass_.target);
    if (!rec) {
        return;
    }
    constexpr float kHalf = 0.5f;
    const float width = float(rec->key.width) * float(kPixelsPerFbw), rows = float(rec->rows);
    const SpanMap device = field_map(gt, width, rows, fields_ && scale_.above(kWovenScale));
    const float across = width * scale_.factor() * kHalf, down = rows * scale_.factor() * kHalf;
    const SpanMap map{device.ax * across, (device.bx + 1.0f) * across, -device.ay * down,
                      (1.0f - device.by) * down};
    const auto end = uint32_t(pass_.vertices.size());
    const double units = depth_max(gt.zpsm);
    turn_soon();
    if (!pass_.worlds.empty()) {
        WorldRun &last = pass_.worlds.back();
        const bool joins = last.end == first && last.mark == world_ && last.map == map;
        if (joins && last.depth_units == units) {
            last.end = end;
            return;
        }
    }
    pass_.worlds.push_back({world_, map, units, first, end});
}
} // namespace dfs::renderer::bridge
