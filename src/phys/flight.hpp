// SPDX-License-Identifier: GPL-3.0-or-later
// What a class that flies does to its body before LivingEntity's aiStep has its turn, as arithmetic (docs/conventions/physics.md,
// "What flies"). What the rest say of theirs are numbers of phys::Kind, and what a move control does to a velocity - a ghast's, a
// vex's, a phantom's - is its mob's.
#pragma once

#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"
#include "phys/physics.hpp"

namespace phys {

// WitherBoss.aiStep down to "super.aiStep()": what it rises or falls by is cut, it comes up to five blocks over whom its middle
// head is after - to no more than that one's own height, once it is `powered` -, and goes for that one while it is more than
// three blocks off; and it turns the way it goes. `target`: where that one is (getAlternativeTarget(0)); null: nobody. The `yaw`
// is yRot, in degrees.
inline void wither_heads(Motion& m, float& yaw, const double* target, bool powered) {
    double v[3] = {m.vel[0] * 1.0, m.vel[1] * 0.6, m.vel[2] * 1.0};
    if (target) {
        double yd = v[1];
        if (m.pos[1] < target[1] || (!powered && m.pos[1] < target[1] + 5.0)) {
            yd = std::max(0.0, yd);
            yd = yd + (0.3 - yd * 0.6000000238418579);
        }
        v[1] = yd;
        const double dx = target[0] - m.pos[0], dz = target[2] - m.pos[2];
        if (dx * dx + dz * dz > 9.0) {
            const double length = std::sqrt(dx * dx + 0.0 * 0.0 + dz * dz);  // Vec3.normalize
            v[0] = v[0] + (dx / length * 0.3 - v[0] * 0.6);
            v[1] = v[1] + 0.0;
            v[2] = v[2] + (dz / length * 0.3 - v[2] * 0.6);
        }
    }
    if (std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]))  // Entity.setDeltaMovement
        for (u32 a = 0; a < 3; ++a) m.vel[a] = v[a];
    if (v[0] * v[0] + v[2] * v[2] > 0.05) {
        const float turned = static_cast<float>(mth_atan2(v[2], v[0])) * 57.295776f - 90.0f;
        if (std::isfinite(turned)) yaw = turned;
    }
}

}  // namespace phys
