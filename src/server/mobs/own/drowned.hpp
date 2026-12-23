// SPDX-License-Identifier: GPL-3.0-or-later
// What the classes Drowned and ZombieVillager keep behind their mind (server/mobs/mob_drowned.cpp, mob_zombie_villager.cpp),
// beside what every Zombie does: its drowningTracker (ConversionOwn). Included by own_states.hpp alone.
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct DrownedOwn {           // Drowned
    bool searching_for_land;  // searchingForLand: its SwimUpGoal runs
};
struct ZombieVillagerOwn {  // ZombieVillager (its offers and its gossip: entity::Cold::unread)
    Uuid starter;           // conversionStarter, if has_starter: who gave it the apple
    i32 conversion_time;    // villagerConversionTime: the ticks it has left, while it converts
    i32 xp;                 // villagerXp
    bool has_starter;
    bool converting;  // DATA_CONVERTING_ID, which is shown too: asked every tick
};
MOBS_OWN(Drowned, DrownedOwn)
MOBS_OWN(ZombieVillager, ZombieVillagerOwn)

}  // namespace server
