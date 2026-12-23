// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/path.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace ai {

// ---------------------------------------------------------------------------------------- paths

bool Path::same_as(const Path* o) const {
    if (!o || o->count != count) return false;
    const PathNode *a = nodes(), *b = o->nodes();
    for (u32 i = 0; i < count; ++i)
        if (a[i].x != b[i].x || a[i].y != b[i].y || a[i].z != b[i].z) return false;
    return true;
}

PathPool::~PathPool() {
    for (auto& list : free_)
        for (Path* p : list) std::free(p);  // (one that was dropped has no debug data any more)
}

Path* PathPool::make(u32 nodes) {
    u32 cls = 0;
    while (cls < kClasses && (8u << cls) < nodes) ++cls;
    Path* p;
    if (cls < kClasses && !free_[cls].empty()) {
        p = free_[cls].back();
        free_[cls].pop_back();
    } else {
        const usize room = cls < kClasses ? 8u << cls : nodes;
        p = static_cast<Path*>(std::malloc(sizeof(Path) + room * sizeof(PathNode)));
        if (!p) std::abort();
    }
    p->count = nodes;
    p->next = 0;
    p->size_class = static_cast<u8>(cls);
    p->debug = nullptr;
    return p;
}

void PathPool::drop(Path* p) {
    if (!p) return;
    if (UNLIKELY(p->debug != nullptr)) {
        delete p->debug;
        p->debug = nullptr;
    }
    if (p->size_class < kClasses)
        free_[p->size_class].push_back(p);
    else
        std::free(p);
}

// ---------------------------------------------------------------------------------------- the scratch

PathScratch::PathScratch()
    : slots_(1024, NodeSlot{0, 0, 0}), types_(4096, TypeSlot{0, 0, 0}), slot_mask_(1023), type_mask_(4095) {
    nodes.reserve(512);
    heap_.reserve(128);
}

void PathScratch::begin() {
    nodes.clear();
    heap_.clear();
    type_count_ = 0;
    if (++stamp_ == 0) {  // (the count came round: what an old search left must not read as this one's)
        for (NodeSlot& s : slots_) s.stamp = 0;
        for (TypeSlot& s : types_) s.stamp = 0;
        stamp_ = 1;
    }
}

u32 PathScratch::node(i32 x, i32 y, i32 z) {
    const i32 key = node_hash(x, y, z);
    for (u32 i = (static_cast<u32>(key) * 0x9E3779B9u >> 12) & slot_mask_;; i = (i + 1) & slot_mask_) {
        NodeSlot& s = slots_[i];
        if (s.stamp != stamp_) {
            s = {key, stamp_, static_cast<u32>(nodes.size())};
            nodes.push_back(Node{x, y, z});
            if (UNLIKELY(nodes.size() * 2 > slots_.size())) grow_nodes();
            return static_cast<u32>(nodes.size() - 1);
        }
        if (s.key == key) return s.node;
    }
}

void PathScratch::grow_nodes() {
    slot_mask_ = slot_mask_ * 2 + 1;
    slots_.assign(slot_mask_ + 1, NodeSlot{0, 0, 0});
    for (u32 n = 0; n < nodes.size(); ++n) {
        const i32 key = node_hash(nodes[n].x, nodes[n].y, nodes[n].z);
        u32 i = (static_cast<u32>(key) * 0x9E3779B9u >> 12) & slot_mask_;
        while (slots_[i].stamp == stamp_) i = (i + 1) & slot_mask_;
        slots_[i] = {key, stamp_, n};
    }
}

void PathScratch::cache_type(i32 x, i32 y, i32 z, PathType t) {
    const u64 key = proto::pack_block_pos(x, y, z);
    u32 i = type_slot(key);
    while (types_[i].stamp == stamp_) i = (i + 1) & type_mask_;
    types_[i] = {key, stamp_, t};
    if (UNLIKELY(++type_count_ * 2 > types_.size())) grow_types();
}

void PathScratch::grow_types() {
    std::vector<TypeSlot> old;
    old.swap(types_);
    type_mask_ = type_mask_ * 2 + 1;
    types_.assign(type_mask_ + 1, TypeSlot{0, 0, 0});
    for (const TypeSlot& s : old) {
        if (s.stamp != stamp_) continue;
        u32 i = type_slot(s.key);
        while (types_[i].stamp == stamp_) i = (i + 1) & type_mask_;
        types_[i] = s;
    }
}

