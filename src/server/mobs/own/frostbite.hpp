// SPDX-License-Identifier: GPL-3.0-or-later
// What the class RangedZombie keeps behind a frostbite's mind (server/mobs/mob_frostbite.cpp). Included by own_states.hpp alone.
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct RangedZombieOwn {  // RangedZombie
    bool is_ranged;       // isRanged: its RangedAttackGoal runs
};
MOBS_OWN(RangedZombie, RangedZombieOwn)

}  // namespace server
