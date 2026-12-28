// SPDX-License-Identifier: GPL-3.0-or-later
// The behaviours of a Brain that lives where land meets water (net.minecraft.world.entity.ai.behavior, 26.3), each
// read from the jar - one-shots all of them, tried again every tick their activity is the active one:
//   RandomStroll.swim            in water, it swims somewhere
//   TryFindLand                  in water, it looks for a place to stand about it, and goes there
//   TryFindLandNearLiquid        ...and out of it, for one at the edge of water
//   TryLaySpawnOnFluidNearLand   beside water, what is pregnant lays its spawn on it
//   TryFindLiquid                out of water, it looks for some about it, and goes there
//   BehaviorBuilder.triggerIf    whether something is so, and nothing else
// and IsInWaterSensor, by which its activities know which of them is theirs. Who else does any of this has the row
// (gen_brains.BEHAVIORS): what is a frog's alone is server/mobs/mob_frog.cpp.
//
// What is NOT here: GoalUtils.isRestricted of getTargetSwimPos (no mob that is built has a home to keep to).
#include <cmath>

#include "server/mobs/behaviors.hpp"

#include "ai/path_type.hpp"
#include "ai/random_pos.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace path = proto::gen::path;

namespace {

constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};  // Direction.Plane.HORIZONTAL

// LevelReader.findBlocksInBoxByManhattanDistance(origin, range).findFirst(take): of the blocks no further from `origin`
// than `range` along each axis the first that is taken, as BlockPos.withinBoxByManhattanDistance walks them - the
// nearest first (the sum of the three), and of those as near from the lowest x up, then from the lowest y, the one on
// the side of greater z before its mirror.
template <class Take>
bool first_in_box(BlockPos origin, i32 range, BlockPos& found, Take&& take) {
    for (i32 depth = 0; depth <= 3 * range; ++depth) {
        const i32 max_x = std::min(range, depth);
        for (i32 x = -max_x; x <= max_x; ++x) {
            const i32 max_y = std::min(range, depth - std::abs(x));
            for (i32 y = -max_y; y <= max_y; ++y) {
                const i32 z = depth - std::abs(x) - std::abs(y);
                if (z > range) continue;
                for (const i32 zz : {z, -z}) {
                    found = {origin.x + x, origin.y + y, origin.z + zz};
                    if (take(found)) return true;
                    if (z == 0) break;  // (its mirror is itself)
                }
            }
        }
    }
    return false;
}

// "state.getCollisionShape(level, pos, CollisionContext.of(body)).isEmpty()" of a block of state `s` asked at `pos`.
// What the tables say of it is what nobody in particular meets (gen::path::kFloor). Two blocks ask who asks, and are
// asked as world/collide.cpp asks them, where they are told at length: powder snow, which is something to who falls on it
// or walks on it, and scaffolding, which is nothing to who is neither above it nor over the floor of a piece that hangs.
// Two are what their block entity says: `there` is whether the block at `pos` is this one - TryFindLandNearLiquid asks
// the block below with the place above it, where vanilla finds no block entity of its kind, and then a shulker box is a
// whole block (ShulkerBoxBlock.getShape) and what a piston moves is nothing (MovingPistonBlock.getCollisionShape).
bool shapeless(const world::Dimension& w, world::BlockState s, BlockPos pos, const world::Who& who, bool there) {
    const u32 floor = path::kFloor[s];
    const double y = static_cast<double>(pos.y);
    if (floor == 0) {
        if (LIKELY(who.snow == world::Who::kSnowNone) || world::block_info_of(s).kind != gen::block_kind::kPowderSnow)
            return true;
        return who.snow != world::Who::kSnowFalling && !(who.bottom > y + 1.0 - 9.999999747378752e-6);
    }
    if (UNLIKELY(floor == path::kFloorAsk)) {
        if (!there) return world::block_info_of(s).kind == gen::block_kind::kMovingPiston;
        double top;
        return !ai::collision_top(w, pos.x, pos.y, pos.z, s, top);
    }
    if (UNLIKELY(world::block_info_of(s).kind == gen::block_kind::kScaffolding)) {
        namespace sc = gen::props::scaffolding;
        if (who.bottom > y + 1.0 - 9.999999747378752e-6) return false;
        const u32 at = s - world::block_info_of(s).first_state;
        const bool hangs = at / sc::kBottomStride % 2 == 0 && at / sc::kDistanceStride % 8 != 0;
        return !(hangs && who.bottom > y - 9.999999747378752e-6);
    }
    return false;
}

}  // namespace

// BehaviorBuilder.triggerIf(predicate): "predicate.test(body)", which is the row's `pre` - asked before this is.
bool Behaviors::trigger_if(T&, const Row&, void*) { return true; }

// ---------------------------------------------------------------------------- RandomStroll.swim

