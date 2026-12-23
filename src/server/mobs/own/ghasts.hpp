// SPDX-License-Identifier: GPL-3.0-or-later
// What a ghast and a happy ghast keep beside their goals (server/mobs/mob_ghast.cpp, mob_happy_ghast.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct GhastOwn {        // Ghast
    i32 float_duration;  // GhastMoveControl.floatDuration: the ticks of its way until it is pushed on
    i8 explosion_power;  // explosionPower, as the byte of its tag that it is: how much a fireball of its breaks
};
MOBS_OWN(Ghast, GhastOwn)

struct HappyGhastOwn {      // HappyGhast
    i32 float_duration;     // GhastMoveControl.floatDuration, of a grown one
    i32 leash_holder_time;  // leashHolderTime: the ticks it is shown yet as one that holds four leads
    i32 still_timeout;      // serverStillTimeout: ...and those it stays where it is, for somebody stands on it (any, of a tag)
};
MOBS_OWN(HappyGhast, HappyGhastOwn)

}  // namespace server
