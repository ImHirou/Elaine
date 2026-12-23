// SPDX-License-Identifier: GPL-3.0-or-later
// What a turtle keeps behind its mind (server/mobs/mob_turtle.cpp). Whether it carries an egg and whether it is laying one is
// what it shows (HAS_EGG, LAYING_EGG: entity::Store::shown).
// (own_states.hpp alone includes it, in the middle of goals.hpp.)
#pragma once

namespace server {

struct TurtleOwn {           // Turtle
    proto::BlockPos home;    // homePos: any three ints, a tag's. (0, 0, 0) as it is made, until something says where it is
    proto::BlockPos travel;  // travelPos - which is null but while its navigation says that it travels (ai::Nav::only_water)
    i32 lay_egg_counter;     // layEggCounter: the ticks it has been digging for, and one; nought while it lays no egg
    bool going_home;         // goingHome
};
MOBS_OWN(Turtle, TurtleOwn)

}  // namespace server
