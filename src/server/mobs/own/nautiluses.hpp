// SPDX-License-Identifier: GPL-3.0-or-later
// What a nautilus and a zombie nautilus keep behind their mind (server/mobs/mob_nautilus.cpp).
#pragma once

#include "server/mobs/goals.hpp"

namespace server {

struct NautilusOwn {    // AbstractNautilus
    i32 dash_cooldown;  // dashCooldown: the ticks until it may dash again - which its rider's client counts too, and minds
    bool dashing;       // DASH, as it is shown (written with it, by set_dashing alone)

    static constexpr i32 kCooldown = 40;  // DASH_COOLDOWN_TICKS
    static constexpr i32 kEnds = 35;      // "dashCooldown < 40 - DASH_MINIMUM_DURATION_TICKS"
    // onSyncedDataUpdated(DASH), as a dash begins and as it ends: "dashCooldown = dashCooldown == 0 ? 40 : dashCooldown".
    constexpr void changed() {
        if (dash_cooldown == 0) dash_cooldown = kCooldown;
    }
    // tick: "if (isDashing() && dashCooldown < 35) setDashing(false)"
    constexpr bool dash_over() const { return dashing && dash_cooldown < kEnds; }
    // ...and "if (dashCooldown > 0) { --dashCooldown; if (dashCooldown == 0) makeSound(getDashReadySound()) }": true, it is
    // heard.
    constexpr bool ready_again() { return dash_cooldown > 0 && --dash_cooldown == 0; }
};
MOBS_OWN(AbstractNautilus, NautilusOwn)

}  // namespace server
