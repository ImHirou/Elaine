// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/navigation.hpp"

#include <algorithm>
#include <cmath>

#include "ai/control.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"

#include PROTO_GEN_BLOCK_DATA_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace ai {

namespace mobs = proto::gen::mobs;

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }  // Mth.floor

// getMaxPathLength: "Math.max((float) mob.getAttributeValue(FOLLOW_RANGE), requiredPathLength)"
ALWAYS_INLINE float max_path_length(const Nav& nav, const Self& self) {
    return std::max(self.follow_range, nav.required_path_length);
}

// GroundPathNavigation.canUpdatePath: "mob.onGround() || mob.isInLiquid() || mob.isPassenger()". AmphibiousPathNavigation's:
// always. WaterBoundPathNavigation's: "allowBreaching || mob.isInLiquid()". FlyingPathNavigation's: "canFloat() &&
// mob.isInLiquid() || !mob.isPassenger()".
ALWAYS_INLINE bool can_update_path(const Nav& nav, const Self& self) {
    if (UNLIKELY(water_bound(nav))) return self.in_water || self.in_lava || nav.kind == mobs::kNavBreaching;
    if (UNLIKELY(flying(nav))) return !self.rides || (nav.can_float && (self.in_water || self.in_lava));
    return self.on_ground || self.in_water || self.in_lava || self.rides || amphibious(nav);
}

// GroundPathNavigation.getSurfaceY: where it is, to the half block - or, of what floats in water, the first
// cell over it that holds none (sixteen up at most).
i32 surface_y(const Nav& nav, const Self& self, const world::Dimension& blocks) {
    if (!(self.in_water && nav.can_float)) return floor_i(self.y + 0.5);
    const i32 x = floor_i(self.x), z = floor_i(self.z), by = floor_i(self.y);
    i32 surface = by;
    for (i32 steps = 0; world::floats_things(blocks.block(x, surface, z));) {
        ++surface;
        if (++steps > 16) return by;
    }
    return surface;
}
// getTempMobPos, as high as it is: the ground's at getSurfaceY, that of what goes in the water "mob.getY(0.5)" - half
// way up the mob - and FlyingPathNavigation's where it is.
double temp_mob_y(const Nav& nav, const Self& self, const world::Dimension& blocks) {
    if (UNLIKELY(flying(nav))) return self.y;
    if (UNLIKELY(in_the_water(nav))) return self.y + static_cast<double>(self.height) * 0.5;
    return static_cast<double>(surface_y(nav, self, blocks));
}

// Path.getEntityPosAtNode: the node, and half of the cells the mob is wide ("(int) (getBbWidth() + 1) * 0.5").
ALWAYS_INLINE void entity_pos_at(const PathNode& n, const Self& self, double out[3]) {
    const double half = static_cast<double>(static_cast<i32>(self.width + 1.0f)) * 0.5;
    out[0] = static_cast<double>(n.x) + half, out[1] = static_cast<double>(n.y), out[2] = static_cast<double>(n.z) + half;
}

void reset_timeout(Nav& nav) {
    nav.timeout_node[0] = nav.timeout_node[1] = nav.timeout_node[2] = 0;
    nav.timeout_timer = 0;
    nav.timeout_limit = 0;
    nav.stuck = false;
}

// PathNavigation.resetStuckCheck: from here on it has a hundred ticks to get anywhere. `mob`: getTempMobPos.
void reset_stuck_check(Nav& nav, const double mob[3]) {
    nav.last_stuck_check = nav.tick;
    nav.last_stuck_pos[0] = mob[0], nav.last_stuck_pos[1] = mob[1], nav.last_stuck_pos[2] = mob[2];
}

// PathNavigation.advancePath: on to the next node - and one that gets on is not stuck.
void advance_path(Nav& nav, const double mob[3]) {
    ++nav.path->next;
    reset_stuck_check(nav, mob);
}

