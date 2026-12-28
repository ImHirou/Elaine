// SPDX-License-Identifier: GPL-3.0-or-later
// FlyNodeEvaluator (26.3): where a search of something that flies begins, and what the neighbours of a node are - the
// twenty-six cells about it, each where every one it lies between is open to the mob as well. It extends WalkNodeEvaluator:
// the type of a mob's box, and what it keeps of it, are that one's (walk_nodes.cpp: type_of_box), over a getPathType of its own.
//
// Written method for method. Two of its ways are seen in the paths, and are kept: a cell that is looked at again costs more
// where it is one to walk on (findAcceptedNode adds one to the node's malus every time), and the neighbours come south, west,
// east, north, up, down, not in a walker's order.
#include <algorithm>
#include <cmath>

#include "ai/path.hpp"
#include "world/block.hpp"

namespace ai::detail {

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }  // Mth.floor

// FlyNodeEvaluator.canStartAt
bool can_start_at(Search& q, i32 x, i32 y, i32 z) { return q.who.malus[type_of_box(q, x, y, z)] >= 0.0f; }

// FlyNodeEvaluator.findAcceptedNode
u32 accepted_node(Search& q, i32 x, i32 y, i32 z) {
    const PathType type = type_of_box(q, x, y, z);
    const float cost = q.who.malus[type];
    if (!(cost >= 0.0f)) return kNoNode;
    const u32 n = q.scratch.node(x, y, z);
    Node& node = q.scratch.nodes[n];
    node.type = type;
    node.malus = std::max(node.malus, cost);
    if (type == path::kWalkable) node.malus = node.malus + 1.0f;
    return n;
}

}  // namespace

// FlyNodeEvaluator.getPathType: the state's own type; where that is open, what lies below decides whether it is a cell over
// something to stand on; and of either, what is dangerous about it.
PathType fly_type(Search& q, i32 x, i32 y, i32 z) {
    PathType type = state_type(q.cells.block(x, y, z));
    if (type == path::kOpen && y >= q.cells.min_y() + 1) {
        switch (state_type(q.cells.block(x, y - 1, z))) {
            case path::kFire:
            case path::kLava: type = path::kFire; break;
            case path::kDamaging: type = path::kDamaging; break;
            case path::kAvoidInAir: type = path::kAvoidInAir; break;
            case path::kFence:
                // "if (!belowPos.equals(context.mobPosition())) blockPathType = PathType.FENCE" - and over the one it stands
                // in the cell is open.
                if (x != floor_i(q.who.x) || y - 1 != floor_i(q.who.y) || z != floor_i(q.who.z)) type = path::kFence;
                break;
            case path::kWalkable:
            case path::kOpen:
            case path::kWater: break;
            default: type = path::kWalkable;
        }
    }
    return type == path::kWalkable || type == path::kOpen ? beside(q.cells, x, y, z, type) : type;
}

// FlyNodeEvaluator.getStart: the cell it is in - over the water, of what floats in some - or, where that is no place to set out
// from, one about it that is.
u32 fly_start(Search& q) {
    const Walker& mob = q.who;
    const i32 bx = floor_i(mob.x), by = floor_i(mob.y), bz = floor_i(mob.z);
    i32 start_y;
    if (mob.can_float && mob.in_floatable_fluid) {
        // "while (state.is(Blocks.WATER))": the block of water alone - a column of bubbles, a plant that stands in water is none.
        start_y = by;
        const u32 water = world::block_of(static_cast<world::BlockState>(proto::gen::block::kWater));
        while (world::block_of(q.cells.block(bx, start_y, bz)) == water) ++start_y;
    } else {
        start_y = floor_i(mob.y + 0.5);
    }
    if (!can_start_at(q, bx, start_y, bz)) {
        // iteratePathfindingStartNodeCandidatePositions - of what is large, on average: the corners of its box, at its feet; of
        // the rest ten cells, drawn one at a time as they are asked, of those that its box reaches into when it is made larger
        // to every side by as much as it is smaller than 1.1.
        const world::Aabb& box = mob.box;
        const double xs = box.max[0] - box.min[0], ys = box.max[1] - box.min[1], zs = box.max[2] - box.min[2];
        if ((xs + ys + zs) / 3.0 >= 1.0) {  // AABB.getSize
            const double corners[4][2] = {
                {box.min[0], box.min[2]}, {box.min[0], box.max[2]}, {box.max[0], box.min[2]}, {box.max[0], box.max[2]}};
            for (const auto& corner : corners) {
                const i32 x = floor_i(corner[0]), z = floor_i(corner[1]);
                if (can_start_at(q, x, by, z)) return start_node(q, x, by, z);
            }
        } else if (mob.draws) {
            constexpr double kLarger = 1.100000023841858;  // (double) 1.1f
            const double px = std::max(0.0, kLarger - xs), py = std::max(0.0, kLarger - ys), pz = std::max(0.0, kLarger - zs);
            const i32 x0 = floor_i(box.min[0] - px), y0 = floor_i(box.min[1] - py), z0 = floor_i(box.min[2] - pz);
            const u32 wide = static_cast<u32>(floor_i(box.max[0] + px) - x0 + 1);
            const u32 tall = static_cast<u32>(floor_i(box.max[1] + py) - y0 + 1);
            const u32 deep = static_cast<u32>(floor_i(box.max[2] + pz) - z0 + 1);
            for (u32 i = 0; i < 10; ++i) {  // BlockPos.randomBetweenClosed
                const i32 x = x0 + static_cast<i32>(mob.draws->int_below(wide));
                const i32 y = y0 + static_cast<i32>(mob.draws->int_below(tall));
                const i32 z = z0 + static_cast<i32>(mob.draws->int_below(deep));
                if (can_start_at(q, x, y, z)) return start_node(q, x, y, z);
            }
        }
    }
    return start_node(q, bx, start_y, bz);
}

