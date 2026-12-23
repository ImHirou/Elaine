// SPDX-License-Identifier: GPL-3.0-or-later
// Following a path: net.minecraft.world.entity.ai.navigation of 26.3 - PathNavigation, and the kind
// nearly every mob has, GroundPathNavigation, with a spider's WallClimberNavigation, which is that one and three
// lines, what walks and swims, AmphibiousPathNavigation, with a frog's and a turtle's class of it, what only swims,
// WaterBoundPathNavigation, a creaking's class of the ground's (whose search is bound to its heart; that it does not tick while
// it may not move is Game::think's), and what flies, FlyingPathNavigation, with a bee's and a ghastling's class of it - as
// arithmetic over a mob's mind (ai::Nav). No object a kind: asking for a path, taking one, walking along it, giving it up. (A
// goal of a spider's own asks for an entity by moveTo(entity, reach, speed); a skeleton that steers one, by the other, which a
// spider has a word on: nav_move_to_entity without a reach.) docs/conventions/pathfinding.md, "A path, and whose it is" and
// "Following one", is the rule of this file.
//
// Which path a mob keeps is vanilla's rule and is seen: asked again for where it is already going it is
// handed the path it has (nav_create_path), and a new path of the same nodes does not start it over
// (nav_move_to). The walk along one is held to walks a vanilla server's cows took
// (tests/unit/walk_test.cpp).
#pragma once

#include <limits>
#include <span>

#include "ai/mind.hpp"