// GroundPathNavigation.findSurfacePosition: a target in the air is the ground below it (or, with none, the
// first block over it), one inside solid blocks the first cell over them.
//
// Over the world and under it there is only air, and that is not gone through a cell at a time, as vanilla goes: a target is
// where a player stands, and that is where its client says - twenty million blocks up, if it says so.
proto::BlockPos surface_position(const world::Dimension& blocks, proto::BlockPos pos) {
    Cells cells(blocks);
    const i32 min_y = cells.min_y(), max_y = cells.max_y();
    if (world::is_air(cells.block(pos.x, pos.y, pos.z))) {
        i32 y = std::min(java_sub(pos.y, 1), max_y);  // (from the lowest there is that is the highest, and so it is in vanilla)
        while (y >= min_y && world::is_air(cells.block(pos.x, y, pos.z))) --y;
        if (y >= min_y) return {pos.x, y + 1, pos.z};
        y = std::max(java_add(pos.y, 1), min_y);
        while (y <= max_y && world::is_air(cells.block(pos.x, y, pos.z))) ++y;
        pos.y = y;
    }
    if (!world::is_solid(cells.block(pos.x, pos.y, pos.z))) return pos;
    i32 y = pos.y + 1;
    while (y <= max_y && world::is_solid(cells.block(pos.x, y, pos.z))) ++y;
    return {pos.x, y, pos.z};
}

// PathNavigation.trimPath: a node in a cauldron is the cell over it, and so is the next, if that is no higher.
void trim_path(Path& p, const world::Dimension& blocks) {
    PathNode* nodes = p.nodes();
    for (u32 i = 0; i < p.count; ++i) {
        const PathNode node = nodes[i];
        if (LIKELY(!(path::kWalk[blocks.block(node.x, node.y, node.z)] & path::kWalkCauldrons))) continue;
        nodes[i].y = node.y + 1;
        if (i + 1 < p.count && node.y >= nodes[i + 1].y) {
            // "node.cloneAndMove(nextNode.x, node.y + 1, nextNode.z)": the node itself, moved - its type too.
            const PathNode next = nodes[i + 1];
            nodes[i + 1] = {next.x, node.y + 1, next.z, node.type};
        }
    }
}

// Who asks, as it is now.
Walker asking(const Mind& m, const Self& self, const NavEnv& env) {
    Walker who = walker_of(self, m.nav);
    if (LIKELY(env.max_fall != nullptr)) who.max_fall = env.max_fall(env.ctx, m.slot);
    if (UNLIKELY(who.flies) && env.random.next_int) who.draws = &env.random;
    return who;
}

// PathNavigation.createPath(targets, radiusOffset, above, reachRange, maxPathLength). (Nearly always of one target.)
Path* create_path(Mind& m, const Self& self, NavEnv& env, std::span<const proto::BlockPos> targets, i32 reach, float max_length) {
    Nav& nav = m.nav;
    if (UNLIKELY(targets.empty())) return nullptr;
    if (self.y < static_cast<double>(env.blocks.min_y())) return nullptr;
    if (!can_update_path(nav, self)) return nullptr;
    if (nav.path && !nav.path->done() && nav.has_target && std::ranges::find(targets, nav.target) != targets.end())
        return nav.path;
    Walker who = asking(m, self, env);
    float swimming[path::kTypeCount];
    if (UNLIKELY(who.amphibious)) {
        swimming_malus(self.malus, swimming);
        who.malus = swimming;
        who.sea_level = env.sea_level;
        nav.water_free = true;
    }
    const PathAsk ask{max_length, reach, nav.max_visited, nav.visited_multiplier};
    PathDebug* debug = env.capture ? new PathDebug : nullptr;
    if (debug) debug->id = env.pool.next_debug_id();
    Path* found = find_path(env.blocks, who, targets, ask, env.scratch, env.pool, debug);
    if (found) {
        found->debug = debug;
        nav.target = found->target, nav.has_target = true;
        nav.reach = reach;
        reset_timeout(nav);
    } else {
        delete debug;
    }
    return found;
}