// getTargetSwimPos: a place to swim a block away, then further that way, tier after tier, for as long as there is a
// fluid there - and the last such place is where it goes. Without one it goes nowhere: it forgets its walk target, and
// has had its turn all the same.
bool Behaviors::random_swim_trigger(T& t, const Row& row, void*) {
    if (!t.self.in_water) return false;
    static constexpr i32 kTiers[][2] = {{1, 1}, {3, 3}, {5, 5}, {6, 5}, {7, 7}, {10, 7}};  // SWIM_XY_DISTANCE_TIERS
    double at[3], way[3] = {0, 0, 0};
    bool found = false;
    for (const auto& tier : kTiers) {
        double next[3];
        if (!found) {
            if (!ai::random_swimmable_pos(Goals::pos_ask(t), tier[0], tier[1], next)) break;
        } else {
            // "position().add(position().vectorTo(fallback).normalize().multiply(distance[0], distance[1], distance[0]))"
            const double x = at[0] - t.self.x, y = at[1] - t.self.y, z = at[2] - t.self.z;
            const double length = std::sqrt(x * x + y * y + z * z);
            if (length < 9.999999747378752e-6)
                way[0] = way[1] = way[2] = 0.0;
            else
                way[0] = x / length, way[1] = y / length, way[2] = z / length;
            next[0] = t.self.x + way[0] * static_cast<double>(tier[0]);
            next[1] = t.self.y + way[1] * static_cast<double>(tier[1]);
            next[2] = t.self.z + way[2] * static_cast<double>(tier[0]);
        }
        if (!world::fluid_of(t.env.blocks.block(floor_int(next[0]), floor_int(next[1]), floor_int(next[2])))) break;
        // "GoalUtils.isRestricted(GoalUtils.mobRestricted(body, distance[0]), body, targetPos)"
        if (t.self.restricted(static_cast<double>(tier[0])) && !t.self.within_home(next)) break;
        at[0] = next[0], at[1] = next[1], at[2] = next[2];
        found = true;
    }
    // "walkTarget.setOrErase(pathGoalPos.map(pos -> new WalkTarget(pos, speedModifier, 0)))"
    if (found)
        set_walk_target(t, block_tracker({floor_int(at[0]), floor_int(at[1]), floor_int(at[2])}), row.f[0], 0);
    else
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    return true;
}

// ---------------------------------------------------------------------------- TryFindLand, TryFindLandNearLiquid

// Its trigger, of what is in water: every sixty ticks (COOLDOWN_TICKS) it looks about it - not above and below itself -
// for a cell with no fluid that it can be in, over a face that holds something up. Whether it finds one or not, and
// while it waits to look again (the wait begins anew each time it is asked before its time: it is asked every tick, and
// so it looks once - and again only after sixty ticks in which it was not asked, for it had somewhere to go), it has had
// its turn.
bool Behaviors::find_land_trigger(T& t, const Row& row, void* state) {
    FindLandState& s = *static_cast<FindLandState*>(state);
    Game& g = t.g;
    const BlockPos own = block_position(t.self);
    if (!world::holds_water(t.env.blocks.block(own.x, own.y, own.z))) return false;
    const i64 now = t.env.game_time;
    if (now < s.next_ok) {
        s.next_ok = now + 60;
        return true;
    }
    s.next_ok = now + 60;
    ai::Cells cells(t.env.blocks);
    BlockPos land;
    const bool found = first_in_box(own, row.n[0], land, [&](BlockPos p) {
        if (p.x == own.x && p.z == own.z) return false;  // BlockPos.differsHorizontally
        const world::BlockState there = cells.block(p.x, p.y, p.z);
        return !world::fluid_of(there) && shapeless(t.env.blocks, there, p, t.self.who, true) &&
               g.face_sturdy_at({p.x, p.y - 1, p.z}, world::kUp);
    });
    if (!found) return true;
    set_look_target(t, block_tracker(land));
    set_walk_target(t, block_tracker(land), row.f[0], 1);
    return true;
}

// Its trigger, of what is in no source of water (the tag it is made with: #frog_tries_to_find_land_near):
// every forty ticks it looks for a cell it can be in with something below - and beside it, on one of the four sides, air
// over water. The wait is TryFindLand's.
bool Behaviors::find_land_near_liquid_trigger(T& t, const Row& row, void* state) {
    FindLandState& s = *static_cast<FindLandState*>(state);
    const BlockPos own = block_position(t.self);
    if (world::fluid_source_is(t.env.blocks.block(own.x, own.y, own.z), world::tag::fluid::kFrogTriesToFindLandNear))
        return false;
    const i64 now = t.env.game_time;
    if (now < s.next_ok) {
        s.next_ok = now + 40;
        return true;
    }
    s.next_ok = now + 40;
    ai::Cells cells(t.env.blocks);
    BlockPos land;
    const bool found = first_in_box(own, row.n[0], land, [&](BlockPos p) {
        if (p.x == own.x && p.z == own.z) return false;
        if (!shapeless(t.env.blocks, cells.block(p.x, p.y, p.z), p, t.self.who, true) ||
            shapeless(t.env.blocks, cells.block(p.x, p.y - 1, p.z), p, t.self.who, false))
            return false;
        for (const u32 dir : kHorizontal) {
            const i32 x = p.x + world::kStepX[dir], z = p.z + world::kStepZ[dir];
            if (world::is_air(cells.block(x, p.y, z)) &&
                world::fluid_source_is(cells.block(x, p.y - 1, z), world::tag::fluid::kFrogTriesToFindLandNear))
                return true;
        }
        return false;
    });
    if (!found) return true;
    set_look_target(t, block_tracker(land));
    set_walk_target(t, block_tracker(land), row.f[0], 0);
    return true;
}

