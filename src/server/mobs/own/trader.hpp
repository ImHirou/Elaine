// SPDX-License-Identifier: GPL-3.0-or-later
// What the wandering trader keeps behind its mind (server/mobs/mob_wandering_trader.cpp).
#pragma once

namespace server {

struct WanderingTraderOwn {  // WanderingTrader
    i32 despawn_delay;       // despawnDelay: the ticks it stays for; nought - as an egg or a command makes one - for good
    i32 target[3];           // wanderTarget: where it is on its way to...
    bool wanders;            // ...if it is ("wanderTarget != null")
};
MOBS_OWN(WanderingTrader, WanderingTraderOwn)

}  // namespace server