// PathNavigation.shouldTargetNextNodeInDirection: near the node it walks to, and that node lying behind
// the way to the one after it, it goes for the one after.
bool should_target_next_node(const Nav& nav, const Self& self, const NavEnv& env, const double mob[3]) {
    const Path& p = *nav.path;
    if (p.next + 1 >= p.count) return false;
    const PathNode& cur = p.nodes()[p.next];
    const double current[3] = {static_cast<double>(cur.x) + 0.5, static_cast<double>(cur.y), static_cast<double>(cur.z) + 0.5};
    const double cx = current[0] - mob[0], cy = current[1] - mob[1], cz = current[2] - mob[2];
    const double current_sqr = cx * cx + cy * cy + cz * cz;
    if (!(current_sqr < 2.0 * 2.0)) return false;  // closerThan(currentNode, 2.0)
    // "if (canMoveDirectly(mobPosition, path.getNextEntityPos(mob))) return true": never, of a navigation on the ground;
    // AmphibiousPathNavigation: in a liquid, where no block is between the two - PathNavigation.isClearForMovementBetween:
    // a line from the middle of the mob to half its height over the node. WaterBoundPathNavigation: wherever it is.
    // FlyingPathNavigation: wherever it is, from its feet, and a fluid is in the way too ("isClearForMovementBetween(mob,
    // startPos, stopPos, true)") - but of a ghastling.
    const bool flies = UNLIKELY(flying(nav));
    if (flies || (UNLIKELY(in_the_water(nav)) && (self.in_water || self.in_lava || water_bound(nav)))) {
        double to[3];
        entity_pos_at(cur, self, to);
        to[1] = to[1] + static_cast<double>(self.height) * 0.5;
        if (flies && nav.kind != mobs::kNavGhastling) {
            if (!world::clip(env.blocks, mob, to, world::ClipBlock::kCollider, world::ClipFluid::kAny).hit) return true;
        } else if (!world::clip_hits(env.blocks, mob, to)) {
            return true;
        }
    }
    const PathNode& nxt = p.nodes()[p.next + 1];
    const double nx = static_cast<double>(nxt.x) + 0.5 - mob[0], ny = static_cast<double>(nxt.y) - mob[1],
                 nz = static_cast<double>(nxt.z) + 0.5 - mob[2];
    const double next_sqr = nx * nx + ny * ny + nz * nz;
    if (!(next_sqr < current_sqr || current_sqr < 0.5)) return false;
    // "mobToNext.normalize().dot(mobToCurrent.normalize()) < 0.0" - Vec3.normalize: nothing, of what is shorter than 1e-5.
    const double cl = std::sqrt(current_sqr), nl = std::sqrt(next_sqr);
    double c[3] = {0, 0, 0}, n[3] = {0, 0, 0};
    if (!(cl < 9.999999747378752E-6)) c[0] = cx / cl, c[1] = cy / cl, c[2] = cz / cl;
    if (!(nl < 9.999999747378752E-6)) n[0] = nx / nl, n[1] = ny / nl, n[2] = nz / nl;
    return n[0] * c[0] + n[1] * c[1] + n[2] * c[2] < 0.0;
}

// PathNavigation.doStuckDetection: every hundred ticks, a path that has moved it less than a quarter of
// what its speed walks in them is given up; and so is one whose node takes three times as long as the
// way to it is.
void stuck_detection(Mind& m, NavEnv& env, const double mob[3]) {
    Nav& nav = m.nav;
    const float speed = m.steer.speed;  // mob.getSpeed()
    if (nav.tick - nav.last_stuck_check > 100) {
        const float effective = speed >= 1.0f ? speed : speed * speed;
        const float threshold = effective * 100.0f * 0.25f;
        const double dx = mob[0] - nav.last_stuck_pos[0], dy = mob[1] - nav.last_stuck_pos[1],
                     dz = mob[2] - nav.last_stuck_pos[2];
        if (dx * dx + dy * dy + dz * dz < static_cast<double>(threshold * threshold)) {
            nav.stuck = true;
            nav_stop(nav, env.pool);
        } else {
            nav.stuck = false;
        }
        reset_stuck_check(nav, mob);
    }
    if (nav.done()) return;
    const PathNode& node = nav.path->nodes()[nav.path->next];
    if (node.x == nav.timeout_node[0] && node.y == nav.timeout_node[1] && node.z == nav.timeout_node[2]) {
        nav.timeout_timer = nav.timeout_timer + (env.game_time - nav.last_timeout_check);
    } else {
        nav.timeout_node[0] = node.x, nav.timeout_node[1] = node.y, nav.timeout_node[2] = node.z;
        const double dx = mob[0] - (static_cast<double>(node.x) + 0.5), dy = mob[1] - static_cast<double>(node.y),
                     dz = mob[2] - (static_cast<double>(node.z) + 0.5);
        const double to_node = std::sqrt(dx * dx + dy * dy + dz * dz);
        nav.timeout_limit = speed > 0.0f ? to_node / static_cast<double>(speed) * 20.0 : 0.0;
    }
    if (nav.timeout_limit > 0.0 && static_cast<double>(nav.timeout_timer) > nav.timeout_limit * 3.0) {
        reset_timeout(nav);  // timeoutPath
        nav_stop(nav, env.pool);
    }
    nav.last_timeout_check = env.game_time;
}