// ---------------------------------------------------------------------------- TryFindLiquid

// Its trigger, of what is in no source of water (the tag it is given: #axolotl_tries_to_find): every forty
// ticks it looks about it - not above and below itself - for a block of water that has air over it, the nearest; without one it
// takes the nearest that is not within a block and a half of itself. While it waits to look again it has had its turn, and waits
// twenty-two ticks from then: asked in every tick it never looks again, and it is not asked while it has somewhere to go.
bool Behaviors::find_liquid_trigger(T& t, const Row& row, void* state) {
    FindLandState& s = *static_cast<FindLandState*>(state);
    const BlockPos own = block_position(t.self);
    if (world::fluid_source_is(t.env.blocks.block(own.x, own.y, own.z), world::tag::fluid::kAxolotlTriesToFind)) return false;
    const i64 now = t.env.game_time;
    if (now < s.next_ok) {
        s.next_ok = now + 20 + 2;
        return true;
    }
    ai::Cells cells(t.env.blocks);
    BlockPos liquid{}, at;
    bool found = false;
    first_in_box(own, row.n[0], at, [&](BlockPos p) {
        if (p.x == own.x && p.z == own.z) return false;  // BlockPos.differsHorizontally
        // "state.getBlock() instanceof LiquidBlock && state.getFluidState().isSourceOfType(fluidTag)"
        const world::BlockState there = cells.block(p.x, p.y, p.z);
        if (world::block_info_of(there).kind != gen::block_kind::kLiquid ||
            !world::fluid_source_is(there, world::tag::fluid::kAxolotlTriesToFind))
            return false;
        if (world::is_air(cells.block(p.x, p.y + 1, p.z))) {
            liquid = p, found = true;
            return true;
        }
        const double dx = static_cast<double>(p.x) + 0.5 - t.self.x, dy = static_cast<double>(p.y) + 0.5 - t.self.y,
                     dz = static_cast<double>(p.z) + 0.5 - t.self.z;
        if (!found && !(dx * dx + dy * dy + dz * dz < 1.5 * 1.5)) liquid = p, found = true;
        return false;
    });
    if (found) {
        set_look_target(t, block_tracker(liquid));
        set_walk_target(t, block_tracker(liquid), row.f[0], 0);
    }
    s.next_ok = now + 40;
    return true;
}

// ---------------------------------------------------------------------------- TryLaySpawnOnFluidNearLand

// Its trigger, of what is pregnant and on its way somewhere: standing on the ground out of water, it lays its spawn
// (frogspawn, the one block it is made with) over the first of the four blocks beside the one it stands on that has no
// face above, holds what frogspawn lies on (FrogspawnBlock.supportsFrogSpawn: a source of a fluid of #supports_frogspawn, or a
// block of that tag) and has air
// over it. It is pregnant no more.
bool Behaviors::lay_spawn_trigger(T& t, const Row&, void*) {
    if (t.self.in_water || !t.self.on_ground) return false;
    Game& g = t.g;
    const BlockPos own = block_position(t.self);
    for (const u32 dir : kHorizontal) {
        const BlockPos over{own.x + world::kStepX[dir], own.y, own.z + world::kStepZ[dir]};
        const world::BlockState beside = t.env.blocks.block(over.x, own.y - 1, over.z);
        // "getCollisionShape(level, relativePos).getFaceShape(Direction.UP).isEmpty()": VoxelShape.calculateFace takes the
        // cells of the shape at 0.9999999 of the block's height.
        double top;
        if (ai::collision_top(t.env.blocks, over.x, own.y - 1, over.z, beside, top) &&
            top - static_cast<double>(own.y - 1) > 0.9999999)
            continue;
        if (!world::fluid_source_is(beside, world::tag::fluid::kSupportsFrogspawn) &&
            !world::is(beside, world::tag::block::kSupportsFrogspawn))
            continue;
        if (!world::is_air(t.env.blocks.block(over.x, over.y, over.z))) continue;
        g.set_block(over, static_cast<world::BlockState>(gen::block::kFrogspawn));  // setBlockAndUpdate
        if (UNLIKELY((t.row = g.ents_.by_slot(t.slot)) == entity::kNone)) return true;
        g.game_event(events::kBlockPlace, over, t.row, static_cast<world::BlockState>(gen::block::kFrogspawn));
        g.entity_sound(t.slot, gen::sound::kEntityFrogLaySpawn, cb::Sound::kSourceBlocks, 1.0f, 1.0f);
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryIsPregnant);
        return true;
    }
    return true;
}

// ---------------------------------------------------------------------------- the sensor

// IsInWaterSensor.doTick
void Behaviors::sense_in_water(T& t) {
    if (t.self.in_water)
        ai::set_unit(*t.brain, *t.def, mobs::kMemoryIsInWater);
    else
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryIsInWater);
}

}  // namespace server
