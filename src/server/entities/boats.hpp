// SPDX-License-Identifier: GPL-3.0-or-later
// A boat, a raft, with a chest or without (AbstractBoat): what the game keeps of one beside its row and what it shows
// (entity::Hull). server/entities/boats.cpp; docs/conventions/riding.md.
#pragma once

#include "base/types.hpp"
#include "server/entities/vehicles.hpp"

namespace server {

// By entity slot (Game::boats_). The boats' own: whoever writes boats.cpp adds what AbstractBoat has.
struct Boat {
    float delta_rotation = 0;  // deltaRotation: how far it turns a tick - and who sits in it with it (Game::boat_turns_rider)
};

// What a tag says of one that is nobody else's to read (addAdditionalSaveData).
struct BoatTag {
    HoldTag hold;
};

}  // namespace server
