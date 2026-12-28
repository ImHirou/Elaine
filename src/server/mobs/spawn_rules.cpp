// SPDX-License-Identifier: GPL-3.0-or-later
// Where a mob may spawn (docs/conventions/spawning.md): SpawnPlacements - where a type is put and the rule
// it is registered with - and what a mob's classes say of a place before it is made there
// (Mob.checkSpawnRules, checkSpawnObstruction). A rule and a class are tables of the type
// (proto::gen::spawning, tools/mcgen/gen_spawning.py): nothing here knows a mob by name. Asked by natural
// spawning (server/mobs/spawning.cpp) and by whatever else makes a mob where the rules hold.
#include <cmath>
#include <iterator>

#include "base/among.hpp"
#include "server/game.hpp"
#include "server/packs/environment.hpp"

#include "world/block.hpp"
#include "world/collide.hpp"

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

}  // namespace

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

namespace {

// NaturalSpawner.isValidEmptySpawnBlock: no whole block, no signal source, no fluid, nothing of
// #prevent_mob_spawning_inside - and nothing that hurts the type (EntityType.isBlockDangerous: what burns one
// that fire hurts, a wither rose, a berry bush, a cactus, powder snow - less what it is immune to).
// EntityType.isBlockDangerous, less what the type is immune to.
bool not_dangerous(world::BlockState s, const sp::Type& t) {
    const u8 bits = sp::kState[s];
    if (LIKELY(!(bits & (sp::kBurning | sp::kHurting)))) return true;
    if (world::is(s, t.immune)) return true;
    if (!(t.flags & sp::kFireImmune) && (bits & sp::kBurning)) return false;
    return !(bits & sp::kHurting);
}

bool empty_for(world::BlockState s, const sp::Type& t) { return (sp::kState[s] & sp::kEmpty) && not_dangerous(s, t); }

}  // namespace

bool block_dangerous(world::BlockState s, u32 type) { return !not_dangerous(s, sp::kTypes[type]); }
bool valid_empty_spawn_block(world::BlockState s, u32 type) { return empty_for(s, sp::kTypes[type]); }

// WorldgenRandom.seedSlimeChunk: "createThreadLocalInstance((seed + (long) (x * x * 4987142) + (long) (x * 5947611) + (long)
// (z * z) * 4392871L + (long) (z * 389711)) ^ salt)" - java.util.Random, and every product in int but one.
bool slime_chunk(u64 seed, i32 cx, i32 cz) {
    const u32 x = static_cast<u32>(cx), z = static_cast<u32>(cz);
    const auto wide = [](u32 product) { return static_cast<u64>(static_cast<i64>(static_cast<i32>(product))); };
    const u64 mixed = seed + wide(x * x * 4987142u) + wide(x * 5947611u) + wide(z * z) * 4392871u + wide(z * 389711u);
    worldgen::LegacyRandom chunk(static_cast<i64>(mixed ^ 987234911u));
    return chunk.next_int(10) == 0;
}

