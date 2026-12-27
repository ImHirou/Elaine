// SPDX-License-Identifier: GPL-3.0-or-later
// WalkNodeEvaluator (26.3): where a search of something that walks begins, and what the neighbours of a
// node are - north, east, south, west, then the four diagonals, each asked of findAcceptedNode with all it
// does: a step up, the first ground below, the first cell that is not water, a way that is free of
// partial blocks, a diagonal that cuts no corner.
//
// Written method for method, with vanilla's names in the comments: what a method does in which order
// decides which node a key stands for when two ways meet in it (getNodeAndUpdateCostToMax keeps the higher
// malus, getBlockedNode and getClosedNode write over a node whoever holds it). A node is referred to by
// its index: making another may move the records.
//
// AmphibiousNodeEvaluator, which extends it, is this one with a flag (Walker::amphibious): a cell of water is a
// node like one it walks on, the cells right over and right below are neighbours where they are water, and a
// cell of water beside a solid block is WATER_BORDER. A frog's own class of it (Walker::frog) is two lines more. A
// creaking's class of WalkNodeEvaluator, HomeNodeEvaluator (Walker::bound), is a question before the rest: how far a cell is
// from its heart.
#include <algorithm>
#include <bit>
#include <cmath>

#include "ai/path.hpp"

namespace ai::detail {

namespace {

using world::BlockState;

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }  // Mth.floor

// Direction.Plane.HORIZONTAL in its order - north, east, south, west - and the one clockwise of each is the next;
// then up and down, which step no way about.
constexpr i32 kStepX[5] = {0, 1, 0, -1, 0};
constexpr i32 kStepZ[5] = {-1, 0, 1, 0, 0};
constexpr u32 kVertical = 4;

ALWAYS_INLINE float malus_of(const Search& q, PathType t) { return q.who.malus[t]; }

// getPathType(context, x, y, z), the evaluator's own: WalkNodeEvaluator's is getPathTypeStatic. The amphibious one's:
// a block of water is WATER, whatever is around it to a walker, but WATER_BORDER where one of the six beside it is
// BLOCKED - and before that a frog's: what lies over a block of #frog_prefer_jump_to is OPEN.
PathType amphibious_type(Search& q, i32 x, i32 y, i32 z) {
    if (q.who.frog && (path::kWalk[q.cells.block(x, y - 1, z)] & path::kWalkFrogPreferJumpTo)) return path::kOpen;
    if (state_type(q.cells.block(x, y, z)) != path::kWater) return cell_type(q.cells, x, y, z);
    constexpr i32 kBeside[6][3] = {{0, -1, 0}, {0, 1, 0}, {0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}};  // Direction.values()
    for (const auto& d : kBeside)
        if (state_type(q.cells.block(x + d[0], y + d[1], z + d[2])) == path::kBlocked) return path::kWaterBorder;
    return path::kWater;
}
// Vec3i.distSqr(other): between the low corners of two blocks.
double block_distance_sqr(const i32 a[3], i32 x, i32 y, i32 z) {
    const double dx = static_cast<double>(a[0]) - static_cast<double>(x), dy = static_cast<double>(a[1]) - static_cast<double>(y),
                 dz = static_cast<double>(a[2]) - static_cast<double>(z);
    return dx * dx + dy * dy + dz * dz;
}
// Creaking.HomeNodeEvaluator.getPathType: "if (homeDistance > 1024.0 && !(homeDistance < homePos.distSqr(context.mobPosition())))
// return PathType.BLOCKED" - one that is further off than it may be still goes back.
bool too_far_from_home(const Walker& who, i32 x, i32 y, i32 z) {
    const double distance = block_distance_sqr(who.home, x, y, z);
    return distance > 1024.0 && !(distance < who.home_sqr);
}
ALWAYS_INLINE PathType own_type(Search& q, i32 x, i32 y, i32 z) {
    if (UNLIKELY(q.who.bound) && too_far_from_home(q.who, x, y, z)) return path::kBlocked;
    if (UNLIKELY(q.who.flies)) return fly_type(q, x, y, z);
    return UNLIKELY(q.who.amphibious) ? amphibious_type(q, x, y, z) : cell_type(q.cells, x, y, z);
}

// WalkNodeEvaluator.getPathTypeWithinMobBB: the types of the cells the mob's box fills at (x, y, z), as a
// set - a bit a type. A door that it opens is a way, an open one that it may not pass a wall, and a rail
// is no way to what does not stand on one.
u32 types_within_box(Search& q, i32 x, i32 y, i32 z) {
    u32 set = 0;
    for (i32 dx = 0; dx < q.width; ++dx) {
        for (i32 dy = 0; dy < q.height; ++dy) {
            for (i32 dz = 0; dz < q.width; ++dz) {
                PathType t = own_type(q, x + dx, y + dy, z + dz);
                if (t == path::kDoorWoodClosed && q.who.can_open_doors && q.who.can_pass_doors) t = path::kWalkableDoor;
                if (t == path::kDoorOpen && !q.who.can_pass_doors) t = path::kBlocked;
                if (t == path::kRail) {
                    if (q.on_rail < 0) {
                        const i32 mx = floor_i(q.who.x), my = floor_i(q.who.y), mz = floor_i(q.who.z);  // blockPosition()
                        q.on_rail = own_type(q, mx, my, mz) == path::kRail || own_type(q, mx, my - 1, mz) == path::kRail;
                    }
                    if (!q.on_rail) t = path::kUnpassableRail;
                }
                set |= 1u << t;
            }
        }
    }
    return set;
}

// WalkNodeEvaluator.getPathTypeOfMob: one type of that set. The set is an EnumSet: it is walked in the
// enum's order, not the cells'.
PathType box_type(Search& q, i32 x, i32 y, i32 z) {
    const u32 set = types_within_box(q, x, y, z);
    if ((set & (set - 1)) == 0) return static_cast<PathType>(std::countr_zero(set));
    if (set & (1u << path::kFence)) return path::kFence;
    if (set & (1u << path::kUnpassableRail)) return path::kUnpassableRail;
    PathType highest = path::kBlocked;
    float highest_malus = malus_of(q, highest);
    for (u32 left = set; left; left &= left - 1) {
        const PathType t = static_cast<PathType>(std::countr_zero(left));
        const float malus = malus_of(q, t);
        if (malus < 0.0f) return t;
        if (malus >= highest_malus) highest_malus = malus, highest = t;
    }
    const PathType own = own_type(q, x, y, z);
    if (q.width > 1) {
        // What is more than a cell wide stands in danger with a part of itself only: that costs less.
        const bool own_cheaper = malus_of(q, own) < highest_malus;
        return own_cheaper && malus_of(q, path::kBigMobsCloseToDanger) < highest_malus ? path::kBigMobsCloseToDanger : highest;
    }
    return own == path::kOpen && highest != path::kOpen && highest_malus == 0.0f ? path::kOpen : highest;
}

// WalkNodeEvaluator.getCachedPathType
ALWAYS_INLINE PathType cached_type(Search& q, i32 x, i32 y, i32 z) {
    PathType t;
    if (q.scratch.cached_type(x, y, z, t)) return t;
    t = box_type(q, x, y, z);
    q.scratch.cache_type(x, y, z, t);
    return t;
}

// WalkNodeEvaluator.getFloorLevel(pos): what one stands on in the cell - the top of the collision shape
// below, as nobody in particular meets it; the middle of a cell of water, to what floats or swims.
double floor_level(Search& q, i32 x, i32 y, i32 z) {
    if ((q.who.can_float || q.who.amphibious) && world::floats_things(q.cells.block(x, y, z)))
        return static_cast<double>(y) + 0.5;
    const BlockState below = q.cells.block(x, y - 1, z);
    const u32 f = path::kFloor[below];
    if (LIKELY(f != path::kFloorAsk)) return static_cast<double>(y - 1) + path::kFloorTops[f];
    // A shape that is its block entity's: what a piston is moving, a shulker box whose lid is not down.
    double boxes[world::Dimension::kMovingBoxes][6];
    const i32 n = q.cells.world().moving_shape(x, y - 1, z, below, boxes);
    double top = 0.0;
    if (n == world::Dimension::kTableShape) {
        bool dynamic;
        for (const world::Box& b : world::collision_boxes(below, dynamic)) top = std::max(top, b.max[1]);
        return static_cast<double>(y - 1) + top;
    }
    if (n == 0) return static_cast<double>(y - 1);
    top = boxes[0][4];
    for (i32 i = 1; i < n; ++i) top = std::max(top, boxes[i][4]);
    return top;  // (a moving shape is told in the world's coordinates)
}

// WalkNodeEvaluator.hasCollisions(box): CollisionGetter.noCollision(mob, box), negated - the blocks and the world border alone
// (a region a path is searched in has no entities, but its level's border). Vanilla remembers the answer by box for the length of
// a search; a box is asked once or twice, and here asking costs less than remembering.
ALWAYS_INLINE bool has_collisions(Search& q, const world::Aabb& box) {
    const world::Dimension& w = q.cells.world();
    return !world::no_collision(w, box, world::kAskSections, q.who.who) ||
           UNLIKELY(world::border_meets(w.border(), q.who.x, q.who.z, box));
}

// WalkNodeEvaluator.getNodeAndUpdateCostToMax, getBlockedNode, getClosedNode
u32 node_with_cost(Search& q, i32 x, i32 y, i32 z, PathType type, float cost) {
    const u32 n = q.scratch.node(x, y, z);
    Node& node = q.scratch.nodes[n];
    node.type = type;
    node.malus = std::max(node.malus, cost);
    return n;
}
u32 blocked_node(Search& q, i32 x, i32 y, i32 z) {
    const u32 n = q.scratch.node(x, y, z);
    Node& node = q.scratch.nodes[n];
    node.type = path::kBlocked;
    node.malus = -1.0f;
    return n;
}
u32 closed_node(Search& q, i32 x, i32 y, i32 z, PathType type) {
    const u32 n = q.scratch.node(x, y, z);
    Node& node = q.scratch.nodes[n];
    node.closed = true;
    node.type = type;
    node.malus = path::kDefaultMalus[type];  // (PathType's own, not the mob's)
    return n;
}

// WalkNodeEvaluator.doesBlockHavePartialCollision
ALWAYS_INLINE bool partial_collision(PathType t) {
    return t == path::kFence || t == path::kDoorWoodClosed || t == path::kDoorIronClosed;
}

// WalkNodeEvaluator.canReachWithoutCollision: the mob's box, moved towards the node in steps of its own
// size, meets nothing. (Asked where the mob's way begins beside a fence or a shut door.)
bool reaches_without_collision(Search& q, u32 to) {
    const Node& node = q.scratch.nodes[to];
    world::Aabb box = q.who.box;
    const double xs = box.max[0] - box.min[0], ys = box.max[1] - box.min[1], zs = box.max[2] - box.min[2];
    double dx = static_cast<double>(node.x) - q.who.x + xs / 2.0, dy = static_cast<double>(node.y) - q.who.y + ys / 2.0,
           dz = static_cast<double>(node.z) - q.who.z + zs / 2.0;
    const i32 steps = static_cast<i32>(std::ceil(std::sqrt(dx * dx + dy * dy + dz * dz) / ((xs + ys + zs) / 3.0)));  // Mth.ceil
    if (steps <= 0) return true;
    const double scale = static_cast<double>(1.0f / static_cast<float>(steps));
    dx *= scale, dy *= scale, dz *= scale;
    for (i32 i = 1; i <= steps; ++i) {
        box = world::moved(box, dx, dy, dz);
        if (has_collisions(q, box)) return false;
    }
    return true;
}

u32 accepted_node(Search& q, i32 x, i32 y, i32 z, i32 jump_size, double node_height, u32 dir, PathType current_type);

// WalkNodeEvaluator.tryJumpOn: the node above - if there is room over the edge for what is narrower than a
// block to get up there.
u32 jump_on(Search& q, i32 x, i32 y, i32 z, i32 jump_size, double node_height, u32 dir, PathType current_type) {
    const u32 above = accepted_node(q, x, y + 1, z, jump_size - 1, node_height, dir, current_type);
    if (above == kNoNode) return kNoNode;
    if (q.who.width >= 1.0f) return above;
    const Node node = q.scratch.nodes[above];
    if (node.type != path::kOpen && node.type != path::kWalkable) return above;
    const double centre_x = static_cast<double>(x - kStepX[dir]) + 0.5, centre_z = static_cast<double>(z - kStepZ[dir]) + 0.5;
    const double half = static_cast<double>(q.who.width) / 2.0;
    // (An AABB orders its corners itself.)
    const double y0 = floor_level(q, floor_i(centre_x), y + 1, floor_i(centre_z)) + 0.001;
    const double y1 = static_cast<double>(q.who.height) + floor_level(q, node.x, node.y, node.z) - 0.002;
    const world::Aabb grow{{centre_x - half, std::min(y0, y1), centre_z - half},
                           {centre_x + half, std::max(y0, y1), centre_z + half}};
    return has_collisions(q, grow) ? kNoNode : above;
}

// WalkNodeEvaluator.tryFindFirstNonWaterBelow: what does not float goes down through the water.
u32 first_non_water_below(Search& q, i32 x, i32 y, i32 z, u32 best) {
    for (--y; y > q.cells.min_y(); --y) {
        const PathType t = cached_type(q, x, y, z);
        if (t != path::kWater) return best;
        best = node_with_cost(q, x, y, z, t, malus_of(q, t));
    }
    return best;
}

// WalkNodeEvaluator.tryFindFirstGroundNodeBelow: the first cell down that is not open - a node if the mob
// goes there, and blocked if it does not, or if that is further than it falls.
u32 first_ground_below(Search& q, i32 x, i32 y, i32 z) {
    for (i32 down = y - 1; down >= q.cells.min_y(); --down) {
        if (y - down > q.who.max_fall) return blocked_node(q, x, down, z);
        const PathType t = cached_type(q, x, down, z);
        const float cost = malus_of(q, t);
        if (t != path::kOpen) return cost >= 0.0f ? node_with_cost(q, x, down, z, t, cost) : blocked_node(q, x, down, z);
    }
    return blocked_node(q, x, y, z);
}

// WalkNodeEvaluator.findAcceptedNode: the node a step to (x, y, z) leads to - that cell, the one above a
// block it steps on, the ground below - or none.
u32 accepted_node(Search& q, i32 x, i32 y, i32 z, i32 jump_size, double node_height, u32 dir, PathType current_type) {
    u32 best = kNoNode;
    // getMobJumpHeight: "Math.max(1.125, (double) mob.maxUpStep())"
    if (floor_level(q, x, y, z) - node_height > std::max(1.125, static_cast<double>(q.who.max_up_step))) return kNoNode;
    const PathType type = cached_type(q, x, y, z);
    const float cost = malus_of(q, type);
    if (cost >= 0.0f) best = node_with_cost(q, x, y, z, type, cost);
    if (partial_collision(current_type) && best != kNoNode && q.scratch.nodes[best].malus >= 0.0f &&
        !reaches_without_collision(q, best))
        best = kNoNode;
    if (type == path::kWalkable || (q.who.amphibious && type == path::kWater)) return best;
    if ((best == kNoNode || q.scratch.nodes[best].malus < 0.0f) && jump_size > 0 &&
        (type != path::kFence || q.who.can_walk_over_fences) && type != path::kUnpassableRail && type != path::kTrapdoor &&
        type != path::kPowderSnow) {
        best = jump_on(q, x, y, z, jump_size, node_height, dir, current_type);
    } else if (type == path::kWater && !q.who.can_float) {  // (what swims has been answered above)
        best = first_non_water_below(q, x, y, z, best);
    } else if (type == path::kOpen) {
        best = first_ground_below(q, x, y, z);
    } else if (partial_collision(type) && best == kNoNode) {
        best = closed_node(q, x, y, z, type);
    }
    return best;
}

// WalkNodeEvaluator.isNeighborValid, isDiagonalValid (of the two beside the diagonal, and of the diagonal)
ALWAYS_INLINE bool neighbor_valid(const Search& q, u32 neighbor, u32 current) {
    if (neighbor == kNoNode) return false;
    const Node& n = q.scratch.nodes[neighbor];
    return !n.closed && (n.malus >= 0.0f || q.scratch.nodes[current].malus < 0.0f);
}
bool diagonal_valid(const Search& q, const Node& pos, u32 first, u32 second) {
    if (first == kNoNode || second == kNoNode) return false;
    const Node &ns = q.scratch.nodes[first], &ew = q.scratch.nodes[second];
    if (ns.y > pos.y || ew.y > pos.y) return false;
    if (ew.type == path::kWalkableDoor || ns.type == path::kWalkableDoor) return false;
    if (q.who.width > 1.0f && (ew.malus > 0.0f || ns.malus > 0.0f)) return false;
    // What is under half a block wide gets between two posts.
    const bool between_posts = ns.type == path::kFence && ew.type == path::kFence && static_cast<double>(q.who.width) < 0.5;
    return (ns.y < pos.y || ns.malus >= 0.0f || between_posts) && (ew.y < pos.y || ew.malus >= 0.0f || between_posts);
}
ALWAYS_INLINE bool diagonal_valid(const Search& q, u32 diagonal) {
    if (diagonal == kNoNode) return false;
    const Node& n = q.scratch.nodes[diagonal];
    return !n.closed && n.type != path::kWalkableDoor && n.malus >= 0.0f;
}

// WalkNodeEvaluator.canStartAt
bool can_start_at(Search& q, i32 x, i32 y, i32 z) {
    const PathType t = cached_type(q, x, y, z);
    return t != path::kOpen && malus_of(q, t) >= 0.0f;
}

}  // namespace