// BinaryHeap.insert: at the end, and up.
void PathScratch::open_insert(u32 n) {
    DCHECK(nodes[n].heap_idx < 0);
    heap_.push_back(n);
    nodes[n].heap_idx = static_cast<i32>(heap_.size() - 1);
    up_heap(static_cast<u32>(heap_.size() - 1));
}

// BinaryHeap.pop: the first, the last in its place, and down.
u32 PathScratch::open_pop() {
    const u32 popped = heap_[0];
    heap_[0] = heap_.back();
    heap_.pop_back();
    if (!heap_.empty()) down_heap(0);
    nodes[popped].heap_idx = -1;
    return popped;
}

// BinaryHeap.changeCost: up for a cost that is less, down for any other.
void PathScratch::open_change_cost(u32 n, float cost) {
    const float old = nodes[n].f;
    nodes[n].f = cost;
    if (cost < old)
        up_heap(static_cast<u32>(nodes[n].heap_idx));
    else
        down_heap(static_cast<u32>(nodes[n].heap_idx));
}

// BinaryHeap.upHeap: past every parent that costs more - and no further than one that costs as much.
void PathScratch::up_heap(u32 idx) {
    const u32 n = heap_[idx];
    const float cost = nodes[n].f;
    while (idx > 0) {
        const u32 parent_idx = (idx - 1) >> 1;
        const u32 parent = heap_[parent_idx];
        if (!(cost < nodes[parent].f)) break;
        heap_[idx] = parent;
        nodes[parent].heap_idx = static_cast<i32>(idx);
        idx = parent_idx;
    }
    heap_[idx] = n;
    nodes[n].heap_idx = static_cast<i32>(idx);
}

// BinaryHeap.downHeap: to the left child when that costs less than the right, else to the right - a child
// that costs as much as the node stays below it.
void PathScratch::down_heap(u32 idx) {
    const u32 n = heap_[idx];
    const float cost = nodes[n].f;
    const u32 size = static_cast<u32>(heap_.size());
    for (;;) {
        const u32 left_idx = 1 + (idx << 1), right_idx = left_idx + 1;
        if (left_idx >= size) break;
        const u32 left = heap_[left_idx];
        const float left_cost = nodes[left].f;
        u32 right = kNoNode;
        float right_cost = std::numeric_limits<float>::infinity();
        if (right_idx < size) {
            right = heap_[right_idx];
            right_cost = nodes[right].f;
        }
        if (left_cost < right_cost) {
            if (!(left_cost < cost)) break;
            heap_[idx] = left;
            nodes[left].heap_idx = static_cast<i32>(idx);
            idx = left_idx;
        } else {
            if (!(right_cost < cost)) break;
            heap_[idx] = right;
            nodes[right].heap_idx = static_cast<i32>(idx);
            idx = right_idx;
        }
    }
    heap_[idx] = n;
    nodes[n].heap_idx = static_cast<i32>(idx);
}

// ---------------------------------------------------------------------------------------- the search

namespace {

// Mth.sqrt(float): the double's root, as a float.
ALWAYS_INLINE float mth_sqrt(float v) { return static_cast<float>(std::sqrt(static_cast<double>(v))); }

// Node.distanceTo(Node) and (BlockPos): floats, squared and added as floats - of the differences of ints, which wrap: the place a
// way is asked to may be one that a tag says, which is any.
ALWAYS_INLINE float distance(i32 ax, i32 ay, i32 az, i32 bx, i32 by, i32 bz) {
    const float xd = static_cast<float>(java_sub(bx, ax)), yd = static_cast<float>(java_sub(by, ay)),
                zd = static_cast<float>(java_sub(bz, az));
    return mth_sqrt(xd * xd + yd * yd + zd * zd);
}
// Node.distanceManhattan
ALWAYS_INLINE float manhattan(i32 ax, i32 ay, i32 az, i32 bx, i32 by, i32 bz) {
    const auto apart = [](i32 a, i32 b) {
        const i32 d = java_sub(b, a);
        return static_cast<float>(d < 0 ? java_sub(0, d) : d);
    };
    return apart(ax, bx) + apart(ay, by) + apart(az, bz);
}

// Target: a node of its own (not the map's) at a target's cell, the nearest node the search came by
// (updateBest), and whether a node within reach was taken off the heap.
struct Target {
    i32 x, y, z;          // the node it was made of: NodeEvaluator.getTargetNodeAt
    proto::BlockPos pos;  // what was asked for: the map's value
    float best_h = std::numeric_limits<float>::max();
    u32 best = kNoNode;
    bool reached = false;
};

// Where a java.util.HashMap of `capacity` buckets keeps a key of that hashCode.
ALWAYS_INLINE u32 bucket(i32 hash, u32 capacity) {
    const u32 h = static_cast<u32>(hash);
    return (h ^ (h >> 16)) & (capacity - 1);
}
// In which order such a map is walked: by bucket, and within one as they were put.
void map_order(std::span<Target*> list, u32 capacity) {
    std::stable_sort(list.begin(), list.end(), [capacity](const Target* a, const Target* b) {
        return bucket(node_hash(a->x, a->y, a->z), capacity) < bucket(node_hash(b->x, b->y, b->z), capacity);
    });
}

u32 chain_length(const std::vector<Node>& nodes, u32 n) {
    u32 count = 1;
    while (nodes[n].came_from != kNoNode) n = nodes[n].came_from, ++count;
    return count;
}

DebugNode debug_node(const Node& n) { return {n.x, n.y, n.z, n.walked, n.malus, n.closed, n.type, n.f}; }

}  // namespace