// PathNavigation.followThePath
void follow_the_path(Mind& m, const Self& self, NavEnv& env) {
    Nav& nav = m.nav;
    const double mob[3] = {self.x, temp_mob_y(nav, self, env.blocks), self.z};  // getTempMobPos
    nav.max_distance_to_waypoint = self.width > 0.75f ? self.width / 2.0f : 0.75f - self.width / 2.0f;
    const Path& p = *nav.path;
    const PathNode& node = p.nodes()[p.next];
    const double xd = std::fabs(self.x - (static_cast<double>(node.x) + 0.5));
    const double yd = std::fabs(self.y - static_cast<double>(node.y));
    const double zd = std::fabs(self.z - (static_cast<double>(node.z) + 0.5));
    const double most = static_cast<double>(nav.max_distance_to_waypoint);
    // getMaxVerticalDistanceToWaypoint: a block, and half of one of what only swims.
    const bool close = xd < most && zd < most && yd < (UNLIKELY(water_bound(nav)) ? 0.5 : 1.0);
    // canCutCorner: not by what burns or pricks, and not through a door - Frog.FrogPathNavigation's: nor beside water.
    const bool may_cut = node.type != path::kFireInNeighbor && node.type != path::kDamagingInNeighbor &&
                         node.type != path::kWalkableDoor && !(node.type == path::kWaterBorder && nav.kind == mobs::kNavFrog);
    if (close || (may_cut && should_target_next_node(nav, self, env, mob))) advance_path(nav, mob);
    stuck_detection(m, env, mob);
}

}  // namespace

Walker walker_of(const Self& self, const Nav& nav) {
    Walker w{};
    w.x = self.x, w.y = self.y, w.z = self.z;
    w.box = world::entity_box(self.x, self.y, self.z, self.width, self.height);
    w.width = self.width, w.height = self.height;
    w.on_ground = self.on_ground;
    w.in_floatable_fluid = self.in_water;
    w.can_float = nav.can_float;
    w.can_open_doors = nav.can_open_doors, w.can_pass_doors = nav.can_pass_doors;
    w.can_walk_over_fences = nav.can_walk_over_fences;
    w.max_up_step = self.max_up_step;
    w.max_fall = self.max_fall;
    w.malus = self.search_malus ? self.search_malus : self.malus;
    w.who = self.who;
    // createPathFinder: AmphibiousPathNavigation's "new AmphibiousNodeEvaluator(false)", Frog.FrogPathNavigation's
    // "new Frog.FrogNodeEvaluator(true)" (whose malus is a search's own: create_path).
    w.amphibious = amphibious(nav);
    w.shallow = w.frog = nav.kind == mobs::kNavFrog;
    w.swims = water_bound(nav), w.breaches = nav.kind == mobs::kNavBreaching;  // "new SwimNodeEvaluator(allowBreaching)"
    // WalkNodeEvaluator.getStart asks the mob itself (canStandOnFluid): only a strider says yes, and only it has this navigation.
    w.stands_on_lava = nav.kind == mobs::kNavStrider;
    w.level_steps = nav.kind == mobs::kNavWarden;  // Warden.createNavigation's PathFinder
    w.flies = flying(nav);                         // "new FlyNodeEvaluator()"
    if (UNLIKELY(self.has_home) && nav.kind == mobs::kNavCreaking) bind_to_home(w, self.home);  // "new HomeNodeEvaluator(this)"
    return w;
}

void nav_init(Nav& nav, double follow_range_base) { nav.max_visited = floor_i(follow_range_base * 16.0); }

void nav_update_max_visited(Nav& nav, const Self& self) {
    nav.max_visited = static_cast<i32>(std::floor(max_path_length(nav, self) * 16.0f));  // Mth.floor(float)
}

void nav_set_required_length(Nav& nav, float length, float follow_range) {
    nav.required_path_length = length;
    nav.max_visited = static_cast<i32>(std::floor(std::max(follow_range, length) * 16.0f));
}

