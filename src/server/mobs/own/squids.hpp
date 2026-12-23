// SPDX-License-Identifier: GPL-3.0-or-later
// What a squid keeps behind its mind (server/mobs/mob_squid.cpp).
#pragma once

#include "ai/squid.hpp"
#include "server/mobs/goals.hpp"

namespace server {

struct SquidOwn {              // Squid (a glow squid's dark ticks are shown: gen::shown)
    double way[3];             // movementVector: where its goals send it, a tick's way
    double from[2];            // where it was as its tick began (x, z): its body's rotation asks, behind its aiStep (turn_body)
    ai::squid::Stroke stroke;  // tentacleMovement, tentacleSpeed, xBodyRot, and how it was turned as its last tick began
};
MOBS_OWN(Squid, SquidOwn)

}  // namespace server