Path* find_path(const world::Dimension& blocks, const Walker& who, std::span<const proto::BlockPos> asked, const PathAsk& ask,
                PathScratch& s, PathPool& pool, PathDebug* debug) {
    if (asked.empty()) return nullptr;
    s.begin();
    // NodeEvaluator.prepare: how many cells the mob is wide and tall.
    detail::Search q{Cells(blocks), who, s, static_cast<i32>(std::floor(who.width + 1.0f)),
                     static_cast<i32>(std::floor(who.height + 1.0f))};
    const u32 from = UNLIKELY(who.flies)   ? detail::fly_start(q)
                     : UNLIKELY(who.swims) ? detail::swim_start(q)
                                           : detail::walk_start(q);

    // "targets.stream().collect(toMap(pos -> nodeEvaluator.getTarget(pos), identity()))": a Target is made of the
    // map's node at its cell - which is then there, for whatever asks for that key - and the targets are walked
    // in the order of that HashMap from here on. Nearly every search has one.
    Target one;
    Target* one_listed = &one;
    std::vector<Target> many;  // (more than one target: allocated, and rare)
    std::vector<Target*> many_listed;
    std::span<Target*> targets(&one_listed, 1);
    const auto make_target = [&](Target& t, const proto::BlockPos& pos) {
        const Node& n = s.nodes[s.node(pos.x, pos.y, pos.z)];
        t.x = n.x, t.y = n.y, t.z = n.z;
        t.pos = pos;
    };
    if (LIKELY(asked.size() == 1)) {
        make_target(one, asked[0]);
    } else {
        many.resize(asked.size());
        for (u32 i = 0; i < asked.size(); ++i) {
            make_target(many[i], asked[i]);
            many_listed.push_back(&many[i]);
        }
        targets = many_listed;
        u32 capacity = 16;  // (a HashMap as it has grown: twice the buckets whenever three quarters are taken)
        while (targets.size() > capacity / 4 * 3) capacity *= 2;
        map_order(targets, capacity);
    }

    // PathFinder.getBestH: how far the node is from the nearest target - and every target remembers the
    // nearest node it was asked about, the first of two as near.
    const auto best_h = [&](u32 n) {
        const Node& node = s.nodes[n];
        float best = std::numeric_limits<float>::max();
        for (Target* t : targets) {
            const float h = distance(node.x, node.y, node.z, t->x, t->y, t->z);
            if (h < t->best_h) t->best_h = h, t->best = n;
            best = std::min(h, best);
        }
        return best;
    };

    s.nodes[from].g = 0;
    s.nodes[from].h = best_h(from);  // (the start's alone is not multiplied)
    s.nodes[from].f = s.nodes[from].h;
    s.open_insert(from);
    if (debug) debug->nodes.clear(), debug->open.clear(), debug->closed.clear(), debug->targets.clear();

    const i32 fx = s.nodes[from].x, fy = s.nodes[from].y, fz = s.nodes[from].z;
    const i32 max_visited = static_cast<i32>(static_cast<float>(ask.max_visited) * ask.visited_multiplier);
    const float reach = static_cast<float>(ask.reach);
    i32 count = 0;
    bool any_reached = false;
    u32 neighbors[32];
    std::vector<u32> closed;  // (only for an operator who asks)
    while (!s.open_empty()) {
        if (++count >= max_visited) break;
        const u32 current = s.open_pop();
        s.nodes[current].closed = true;
        const i32 cx = s.nodes[current].x, cy = s.nodes[current].y, cz = s.nodes[current].z;
        for (Target* t : targets) {
            if (manhattan(cx, cy, cz, t->x, t->y, t->z) <= reach) t->reached = any_reached = true;
        }
        if (any_reached) break;
        if (debug) closed.push_back(current);
        if (!(distance(cx, cy, cz, fx, fy, fz) < ask.max_length)) continue;
        const u32 n = UNLIKELY(who.flies)   ? detail::fly_neighbors(q, current, neighbors)
                      : UNLIKELY(who.swims) ? detail::swim_neighbors(q, current, neighbors)
                                            : detail::walk_neighbors(q, current, neighbors);
        for (u32 i = 0; i < n; ++i) {
            const u32 neighbor = neighbors[i];
            Node& to = s.nodes[neighbor];
            const Node& at = s.nodes[current];
            const i32 from_y = UNLIKELY(who.level_steps) ? to.y : at.y;
            const float step = distance(at.x, from_y, at.z, to.x, to.y, to.z);
            to.walked = at.walked + step;  // (written whether the node is taken or not: an operator is shown it)
            const float tentative = at.g + step + to.malus;
            if (to.walked < ask.max_length && (to.heap_idx < 0 || tentative < to.g)) {
                to.came_from = current;
                to.g = tentative;
                to.h = best_h(neighbor) * 1.5f;  // FUDGING
                if (to.heap_idx >= 0) {
                    s.open_change_cost(neighbor, to.g + to.h);
                } else {
                    to.f = to.g + to.h;
                    s.open_insert(neighbor);
                }
            }
        }
    }

    // Of the targets reached, the path of fewest nodes; with none reached, to each target its best node, and of
    // those paths the one that ends nearest its target, then the one of fewest nodes. The first of equals - in
    // the order of the set they are walked in: the targets reached are a HashSet of their own.
    const Target* chosen = nullptr;
    u32 chosen_count = 0;
    float chosen_dist = 0;
    if (targets.size() == 1) {
        chosen = targets[0];
        chosen_count = chain_length(s.nodes, chosen->best);
    } else if (any_reached) {
        std::vector<Target*> reached;
        for (Target* t : targets)
            if (t->reached) reached.push_back(t);
        // Sets.newHashSetWithExpectedSize(targets.size()): room for so many without growing.
        const usize expected = targets.size();
        const usize room = expected < 3 ? expected + 1 : static_cast<usize>(std::ceil(static_cast<double>(expected) / 0.75));
        u32 capacity = 1;
        while (capacity < room) capacity *= 2;
        map_order(reached, capacity);
        for (const Target* t : reached) {
            const u32 nodes = chain_length(s.nodes, t->best);
            if (!chosen || nodes < chosen_count) chosen = t, chosen_count = nodes;
        }
    } else {
        for (const Target* t : targets) {
            const u32 nodes = chain_length(s.nodes, t->best);
            const Node& last = s.nodes[t->best];
            const float dist = manhattan(last.x, last.y, last.z, t->pos.x, t->pos.y, t->pos.z);
            if (!chosen || dist < chosen_dist || (dist == chosen_dist && nodes < chosen_count))
                chosen = t, chosen_count = nodes, chosen_dist = dist;
        }
    }

    // PathFinder.reconstructPath: from the node back to where it came from.
    Path* out = pool.make(chosen_count);
    PathNode* nodes = out->nodes();
    u32 n = chosen->best;
    for (u32 i = chosen_count; i-- > 0; n = s.nodes[n].came_from)
        nodes[i] = {s.nodes[n].x, s.nodes[n].y, s.nodes[n].z, s.nodes[n].type};
    out->target = chosen->pos;
    out->reached = any_reached;
    const PathNode& last = nodes[chosen_count - 1];
    out->dist_to_target = manhattan(last.x, last.y, last.z, chosen->pos.x, chosen->pos.y, chosen->pos.z);
    if (debug) {
        debug->nodes.resize(chosen_count);
        n = chosen->best;
        for (u32 i = chosen_count; i-- > 0; n = s.nodes[n].came_from) debug->nodes[i] = debug_node(s.nodes[n]);
        for (u32 open : s.heap()) debug->open.push_back(debug_node(s.nodes[open]));
        for (u32 shut : closed) debug->closed.push_back(debug_node(s.nodes[shut]));
        for (const Target* t : targets) debug->targets.push_back({t->x, t->y, t->z});
    }
    return out;
}

}  // namespace ai