Path* nav_create_path(Mind& m, const Self& self, NavEnv& env, proto::BlockPos pos, i32 reach) {
    // WallClimberNavigation.createPath: "this.pathToPosition = pos", whatever becomes of the search.
    if (UNLIKELY(m.nav.kind == mobs::kNavWallClimber)) m.nav.path_to = pos, m.nav.has_path_to = true;
    // (PathNavigation.createPath, which what goes in the water and what flies have: no question about the chunk, no surface.)
    if (UNLIKELY(in_the_water(m.nav) || flying(m.nav)))
        return create_path(m, self, env, {&pos, 1}, reach, max_path_length(m.nav, self));
    if (!env.blocks.find(pos.x >> 4, pos.z >> 4)) return nullptr;  // getChunkNow
    if (!m.nav.below_surface) pos = surface_position(env.blocks, pos);
    return create_path(m, self, env, {&pos, 1}, reach, max_path_length(m.nav, self));
}

Path* nav_create_path_within(Mind& m, const Self& self, NavEnv& env, proto::BlockPos pos, i32 reach, i32 max_length) {
    return create_path(m, self, env, {&pos, 1}, reach, static_cast<float>(max_length));
}

Path* nav_create_path_to_any(Mind& m, const Self& self, NavEnv& env, std::span<const proto::BlockPos> targets, i32 reach) {
    // As the HashSet they are put in is walked: sixteen buckets for no more than twelve, each block's "(y + z * 31) * 31 + x"
    // (Vec3i.hashCode) spread over them, and of one bucket in the order they are given in. The search puts them in a map of its
    // own (find_path), which walks two of one bucket as they came: that is all this order decides.
    DCHECK(targets.size() <= kMostTargets);
    const auto bucket_of = [](const proto::BlockPos& p) {
        const u32 h = (static_cast<u32>(p.y) + static_cast<u32>(p.z) * 31) * 31 + static_cast<u32>(p.x);
        return (h ^ h >> 16) & 15;
    };
    proto::BlockPos ordered[kMostTargets];
    u32 n = 0;
    for (u32 bucket = 0; bucket < 16; ++bucket)
        for (const proto::BlockPos& p : targets)
            if (bucket_of(p) == bucket && n < kMostTargets) ordered[n++] = p;
    return create_path(m, self, env, {ordered, n}, reach, max_path_length(m.nav, self));
}

bool nav_move_to(Mind& m, const Self& self, NavEnv& env, Path* path, double speed_modifier) {
    Nav& nav = m.nav;
    if (!path) {
        nav_stop(nav, env.pool);
        return false;
    }
    bool changed = false;
    if (path != nav.path) {
        // "if (!newPath.sameAs(this.path)) this.path = newPath": the one it has is kept - and how far along it
        // the mob is - where the new one has the same nodes.
        if (path->same_as(nav.path)) {
            env.pool.drop(path);
        } else {
            env.pool.drop(nav.path);
            nav.path = path;
            changed = true;
        }
    }
    if (nav.done()) return false;
    trim_path(*nav.path, env.blocks);
    // GroundPathNavigation.trimPath, of one that avoids the sun (RestrictSunGoal): a mob that stands out of it
    // goes no further than the last node the sky is not over.
    if (UNLIKELY(nav.avoid_sun) && env.sees_sky &&
        !env.sees_sky(env.ctx, {floor_i(self.x), floor_i(self.y + 0.5), floor_i(self.z)})) {
        Path& p = *nav.path;
        for (u32 i = 0; i < p.count; ++i) {
            const PathNode& node = p.nodes()[i];
            if (!env.sees_sky(env.ctx, {node.x, node.y, node.z})) continue;
            p.count = i;  // Path.truncateNodes
            break;
        }
    }
    if (nav.path->count == 0) return false;
    nav.speed_modifier = speed_modifier;
    if (changed) {  // (one that is told again and again to go where it goes already is stuck all the same)
        const double mob[3] = {self.x, temp_mob_y(nav, self, env.blocks), self.z};
        reset_stuck_check(nav, mob);
    }
    return true;
}

bool nav_move_to(Mind& m, const Self& self, NavEnv& env, double x, double y, double z, i32 reach, double speed_modifier) {
    return nav_move_to(m, self, env, nav_create_path(m, self, env, {floor_i(x), floor_i(y), floor_i(z)}, reach), speed_modifier);
}