namespace ai {

// What a navigation asks of the game beside its mob, for the length of one mob's tick.
struct NavEnv {
    const world::Dimension& blocks;
    PathScratch& scratch;
    PathPool& pool;
    i64 game_time;         // Level.getGameTime()
    bool capture = false;  // an operator is subscribed to entity_paths: a search keeps what it looked at (Path::debug)
    // Level.canSeeSky(pos), for a navigation that avoids the sun (GroundPathNavigation.trimPath): the game's to answer.
    bool (*sees_sky)(void* ctx, proto::BlockPos pos) = nullptr;
    void* ctx = nullptr;
    i32 sea_level = 0;  // Level.getSeaLevel(): what a frog calls deep is by it
    // Mob.getMaxFallDistance() of a mob, by its slot: the search asks its mob as it looks down a drop, and it is by the
    // target and the health of that moment - which a goal or a behaviour of this very tick may have changed. The game's to
    // answer, once a search; null: Self::max_fall.
    i32 (*max_fall)(void* ctx, u32 slot) = nullptr;
    // Mob.getRandom(), for a search of what flies (Walker::draws). None: such a search draws nothing.
    Random random{};
};
// AmphibiousPathNavigation, or a class of it.
ALWAYS_INLINE bool amphibious(const Nav& nav) {
    return nav.kind == proto::gen::mobs::kNavAmphibious || nav.kind == proto::gen::mobs::kNavFrog ||
           nav.kind == proto::gen::mobs::kNavTurtle;
}
// WaterBoundPathNavigation - a dolphin's kNavBreaching: "allowBreaching = mob.is(EntityTypes.DOLPHIN)".
ALWAYS_INLINE bool water_bound(const Nav& nav) {
    return nav.kind == proto::gen::mobs::kNavWaterBound || nav.kind == proto::gen::mobs::kNavBreaching;
}
// Either of the two: what they have in common is that they are not the ground's (PathNavigation's own createPath, a mob
// measured from its middle, a node's own height).
ALWAYS_INLINE bool in_the_water(const Nav& nav) { return nav.kind >= proto::gen::mobs::kNavFirstOfWater; }
// setCanFloat(true), what making a FloatGoal or a Swim does: of what goes in the water nothing ("setCanFloat(boolean) {}").
// Whoever calls it says so to its body too (phys::Steer::floats, what Mob.jumpInLiquid asks: canFloat()).
ALWAYS_INLINE void nav_set_can_float(Mind& m) {
    if (!in_the_water(m.nav)) m.nav.can_float = m.steer.floats = true;
}

// FlyingPathNavigation, or a class of it: a bee's (Bee's anonymous one), a ghastling's (HappyGhast.BabyFlyingPathNavigation).
ALWAYS_INLINE bool flying(const Nav& nav) {
    return nav.kind == proto::gen::mobs::kNavFlying || nav.kind == proto::gen::mobs::kNavBee ||
           nav.kind == proto::gen::mobs::kNavGhastling;
}
// canNavigateGround(), and GoalUtils.hasGroundPathNavigation(mob): a goal that opens doors, walks through a village or keeps out
// of the sun is of a mob of which this is so. (What walks and swims says yes: AmphibiousPathNavigation has "return true".)
ALWAYS_INLINE bool nav_on_ground(const Nav& nav) { return !flying(nav) && !water_bound(nav); }

// What a search is told of the mob (NodeEvaluator's fields): its body, and what its navigation allows.
Walker walker_of(const Self& self, const Nav& nav);

// PathNavigation's constructor: the search may look at sixteen nodes a block of the FOLLOW_RANGE its mob
// is made with ("Mth.floor(getAttributeBaseValue(FOLLOW_RANGE) * 16.0)").
void nav_init(Nav& nav, double follow_range_base);
// updatePathfinderMaxVisitedNodes (Mob.onAttributeUpdated of FOLLOW_RANGE and TEMPT_RANGE; setRequiredPathLength).
void nav_update_max_visited(Nav& nav, const Self& self);
// setRequiredPathLength(length): from now on it looks for paths of that length at the least, whatever its follow range - and at
// as many nodes ("updatePathfinderMaxVisitedNodes()"). `follow_range`: what FOLLOW_RANGE is now.
void nav_set_required_length(Nav& nav, float length, float follow_range);
// stop()
ALWAYS_INLINE void nav_stop(Nav& nav, PathPool& pool) {
    if (LIKELY(nav.path != nav.lent)) pool.drop(nav.path);  // (one a goal holds for its start is that goal's now)
    nav.path = nullptr;
}
// A goal keeps the path createPath answered it with until its start, which follows in the same look of its
// selector (MeleeAttackGoal.path, AvoidEntityGoal.path): `path` may be the navigation's own, and the goals that
// stop for this one must not give it back. nav_take: start has it - the navigation's to take or to drop.
ALWAYS_INLINE void nav_lend(Nav& nav, Path* path) { nav.lent = path && path == nav.path ? path : nullptr; }
ALWAYS_INLINE void nav_take(Nav& nav) { nav.lent = nullptr; }
// "getPath().getNextEntityPos(mob)": where the node it goes to next would have it. Of a navigation that is not done().
void nav_next_pos(const Nav& nav, const Self& self, double out[3]);
// PathNavigation.setSpeedModifier
ALWAYS_INLINE void nav_set_speed(Nav& nav, double speed_modifier) { nav.speed_modifier = speed_modifier; }

// GroundPathNavigation.createPath(pos, reachRange) - and of an entity: of the block it is in. Null where the
// target's chunk is not loaded, the mob is below the world, or it cannot ask now (in the air). The path it
// has, where that is not done and leads there already - else a new one, the caller's to hand to nav_move_to
// or to drop. (What goes in the water has PathNavigation's: of the very block it is given, loaded or not - and what only swims
// can ask in a liquid alone, but a dolphin, anywhere. So has what flies, which asks wherever it is but on somebody's back.)
Path* nav_create_path(Mind& m, const Self& self, NavEnv& env, proto::BlockPos pos, i32 reach);
// moveTo(path, speedModifier): `path` is the navigation's from here on (or dropped). Null: it has none any more.
bool nav_move_to(Mind& m, const Self& self, NavEnv& env, Path* path, double speed_modifier);
// moveTo(x, y, z, reachRange, speedModifier): "moveTo(createPath(x, y, z, reachRange), speedModifier)" - no
// path to there takes the one it has.
bool nav_move_to(Mind& m, const Self& self, NavEnv& env, double x, double y, double z, i32 reach, double speed_modifier);
// ...of one that asks so in every tick, wherever it is (Leashable.closeRangeLeashBehaviour: a mob on a lead). Once it stands
// where the search would have it stand, each search finds that one node again, and nothing comes of it - but where it cannot get
// to its holder, out of a pen, only after a look at all it can reach. So what is asked is remembered, and a search that would be
// the same to the bit is not made: the same mob in the same place, the same block to go to, and no chunk changed that the last
// one can have read. What a search leaves in the navigation is left there all the same. `last`: the mob's own, new as `{}`.
struct NavAsked {
    u64 changes = 0;            // Dimension::changes() when it was asked; 0: nothing is remembered
    i32 cx0, cz0, cx1, cz1;     // the chunks it can have read
    proto::BlockPos at, found;  // where to; and Path.getTarget()
    PathNode stands;            // the one node there was
    PathAsk ask;
    Walker who;
};
bool nav_move_to_again(NavAsked& last, Mind& m, const Self& self, NavEnv& env, double x, double y, double z, i32 reach,
                       double speed_modifier);
// moveTo(entity, reachRange, speedModifier), of an entity in the block `at`: no path to it leaves the one it has.
bool nav_move_to_entity(Mind& m, const Self& self, NavEnv& env, proto::BlockPos at, i32 reach, double speed_modifier);
// moveTo(entity, speed): the same with a reach of one - but for WallClimberNavigation, whose own has none, and which goes for the
// entity though it finds no path, as fast.
bool nav_move_to_entity(Mind& m, const Self& self, NavEnv& env, proto::BlockPos at, double speed_modifier);
// ...of one that asks so in every tick (OcelotAttackGoal), as nav_move_to_again is of a place.
bool nav_move_to_entity_again(NavAsked& last, Mind& m, const Self& self, NavEnv& env, proto::BlockPos at, double speed_modifier);
// recomputePath(): now, if the last time is more than twenty ticks ago and it can ask; else with a later tick.
void nav_recompute(Mind& m, const Self& self, NavEnv& env);
// shouldRecomputePath(pos): a block changed there - is that near the way it has left?
bool nav_should_recompute(const Nav& nav, const Self& self, proto::BlockPos pos);
// tick(): the recomputation that was put off, a node passed or the path given up (followThePath,
// doStuckDetection), and the place to walk to handed to the move control. A wall climber whose path is done
// goes on for the place it was last asked a path to (WallClimberNavigation.tick), up whatever is in its way -
// and that is all of its tick then. `moves`: whose move control it is handed to, where that is not its own: of a mob that
// steers what it sits on ("mob.getMoveControl()").
void nav_tick(Mind& m, const Self& self, NavEnv& env, Mind* moves = nullptr);
// isStableDestination(pos): "level.getBlockState(pos.below()).isSolidRender()".
bool nav_stable_destination(const world::Dimension& blocks, proto::BlockPos pos);
// ...of the navigation it has: of what walks and swims, and of a bee, "!level.getBlockState(pos.below()).isAir()"; of what only
// swims "!level.getBlockState(pos).isSolidRender()"; of what else flies "level.getBlockState(pos).entityCanStandOn(level, pos,
// mob)" - the block itself is one to stand on. `y`: how high that mob is, which scaffolding asks.
bool nav_stable_destination(const Nav& nav, const world::Dimension& blocks, proto::BlockPos pos,
                            double y = std::numeric_limits<double>::infinity());
// PathNavigation.createPath(pos, reachRange, maxPathLength): a path no longer than that - to the block itself:
// GroundPathNavigation overrides only the one without a length, and looks for no ground under this one's. Whose the
// path is, is as with nav_create_path's.
Path* nav_create_path_within(Mind& m, const Self& self, NavEnv& env, proto::BlockPos pos, i32 reach, i32 max_length);
// PathNavigation.createPath(Set<BlockPos>, reachRange): a path to whichever of them is the nearest way off (Path::target), or -
// if none can be got to - to where it comes nearest to one. To the blocks themselves, loaded or not, as with a length above. No
// more than twelve of them. None: null.
inline constexpr u32 kMostTargets = 12;
Path* nav_create_path_to_any(Mind& m, const Self& self, NavEnv& env, std::span<const proto::BlockPos> targets, i32 reach);

// BlockState.entityCanStandOn(level, pos, mob): "Block.isFaceFull(getCollisionShape(level, pos, CollisionContext.of(entity)),
// Direction.UP)", of who is at the height `y`: the top of the shape is whole.
bool can_stand_on(const world::Dimension& blocks, proto::BlockPos pos, double y);

}  // namespace ai
