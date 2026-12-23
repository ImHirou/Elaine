// SPDX-License-Identifier: GPL-3.0-or-later
// The path search: net.minecraft.world.level.pathfinder of 26.3 - PathFinder, BinaryHeap, Node, Target,
// Path - and the evaluators that say what the neighbours of a node are (walk_nodes.cpp:
// WalkNodeEvaluator; swim_nodes.cpp: SwimNodeEvaluator; fly_nodes.cpp: FlyNodeEvaluator). docs/conventions/pathfinding.md is the
// rule of this file.
//
// A path is vanilla's, node for node: which way a mob takes round a fence is seen, and farms are built on
// it. So the order is vanilla's and is not improved - the heap is BinaryHeap method for method (which of two
// nodes of one f comes out first is its history), the neighbours come in WalkNodeEvaluator's order, a cost
// is a float where vanilla has a float, and a node is one record a key, the key being Node.createHash
// (two positions 256 apart in height are one node there, and here). tests/unit/path_test.cpp holds the
// search to paths a vanilla server found itself, with its open and closed sets
// (tools/vanilla/mob_probe.py).
//
// What is ours is what a search costs: the type of a cell is a table (path_type.hpp), nothing is
// allocated once the scratch has grown, and a search is a pure function of the blocks, the walker and
// the targets - no game, no entity table, no clock.
#pragma once

#include <span>
#include <vector>

#include "ai/path_type.hpp"
#include "ai/random.hpp"
#include "proto/wire.hpp"
#include "world/collide.hpp"

namespace ai {

// ---------------------------------------------------------------------------------------- what is asked

// What NodeEvaluator reads of its mob, as plain numbers made by whoever asks, for this one search.
struct Walker {
    double x, y, z;       // Entity.position()
    world::Aabb box;      // getBoundingBox()
    float width, height;  // getBbWidth(), getBbHeight()
    bool on_ground = true;
    bool in_floatable_fluid = false;  // Entity.isInFloatableFluid(): in water
    bool can_float = false;           // NodeEvaluator.canFloat: a FloatGoal sets it
    bool can_open_doors = false, can_pass_doors = true, can_walk_over_fences = false;
    bool stands_on_lava = false;  // LivingEntity.canStandOnFluid: a strider's, of lava
    bool level_steps = false;     // PathFinder.distance: "from.distanceToXZ(to)", a warden's - up or down is no way at all
    float max_up_step;            // maxUpStep(): its STEP_HEIGHT
    i32 max_fall;                 // Mob.getMaxFallDistance(): its health, its target and the difficulty are in it
    const float* malus;           // Mob.getPathfindingMalus by PathType: a row of gen::mobs::kMalus, or the mind's own
    world::Who who;               // who it is to a collision shape that asks (CollisionContext.of(mob))
    // ---- of what walks and swims (AmphibiousNodeEvaluator; its malus is swimming_malus's)
    bool amphibious = false;
    bool shallow = false;  // prefersShallowSwimming: water ten blocks and more below the sea's level costs one more
    bool frog = false;     // Frog.FrogNodeEvaluator: a cell over a lily pad or a big dripleaf is open
    i32 sea_level = 0;     // Level.getSeaLevel(), of what is `shallow`
    // ---- of what only swims (SwimNodeEvaluator: swim_nodes.cpp), and of that what goes through the air over the water
    bool swims = false;
    bool breaches = false;  // allowBreaching: a dolphin's
    // ---- of a creaking that is bound to a heart (Creaking.HomeNodeEvaluator): the heart's block, and how far from it the mob
    // is ("homePos.distSqr(context.mobPosition())") - a cell further than thirty-two blocks from the one, and no nearer than the
    // mob itself is, is BLOCKED
    bool bound = false;
    i32 home[3] = {0, 0, 0};
    double home_sqr = 0;
    // ---- of what flies (FlyNodeEvaluator: fly_nodes.cpp)
    bool flies = false;
    // Mob.getRandom(): what is less than a block large draws the cells about it that it may set out from, where its own is no
    // place to. Null: it sets out from its own.
    const Random* draws = nullptr;
    bool operator==(const Walker&) const = default;  // (the malus by its row: what is in one does not change)
};
// AmphibiousNodeEvaluator.prepare: what a path type costs such a mob for the length of a search - water nothing, a
// place to walk six, one beside water four - and else what it costs it anyway. (done() gives back the last two:
// water costs it nothing from its first search on - Nav::water_free.)
void swimming_malus(const float* own, float out[path::kTypeCount]);
// Creaking.HomeNodeEvaluator: from now on `who` is bound to the heart at `home`. (Its place is set already: how far it is itself
// is part of the rule.)
void bind_to_home(Walker& who, const i32 home[3]);

// What PathFinder.findPath is asked, and what its PathFinder was made with.
struct PathAsk {
    float max_length;                 // maxPathLength
    i32 reach;                        // reachRange: a node this near a target (distanceManhattan) reaches it
    i32 max_visited;                  // PathFinder.maxVisitedNodes
    float visited_multiplier = 1.0f;  // maxVisitedNodesMultiplier
    bool operator==(const PathAsk&) const = default;
};

// ---------------------------------------------------------------------------------------- what is answered

struct PathNode {
    i32 x, y, z;
    PathType type;
};
struct PathDebug;

// Path: its nodes, where it leads, whether that was reached, and how far along it its mob is. It lives in
// a PathPool and belongs to one navigation or one goal at a time; whoever drops it gives it back.
struct Path {
    u32 count;               // getNodeCount()
    u32 next;                // nextNodeIndex
    proto::BlockPos target;  // getTarget()
    float dist_to_target;    // getDistToTarget(): the last node's distanceManhattan to the target
    bool reached;            // canReach()
    u8 size_class;           // (the pool's)
    // Path.debugData: what its search looked at, kept only while an operator is subscribed to entity_paths
    // (PathFinder.captureDebug). The path's own: gone with it.
    PathDebug* debug;
    PathNode* nodes() { return reinterpret_cast<PathNode*>(this + 1); }
    const PathNode* nodes() const { return reinterpret_cast<const PathNode*>(this + 1); }
    bool done() const { return next >= count; }  // isDone()
    // Path.sameAs: the same nodes (Node.equals: the positions).
    bool same_as(const Path* o) const;
};

// Where paths are kept: by size, so that a search allocates nothing once paths of its length have been.
class PathPool {
  public:
    PathPool() = default;
    ~PathPool();
    PathPool(const PathPool&) = delete;
    PathPool& operator=(const PathPool&) = delete;
    Path* make(u32 nodes);  // room for so many; count is set, the nodes are the caller's to write
    void drop(Path* p);     // null: nothing
    u64 next_debug_id() { return ++debug_serial_; }