namespace {

// `entity`: moveTo of one, to which no path leaves the one it has ("newPath != null && moveTo(newPath, speedModifier)").
bool move_to_again(NavAsked& last, Mind& m, const Self& self, NavEnv& env, proto::BlockPos at, i32 reach, double speed_modifier,
                   bool entity) {
    Nav& nav = m.nav;
    // (Of a navigation on the ground alone: the others remember more of what they were asked. And an operator who watches is told
    // of every search.)
    const bool plain = (nav.kind == mobs::kNavGround || nav.kind == mobs::kNavStrider) && !env.capture;
    const auto stands = [&] { return nav.path && nav.path->count == 1 && nav.path->next >= 1; };
    const PathAsk ask{max_path_length(nav, self), reach, nav.max_visited, nav.visited_multiplier};
    if (plain && last.changes != 0 && stands() && last.at == at && last.ask == ask && can_update_path(nav, self)) {
        const PathNode& node = nav.path->nodes()[0];
        bool same = node.x == last.stands.x && node.y == last.stands.y && node.z == last.stands.z;  // Path.sameAs
        for (i32 cx = last.cx0; same && cx <= last.cx1; ++cx) {
            for (i32 cz = last.cz0; same && cz <= last.cz1; ++cz) {
                const world::Chunk* c = env.blocks.find(cx, cz);
                same = c && c->frame_version <= last.changes;
            }
        }
        if (same && asking(m, self, env) == last.who) {
            // createPath: "targetPos = path.getTarget(); this.reachRange = reachRange; resetTimeout()" - and moveTo keeps
            // the path it has, which is done: false.
            nav.target = last.found, nav.has_target = true;
            nav.reach = reach;
            reset_timeout(nav);
            return false;
        }
    }
    last.changes = 0;
    const u64 changes = env.blocks.changes(), shapes = env.blocks.shapes_asked();
    Path* const path = nav_create_path(m, self, env, at, reach);
    if (!path && entity) return false;
    if (nav_move_to(m, self, env, path, speed_modifier)) return true;
    // Nothing came of it and it has a path of one node, which is done: that is what was found (nav_move_to: any other would be
    // its path now, and not done).
    if (!plain || !stands() || env.blocks.shapes_asked() != shapes) return false;
    // What a search reads is about its nodes - of which its target is one -: the cells the mob is wide, one further for a step,
    // one for what is dangerous beside that, and one to spare.
    i32 x0 = std::min(floor_i(self.x), at.x), x1 = std::max(floor_i(self.x), at.x);
    i32 z0 = std::min(floor_i(self.z), at.z), z1 = std::max(floor_i(self.z), at.z);
    for (const Node& n : env.scratch.nodes)
        x0 = std::min(x0, n.x), x1 = std::max(x1, n.x), z0 = std::min(z0, n.z), z1 = std::max(z1, n.z);
    const i32 wide = static_cast<i32>(self.width + 1.0f) + 2;
    last.cx0 = (x0 - wide) >> 4, last.cx1 = (x1 + wide) >> 4, last.cz0 = (z0 - wide) >> 4, last.cz1 = (z1 + wide) >> 4;
    for (i32 cx = last.cx0; cx <= last.cx1; ++cx)
        for (i32 cz = last.cz0; cz <= last.cz1; ++cz)
            if (!env.blocks.find(cx, cz)) return false;  // (what is not loaded was air to it, and may come)
    last.at = at, last.found = nav.target;
    last.stands = nav.path->nodes()[0];
    last.ask = ask;
    last.who = asking(m, self, env);
    last.changes = changes;
    return false;
}

}  // namespace

bool nav_move_to_again(NavAsked& last, Mind& m, const Self& self, NavEnv& env, double x, double y, double z, i32 reach,
                       double speed_modifier) {
    return move_to_again(last, m, self, env, {floor_i(x), floor_i(y), floor_i(z)}, reach, speed_modifier, false);
}

bool nav_move_to_entity(Mind& m, const Self& self, NavEnv& env, proto::BlockPos at, i32 reach, double speed_modifier) {
    Path* path = nav_create_path(m, self, env, at, reach);
    return path && nav_move_to(m, self, env, path, speed_modifier);
}

