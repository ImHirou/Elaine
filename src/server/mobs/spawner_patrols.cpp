// SPDX-License-Identifier: GPL-3.0-or-later
// PatrolSpawner (net.minecraft.world.level.levelgen, 26.3; its state: server/mobs/custom_spawners.hpp): every ten or eleven
// minutes of the overworld's, by day and one time in five, a patrol comes over the land two or three chunks off somebody - as
// many as the place is hard, and one, whose first leads. What it does from there on is its goals' (goals_raid.cpp;
// docs/conventions/raids.md).
#include <cmath>

#include "server/mobs/goals.hpp"
#include "server/mobs/spawning.hpp"

#include PROTO_GEN_BIOMES_HPP
#include PROTO_GEN_RAIDS_HPP

namespace server {

using namespace proto;
namespace raids = proto::gen::raids;

namespace {
constexpr i32 kBetween = 12000, kUpTo = 1200;  // from one to the next: "12000 + random.nextInt(1200)"
constexpr u32 kPatroller = entity_type::kPillager;
}  // namespace

// "level.environmentAttributes().getValue(EnvironmentAttributes.CAN_PILLAGER_PATROL_SPAWN, pos)": not on the mushrooms' fields,
// and not in the first five days of the overworld's clock.
bool Game::patrols_come_to(BlockPos pos) const {
    if (UNLIKELY(places_ != nullptr)) return says(of_place::kGameplayCanPillagerPatrolSpawn, pos) != 0;
    if (raids::kPatrolsWait[dim_.type] && clocks_[reg::world_clock::kOverworld].total_ticks < raids::kPatrolsFrom) return false;
    namespace environment = proto::gen::environment;
    return environment::says(noise_biome_at(pos.x, pos.y, pos.z), environment::kAsksCanPillagerPatrolSpawn, true);
}

// PatrolSpawner.tick. `enemies`: spawnEnemies.
void Game::tick_patrol_spawner(bool enemies) {
    if (!enemies || !spawn_patrols_) return;
    i32& next = custom_spawners_.patrols.next_tick;
    if (LIKELY(--next > 0)) return;
    next += kBetween + static_cast<i32>(random_int(kUpTo));
    if (!bright_outside() || random_int(5) != 0) return;
    // "level.players()": whoever is in the level, a spectator too - who is then nobody a patrol comes to.
    const auto here = [&](u32 pi) { return !(ents_.flags[pi] & entity::flag::kGone); };
    const u32 np = static_cast<u32>(players_.size());
    u32 count = 0;
    for (u32 pi = 0; pi < np; ++pi) count += here(pi);
    if (count == 0) return;
    u32 which = random_int(count), pi = 0;
    while (!here(pi) || which-- != 0) ++pi;
    if (players_[pi].spectator()) return;
    BlockPos at{floor_int(ents_.x[pi]), floor_int(ents_.y[pi]), floor_int(ents_.z[pi])};
    if (close_to_village(at, 2)) return;
    const auto off = [&] {
        const i32 far = 24 + static_cast<i32>(random_int(24));
        return (random() >> 63) ? -far : far;  // "* (random.nextBoolean() ? -1 : 1)"
    };
    at.x += off();
    at.z += off();
    if (!chunks_about(at.x, at.z, 10) || !patrols_come_to(at)) return;
    const i32 size = static_cast<i32>(std::ceil(static_cast<double>(effective_difficulty(at)))) + 1;
    for (i32 i = 0; i < size; ++i) {
        at.y = on_the_ground(at).y;
        if (!spawn_patrol_member(at, i == 0) && i == 0) break;  // (without one that leads there is no patrol)
        at.x += static_cast<i32>(random_int(5)), at.x -= static_cast<i32>(random_int(5));
        at.z += static_cast<i32>(random_int(5)), at.z -= static_cast<i32>(random_int(5));
    }
}

// spawnPatrolMember. False: nobody can stand there, or none is made.
bool Game::spawn_patrol_member(BlockPos at, bool leads) {
    if (!valid_empty_spawn_block(world_.block(at.x, at.y, at.z), kPatroller)) return false;
    if (!check_spawn_rules(kPatroller, SpawnReason::kPatrol, at)) return false;
    // "mob.setPos(pos.getX(), pos.getY(), pos.getZ())": on the block's corner
    const u32 slot = make_raider(kPatroller, static_cast<double>(at.x), static_cast<double>(at.y), static_cast<double>(at.z));
    if (slot == kNone) return false;
    if (leads) {
        // "mob.setPatrolLeader(true); mob.findPatrolTarget()" - ahead of setPos, so about where whatever is made is until then:
        // the first way of every patrol is to the middle of the world.
        set_patrol_leader(ents_.by_slot(slot), true);
        find_patrol_target(ents_.by_slot(slot), {0, 0, 0});
    }
    finalize_spawn(slot, nullptr, SpawnReason::kPatrol);
    return true;
}

}  // namespace server
