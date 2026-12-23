// SPDX-License-Identifier: GPL-3.0-or-later
// What the classes of the fish keep behind their mind (server/mobs/mob_fish.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct SchoolOwn {   // AbstractSchoolingFish - and its FollowFlockLeaderGoal, which every one of them has once
    u64 leader;      // leader, as an entity handle: whom it swims behind
    i32 more;        // schoolSize - 1: who swims behind it. (Below nought once its count was put back while some still did.)
    i32 next_start;  // nextStartTick
    i32 recalc;      // timeToRecalcPath
};
struct PufferfishOwn {  // Pufferfish
    i32 inflate;        // inflateCounter
    i32 deflate;        // deflateTimer
};

MOBS_OWN(AbstractSchoolingFish, SchoolOwn)
MOBS_OWN(Pufferfish, PufferfishOwn)

}  // namespace server
