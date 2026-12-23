// SPDX-License-Identifier: GPL-3.0-or-later
// What a copper golem keeps behind its mind (server/mobs/mob_copper_golem.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct CopperGolemOwn {      // CopperGolem
    i64 next_weathering;     // nextWeatheringTick: the game time it is a stage greener at - or kUnset, or kWaxed
    proto::BlockPos opened;  // openedChestPos, if has_opened: the chest it stands at with its lid up (Game::chest_golems_)
    bool has_opened;
    static constexpr i64 kWaxed = -2, kUnset = -1;  // IGNORE_WEATHERING_TICK, UNSET_WEATHERING_TICK
};
MOBS_OWN(CopperGolem, CopperGolemOwn)

}  // namespace server
