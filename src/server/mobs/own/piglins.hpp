// SPDX-License-Identifier: GPL-3.0-or-later
// What a piglin and a piglin brute keep behind their mind (server/mobs/mob_piglins.cpp), beside what they show: that one is
// immune, a baby, dances, draws its crossbow (gen::shown). Included by own_states.hpp alone.
#pragma once

#include "item/stack.hpp"
#include "server/mobs/goals.hpp"

namespace server {

struct AbstractPiglinOwn {  // AbstractPiglin
    i32 time_in_overworld;  // timeInOverworld: the ticks of its mind it has been converting for; over 300 it is somebody else
};
struct PiglinOwn {                 // Piglin
    item::ItemStack inventory[8];  // inventory: "new SimpleContainer(8)" (given back with its mind: end_own)
    u16 flees_from;                // of what type AVOID_TARGET is: asked also once that one is gone (PiglinAi.wantsToStopFleeing)
    bool cannot_hunt;              // cannotHunt: a bastion's do not
};

MOBS_OWN(AbstractPiglin, AbstractPiglinOwn)
MOBS_OWN(Piglin, PiglinOwn)

}  // namespace server
