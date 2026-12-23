// SPDX-License-Identifier: GPL-3.0-or-later
// The camel husk (net.minecraft.world.entity.animal.camel.CamelHusk, 26.3): a Camel, whose Brain, body, hand and tag it has
// (mob_camel.cpp). What its class says otherwise, and where that is:
//   canFallInLove, canMate                      here
//   isMobControlled                             Behaviors::camel_panic_can_start (mob_camel.cpp), who asks it
//   chargeSpeedModifier                         Goals::charge_speed (goals_weapons.cpp)
//   interact                                    Game::interact_on (interact.cpp): a hand on it, and it is there for good
//   canBeLeashed                                leashes::kRows (tools/mcgen/gen_leashes.py)
//   isFood, removeWhenFarAway, canBeABaby,
//     getBreedOffspring, getAmbientSound        its row of gen::mobs (tools/mcgen/mobs/camel_husk.py)
//   its other sounds                            mob_camel.cpp, mounts.cpp, pickup.cpp, the rows of gen::damage and gen::steps
// Who comes on one: Husk.finalizeSpawn (jockeys.cpp).
#include "server/mobs/class_hooks.hpp"

namespace server {

namespace {

// "return false", both: its food only mends it, and what a tag says of its love comes to nothing.
bool loves_nobody(const Game&, u32) { return false; }
bool mates_with_nobody(const Game&, u32, u32) { return false; }

}  // namespace

constinit const ClassHooks kHooksCamelHusk = {.may_love = loves_nobody, .may_mate = mates_with_nobody};

}  // namespace server
