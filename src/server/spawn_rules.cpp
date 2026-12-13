// SPDX-License-Identifier: GPL-3.0-or-later
// Where a mob may spawn (docs/conventions/spawning.md): SpawnPlacements - where a type is put and the rule
// it is registered with - and what a mob's classes say of a place before it is made there
// (Mob.checkSpawnRules, checkSpawnObstruction). A rule and a class are tables of the type
// (proto::gen::spawning, tools/mcgen/gen_spawning.py): nothing here knows a mob by name. Asked by natural
// spawning (server/spawning.cpp) and by whatever else makes a mob where the rules hold.
#include <cmath>

#include "server/game.hpp"

#include "world/block.hpp"

#include PROTO_GEN_BLOCK_DATA_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace server {

using namespace proto;
namespace sp = proto::gen::spawning;
namespace mobs = proto::gen::mobs;

// Game::walk_target_value is asked with gen_mobs's kinds, a type's row here with gen_spawning's: the same words.
static_assert(sp::kWalkNone == mobs::kWalkValueNone && sp::kWalkAnimal == mobs::kWalkValueAnimal &&
              sp::kWalkMooshroom == mobs::kWalkValueMooshroom && sp::kWalkMonster == mobs::kWalkValueMonster);

namespace {

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

ALWAYS_INLINE bool listed(u32 first, u32 count, world::BlockState s) {
    const u32 block = world::block_of(s);
    for (u32 i = first; i < first + count; ++i)
        if (sp::kBlocks[i] == block) return true;
    return false;
}

// BlockState.isValidSpawn(level, pos, type): the predicate its block was given.
bool valid_spawn(world::BlockState s, u32 type) {
    const u32 set = sp::kState[s] & sp::kSpawnSet;
    if (set == sp::kSetNone) return false;
    if (set == sp::kSetAll) return true;
    const sp::Span span = sp::kSpawnSets[set];
    for (u32 i = span.first; i < static_cast<u32>(span.first + span.count); ++i)
        if (sp::kSetTypes[i] == type) return true;
    return false;
}

// NaturalSpawner.isValidEmptySpawnBlock: no whole block, no signal source, no fluid, nothing of
// #prevent_mob_spawning_inside - and nothing that hurts the type (EntityType.isBlockDangerous: what burns one
// that fire hurts, a wither rose, a berry bush, a cactus, powder snow - less what it is immune to).
bool empty_for(world::BlockState s, const sp::Type& t) {
    const u8 bits = sp::kState[s];
    if (!(bits & sp::kEmpty)) return false;
    if (LIKELY(!(bits & (sp::kBurning | sp::kHurting)))) return true;
    if (listed(t.immune, t.immune_count, s)) return true;
    if (!(t.flags & sp::kFireImmune) && (bits & sp::kBurning)) return false;
    return !(bits & sp::kHurting);
}

}  // namespace

// SpawnPlacements.isSpawnPositionOk: the type's placement - on the ground (a block below that lets it spawn,
// room for it in the two cells over it), in water, in lava, anywhere. (The world's border is not asked: there
// is none short of where coordinates end.)
bool Game::spawn_position_ok(u32 type, BlockPos pos) const {
    const sp::Type& t = sp::kTypes[type];
    switch (t.placement) {
        case sp::kOnGround:
            if (!valid_spawn(world_.block(pos.x, pos.y - 1, pos.z), type)) return false;
            return empty_for(world_.block(pos.x, pos.y, pos.z), t) && empty_for(world_.block(pos.x, pos.y + 1, pos.z), t);
        case sp::kInWater:
            return (world::fluid::kFlags[world::fluid_of(world_.block(pos.x, pos.y, pos.z))] & world::fluid::kInWater) &&
                   !(sp::kState[world_.block(pos.x, pos.y + 1, pos.z)] & sp::kConductor);
        case sp::kInLava: return world::fluid::kFlags[world::fluid_of(world_.block(pos.x, pos.y, pos.z))] & world::fluid::kInLava;
        default: return true;
    }
}

// NaturalSpawner.getTopNonCollidingPos, of a world without a ceiling: the first free cell of the column by the
// heightmap the type spawns on - and one lower where what is under it can be walked through
// (SpawnPlacementTypes.ON_GROUND.adjustSpawnPosition: grass, snow).
BlockPos Game::top_spawn_pos(u32 type, const world::Chunk& c, i32 x, i32 z) const {
    const sp::Type& t = sp::kTypes[type];
    const world::ColumnMap& map = t.heightmap == sp::kMotionBlocking ? c.motion_blocking : c.motion_blocking_no_leaves;
    const BlockPos top{
        x, world_.min_y() + static_cast<i32>(map.get((static_cast<u32>(x) & 15) | (static_cast<u32>(z) & 15) << 4)), z};
    if (t.placement == sp::kOnGround && (sp::kState[world_.block(x, top.y - 1, z)] & sp::kLandPath)) return {x, top.y - 1, z};
    return top;
}

// Monster.isDarkEnoughToSpawn: a draw against the sky's light, none of a block's (the overworld's limit), and
// a draw against what there is of both - in a thunderstorm the sky counts ten less.
bool Game::dark_enough_to_spawn(BlockPos pos) {
    const world::LightEngine& light = world_.light();
    const u32 sky = world_.has_skylight() ? light.light(world::LightEngine::kSky, pos.x, pos.y, pos.z) : 0;
    if (sky > random_int(32)) return false;
    if (sp::kMonsterBlockLightLimit < 15 &&
        static_cast<i32>(light.light(world::LightEngine::kBlock, pos.x, pos.y, pos.z)) > sp::kMonsterBlockLightLimit)
        return false;
    const i32 brightness = static_cast<i32>(thundering() ? raw_brightness(pos, 10) : raw_brightness(pos));
    return brightness <= sp::kMonsterLightMin + static_cast<i32>(random_int(sp::kMonsterLightMax - sp::kMonsterLightMin + 1));
}