// FlyNodeEvaluator.getNeighbors. All twenty-six are asked for, whatever becomes of those before: a cell that is asked for is a
// node, and dearer for it (accepted_node).
u32 fly_neighbors(Search& q, u32 current, u32* out) {
    const i32 x = q.scratch.nodes[current].x, y = q.scratch.nodes[current].y, z = q.scratch.nodes[current].z;
    u32 count = 0;
    const auto at = [&](i32 dx, i32 dy, i32 dz) { return accepted_node(q, x + dx, y + dy, z + dz); };
    // isOpen: "node != null && !node.closed". hasMalus: "node != null && node.costMalus >= 0.0f".
    const auto open = [&](u32 n) { return n != kNoNode && !q.scratch.nodes[n].closed; };
    const auto goes = [&](u32 n) { return n != kNoNode && q.scratch.nodes[n].malus >= 0.0f; };
    const auto take = [&](u32 n, bool may) {
        if (open(n) && may) out[count++] = n;
        return n;
    };
    const u32 south = take(at(0, 0, 1), true);
    const u32 west = take(at(-1, 0, 0), true);
    const u32 east = take(at(1, 0, 0), true);
    const u32 north = take(at(0, 0, -1), true);
    const u32 up = take(at(0, 1, 0), true);
    const u32 down = take(at(0, -1, 0), true);

    const u32 south_up = take(at(0, 1, 1), goes(south) && goes(up));
    const u32 west_up = take(at(-1, 1, 0), goes(west) && goes(up));
    const u32 east_up = take(at(1, 1, 0), goes(east) && goes(up));
    const u32 north_up = take(at(0, 1, -1), goes(north) && goes(up));
    const u32 south_down = take(at(0, -1, 1), goes(south) && goes(down));
    const u32 west_down = take(at(-1, -1, 0), goes(west) && goes(down));
    const u32 east_down = take(at(1, -1, 0), goes(east) && goes(down));
    const u32 north_down = take(at(0, -1, -1), goes(north) && goes(down));

    const u32 north_east = take(at(1, 0, -1), goes(north) && goes(east));
    const u32 south_east = take(at(1, 0, 1), goes(south) && goes(east));
    const u32 north_west = take(at(-1, 0, -1), goes(north) && goes(west));
    const u32 south_west = take(at(-1, 0, 1), goes(south) && goes(west));

    const auto between = [&](u32 flat, u32 a, u32 b, u32 level, u32 a_level, u32 b_level) {
        return goes(flat) && goes(a) && goes(b) && goes(level) && goes(a_level) && goes(b_level);
    };
    take(at(1, 1, -1), between(north_east, north, east, up, north_up, east_up));
    take(at(1, 1, 1), between(south_east, south, east, up, south_up, east_up));
    take(at(-1, 1, -1), between(north_west, north, west, up, north_up, west_up));
    take(at(-1, 1, 1), between(south_west, south, west, up, south_up, west_up));
    take(at(1, -1, -1), between(north_east, north, east, down, north_down, east_down));
    take(at(1, -1, 1), between(south_east, south, east, down, south_down, east_down));
    take(at(-1, -1, -1), between(north_west, north, west, down, north_down, west_down));
    take(at(-1, -1, 1), between(south_west, south, west, down, south_down, west_down));
    return count;
}

}  // namespace ai::detail