PathType type_of_box(Search& q, i32 x, i32 y, i32 z) { return cached_type(q, x, y, z); }

// WalkNodeEvaluator.getStartNode
u32 start_node(Search& q, i32 x, i32 y, i32 z) {
    const u32 n = q.scratch.node(x, y, z);
    const Node at = q.scratch.nodes[n];
    const PathType t = cached_type(q, at.x, at.y, at.z);
    q.scratch.nodes[n].type = t;
    q.scratch.nodes[n].malus = malus_of(q, t);
    return n;
}

// WalkNodeEvaluator.getStart: the cell the mob's way begins in - where it stands; above the fluid it stands
// on or floats in; below it, on the first thing that is in the way, if it is in the air - or, if that is no
// place to start from, one of the corners of its box that is.
u32 walk_start(Search& q) {
    const Walker& mob = q.who;
    // AmphibiousNodeEvaluator.getStart: "if (!mob.isInWater()) return super.getStart(); return getStartNode(new
    // BlockPos(Mth.floor(box.minX), Mth.floor(box.minY + 0.5), Mth.floor(box.minZ)))" - a frog's: of "box.minY".
    if (mob.amphibious && mob.in_floatable_fluid) {
        const double low = mob.frog ? mob.box.min[1] : mob.box.min[1] + 0.5;
        return start_node(q, floor_i(mob.box.min[0]), floor_i(low), floor_i(mob.box.min[2]));
    }
    const i32 bx = floor_i(mob.x), bz = floor_i(mob.z);
    i32 start_y = floor_i(mob.y);  // getBlockY()
    BlockState state = q.cells.block(bx, start_y, bz);
    const auto stands_on = [&](BlockState s) {  // mob.canStandOnFluid(state.getFluidState())
        return mob.stands_on_lava && (world::fluid::kFlags[world::fluid_of(s)] & world::fluid::kInLava) != 0;
    };
    if (stands_on(state)) {
        while (stands_on(state)) state = q.cells.block(bx, ++start_y, bz);
        --start_y;
    } else if (mob.can_float && mob.in_floatable_fluid) {
        while (world::floats_things(state)) state = q.cells.block(bx, ++start_y, bz);
        --start_y;
    } else if (mob.on_ground) {
        start_y = floor_i(mob.y + 0.5);
    } else {
        // (From the top of the world, if it is higher up: there is air over it.)
        for (i32 y = std::min(floor_i(mob.y + 1.0), q.cells.max_y() + 1); y > q.cells.min_y();) {
            start_y = y;
            --y;
            const BlockState below = q.cells.block(bx, y, bz);
            if (!world::is_air(below) && !pathfindable_land(below)) break;
        }
    }
    if (!can_start_at(q, bx, start_y, bz)) {
        const world::Aabb& box = mob.box;
        const double corners[4][2] = {
            {box.min[0], box.min[2]}, {box.min[0], box.max[2]}, {box.max[0], box.min[2]}, {box.max[0], box.max[2]}};
        for (const auto& corner : corners) {
            const i32 x = floor_i(corner[0]), z = floor_i(corner[1]);
            if (can_start_at(q, x, start_y, z)) return start_node(q, x, start_y, z);
        }
    }
    return start_node(q, bx, start_y, bz);
}