// PathNavigation.moveTo(Entity, double): "return moveTo(target, 1, speedModifier)". WallClimberNavigation's: "Path newPath =
// createPath(target, 0); if (newPath != null) return moveTo(newPath, speedModifier); pathToPosition = target.blockPosition();
// this.speedModifier = speedModifier; return true" - the path it had, if it had one, stays, and what is behind the end of that
// is where the entity is (nav_create_path has said so already).
bool nav_move_to_entity(Mind& m, const Self& self, NavEnv& env, proto::BlockPos at, double speed_modifier) {
    if (LIKELY(m.nav.kind != mobs::kNavWallClimber)) return nav_move_to_entity(m, self, env, at, 1, speed_modifier);
    if (Path* path = nav_create_path(m, self, env, at, 0)) return nav_move_to(m, self, env, path, speed_modifier);
    m.nav.speed_modifier = speed_modifier;
    return true;
}

bool nav_move_to_entity_again(NavAsked& last, Mind& m, const Self& self, NavEnv& env, proto::BlockPos at, double speed_modifier) {
    if (UNLIKELY(m.nav.kind == mobs::kNavWallClimber)) return nav_move_to_entity(m, self, env, at, speed_modifier);
    return move_to_again(last, m, self, env, at, 1, speed_modifier, true);
}

void nav_recompute(Mind& m, const Self& self, NavEnv& env) {
    Nav& nav = m.nav;
    if (env.game_time - nav.time_last_recompute > 20 && can_update_path(nav, self)) {
        if (!nav.has_target) return;
        nav_stop(nav, env.pool);  // "this.path = null"
        nav.path = nav_create_path(m, self, env, nav.target, nav.reach);
        nav.time_last_recompute = env.game_time;
        nav.delayed_recompute = false;
    } else {
        nav.delayed_recompute = true;
    }
}

bool nav_should_recompute(const Nav& nav, const Self& self, proto::BlockPos pos) {
    if (nav.delayed_recompute) return false;
    if (nav.done() || nav.path->count == 0) return false;
    const PathNode& end = nav.path->nodes()[nav.path->count - 1];
    const double mid[3] = {(static_cast<double>(end.x) + self.x) / 2.0, (static_cast<double>(end.y) + self.y) / 2.0,
                           (static_cast<double>(end.z) + self.z) / 2.0};
    // "pos.closerToCenterThan(middlePos, nodeCount - nextNodeIndex)": from the middle of the block
    const double dx = static_cast<double>(pos.x) + 0.5 - mid[0], dy = static_cast<double>(pos.y) + 0.5 - mid[1],
                 dz = static_cast<double>(pos.z) + 0.5 - mid[2];
    const double reach = static_cast<double>(static_cast<i32>(nav.path->count) - static_cast<i32>(nav.path->next));
    return dx * dx + dy * dy + dz * dz < reach * reach;
}

void nav_tick(Mind& m, const Self& self, NavEnv& env, Mind* moves) {
    Nav& nav = m.nav;
    if (UNLIKELY(nav.held)) return;
    Mind& to = moves ? *moves : m;  // whose move control is told
    if (UNLIKELY(nav.kind == mobs::kNavWallClimber) && nav.done()) {
        // WallClimberNavigation.tick: no path any more - on to where the last one was asked to, until it is within
        // its own width of the middle of that block, or over it and within that of the block's column.
        if (!nav.has_path_to) return;
        const auto near = [&](i32 by) {  // BlockPos.closerToCenterThan(mob.position(), mob.getBbWidth())
            const double dx = static_cast<double>(nav.path_to.x) + 0.5 - self.x, dy = static_cast<double>(by) + 0.5 - self.y,
                         dz = static_cast<double>(nav.path_to.z) + 0.5 - self.z;
            const double reach = static_cast<double>(self.width);
            return dx * dx + dy * dy + dz * dz < reach * reach;
        };
        if (near(nav.path_to.y) || (self.y > static_cast<double>(nav.path_to.y) && near(floor_i(self.y))))
            nav.has_path_to = false;
        else
            set_wanted_position(to, static_cast<double>(nav.path_to.x), static_cast<double>(nav.path_to.y),
                                static_cast<double>(nav.path_to.z), nav.speed_modifier);
        return;
    }
    ++nav.tick;
    if (UNLIKELY(nav.delayed_recompute)) nav_recompute(m, self, env);
    if (nav.done()) return;
    if (can_update_path(nav, self)) {
        follow_the_path(m, self, env);
    } else if (UNLIKELY(flying(nav))) {
        // FlyingPathNavigation.tick, of one that sits on somebody: a node whose cell it is in is passed ("this.path.advance()":
        // its stuck check goes on).
        double at[3];
        entity_pos_at(nav.path->nodes()[nav.path->next], self, at);
        if (floor_i(self.x) == floor_i(at[0]) && floor_i(self.y) == floor_i(at[1]) && floor_i(self.z) == floor_i(at[2]))
            ++nav.path->next;
    } else {
        // In the air: a node it is falling past, in its column and below it, is passed.
        double at[3];
        entity_pos_at(nav.path->nodes()[nav.path->next], self, at);
        const double mob[3] = {self.x, temp_mob_y(nav, self, env.blocks), self.z};
        if (mob[1] > at[1] && !self.on_ground && floor_i(self.x) == floor_i(at[0]) && floor_i(self.z) == floor_i(at[2]))
            advance_path(nav, mob);
    }
    if (nav.done()) return;
    double at[3];
    entity_pos_at(nav.path->nodes()[nav.path->next], self, at);
    // getGroundY: the floor of the cell it walks to, where there is one - of what goes in the water: "target.y", and
    // FlyingPathNavigation.tick asks for none.
    if (UNLIKELY(in_the_water(nav) || flying(nav))) return set_wanted_position(to, at[0], at[1], at[2], nav.speed_modifier);
    const i32 bx = floor_i(at[0]), by = floor_i(at[1]), bz = floor_i(at[2]);
    const double ground = world::is_air(env.blocks.block(bx, by - 1, bz)) ? at[1] : floor_level(env.blocks, bx, by, bz);
    set_wanted_position(to, at[0], ground, at[2], nav.speed_modifier);
}

