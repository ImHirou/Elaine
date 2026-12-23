// SPDX-License-Identifier: GPL-3.0-or-later
// What a warden keeps behind its mind (server/mobs/mob_warden.cpp). Included by own_states.hpp alone.
#pragma once

#include "server/game_events.hpp"
#include "server/mobs/warden_anger.hpp"

namespace server {

struct WardenOwn {      // Warden
    MobEar ear;         // vibrationData
    WardenAnger anger;  // angerManagement (given back with its mind: end_own)
    // Whom it is after or roars at (ATTACK_TARGET, ROAR_TARGET: never both), as it saw them last, for they may be gone by now:
    // who that is, in which block, and whether they were dying - or are a creeper, which is dead if it is gone: it blew up.
    WardenAnger::Suspect seen;
    i32 seen_at[3];
    bool seen_dies;
    float looks_within;  // how far off it looks at whom it is after: its FOLLOW_RANGE when its brain was made (initFightActivity)
};
MOBS_OWN(Warden, WardenOwn)

}  // namespace server