// SpawnPlacements.checkSpawnRules: nothing that peace forbids, and the rule the type is registered with.
// (A rule draws from the level's random: a monster's, for the light.)
bool Game::check_spawn_rules(u32 type, SpawnReason why, BlockPos pos) {
    const sp::Type& t = sp::kTypes[type];
    if (!(t.flags & sp::kPeaceful) && difficulty_ == Difficulty::kPeaceful) return false;
    const world::BlockState below = world_.block(pos.x, pos.y - 1, pos.z);
    // Animal.isBrightEnoughToSpawn: "level.getRawBrightness(pos, 0) > 8" - the sky's light at noon, whatever the hour.
    const auto bright = [&] { return raw_brightness(pos, 0) > 8; };
    // Mob.checkMobSpawnRules: a spawner asks nothing of the block.
    const auto mob = [&] { return why == SpawnReason::kSpawner || valid_spawn(below, type); };
    switch (t.rule) {
        case sp::kRuleNone: return true;
        case sp::kRuleBrightOn: return listed(t.on, t.on_count, below) && bright();
        case sp::kRulePolarBear: {
            const u32 biome = biome_at(pos.x, pos.y, pos.z);
            if (biome < sp::kBiomes && (sp::kPolarBearAlternate[biome >> 6] >> (biome & 63) & 1))
                return bright() && listed(t.on, t.on_count, below);
            return listed(sp::kAnimalsOn.first, sp::kAnimalsOn.count, below) && bright();
        }
        case sp::kRuleTurtle: return pos.y < info_.sea_level + 4 && listed(t.on, t.on_count, below) && bright();
        case sp::kRuleMonster: return dark_enough_to_spawn(pos) && mob();
        case sp::kRuleSurfaceMonster:
            return dark_enough_to_spawn(pos) && mob() && (why == SpawnReason::kSpawner || sees_sky(pos));
        case sp::kRuleMob: return mob();
        default: return false;  // (a rule that is not entered: the type spawns nowhere)
    }
}

// "level.noCollision(type.getSpawnAABB(x, y, z))": room among the blocks for a box of the type's size.
bool Game::spawn_box_free(u32 type, double x, double y, double z) const {
    const sp::Type& t = sp::kTypes[type];
    const float half = t.scale * t.width / 2.0f, height = t.scale * t.height;
    const double w = static_cast<double>(half);
    return world::no_collision(world_, world::Aabb{{x - w, y, z - w}, {x + w, y + static_cast<double>(height), z + w}});
}

// What the mob itself says of the place it was put, before it is finished and added - asked of its type, and
// so before one is made: Mob.checkSpawnRules (a PathfinderMob: a place it would walk to - an animal anywhere,
// a monster only in the dark) and Mob.checkSpawnObstruction (no liquid in its box, nobody in it that a block
// could not be built through - asked of the world, which a chunk that is being made is not in yet).
bool Game::mob_may_spawn(u32 type, SpawnReason why, double x, double y, double z) {
    const sp::Type& t = sp::kTypes[type];
    const BlockPos at{floor_i(x), floor_i(y), floor_i(z)};
    if (t.flags & sp::kPathfinder) {
        float value;
        if (t.walk == sp::kWalkTurtle) {
            // Turtle.getWalkTargetValue, of one that is not going home: water, or sand under it, is ten.
            const bool water = world::fluid::kFlags[world::fluid_of(world_.block(at.x, at.y, at.z))] & world::fluid::kInWater;
            value = water || listed(t.on, t.on_count, world_.block(at.x, at.y - 1, at.z)) ? 10.0f : light_magic(at) - 0.5f;
        } else {
            value = walk_target_value(t.walk, at);
        }
        if (value < 0.0f) return false;
    }
    const world::Aabb box = world::entity_box(x, y, z, t.width, t.height);
    // LevelReader.containsAnyLiquid: a cell the box reaches into that holds a fluid.
    for (i32 by = floor_i(box.min[1]); by <= floor_i(box.max[1]); ++by)
        for (i32 bz = floor_i(box.min[2]); bz <= floor_i(box.max[2]); ++bz)
            for (i32 bx = floor_i(box.min[0]); bx <= floor_i(box.max[0]); ++bx)
                if (world::fluid_of(world_.block(bx, by, bz)) != 0) return false;
    // EntityGetter.isUnobstructed: nobody in the box that blocksBuilding - a player that is no spectator,
    // whatever lives. (A boat, a minecart: there are none. Primed TNT and a block that falls are not asked.)
    // A chunk that is generated asks a WorldGenRegion, which has no entities: its herd may stand in itself.
    if (why == SpawnReason::kChunkGeneration) return true;
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].spectator() || (ents_.flags[pi] & entity::flag::kGone)) continue;
        if (world::intersects(box, box_of(pi))) return false;
    }
    bool free = true;
    const auto look = [&](u32 slot) {
        const u32 row = ents_.by_slot(slot);
        if (row != kNone && free && living(row) && world::intersects(box, box_of(row))) free = false;
    };
    const double reach = static_cast<double>(std::max(push_half_width_, still_half_width_));
    const i32 x0 = push_cell_of(box.min[0] - reach), z0 = push_cell_of(box.min[2] - reach);
    const i32 x1 = push_cell_of(box.max[0] + reach), z1 = push_cell_of(box.max[2] + reach);
    push_grid_.for_each(x0, z0, x1, z1, look);
    still_grid_.for_each(x0, z0, x1, z1, look);
    return free;
}

}  // namespace server