void nav_next_pos(const Nav& nav, const Self& self, double out[3]) {
    entity_pos_at(nav.path->nodes()[nav.path->next], self, out);
}

bool nav_stable_destination(const world::Dimension& blocks, proto::BlockPos pos) {
    return (proto::gen::state::kFaceFull[blocks.block(pos.x, pos.y - 1, pos.z)] & proto::gen::state::kSolidRender) != 0;
}
// (Of the two blocks that ask who it is, scaffolding is one to who is above it - ScaffoldingBlock.getCollisionShape:
// "context.isAbove(Shapes.block(), pos, true)" - and powder snow to nobody: none of who asks here walks on it. Of what a piston
// is moving, whose shape is its block entity's: none.)
bool can_stand_on(const world::Dimension& blocks, proto::BlockPos pos, double y) {
    namespace physics = proto::gen::physics;
    const world::BlockState s = blocks.block(pos.x, pos.y, pos.z);
    if (UNLIKELY(physics::kMaterials[physics::kState[s] >> physics::kMaterialShift].flags & physics::kAskedShape))
        return y > static_cast<double>(pos.y) + 1.0 - 9.999999747378752e-6;
    return world::collision_face_full(s, world::kUp);
}

bool nav_stable_destination(const Nav& nav, const world::Dimension& blocks, proto::BlockPos pos, double y) {
    if (UNLIKELY(flying(nav)) && nav.kind != mobs::kNavBee) return can_stand_on(blocks, pos, y);
    if (UNLIKELY(nav.kind == mobs::kNavBee)) return !world::is_air(blocks.block(pos.x, pos.y - 1, pos.z));
    if (UNLIKELY(in_the_water(nav))) {
        const world::BlockState there = blocks.block(pos.x, pos.y, pos.z);
        if (water_bound(nav)) return (proto::gen::state::kFaceFull[there] & proto::gen::state::kSolidRender) == 0;
        // Turtle.TurtlePathNavigation, of one that travels: "level.getBlockState(pos).is(Blocks.WATER)"
        if (nav.kind == mobs::kNavTurtle && nav.only_water)
            return world::block_of(there) == world::block_of(static_cast<world::BlockState>(proto::gen::block::kWater));
        return !world::is_air(blocks.block(pos.x, pos.y - 1, pos.z));
    }
    // Strider.StriderPathNavigation: "level.getBlockState(pos).is(Blocks.LAVA) || super.isStableDestination(pos)"
    if (UNLIKELY(nav.kind == mobs::kNavStrider) && world::holds_lava(blocks.block(pos.x, pos.y, pos.z))) return true;
    return nav_stable_destination(blocks, pos);
}

}  // namespace ai
