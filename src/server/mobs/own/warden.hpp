// SPDX-License-Identifier: GPL-3.0-or-later
// What a warden keeps behind its mind (server/mobs/mob_warden.cpp). Included by own_states.hpp alone.
#pragma once

#include "server/game_events.hpp"
#include "server/mobs/warden_anger.hpp"

namespace server {

struct WardenOwn {       // Warden
    MobEar ear;          // vibrationData
    WardenAnger anger;   // angerManagement (given back with its mind: end_own)
    float looks_within;  // how far off it looks at whom it is after: its FOLLOW_RANGE when its brain was made (initFightActivity)
    i32 roars_at[3];     // the block its ROAR_TARGET was last in, which it looks at even once that one is gone
};
MOBS_OWN(Warden, WardenOwn)

}  // namespace server
