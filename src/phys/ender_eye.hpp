// SPDX-License-Identifier: GPL-3.0-or-later
// How an eye of ender flies: EyeOfEnder of the 26.3 jar, what of it is arithmetic. It is no Projectile: nothing pulls it down,
// nothing slows it and nothing is in its way - with every tick it is where its velocity took it, and its velocity is made anew,
// towards a place twelve blocks on. (Its Entity.baseTick is phys::still_tick; the rest is server/entities/ender_eyes.cpp's.)
#pragma once

#include <cmath>

#include "base/types.hpp"

namespace phys {

// EyeOfEnder.signalTo: where one that is thrown at `pos` flies to, of what lies at `to` - "position().add(delta.x /
// horizontalDistance * 12.0, 8.0, delta.z / horizontalDistance * 12.0)": twelve blocks along the way over the ground and eight
// up (TOO_FAR_DISTANCE, TOO_FAR_SIGNAL_HEIGHT) - or that place itself, of one no farther than that.
inline void ender_eye_target(const double pos[3], const double to[3], double target[3]) {
    const double dx = to[0] - pos[0], dz = to[2] - pos[2];
    const double horizontal = std::sqrt(dx * dx + dz * dz);
    if (horizontal > 12.0) {
        target[0] = pos[0] + dx / horizontal * 12.0;
        target[1] = pos[1] + 8.0;
        target[2] = pos[2] + dz / horizontal * 12.0;
    } else {
        target[0] = to[0], target[1] = to[1], target[2] = to[2];
    }
}

// EyeOfEnder.updateDeltaMovement(oldMovement, position, target), as setDeltaMovement takes it: `at` is where the eye is about to
// be. Over the ground it is a four-hundredth of the way from as fast as it was to as fast as it is far off (Mth.lerp(0.0025,
// ...)), straight there; up and down it goes towards one block a tick, up while it is under its target. Within a block of it
// both are a fifth less.
// (Of one that is exactly over its target the way there is nought long, and what comes of that is no number: "if
// (deltaMovement.isFinite())" - it goes on as it went.)
inline void ender_eye_steer(double vel[3], const double at[3], const double target[3]) {
    const double dx = target[0] - at[0], dz = target[2] - at[2];
    const double length = std::sqrt(dx * dx + 0.0 * 0.0 + dz * dz);
    const double was = std::sqrt(vel[0] * vel[0] + vel[2] * vel[2]);
    double wanted = was + 0.0025 * (length - was);
    double vy = vel[1];
    if (length < 1.0) {
        wanted = wanted * 0.8;
        vy = vy * 0.8;
    }
    const double wanted_y = at[1] - vel[1] < target[1] ? 1.0 : -1.0;
    const double scale = wanted / length;
    const double next[3] = {dx * scale + 0.0, 0.0 * scale + (vy + (wanted_y - vy) * 0.015), dz * scale + 0.0};
    if (!(std::isfinite(next[0]) && std::isfinite(next[1]) && std::isfinite(next[2]))) return;
    vel[0] = next[0], vel[1] = next[1], vel[2] = next[2];
}

}  // namespace phys