// SpawnPlacements.isSpawnPositionOk: the type's placement - on the ground (a block below that lets it spawn,
// room for it in the two cells over it), in water, in lava, anywhere.
bool Game::spawn_position_ok(u32 type, BlockPos pos) const {
    const sp::Type& t = sp::kTypes[type];
    // "level.getWorldBorder().isWithinBounds(blockPos)", which all but NO_RESTRICTIONS begin with. (A chunk that is made asks
    // it too - WorldGenRegion.getWorldBorder: its level's -: what is made beyond the border has no herd.)
    if (UNLIKELY(!in_border(pos)) && (t.placement == sp::kOnGround || t.placement == sp::kInWater || t.placement == sp::kInLava))
        return false;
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

// "do { pos.move(DOWN) } while (!level.getBlockState(pos).isAir()); do { pos.move(DOWN) } while (level.getBlockState(pos).isAir()
// && pos.getY() > level.getMinY())". (Below the world all is air: the first of the two ends there.)
i32 under_the_roof(const world::Dimension& blocks, i32 x, i32 y, i32 z) {
    do --y;
    while (!world::is_air(blocks.block(x, y, z)));
    do --y;
    while (world::is_air(blocks.block(x, y, z)) && y > blocks.min_y());
    return y;
}

// NaturalSpawner.getTopNonCollidingPos: the first free cell of the column by the heightmap the type spawns on - of a
// dimension with a ceiling, whose top is the roof's, the first block under the first air there is: the lava a strider spawns
// in, and for what spawns on the ground the ground itself, where it finds no room - and one lower where what is under
// it can be walked through (SpawnPlacementTypes.ON_GROUND.adjustSpawnPosition: grass, snow).
BlockPos Game::top_spawn_pos(u32 type, const world::Chunk& c, i32 x, i32 z) const {
    const sp::Type& t = sp::kTypes[type];
    const u32 column = (static_cast<u32>(x) & 15) | (static_cast<u32>(z) & 15) << 4;
    const u32 up = t.heightmap == sp::kMotionBlocking ? c.motion_blocking_at(column) : c.motion_blocking_no_leaves_at(column);
    BlockPos top{x, world_.min_y() + static_cast<i32>(up), z};
    if (dim_type_.has_ceiling) top.y = under_the_roof(world_, x, top.y, z);
    if (t.placement == sp::kOnGround && (sp::kState[world_.block(x, top.y - 1, z)] & sp::kLandPath)) return {x, top.y - 1, z};
    return top;
}

static_assert(std::size(sp::jar::kMonsterLight) == std::size(proto::gen::dimension::jar::kTypes));

// Monster.isDarkEnoughToSpawn: a draw against the sky's light, no more of a block's than the dimension's limit (none
// in the overworld and the end; in the nether it is not asked), and what there is of both against the dimension's
// test - in the overworld a draw, in the nether seven, in the end fifteen, which is any. In a thunderstorm the sky
// counts ten less.
bool Game::dark_enough_to_spawn(BlockPos pos) {
    const sp::MonsterLight& limit = sp::kMonsterLight[dim_.type];
    const world::LightEngine& light = world_.light();
    const u32 sky = world_.has_skylight() ? light.light(world::LightEngine::kSky, pos.x, pos.y, pos.z) : 0;
    if (sky > random_int(32)) return false;
    if (limit.block_limit < 15 &&
        static_cast<i32>(light.light(world::LightEngine::kBlock, pos.x, pos.y, pos.z)) > limit.block_limit)
        return false;
    const i32 brightness = static_cast<i32>(thundering() ? raw_brightness(pos, 10) : raw_brightness(pos));
    if (limit.min == limit.max) return brightness <= limit.min;
    if (UNLIKELY(limit.min > limit.max))  // a data pack's dimension type, whose number is drawn in another way
        return brightness <= environment_->types[dim_.type].monster_light.sample(provider_draws());
    return brightness <= limit.min + static_cast<i32>(random_int(static_cast<u32>(limit.max - limit.min + 1)));
}

// LevelReader.canSeeSkyFromBelowWater: at the sea's level or over, the sky; under it, the sky seen from the sea's
// level and nothing but what lets light through, or is a liquid, between.
bool Game::sees_sky_from_below_water(BlockPos pos) const {
    const i32 sea = sea_level_;
    if (pos.y >= sea) return sees_sky(pos);
    if (!sees_sky({pos.x, sea, pos.z})) return false;
    for (i32 y = sea - 1; y > pos.y; --y) {
        const world::BlockState s = world_.block(pos.x, y, pos.z);
        if (world::dampening(s) > 0 && !(world::state::kHolds[s] & world::state::kLiquid)) return false;
    }
    return true;
}

// EntityGetter.getNearestPlayer(x, y, z, range, true) != null: a player within the range that is neither in
// creative nor a spectator (EntitySelector.NO_CREATIVE_OR_SPECTATOR).
bool Game::survival_player_within(double x, double y, double z, double range) const {
    for (u32 pi = 0; pi < players_.size(); ++pi) {
        if (players_[pi].spectator() || players_[pi].instabuild()) continue;
        const double dx = ents_.x[pi] - x, dy = ents_.y[pi] - y, dz = ents_.z[pi] - z;
        if (dx * dx + dy * dy + dz * dz < range * range) return true;
    }
    return false;
}

// SpawnPlacements.checkSpawnRules: nothing that peace forbids, and the rule the type is registered with.
// (A rule draws from the level's random: a monster's, for the light - and the others' own draws, in their order.)
bool Game::check_spawn_rules(u32 type, SpawnReason why, BlockPos pos) {
    const sp::Type& t = sp::kTypes[type];
    const bool peaceful = difficulty_ == Difficulty::kPeaceful;
    if (!(t.flags & sp::kPeaceful) && peaceful) return false;
    const bool any_light = why == SpawnReason::kTrialSpawner;        // EntitySpawnReason.ignoresLightRequirements
    const bool spawner = why == SpawnReason::kSpawner || any_light;  // EntitySpawnReason.isSpawner
    const world::BlockState below = world_.block(pos.x, pos.y - 1, pos.z);
    const i32 sea = sea_level_;
    // Animal.isBrightEnoughToSpawn: "level.getRawBrightness(pos, 0) > 8" - the sky's light at noon, whatever the hour.
    const auto bright = [&] { return raw_brightness(pos, 0) > 8; };
    // Mob.checkMobSpawnRules: a spawner asks nothing of the block.
    const auto mob = [&] { return spawner || valid_spawn(below, type); };
    // "EntitySpawnReason.ignoresLightRequirements(reason) || isDarkEnoughToSpawn(level, pos, random)": Monster's rules, Drowned's
    const auto dark = [&] { return any_light || dark_enough_to_spawn(pos); };
    // Animal.checkAnimalSpawnRules, on what animals may be made on (a rabbit's rule and its like ask the light whoever makes it)
    const auto animal = [&] { return world::is(below, sp::kAnimalsOn) && (any_light || bright()); };
    // Monster.checkMonsterSpawnRules: dark enough (only a trial spawner does not ask), and a mob's. (Peace is not
    // its question - check_spawn_rules has asked by now - and is asked again here, to no effect.)
    const auto monster = [&] { return !peaceful && dark() && mob(); };
    const auto water_at = [&](i32 y) {
        return (world::fluid::kFlags[world::fluid_of(world_.block(pos.x, y, pos.z))] & world::fluid::kInWater) != 0;
    };
    const auto water_block_above = [&] {
        return world::block_of(world_.block(pos.x, pos.y + 1, pos.z)) == world::block_of(gen::block::kWater);
    };
    const auto biome_in = [&](gen::tag::Biome set) { return base::among(set, biome_at(pos.x, pos.y, pos.z)); };
    const auto wart_below = [&] { return world::block_of(below) == world::block_of(gen::block::kNetherWartBlock); };
    // WaterAnimal.checkSurfaceWaterAnimalSpawnRules (and AgeableWaterCreature's, the same lines)
    const auto surface_water = [&] { return pos.y >= sea - 13 && pos.y <= sea && water_at(pos.y - 1) && water_block_above(); };
    switch (t.rule) {
        case sp::kRuleNone: return true;
        case sp::kRuleBrightOn: return t.on.row == sp::kAnimalsOn.row ? animal() : world::is(below, t.on) && bright();
        case sp::kRulePolarBear:
            if (biome_in(sp::kPolarBearAlternate)) return bright() && world::is(below, t.on);
            return animal();
        case sp::kRuleTurtle: return pos.y < sea + 4 && world::is(below, t.on) && bright();
        case sp::kRuleMonster: return dark() && mob();
        case sp::kRuleSurfaceMonster: return dark() && mob() && (spawner || sees_sky(pos));
        case sp::kRuleMob: return mob();
        case sp::kRuleOn: return world::is(below, t.on);
        case sp::kRuleBat: {
            // under the surface (the heightmap WORLD_SURFACE: the first block over the top), a coin, darker than a
            // draw of four, on what lets a bat spawn
            const world::Chunk* c = world_.find(pos.x >> 4, pos.z >> 4);
            if (!c) return false;
            const i32 top = world_.min_y() + static_cast<i32>(c->world_surface_at((static_cast<u32>(pos.x) & 15) |
                                                                                  (static_cast<u32>(pos.z) & 15) << 4));
            if (pos.y >= top) return false;
            if (random() >> 63) return false;  // "random.nextBoolean()"
            if (static_cast<i32>(raw_brightness(pos)) > static_cast<i32>(random_int(4))) return false;
            return world::is(below, t.on) && mob();
        }
        case sp::kRuleSurfaceWater: return surface_water();
        case sp::kRuleNautilus: return pos.y >= sea - 25 && pos.y <= sea - 5 && water_at(pos.y - 1) && water_block_above();
        case sp::kRuleDrowned: {
            if (!water_at(pos.y - 1) && !spawner) return false;
            const bool more = biome_in(sp::kMoreDrowned);  // ("level.getBiome(pos)", before anything is drawn)
            const bool can = !peaceful && dark() && (spawner || water_at(pos.y));
            if (can && (spawner || why == SpawnReason::kReinforcement)) return true;
            if (more) return random_int(15) == 0 && can;
            return random_int(40) == 0 && pos.y < sea - 5 && can;  // Drowned.isDeepEnoughToSpawn
        }
        case sp::kRuleAloneMonster:  // Endermite, Silverfish: checkAnyLightMonsterSpawnRules, then nobody near
            if (peaceful || !mob()) return false;
            return spawner || !survival_player_within(pos.x + 0.5, pos.y + 0.5, pos.z + 0.5, 5.0);
        case sp::kRuleGhast: return !peaceful && random_int(20) == 0 && mob();
        case sp::kRuleGlowSquid:
            return pos.y <= sea - 33 && raw_brightness(pos, 0) == 0 &&
                   world::block_of(world_.block(pos.x, pos.y, pos.z)) == world::block_of(gen::block::kWater);
        case sp::kRuleGuardian:
            if (random_int(20) != 0 && sees_sky_from_below_water(pos)) return false;
            if (peaceful || (!spawner && !water_at(pos.y))) return false;
            return water_at(pos.y - 1);
        case sp::kRuleNotOnWart: return !wart_below();
        case sp::kRuleNotPeaceful: return !peaceful;
        case sp::kRuleOcelot: return random_int(3) != 0;
        case sp::kRulePatrolling:  // "level.getBrightness(LightLayer.BLOCK, pos) <= 8", then any light's monster
            return world_.light().light(world::LightEngine::kBlock, pos.x, pos.y, pos.z) <= 8 && !peaceful && mob();
        case sp::kRuleSkeletonHorse:
            if (spawner) return any_light || bright();
            return animal();  // Animal.checkAnimalSpawnRules
        case sp::kRuleSlime: {
            if (peaceful) return false;
            if (spawner) return mob();
            if (biome_in(sp::kSurfaceSlimes) && pos.y > 50 && pos.y < 70) {
                if (random_float() < slime_surface_chance(pos) &&
                    static_cast<i32>(raw_brightness(pos)) <= static_cast<i32>(random_int(8)))
                    return mob();
            }
            const bool in_a_slime_chunk = slime_chunk(static_cast<u64>(info_.seed), pos.x >> 4, pos.z >> 4);
            return random_int(10) == 0 && in_a_slime_chunk && pos.y < 40 && mob();
        }
        case sp::kRuleColdVariant: {  // Monster.checkColdVariantSpawnRules
            if (!monster()) return false;
            if (spawner || biome_in(sp::kColdUnderground)) return true;
            i32 y = pos.y + 1;
            while (world::block_of(world_.block(pos.x, y, pos.z)) == world::block_of(gen::block::kPowderSnow)) ++y;
            return sees_sky({pos.x, y - 1, pos.z});
        }
        case sp::kRuleStrider: {
            i32 y = pos.y + 1;
            while (world::fluid::kFlags[world::fluid_of(world_.block(pos.x, y, pos.z))] & world::fluid::kInLava) ++y;
            return world::is_air(world_.block(pos.x, y, pos.z));
        }
        case sp::kRuleTropicalFish:
            if (!water_at(pos.y - 1) || !water_block_above()) return false;
            return biome_in(sp::kTropicalFishAnywhere) || surface_water();
        case sp::kRuleZombifiedPiglin: return !peaceful && !wart_below();
        default: return false;  // (a rule that is not entered: the type spawns nowhere)
    }
}

// EnvironmentAttributes.SURFACE_SLIME_SPAWN_CHANCE: the timeline `moon`'s, by the day of its period - and nought, its
// default, where that does not run.
float Game::slime_surface_chance(BlockPos pos) const {
    if (UNLIKELY(places_ != nullptr)) return says_number(of_place::kGameplaySurfaceSlimeSpawnChance, pos);
    if (!dim_type_.has_moon) return 0.0f;
    const i64 total = clocks_[reg::world_clock::kOverworld].total_ticks;
    const i64 at = ((total % sp::kMoonPeriod) + sp::kMoonPeriod) % sp::kMoonPeriod;
    return sp::kSurfaceSlimeChance[at / sp::kMoonDay];
}

// "level.noCollision(...)" of a box a mob is to have: room among the blocks, and beside a shulker or a boat. But a chunk
// that is generated asks a WorldGenRegion, which has no entities ("getEntities: Collections.emptyList()"): its herd is the
// seed's and its place's, whatever lies across the border of the chunk or in it by now.
bool Game::spawn_no_collision(SpawnReason why, const world::Aabb& box) const {
    return why == SpawnReason::kChunkGeneration ? world::no_collision(world_, box) : no_collision(box);
}

// "level.noCollision(type.getSpawnAABB(x, y, z))": room for a box of the type's size.
bool Game::spawn_box_free(u32 type, SpawnReason why, double x, double y, double z) const {
    const sp::Type& t = sp::kTypes[type];
    const float half = t.scale * t.width / 2.0f, height = t.scale * t.height;
    const double w = static_cast<double>(half);
    return spawn_no_collision(why, {{x - w, y, z - w}, {x + w, y + static_cast<double>(height), z + w}});
}

// PathfinderMob.getWalkTargetValue(pos) of a new mob of the type, by the class that says it.
float Game::spawn_walk_value(u32 type, BlockPos at) const {
    const sp::Type& t = sp::kTypes[type];
    const world::BlockState here = world_.block(at.x, at.y, at.z), below = world_.block(at.x, at.y - 1, at.z);
    const auto in = [&](u8 fluid) { return (world::fluid::kFlags[world::fluid_of(here)] & fluid) != 0; };
    const float cost = light_magic(at) - 0.5f;  // LevelReader.getPathfindingCostFromLightLevels
    switch (t.walk) {
        // Turtle's, of one that is not going home: water, or sand under it, is ten.
        case sp::kWalkTurtle: return in(world::fluid::kInWater) || world::is(below, t.on) ? 10.0f : cost;
        case sp::kWalkBee: return world::is_air(here) ? 10.0f : 0.0f;
        case sp::kWalkHappyGhast:
            if (!world::is_air(here)) return 0.0f;  // ("level.isEmptyBlock")
            return world::is_air(below) && !world::is_air(world_.block(at.x, at.y - 2, at.z)) ? 10.0f : 5.0f;
        case sp::kWalkGiant: return cost;
        case sp::kWalkGuardian: return in(world::fluid::kInWater) ? 10.0f + cost : -cost;
        case sp::kWalkSilverfish: return base::among(sp::kInfestedHosts, world::block_of(below)) ? 10.0f : -cost;
        case sp::kWalkStrider: return in(world::fluid::kInLava) ? 10.0f : 0.0f;
        case sp::kWalkHoglin: return world::block_of(below) == world::block_of(gen::block::kCrimsonNylium) ? 10.0f : 0.0f;
        default: return walk_target_value(t.walk, at);  // none, an animal's, a mooshroom's, a monster's
    }
}

// EntityGetter.isUnobstructed(mob): nobody in its box whom no block could be placed into (Game::anybody_in).
bool Game::spawn_unobstructed(const world::Aabb& box) const {
    const world::Box whole{{box.min[0], box.min[1], box.min[2]}, {box.max[0], box.max[1], box.max[2]}};
    constexpr double kWhereItIs[3] = {0.0, 0.0, 0.0};
    return !anybody_in({&whole, 1}, kWhereItIs);
}

// What the mob itself says of the place it was put, before it is finished and added - asked of its type, and
// so before one is made: Mob.checkSpawnRules (a PathfinderMob: a place it would walk to - an animal anywhere,
// a monster only in the dark; `rules` false: a spawner's custom rules stand for it) and Mob.checkSpawnObstruction
// of its classes (no liquid in its box, nobody in it that a block could not be built through - asked of the
// world, which a chunk that is being made is not in yet). `size`: how large it is to be, if that is not its type's size.
bool Game::mob_may_spawn(u32 type, SpawnReason why, double x, double y, double z, bool rules, const PoseSize* size) {
    const sp::Type& t = sp::kTypes[type];
    const BlockPos at{floor_i(x), floor_i(y), floor_i(z)};
    if (rules && (t.flags & sp::kPathfinder) && spawn_walk_value(type, at) < 0.0f) return false;
    world::Aabb box = world::entity_box(x, y, z, size ? size->width : t.width, size ? size->height : t.height);
    // LevelReader.containsAnyLiquid: a cell the box reaches into that holds a fluid.
    const auto liquid = [&] {
        for (i32 by = floor_i(box.min[1]); by <= floor_i(box.max[1]); ++by)
            for (i32 bz = floor_i(box.min[2]); bz <= floor_i(box.max[2]); ++bz)
                for (i32 bx = floor_i(box.min[0]); bx <= floor_i(box.max[0]); ++bx)
                    if (world::fluid_of(world_.block(bx, by, bz)) != 0) return true;
        return false;
    };
    // A chunk that is generated asks a WorldGenRegion, which has no entities: its herd may stand in itself.
    const auto unobstructed = [&] { return why == SpawnReason::kChunkGeneration || spawn_unobstructed(box); };
    switch (t.obstruction) {
        case sp::kObstructUnobstructed: return unobstructed();
        case sp::kObstructNoLiquid: return !liquid();
        case sp::kObstructOcelot: {
            if (!unobstructed() || liquid() || at.y < sea_level_) return false;
            const world::BlockState below = world_.block(at.x, at.y - 1, at.z);
            return world::block_of(below) == world::block_of(gen::block::kGrassBlock) || world::is(below, sp::kLeaves);
        }
        case sp::kObstructIronGolem: {
            // BlockState.entityCanStandOn: the top of its collision shape is whole
            if (!world::collision_face_full(world_.block(at.x, at.y - 1, at.z), world::kUp)) return false;
            for (i32 i = 1; i < 3; ++i)
                if (!empty_for(world_.block(at.x, at.y + i, at.z), t)) return false;
            // its own block as if it held no fluid ("Fluids.EMPTY.defaultFluidState()")
            const world::BlockState own = world_.block(at.x, at.y, at.z);
            if (!(sp::kEmptyIfDry[own >> 6] >> (own & 63) & 1) || !not_dangerous(own, t)) return false;
            return unobstructed();
        }
        case sp::kObstructWarden: {
            // Mob's, and "level.noCollision(this, getType().getDimensions().makeBoundingBox(position()))". (One that is called up
            // is finished before it is asked, and lies in the ground by then, a block high - Warden.getDefaultDimensions: Mob's
            // asks what is wet and who is in that, and what is wet in the block over it, where the box ends.)
            const world::Aabb whole = box;
            if (why == SpawnReason::kTriggered) box.max[1] = y + 1.0;
            return !liquid() && unobstructed() && spawn_no_collision(why, whole) &&
                   !world::border_meets(world_.border(), x, z, whole);  // ("noCollision(this, ...)": it asks for itself)
        }
        default: return !liquid() && unobstructed();  // Mob's (ZombifiedPiglin's asks the two the other way round)
    }
}

}  // namespace server
