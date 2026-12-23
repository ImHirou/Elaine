// SPDX-License-Identifier: GPL-3.0-or-later
// What a breeze keeps behind its mind (server/mobs/mob_breeze.cpp).
#pragma once

namespace server {

struct BreezeOwn {
    // Sensor.rememberPositives' positivesLeft, of the wasEntityAttackableLastNTicks(body, 100) that its fight was made with: for
    // how many ticks more it is after somebody whom it may not attack where they are.
    i32 attackable_left;
};
MOBS_OWN(Breeze, BreezeOwn)

}  // namespace server
