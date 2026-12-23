// SPDX-License-Identifier: GPL-3.0-or-later
// What a rabbit keeps behind its mind (server/mobs/mob_rabbit.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct RabbitOwn {
    double next_jump_speed;  // RabbitMoveControl.nextJumpSpeed: how fast it goes once it has left the ground
    i32 more_carrots;        // moreCarrotTicks: until it wants another carrot (its tag's: any int)
    u8 jump_ticks;           // jumpTicks, jumpDuration: how far it is in its hop, of 15 - 0 and 0 between two
    u8 jump_duration;
    u8 jump_delay;                 // jumpDelayTicks: since it came down
    bool was_on_ground;            // wasOnGround
    bool wants_to_raid, can_raid;  // RaidGardenGoal.wantsToRaid, canRaid: its isValidTarget asks them, and sets the second
};
MOBS_OWN(Rabbit, RabbitOwn)

}  // namespace server
