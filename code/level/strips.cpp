// SPDX-License-Identifier: GPL-3.0-or-later
// Each strip starts at the free triangle with the fewest free neighbors, so that the rim goes first
// and few triangles are left alone. Of the ways to start there, the longest strip is taken.
#include "strips.h"
#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace df::level {
namespace {
/** An edge from one corner to another, as a triangle winds. */
using Edge = std::pair<uint32_t, uint32_t>;

/** The triangles that are not in a strip yet. */
class Free {
  public:
    explicit Free(const std::vector<ObTriangle> &triangles) : triangles_(triangles) {
        for (uint32_t t = 0; t < triangles.size(); ++t) {
            const auto &[a, b, c] = triangles[t];
            if (a == b || b == c || c == a) {
                continue;
            }
            for (size_t side = 0; side < kTriangleCorners; ++side) {
                sides_[edge(t, side)].insert(t);
            }
            free_.insert(t);
        }
        for (const uint32_t t : free_) {
            order_.insert({neighbors(t), t});
        }
    }
    /** Tells whether every triangle is in a strip. */
    bool empty() const {
        return order_.empty();
    }
    /** The triangle with the fewest free neighbors. */
    uint32_t next() const {
        return order_.begin()->second;
    }
    /** The longest strip that starts with a triangle, and its triangles. */
    std::pair<Strip, std::vector<uint32_t>> longest(uint32_t start, size_t most) const {
        std::pair<Strip, std::vector<uint32_t>> best;
        for (size_t way = 0; way < 2 * kTriangleCorners; ++way) {
            auto tried = run(start, way / 2, way % 2 != 0, most);
            if (tried.second.size() > best.second.size()) {
                best = std::move(tried);
            }
        }
        return best;
    }
    /** Takes triangles away. */
    void take(const std::vector<uint32_t> &taken) {
        std::set<uint32_t> near;
        for (const uint32_t t : taken) {
            order_.erase({neighbors(t), t});
            free_.erase(t);
        }
        for (const uint32_t t : taken) {
            for (size_t side = 0; side < kTriangleCorners; ++side) {
                const auto [from, to] = edge(t, side);
                const auto beside = sides_.find({to, from});
                if (beside != sides_.end()) {
                    near.insert(beside->second.begin(), beside->second.end());
                }
            }
        }
        // The count of a neighbor falls once its sides are gone, so its old place goes first.
        for (const uint32_t t : near) {
            order_.erase({neighbors(t), t});
        }
        for (const uint32_t t : taken) {
            for (size_t side = 0; side < kTriangleCorners; ++side) {
                sides_[edge(t, side)].erase(t);
            }
        }
        for (const uint32_t t : near) {
            if (free_.contains(t)) {
                order_.insert({neighbors(t), t});
            }
        }
    }

  private:
    /** One side of a triangle. */
    Edge edge(uint32_t t, size_t side) const {
        return {triangles_[t][side], triangles_[t][(side + 1) % kTriangleCorners]};
    }
    /** The free triangles that share a side. */
    size_t neighbors(uint32_t t) const {
        size_t count = 0;
        for (size_t side = 0; side < kTriangleCorners; ++side) {
            const auto [from, to] = edge(t, side);
            const auto beside = sides_.find({to, from});
            count += beside == sides_.end() ? 0 : beside->second.size();
        }
        return count;
    }
    /** The corner of a triangle that an edge leaves out. */
    uint32_t across(uint32_t t, const Edge &from) const {
        const auto &corners = triangles_[t];
        return *std::ranges::find_if(
            corners, [&](uint32_t c) { return c != from.first && c != from.second; });
    }
    /** The strip that starts with a triangle turned this far. */
    std::pair<Strip, std::vector<uint32_t>> run(uint32_t start, size_t turn, bool flip,
                                                size_t most) const {
        const auto corner = [&](size_t i) {
            return triangles_[start][(turn + i) % kTriangleCorners];
        };
        std::pair<Strip, std::vector<uint32_t>> out;
        auto &[strip, used] = out;
        strip.flip = flip;
        const size_t second = flip ? 2 : 1;
        strip.corners = {corner(0), corner(second), corner(kTriangleCorners - second)};
        used.push_back(start);
        for (bool other = !flip; strip.corners.size() < most; other = !other) {
            Edge side{strip.corners[strip.corners.size() - 2], strip.corners.back()};
            if (other) {
                std::swap(side.first, side.second);
            }
            const auto beside = sides_.find(side);
            if (beside == sides_.end()) {
                break;
            }
            const auto next = std::ranges::find_if(beside->second, [&](uint32_t t) {
                return std::ranges::find(used, t) == used.end();
            });
            if (next == beside->second.end()) {
                break;
            }
            strip.corners.push_back(across(*next, side));
            used.push_back(*next);
        }
        return out;
    }

    const std::vector<ObTriangle> &triangles_;
    std::map<Edge, std::set<uint32_t>> sides_;
    std::set<uint32_t> free_;
    std::set<std::pair<size_t, uint32_t>> order_;
};
} // namespace

std::vector<Strip> strips_of(const std::vector<ObTriangle> &triangles, size_t most) {
    Free free(triangles);
    std::vector<Strip> out;
    while (!free.empty()) {
        auto [strip, used] = free.longest(free.next(), most);
        free.take(used);
        out.push_back(std::move(strip));
    }
    return out;
}

} // namespace df::level
