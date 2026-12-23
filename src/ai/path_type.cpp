// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/path_type.hpp"

#include <algorithm>

#include "world/collide.hpp"

namespace ai {

namespace {

// WalkNodeEvaluator.checkNeighbourBlocks(context, x, y, z, WALKABLE): the first of the 24 cells around the
// column - x, then y, then z, as vanilla walks them - that is something a path keeps away from decides. The
// order is kept: a cell beside both water and a cactus is what the walk meets first.
template <class Block>
ALWAYS_INLINE PathType check_neighbours(Block&& block, i32 x, i32 y, i32 z) {
    for (i32 dx = -1; dx <= 1; ++dx) {
        for (i32 dy = -1; dy <= 1; ++dy) {
            for (i32 dz = -1; dz <= 1; ++dz) {
                if (dx == 0 && dz == 0) continue;
                const PathType t = state_type(block(x + dx, y + dy, z + dz));
                if (t == path::kDamaging) return path::kDamagingInNeighbor;
                if (t == path::kFire || t == path::kLava) return path::kFireInNeighbor;
                if (t == path::kWater) return path::kWaterBorder;
                if (t == path::kDamageCautious) return path::kDamageCautious;
            }
        }
    }
    return path::kWalkable;
}

// getPathTypeStatic, up to the neighbours: true, and the type, where they are not asked.
template <class Block>
ALWAYS_INLINE bool own_type(Block&& block, i32 min_y, i32 x, i32 y, i32 z, PathType& out) {
    out = state_type(block(x, y, z));
    if (out != path::kOpen || y < min_y + 1) return true;
    switch (state_type(block(x, y - 1, z))) {
        case path::kOpen:
        case path::kWater:
        case path::kLava:
        case path::kWalkable: out = path::kOpen; return true;
        case path::kFire: out = path::kFire; return true;
        case path::kDamaging: out = path::kDamaging; return true;
        case path::kStickyHoney: out = path::kStickyHoney; return true;
        case path::kPowderSnow: out = path::kOnTopOfPowderSnow; return true;
        case path::kDamageCautious: out = path::kDamageCautious; return true;
        case path::kTrapdoor: out = path::kOnTopOfTrapdoor; return true;
        default: return false;
    }
}

}  // namespace

PathType beside(Cells& cells, i32 x, i32 y, i32 z, PathType type) {
    if (!cells.danger_near(x, y, z)) return type;
    const PathType found = check_neighbours([&](i32 bx, i32 by, i32 bz) { return cells.block(bx, by, bz); }, x, y, z);
    return found == path::kWalkable ? type : found;
}

PathType cell_type(Cells& cells, i32 x, i32 y, i32 z) {
    const auto block = [&](i32 bx, i32 by, i32 bz) { return cells.block(bx, by, bz); };
    PathType t;
    if (own_type(block, cells.min_y(), x, y, z, t)) return t;
    return beside(cells, x, y, z, path::kWalkable);
}

bool collision_top(const world::Dimension& w, i32 x, i32 y, i32 z, world::BlockState s, double& top) {
    const u32 f = path::kFloor[s];
    if (LIKELY(f != path::kFloorAsk)) {
        top = static_cast<double>(y) + path::kFloorTops[f];
        return f != 0;  // (kFloorTops[0] is no shape at all: none has its top at nought)
    }
    // A shape that is its block entity's: what a piston is moving, a shulker box whose lid is not down.
    double boxes[world::Dimension::kMovingBoxes][6];
    const i32 n = w.moving_shape(x, y, z, s, boxes);
    if (n == world::Dimension::kTableShape) {
        bool dynamic;
        double most = 0.0;
        bool any = false;
        for (const world::Box& b : world::collision_boxes(s, dynamic)) most = std::max(most, b.max[1]), any = true;
        top = static_cast<double>(y) + most;
        return any;
    }
    if (n == 0) return false;
    top = boxes[0][4];
    for (i32 i = 1; i < n; ++i) top = std::max(top, boxes[i][4]);
    return true;  // (a moving shape is told in the world's coordinates)
}

namespace slow {

PathType cell_type(const world::Dimension& w, i32 x, i32 y, i32 z) {
    const auto block = [&](i32 bx, i32 by, i32 bz) { return w.block(bx, by, bz); };
    PathType t;
    if (own_type(block, w.min_y(), x, y, z, t)) return t;
    return check_neighbours(block, x, y, z);
}

}  // namespace slow

}  // namespace ai