  private:
    static constexpr u32 kClasses = 9;  // 8, 16 ... 2048 nodes; a longer one is the heap's own
    std::vector<Path*> free_[kClasses];
    u64 debug_serial_ = 0;
};

// What a vanilla server keeps of a search while an operator is subscribed to entity_paths
// (PathFinder.captureDebug -> Path.DebugData), and tells: the nodes of the path as the search left them,
// the open set as the heap holds it, the closed set (a HashSet there: its order is nobody's), the targets.
struct DebugNode {
    i32 x, y, z;
    float walked, malus;  // walkedDistance, costMalus
    bool closed;
    PathType type;
    float f;
};
struct PathDebug {
    std::vector<DebugNode> nodes, open, closed;
    std::vector<proto::BlockPos> targets;
    u64 id =
        0;  // which search it is of, to whoever tells of it (PathPool::next_debug_id; Path.equals asks "debugData == debugData")
};

// ---------------------------------------------------------------------------------------- the search's own

inline constexpr u32 kNoNode = ~0u;

// Node. A record a key (Node.createHash) for the length of a search; referred to by its index, which a
// search that makes more nodes does not move.
struct Node {
    i32 x, y, z;
    i32 heap_idx = -1;  // where it is in the open set; below nought: not in it
    float g = 0, h = 0, f = 0;
    float walked = 0;  // walkedDistance
    float malus = 0;   // costMalus
    u32 came_from = kNoNode;
    PathType type = path::kBlocked;
    bool closed = false;
};

// Everything a search allocates, kept by the caller and reused: the node records and the table from key
// to node, the heap, the types of the mob's box by position (pathTypesByPosCacheByMob). Cleared by a
// count, not by a sweep.
class PathScratch {
  public:
    PathScratch();
    void begin();  // a new search: no node, nothing remembered

