// SPDX-License-Identifier: GPL-3.0-or-later
// ServerLevel.tickCustomSpawners, and SpawnUtil: a mob that something calls to its side. Ports of (26.3):
//   ServerLevel.tickCustomSpawners, the list of MinecraftServer.createLevels
//   SpawnUtil (trySpawnMob, moveToPossibleSpawnPosition), its three strategies
#include "server/game.hpp"
#include "server/mobs/spawning.hpp"

namespace server {

namespace gen = proto::gen;
namespace block_kind = proto::gen::block_kind;
using proto::BlockPos;
using world::BlockState;

// "overworldCustomSpawners = ImmutableList.of(new PhantomSpawner(), new PatrolSpawner(), new CatSpawner(), new VillageSiege(),
// new WanderingTraderSpawner(savedDataStorage))": the overworld's, in this order; any other dimension has none. Called as
// ServerChunkCache.tickChunks ends - behind the chunks' own ticks -, where the rule spawn_mobs lets mobs come at all.
// `enemies`: ServerChunkCache.spawnEnemies.
//
// (Where no mob thinks - the option mobs.think - a patrol goes nowhere, a siege besieges nothing and a trader never walks off:
// none of the three comes. A phantom and a cat do, and are gone again for being far away.)
void Game::tick_custom_spawners(bool enemies) {
    if (dimension_ != kOverworldDimension) return;
    tick_phantom_spawner(enemies);
    if (LIKELY(has_.think)) tick_patrol_spawner(enemies);
    tick_cat_spawner(enemies);
    if (UNLIKELY(!has_.think)) return;
    tick_village_siege(enemies);
    tick_trader_spawner(enemies);
}

// EntityType.spawn(level, pos, reason): create, "snapTo(x + 0.5, y, z + 0.5, wrapDegrees(random.nextFloat() * 360.0f), 0.0f)",
// its head and its body as it is turned, finalizeSpawn, addFreshEntityWithPassengers, playAmbientSound. (Of a kind that peace
// allows: EntityType.canSpawn is the caller's.)
u32 Game::spawn_type(u32 type, BlockPos at, SpawnReason why, const double* exactly) {
    if (ents_.full()) return kNone;
    const float yaw = ai::wrap_degrees(random_float() * 360.0f);
    const u32 slot =
        exactly ? summon(type, exactly[0], exactly[1], exactly[2], yaw)
                : summon(type, static_cast<double>(at.x) + 0.5, static_cast<double>(at.y), static_cast<double>(at.z) + 0.5, yaw);
    if (slot == kNone) return kNone;
    finalize_spawn(slot, nullptr, why);
    const u32 row = ents_.by_slot(slot);
    if (row == kNone) return kNone;
    if (const ai::Mind* m = mind_of(slot)) play_ambient_sound(row, *m);
    return slot;
}

// SpawnUtil.trySpawnMob(type, spawnReason, level, start, spawnAttempts, spawnRangeXZ, spawnRangeY, strategy, checkCollisions):
// a column is drawn about `start` and the first ground looked for in it from `y` over it to `y` under. The mob's slot, made and
// finished, and heard; kNone: no try found a place.
//
// Vanilla makes the mob first and asks its class after; here the class is asked by its type (mob_may_spawn), and what a try that
// comes to nothing would have drawn in finalizeSpawn is not drawn.
u32 Game::try_spawn_mob(u32 type, SpawnReason why, BlockPos start, i32 attempts, i32 xz, i32 y, SpawnStrategy strategy,
                        bool check_collisions) {
    // "aboveState.getCollisionShape(level, abovePos).isEmpty()": to nobody in particular - powder snow is nothing
    const auto nothing_in = [&](BlockPos pos) {
        const world::Reach shape = world::collision_reach(world_, pos.x, pos.y, pos.z);
        return shape.low > shape.high;
    };
    // "getBlock() instanceof StainedGlassPaneBlock", "... StainedGlassBlock": the sixteen of each stand side by side
    const auto stained = [](u32 kind) {
        const auto among = [&](u32 first, u32 last) {
            return kind >= world::block_of(static_cast<BlockState>(first)) &&
                   kind <= world::block_of(static_cast<BlockState>(last));
        };
        return among(gen::block::kWhiteStainedGlass, gen::block::kBlackStainedGlass) ||
               among(gen::block::kWhiteStainedGlassPane, gen::block::kBlackStainedGlassPane);
    };
    // SpawnUtil.Strategy.canSpawnOn(level, pos, state, abovePos, aboveState)
    const auto holds = [&](BlockState on, BlockState above, BlockPos above_at) {
        if (strategy == SpawnStrategy::kLegacyIronGolem) {
            const u32 kind = world::block_of(on);
            for (const u32 never :
                 {gen::block::kCobweb, gen::block::kCactus, gen::block::kGlassPane, gen::block::kConduit, gen::block::kIce,
                  gen::block::kTnt, gen::block::kGlowstone, gen::block::kBeacon, gen::block::kSeaLantern, gen::block::kFrostedIce,
                  gen::block::kBrittleIce, gen::block::kTintedGlass, gen::block::kGlass})
                if (kind == world::block_of(static_cast<BlockState>(never))) return false;
            if (stained(kind) || world::block_info_of(on).kind == block_kind::kLeaves) return false;
            // "(aboveState.isAir() || aboveState.liquid()) && (blockState.isSolid() || blockState.is(Blocks.POWDER_SNOW))"
            // (Properties.liquid: water, lava and a column of bubbles)
            const u8 over = world::block_info_of(above).kind;
            return (world::is_air(above) || over == block_kind::kLiquid || over == block_kind::kBubbleColumn) &&
                   (world::is_solid(on) || kind == world::block_of(static_cast<BlockState>(gen::block::kPowderSnow)));
        }
        if (!nothing_in(above_at) || !world::collision_face_full(on, world::kUp)) return false;
        return strategy != SpawnStrategy::kOnColliderNoLeaves || world::block_info_of(on).kind != block_kind::kLeaves;
    };
    for (i32 i = 0; i < attempts; ++i) {
        const i32 dx = random_between(-xz, xz), dz = random_between(-xz, xz);
        BlockPos at{start.x + dx, start.y + y, start.z + dz};
        if (UNLIKELY(!in_border(at))) continue;            // "level.getWorldBorder().isWithinBounds(searchPos)"
        if (!world_.find(at.x >> 4, at.z >> 4)) continue;  // (vanilla has a chunk loaded that is not)
        // moveToPossibleSpawnPosition
        BlockState above = state_for_client(at);
        bool found = false;
        for (i32 k = y; k >= -y && !found; --k) {
            --at.y;
            const BlockState on = state_for_client(at);
            found = holds(on, above, {at.x, at.y + 1, at.z});
            above = on;
        }
        if (!found) continue;
        ++at.y;
        const double x = static_cast<double>(at.x) + 0.5, sy = static_cast<double>(at.y), z = static_cast<double>(at.z) + 0.5;
        if (check_collisions && !spawn_box_free(type, why, x, sy, z)) continue;
        // "mob.checkSpawnRules(level, spawnReason) && mob.checkSpawnObstruction(level)"
        if (ents_.full() || !mob_may_spawn(type, why, x, sy, z)) continue;
        const u32 slot = summon(type, x, sy, z, ai::wrap_degrees(random_float() * 360.0f));
        if (slot == kNone) continue;
        finalize_spawn(slot, nullptr, why);
        const u32 row = ents_.by_slot(slot);
        if (row == kNone) return kNone;
        if (const ai::Mind* m = mind_of(slot)) play_ambient_sound(row, *m);
        return slot;
    }
    return kNone;
}

}  // namespace server
