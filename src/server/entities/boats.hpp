// SPDX-License-Identifier: GPL-3.0-or-later
// A boat, a raft, with a chest or without (AbstractBoat): what the game keeps of one beside its row and what it shows
// (entity::Hull). server/entities/boats.cpp; docs/conventions/riding.md.
#pragma once

#include "base/types.hpp"
#include "phys/boat.hpp"
#include "server/entities/vehicles.hpp"

namespace server {

// By entity slot (Game::boats_). None of it is saved, in vanilla either.
//
// (deltaRotation is not here: on the server it is nought for ever. What turns a boat is AbstractBoat.controlBoat, which runs
// where its rider's client moves it, and the turn comes with where the boat is: `move_vehicle`.)
struct Boat {
    phys::BoatWay way;         // status, oldStatus, waterLevel, landFriction, lastYd
    float out_of_control = 0;  // outOfControlTicks: for how long it has been under water. At sixty everybody is out
    float paddle[2] = {0, 0};  // paddlePositions: how far each paddle has gone, in radians; a stroke is heard by it
    double at[3] = {0, 0, 0};  // where its last tick left it: what lies where it comes to is told that a wall came
};

// What a tag says of one that is nobody else's to read (addAdditionalSaveData).
struct BoatTag {
    HoldTag hold;
};

}  // namespace server
