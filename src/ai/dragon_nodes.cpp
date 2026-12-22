// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/dragon_nodes.hpp"

#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"

namespace ai {

namespace {

// EnderDragon.nodeAdjacency: a bit for each node that is next to this one.
constexpr u32 kAdjacent[kDragonNodes] = {6146,    8197,     8202,    16404,   32808,    32848,    65696,    131392,
                                         131712,  263424,   526848,  525313,  1581057,  3166214,  2138120,  6373424,
                                         4358208, 12910976, 9044480, 9706496, 15216640, 13688832, 11763712, 8257536};

// Node.distanceToSqr, distanceTo: "(float) (to.x - this.x)", a difference of ints, which wraps (a tag puts a dragon anywhere)
float distance_sqr(const Node& a, const Node& b) {
    const float xd = static_cast<float>(java_sub(b.x, a.x)), yd = static_cast<float>(java_sub(b.y, a.y)),
                zd = static_cast<float>(java_sub(b.z, a.z));
    return xd * xd + yd * yd + zd * zd;
}
float distance(const Node& a, const Node& b) { return std::sqrt(distance_sqr(a, b)); }  // Mth.sqrt: "(float) Math.sqrt(x)"

}  // namespace

proto::BlockPos DragonNodes::column(u32 i) {
    const float radius = i < 12 ? 60.0f : i < 20 ? 40.0f : 20.0f;
    const float step = i < 12 ? 0.2617994f : i < 20 ? 0.3926991f : 0.7853982f;
    const float turn = static_cast<float>(i < 12 ? i : i < 20 ? i - 12 : i - 20);
    const double angle = static_cast<double>(2.0f * (-3.1415927f + step * turn));
    return {static_cast<i32>(std::floor(radius * phys::mth_cos(angle))), 0,
            static_cast<i32>(std::floor(radius * phys::mth_sin(angle)))};
}

u32 DragonNodes::closest(i32 x, i32 y, i32 z, bool towers) const {
    float best = 10000.0f;
    u32 found = 0;
    const Node here{x, y, z};
    for (u32 i = towers ? 0 : 12; i < kDragonNodes; ++i) {
        const float d = distance_sqr(Node{at[i].x, at[i].y, at[i].z}, here);
        if (d < best) best = d, found = i;
    }
    return found;
}

bool DragonNodes::find_path(PathScratch& s, u32 from, u32 to, const proto::BlockPos* last, bool towers,
                            std::vector<proto::BlockPos>& path) const {
    path.clear();
    s.begin();
    for (const proto::BlockPos& p : at) s.nodes.push_back(Node{p.x, p.y, p.z});  // (the nodes 0 to 23 of the search)
    if (last) s.nodes.push_back(Node{last->x, last->y, last->z});
    const auto node = [&](u32 i) -> Node& { return s.nodes[i]; };
    const auto same = [&](u32 a, u32 b) { return node(a).x == node(b).x && node(a).y == node(b).y && node(a).z == node(b).z; };
    // reconstructPath(from, to): back along where each was come from.
    const auto reconstruct = [&](u32 end) {
        if (last) node(kDragonNodes).came_from = end, end = kDragonNodes;
        for (u32 n = end; n != kNoNode; n = node(n).came_from) path.push_back({node(n).x, node(n).y, node(n).z});
        std::reverse(path.begin(), path.end());
        return true;
    };
    node(from).g = 0.0f;
    node(from).h = node(from).f = distance(node(from), node(to));
    s.open_insert(from);
    u32 closest = from;
    while (!s.open_empty()) {
        const u32 open = s.open_pop();
        if (same(open, to)) return reconstruct(to);
        if (distance(node(open), node(to)) < distance(node(closest), node(to))) closest = open;
        node(open).closed = true;
        for (u32 i = towers ? 0 : 12; i < kDragonNodes; ++i) {
            if (!(kAdjacent[open] >> i & 1) || node(i).closed) continue;
            const float g = node(open).g + distance(node(open), node(i));
            const bool waits = node(i).heap_idx >= 0;  // inOpenSet
            if (waits && !(g < node(i).g)) continue;
            node(i).came_from = open;
            node(i).g = g;
            node(i).h = distance(node(i), node(to));
            if (waits) {
                s.open_change_cost(i, node(i).g + node(i).h);
            } else {
                node(i).f = node(i).g + node(i).h;
                s.open_insert(i);
            }
        }
    }
    return closest != from && reconstruct(closest);
}

}  // namespace ai
