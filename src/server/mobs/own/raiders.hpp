// SPDX-License-Identifier: GPL-3.0-or-later
// What a witch, a ravager and a pillager keep behind their mind (server/mobs/mob_witch.cpp, mob_ravager.cpp, mob_pillager.cpp),
// beside what every raider does (RaiderOwn). Included by own_states.hpp alone.
#pragma once

#include "item/stack.hpp"
#include "server/mobs/goals.hpp"

namespace server {

struct WitchOwn {           // Witch
    item::ItemStack drunk;  // what she has just drunk: what it gives is given behind her tick (given back: ClassHooks::removed)
    i32 using_time;         // usingTime: the ticks until what she drinks is drunk (that she drinks is shown: witch::kUsingItem)
};
struct RavagerOwn {    // Ravager: any int a tag says, and counted down while it is over nought
    i32 attack_tick;   // attackTick: it has struck, and stands
    i32 stunned_tick;  // stunnedTick: a shield has stunned it
    i32 roar_tick;     // roarTick: it gathers its breath, and roars at ten
};
struct PillagerOwn {               // Pillager
    item::ItemStack inventory[5];  // what it carries: a tag's (given back as it goes: ClassHooks::removed)
};

MOBS_OWN(Witch, WitchOwn)
MOBS_OWN(Ravager, RavagerOwn)
MOBS_OWN(Pillager, PillagerOwn)

}  // namespace server
