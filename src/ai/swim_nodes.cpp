// SPDX-License-Identifier: GPL-3.0-or-later
// SwimNodeEvaluator (26.3): what a search is to something that only swims - a fish, a dolphin, a guardian, a
// nautilus. A cell is WATER where every block of the mob's box is water and the last of them can be swum
// through, else it is nothing; and to what leaps (a dolphin: Walker::breaches) a cell of air over what can be swum
// through is BREACH. The neighbours are the six beside a node in Direction's order, then the four diagonals of its
// level, each between two that were found. There is no floor, no step and no fall to it.
#include <algorithm>
#include <cmath>

#include "ai/path.hpp"

namespace ai::detail {

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }  // Mth.floor

// Direction.values(): down, up, north, south, west, east.
constexpr i32 kBeside[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};
// Direction.Plane.HORIZONTAL - north, east, south, west -, as that list has them: the one clockwise of each is the next.
constexpr u32 kHorizontal[4] = {2, 5, 3, 4};

ALWAYS_INLINE bool pathfindable_water(world::BlockState s) { return (path::kState[s] & path::kByWater) != 0; }

// getPathTypeOfMob(context, x, y, z, mob): x, then y, then z over the cells of its box; the first that is no water says
// what the whole is. Behind them "context.getBlockState(pos)" is of the last cell that was looked at.
PathType swim_type(Search& q, i32 x, i32 y, i32 z) {
    world::BlockState state = world::kAir;
    for (i32 xx = x; xx < x + q.width; ++xx) {
        for (i32 yy = y; yy < y + q.height; ++yy) {
            for (i32 zz = z; zz < z + q.width; ++zz) {
                state = q.cells.block(xx, yy, zz);
                const world::FluidState fluid = world::fluid_of(state);
                if (!fluid && world::is_air(state) && pathfindable_water(q.cells.block(xx, yy - 1, zz))) return path::kBreach;
                if (!(world::fluid::kFlags[fluid] & world::fluid::kInWater)) return path::kBlocked;
            }
        }
    }
    return pathfindable_water(state) ? path::kWater : path::kBlocked;
}

// getCachedBlockType
ALWAYS_INLINE PathType cached_type(Search& q, i32 x, i32 y, i32 z) {
    PathType t;
    if (q.scratch.cached_type(x, y, z, t)) return t;
    t = swim_type(q, x, y, z);
    q.scratch.cache_type(x, y, z, t);
    return t;
}

// findAcceptedNode: "best.costMalus = Math.max(best.costMalus, pathCost)", and eight more where the cell itself holds no
// fluid - each time it is looked at: the malus of a cell over the water grows with every node it is beside.
u32 accepted_node(Search& q, i32 x, i32 y, i32 z) {
    const PathType type = cached_type(q, x, y, z);
    if (!(q.who.breaches && type == path::kBreach) && type != path::kWater) return kNoNode;
    const float cost = q.who.malus[type];
    if (!(cost >= 0.0f)) return kNoNode;
    const u32 n = q.scratch.node(x, y, z);
    Node& node = q.scratch.nodes[n];
    node.type = type;
    node.malus = std::max(node.malus, cost);
    if (!world::fluid_of(q.cells.block(x, y, z))) node.malus = node.malus + 8.0f;
    return n;
}

ALWAYS_INLINE bool valid(const Search& q, u32 n) { return n != kNoNode && !q.scratch.nodes[n].closed; }            // isNodeValid
ALWAYS_INLINE bool has_malus(const Search& q, u32 n) { return n != kNoNode && q.scratch.nodes[n].malus >= 0.0f; }  // hasMalus

}  // namespace

// getStart: "getNode(Mth.floor(box.minX), Mth.floor(box.minY + 0.5), Mth.floor(box.minZ))" - whatever is there, and of no
// type: it is BLOCKED, as a node is made.
u32 swim_start(Search& q) {
    const world::Aabb& box = q.who.box;
    return q.scratch.node(floor_i(box.min[0]), floor_i(box.min[1] + 0.5), floor_i(box.min[2]));
}

u32 swim_neighbors(Search& q, u32 current, u32* out) {
    const i32 x = q.scratch.nodes[current].x, y = q.scratch.nodes[current].y, z = q.scratch.nodes[current].z;
    u32 count = 0;
    u32 beside[6];
    for (u32 d = 0; d < 6; ++d) {
        beside[d] = accepted_node(q, x + kBeside[d][0], y + kBeside[d][1], z + kBeside[d][2]);
        if (valid(q, beside[d])) out[count++] = beside[d];
    }
    for (u32 i = 0; i < 4; ++i) {
        const u32 first = kHorizontal[i], second = kHorizontal[(i + 1) & 3];  // getClockWise()
        if (!has_malus(q, beside[first]) || !has_malus(q, beside[second])) continue;
        const u32 diagonal =
            accepted_node(q, x + kBeside[first][0] + kBeside[second][0], y, z + kBeside[first][2] + kBeside[second][2]);
        if (valid(q, diagonal)) out[count++] = diagonal;
    }
    return count;
}

}  // namespace ai::detail
