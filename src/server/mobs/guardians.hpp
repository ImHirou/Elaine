// SPDX-License-Identifier: GPL-3.0-or-later
// How a guardian goes (net.minecraft.world.entity.monster.Guardian$GuardianMoveControl, 26.3): arithmetic over its mind and its
// velocity, with no game. Whether it moves is shown, and is the game's to say (mob_guardians.cpp).
#pragma once

#include <cmath>

#include "ai/control.hpp"
#include "ai/navigation.hpp"

namespace server::guardians {

// GuardianMoveControl.tick: with a path (`way`), and once it was sent somewhere, it comes up to its speed by an eighth of the way
// a tick, sways to its side and up and down as it goes, and looks two blocks ahead of itself, or a little that way from what it
// looks at. It never goes back to waiting: a path that is over is what stops it. `count`: "tickCount + getId()". `vel`: its
// velocity. True: it moves.
inline bool move_control(ai::Mind& m, ai::Self& self, const ai::Nav& way, i32 count, double vel[3]) {
    if (m.move_op != ai::kMoveTo || way.done()) {
        ai::set_speed(m, 0.0f);
        return false;
    }
    const double dx = m.wanted[0] - self.x, dy = m.wanted[1] - self.y, dz = m.wanted[2] - self.z;
    const double length = std::sqrt(dx * dx + dy * dy + dz * dz);
    const double xd = dx / length, yd = dy / length, zd = dz / length;
    ai::turn_to(m, self, dx, dz);
    ai::ease_speed(m, self);
    const double push = std::sin(static_cast<double>(count) * 0.5) * 0.05;
    const double angle = static_cast<double>(self.yaw * 0.017453292f);
    const double cos = std::cos(angle), sin = std::sin(angle);
    const double y_push = std::sin(static_cast<double>(count) * 0.75) * 0.05;
    const double to[3] = {vel[0] + push * cos,
                          vel[1] + (y_push * (sin + cos) * 0.25 + static_cast<double>(m.steer.speed) * yd * 0.1),
                          vel[2] + push * sin};
    // (One that is where it was sent, to the last bit, has no way there - 0 / 0 -, and setDeltaMovement takes no such velocity.)
    if (LIKELY(std::isfinite(to[0]) && std::isfinite(to[1]) && std::isfinite(to[2])))
        vel[0] = to[0], vel[1] = to[1], vel[2] = to[2];
    const double ahead[3] = {self.x + xd * 2.0, self.eye_y() + yd / length, self.z + zd * 2.0};
    double look[3];
    for (u32 a = 0; a < 3; ++a) {
        const double from = m.look_cooldown > 0 ? m.look[a] : ahead[a];  // isLookingAtTarget
        look[a] = from + 0.125 * (ahead[a] - from);                      // Mth.lerp
    }
    ai::set_look_at(m, look[0], look[1], look[2], 10.0f, 40.0f);
    return true;
}

}  // namespace server::guardians