    // NodeEvaluator.getNode(x, y, z): the node of that key - made if there is none, and then at (x, y, z).
    u32 node(i32 x, i32 y, i32 z);
    // WalkNodeEvaluator.getCachedPathType's map: false if the position was not asked in this search.
    ALWAYS_INLINE bool cached_type(i32 x, i32 y, i32 z, PathType& out) const {
        const u64 key = proto::pack_block_pos(x, y, z);
        for (u32 i = type_slot(key);; i = (i + 1) & type_mask_) {
            const TypeSlot& s = types_[i];
            if (s.stamp != stamp_) return false;
            if (s.key == key) {
                out = s.type;
                return true;
            }
        }
    }
    void cache_type(i32 x, i32 y, i32 z, PathType t);

    // ---- BinaryHeap, method for method
    bool open_empty() const { return heap_.empty(); }
    void open_insert(u32 n);
    u32 open_pop();
    void open_change_cost(u32 n, float cost);

    std::vector<Node> nodes;
    const std::vector<u32>& heap() const { return heap_; }

  private:
    struct NodeSlot {
        i32 key;
        u32 stamp;
        u32 node;
    };
    struct TypeSlot {
        u64 key;
        u32 stamp;
        PathType type;
    };
    ALWAYS_INLINE u32 type_slot(u64 key) const { return static_cast<u32>((key * 0x9E3779B97F4A7C15ull) >> 40) & type_mask_; }
    void up_heap(u32 idx);
    void down_heap(u32 idx);
    void grow_nodes();
    void grow_types();

    std::vector<NodeSlot> slots_;
    std::vector<TypeSlot> types_;
    std::vector<u32> heap_;
    u32 slot_mask_, type_mask_;
    u32 stamp_ = 0;
    u32 type_count_ = 0;
};

// Node.createHash: the key of a node - eight bits of y, fifteen of x and of z (of which the shift keeps
// eight), and a sign each.
ALWAYS_INLINE constexpr i32 node_hash(i32 x, i32 y, i32 z) {
    return static_cast<i32>((static_cast<u32>(y) & 0xFF) | ((static_cast<u32>(x) & 0x7FFF) << 8) |
                            ((static_cast<u32>(z) & 0x7FFF) << 24) | (x < 0 ? 0x80000000u : 0u) | (z < 0 ? 0x8000u : 0u));
}

namespace detail {

// One search, as its evaluator sees it.
struct Search {
    Cells cells;
    const Walker& who;
    PathScratch& scratch;
    i32 width, height;  // NodeEvaluator.entityWidth (and Depth), entityHeight: floor(size + 1) cells
    i8 on_rail = -1;    // is the mob on a rail? Not asked yet: below nought
};
// WalkNodeEvaluator.getStart, getNeighbors (walk_nodes.cpp) - and AmphibiousNodeEvaluator's, of a walker that is
// one. `out`: room for 32, as PathFinder has.
u32 walk_start(Search& q);
u32 walk_neighbors(Search& q, u32 node, u32* out);
// SwimNodeEvaluator.getStart, getNeighbors (swim_nodes.cpp), of a walker that `swims`.
u32 swim_start(Search& q);
u32 swim_neighbors(Search& q, u32 node, u32* out);
// FlyNodeEvaluator.getStart, getNeighbors (fly_nodes.cpp), of a walker that `flies` - and what its getPathType makes of a cell.
u32 fly_start(Search& q);
u32 fly_neighbors(Search& q, u32 node, u32* out);
PathType fly_type(Search& q, i32 x, i32 y, i32 z);
// What the evaluators share (walk_nodes.cpp): getCachedPathType - the type of the mob's box with its corner at a cell, by the
// evaluator's own getPathType - and WalkNodeEvaluator.getStartNode, canStartAt aside.
PathType type_of_box(Search& q, i32 x, i32 y, i32 z);
u32 start_node(Search& q, i32 x, i32 y, i32 z);

}  // namespace detail

// PathFinder.findPath(region, mob, targets, maxPathLength, reachRange, maxVisitedNodesMultiplier): the way of
// `who` over `blocks` to the nearest of `targets` it can get to - or, with none reached, as near as it
// came to one. Never null for a target or more: a mob that cannot move a step gets the node it stands
// in. The path is `pool`'s, and the caller's to drop. `debug`: what an operator is told of the search.
Path* find_path(const world::Dimension& blocks, const Walker& who, std::span<const proto::BlockPos> targets, const PathAsk& ask,
                PathScratch& scratch, PathPool& pool, PathDebug* debug = nullptr);

}  // namespace ai