// WalkNodeEvaluator.getNeighbors: the four beside the node, then the four diagonals - each between two that
// were found, and only where no corner is cut.
u32 walk_neighbors(Search& q, u32 current, u32* out) {
    const Node pos = q.scratch.nodes[current];
    u32 count = 0;
    i32 jump_size = 0;
    const PathType above = cached_type(q, pos.x, pos.y + 1, pos.z);
    const PathType type = cached_type(q, pos.x, pos.y, pos.z);
    if (malus_of(q, above) >= 0.0f && type != path::kStickyHoney)
        jump_size = static_cast<i32>(std::floor(std::max(1.0f, q.who.max_up_step)));
    const double height = floor_level(q, pos.x, pos.y, pos.z);
    u32 beside[4];
    for (u32 dir = 0; dir < 4; ++dir) {
        beside[dir] = accepted_node(q, pos.x + kStepX[dir], pos.y, pos.z + kStepZ[dir], jump_size, height, dir, type);
        if (neighbor_valid(q, beside[dir], current)) out[count++] = beside[dir];
    }
    for (u32 dir = 0; dir < 4; ++dir) {
        const u32 second = (dir + 1) & 3;  // getClockWise()
        if (!diagonal_valid(q, pos, beside[dir], beside[second])) continue;
        const u32 diagonal = accepted_node(q, pos.x + kStepX[dir] + kStepX[second], pos.y, pos.z + kStepZ[dir] + kStepZ[second],
                                           jump_size, height, dir, type);
        if (diagonal_valid(q, diagonal)) out[count++] = diagonal;
    }
    if (LIKELY(!q.who.amphibious)) return count;
    // AmphibiousNodeEvaluator.getNeighbors, behind super's: the cells right over and right below, both looked at
    // before either is taken - up, then down - and taken where they are water (isVerticalNeighborValid).
    const u32 up = accepted_node(q, pos.x, pos.y + 1, pos.z, std::max(0, jump_size - 1), height, kVertical, type);
    const u32 down = accepted_node(q, pos.x, pos.y - 1, pos.z, jump_size, height, kVertical, type);
    if (neighbor_valid(q, up, current) && q.scratch.nodes[up].type == path::kWater) out[count++] = up;
    if (neighbor_valid(q, down, current) && q.scratch.nodes[down].type == path::kWater && type != path::kTrapdoor)
        out[count++] = down;
    // "if (neighbor.type == WATER && prefersShallowSwimming && neighbor.y < level.getSeaLevel() - 10) neighbor.costMalus++"
    // - once more with every node it is a neighbour of.
    if (q.who.shallow) {
        for (u32 i = 0; i < count; ++i) {
            Node& n = q.scratch.nodes[out[i]];
            if (n.type == path::kWater && n.y < q.who.sea_level - 10) n.malus = n.malus + 1.0f;
        }
    }
    return count;
}

}  // namespace ai::detail

void ai::bind_to_home(Walker& who, const i32 home[3]) {
    who.bound = true;
    std::copy_n(home, 3, who.home);
    who.home_sqr = detail::block_distance_sqr(home, detail::floor_i(who.x), detail::floor_i(who.y), detail::floor_i(who.z));
}

void ai::swimming_malus(const float* own, float out[path::kTypeCount]) {
    std::copy_n(own, path::kTypeCount, out);
    out[path::kWater] = 0.0f, out[path::kWalkable] = 6.0f, out[path::kWaterBorder] = 4.0f;
}
