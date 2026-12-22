// SPDX-License-Identifier: GPL-3.0-or-later
// A cart (AbstractMinecart and the seven below it): what the game keeps of one beside its row and what it shows (entity::Hull).
// server/entities/minecarts.cpp; docs/conventions/riding.md.
#pragma once

#include "base/types.hpp"
#include "server/entities/vehicles.hpp"

namespace server {

// By entity slot (Game::carts_). The carts' own: whoever writes minecarts.cpp adds what AbstractMinecart and its classes have.
struct Cart {
    bool on_rails = false;  // onRails
    bool flipped = false;   // flipped: it goes the other way than it looks
};

// What a tag says of one that is nobody else's to read (addAdditionalSaveData).
struct CartTag {
    HoldTag hold;
};

}  // namespace server
