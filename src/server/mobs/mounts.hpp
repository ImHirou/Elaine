// SPDX-License-Identifier: GPL-3.0-or-later
// What is ridden and is no horse with a mind of its own: a pig, a strider (ItemBasedSteering), a camel (its dash). What these
// count, as arithmetic (tests/unit/mount_test.cpp). server/mobs/mounts.cpp; docs/conventions/riding.md.
#pragma once

#include "base/types.hpp"

namespace server {

// ItemBasedSteering, by entity slot (Game::steering_), of a pig or a strider that has run for what is on its rider's stick. (For
// how long it runs, which its client is told, is Cold::boost_time: boostTimeTotal.)
struct Steering {
    bool boosting = false;
    i32 boost_ticks = 0;  // boostTime: how long it has run, or did the last time

    // ItemBasedSteering.boost: "setBoostTimeTotal(random.nextIntBetweenInclusive(140, 700))".
    static constexpr i32 kLeast = 140, kMost = 700;
    // tickBoost, for each tick that somebody steers it: "if (boosting && boostTime++ > boostTimeTotal()) { boosting = false;
    // setBoostTimeTotal(0); }" - so it runs for two ticks more than its number says. True: it has just stopped.
    constexpr bool tick(i32 total) {
        if (!boosting) return false;
        const i32 ran = boost_ticks;
        boost_ticks = java_add(boost_ticks, 1);
        if (ran <= total) return false;
        boosting = false;
        return true;
    }
};

// Of a camel, by entity slot (Game::dashes_): Camel.dashCooldown, while it counts.
struct Dash {
    i32 cooldown = 0;

    static constexpr i32 kCooldown = 55;  // DASH_COOLDOWN_TICKS
    static constexpr i32 kLeast = 50;     // "dashCooldown < 55 - DASH_MINIMUM_DURATION_TICKS": five ticks of it at the least
    // onSyncedDataUpdated(DASH), as it begins and as it ends: "dashCooldown = dashCooldown == 0 ? 55 : dashCooldown".
    constexpr void changed() {
        if (cooldown == 0) cooldown = kCooldown;
    }
    // Camel.tick: "if (isDashing() && dashCooldown < 50 && (onGround() || isInLiquid() || isPassenger())) setDashing(false)".
    constexpr bool may_end() const { return cooldown < kLeast; }
    // ...and "if (dashCooldown > 0) { --dashCooldown; if (dashCooldown == 0) playSound(getDashReadySound()); }".
    // True: it can dash again, and is heard to say so.
    constexpr bool tick() { return cooldown > 0 && --cooldown == 0; }
};

}  // namespace server
