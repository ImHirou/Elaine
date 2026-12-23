// SPDX-License-Identifier: GPL-3.0-or-later
// ServerLevel.customSpawners: what brings mobs by a clock of its own and not by a chunk's - the overworld's five
// (MinecraftServer.createLevels), each an object of the level that keeps a few numbers, one of them on disk
// (docs/conventions/spawning.md, "The custom spawners").
//
// Each is a struct here, a member of Game::custom_spawners_, and one function of Game's in a file of its own. A spawner that is
// not written yet has its struct and an empty function: whoever writes it fills those two and touches nothing else.
#pragma once

#include "base/types.hpp"
#include "proto/wire.hpp"

namespace server {

// PhantomSpawner (spawner_phantoms.cpp)
struct PhantomSpawner {
    i32 next_tick = 0;  // nextTick
};

// PatrolSpawner (spawner_patrols.cpp)
struct PatrolSpawner {
    i32 next_tick = 0;  // nextTick
};

// CatSpawner (spawner_cats.cpp)
struct CatSpawner {
    i32 next_tick = 0;  // nextTick
};

// VillageSiege (village_siege.cpp)
struct VillageSiege {
    bool set_up = false;   // hasSetupSiege
    bool tonight = false;  // siegeState: SIEGE_TONIGHT, or SIEGE_DONE (nothing makes it SIEGE_CAN_ACTIVATE)
    i32 zombies = 0;       // zombiesToSpawn
    i32 next_spawn = 0;    // nextSpawnTime
    proto::BlockPos at{};  // spawnX, spawnY, spawnZ
};

// WanderingTraderData, which is the world's (world.json, `wandering_trader`): the ticks until a trader is thought of again
// (DEFAULT_SPAWN_DELAY), and how likely one is then, of a hundred (MIN_SPAWN_CHANCE). Any numbers, as its codec has them.
struct TraderVisits {
    i32 spawn_delay = 24000;
    i32 spawn_chance = 25;
};
// WanderingTraderSpawner (spawner_trader.cpp)
struct TraderSpawner {
    i32 tick_delay = 1200;  // tickDelay: DEFAULT_TICK_DELAY - of this run of the server
    TraderVisits visits;    // traderData
};

struct CustomSpawners {
    PhantomSpawner phantoms;

    PatrolSpawner patrols;

    CatSpawner cats;

    VillageSiege siege;

    TraderSpawner trader;
};

}  // namespace server
