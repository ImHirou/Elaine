// SPDX-License-Identifier: GPL-3.0-or-later
// What is ridden and is no horse with a mind of its own: a pig, a strider (ItemBasedSteering), a camel (its dash).
// server/mobs/mounts.cpp; docs/conventions/riding.md.
#pragma once

#include "base/types.hpp"

namespace server {

// ItemBasedSteering, by entity slot (Game::steering_), of a pig or a strider that runs for what is on its rider's stick: gone
// when it does no more. (What its client is told is Cold::boost_time.)
struct Steering {
    bool boosting = false;
    i32 boost_ticks = 0;  // boostTime: how long it has run
};

// Of a camel, by entity slot (Game::dashes_): Camel.dashCooldown.
struct Dash {
    i32 cooldown = 0;
};

}  // namespace server
