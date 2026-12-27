// SPDX-License-Identifier: GPL-3.0-or-later
// What a cell is to a path: PathType, and WalkNodeEvaluator.getPathTypeStatic over tables
// (docs/conventions/pathfinding.md, "The type of a cell is a table and a rule").
//
// The type of a block state is a byte (gen::path::kState: the jar's own getPathTypeFromState, asked for
// every state). The type of a cell is that, and where the cell is open, what lies below it and - where it
// would be walkable - the first thing a path keeps away from among the 24 cells around it. Those 24 are
// not read where their sections hold nothing of the kind (Cells::danger_near); `slow::` reads them always,
// and the tests hold the two against each other.
#pragma once

#include <limits>

#include "world/dimension.hpp"

#include PROTO_GEN_MOBS_HPP

namespace ai {

namespace path = proto::gen::path;
using PathType = u8;  // net.minecraft.world.level.pathfinder.PathType by id: path::kWalkable...

// WalkNodeEvaluator.getPathTypeFromState, and BlockState.isPathfindable(PathComputationType.LAND), (WATER).
ALWAYS_INLINE PathType state_type(world::BlockState s) { return path::kState[s] & path::kTypeMask; }
ALWAYS_INLINE bool pathfindable_land(world::BlockState s) { return (path::kState[s] & path::kByLand) != 0; }
ALWAYS_INLINE bool pathfindable_water(world::BlockState s) { return (path::kState[s] & path::kByWater) != 0; }

// The blocks a search reads: the world as it is, air where no chunk is and outside its height
// (PathNavigationRegion). It remembers the chunk it read last - a search reads thousands of cells of a
// few chunks. Good for as long as no chunk enters or leaves the world: the length of one question.
class Cells {
  public:
    explicit Cells(const world::Dimension& w) : w_(w), min_y_(w.min_y()), sections_(w.sections()) {}

    const world::Dimension& world() const { return w_; }
    i32 min_y() const { return min_y_; }
    i32 max_y() const { return min_y_ + static_cast<i32>(sections_) * 16 - 1; }  // inclusive

    ALWAYS_INLINE world::BlockState block(i32 x, i32 y, i32 z) {
        const world::Chunk* c = chunk(x >> 4, z >> 4);
        const u32 si = static_cast<u32>(java_sub(y, min_y_) >> 4);  // (a place out of a tag may be of any height)
        if (UNLIKELY(!c || si >= sections_)) return world::kAir;
        return c->sections[si].get(
            world::Section::index(static_cast<u32>(x & 15), static_cast<u32>(y & 15), static_cast<u32>(z & 15)));
    }
    // May the 27 cells around (x, y, z) hold what a path keeps away from (path::kDanger)? Their sections say:
    // one that holds no fluid and has held nothing else of the kind has nothing to find.
    ALWAYS_INLINE bool danger_near(i32 x, i32 y, i32 z) {
        if (LIKELY(((x + 1) & 15) >= 2 && ((z + 1) & 15) >= 2)) {  // the column and those around it are one chunk's
            const world::Chunk* c = chunk(x >> 4, z >> 4);
            const i32 s0 = std::max((y - 1 - min_y_) >> 4, 0),
                      s1 = std::min((y + 1 - min_y_) >> 4, static_cast<i32>(sections_) - 1);
            if (!c || s0 > s1) return false;
            // (Of a tall chunk the first has both, section 32 told as the first again: Tall::danger_at. A shift takes its count
            // modulo 32 as it is.)
            return ((c->danger_sections | c->fluid_sections) & ((2u << (s1 & 31)) - (1u << (s0 & 31)))) != 0;
        }
        return (w_.holds(x - 1, y - 1, z - 1, x + 1, y + 1, z + 1) & world::Dimension::kDanger) != 0;
    }

  private:
    ALWAYS_INLINE const world::Chunk* chunk(i32 cx, i32 cz) {
        if (UNLIKELY(cx != cx_ || cz != cz_)) {
            chunk_ = w_.find(cx, cz);
            cx_ = cx, cz_ = cz;
        }
        return chunk_;
    }

    const world::Dimension& w_;
    i32 min_y_;
    u32 sections_;
    i32 cx_ = std::numeric_limits<i32>::min(), cz_ = 0;  // (no chunk is there: x >> 4 is never that)
    const world::Chunk* chunk_ = nullptr;
};

// WalkNodeEvaluator.getPathTypeStatic(context, pos): the type of the cell (x, y, z).
PathType cell_type(Cells& cells, i32 x, i32 y, i32 z);
inline PathType cell_type(const world::Dimension& w, i32 x, i32 y, i32 z) {
    Cells cells(w);
    return cell_type(cells, x, y, z);
}

// WalkNodeEvaluator.checkNeighbourBlocks(context, x, y, z, type): what a path keeps away from among the 24 cells around the
// cell's column, or `type` where there is nothing of the kind.
PathType beside(Cells& cells, i32 x, i32 y, i32 z, PathType type);

// The top of the collision shape of the block at (x, y, z), state `s`, as nobody in particular meets it
// (getCollisionShape(level, pos): CollisionContext.empty()) - in the world's coordinates; false: it has none.
bool collision_top(const world::Dimension& w, i32 x, i32 y, i32 z, world::BlockState s, double& top);
// WalkNodeEvaluator.getFloorLevel(level, pos), the static one: what one stands on in the cell.
inline double floor_level(const world::Dimension& w, i32 x, i32 y, i32 z) {
    double top;
    return collision_top(w, x, y - 1, z, w.block(x, y - 1, z), top) ? top : static_cast<double>(y - 1);
}

// The same the long way round: every cell read. For tests and for nothing else.
namespace slow {
PathType cell_type(const world::Dimension& w, i32 x, i32 y, i32 z);
}

}  // namespace ai
