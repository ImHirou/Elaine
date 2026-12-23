// SPDX-License-Identifier: GPL-3.0-or-later
// How a bat flies, as pure functions: what of Bat.customServerAiStep needs no game (26.3). server/mobs/mob_bat.cpp has the rest.
#pragma once

#include <cmath>

#include "ai/mind.hpp"
#include "base/types.hpp"
#include "phys/mth.hpp"
#include "proto/wire.hpp"

namespace server::bats {

// Vec3i.closerToCenterThan(position, 2.0): it is as good as there.
inline bool there(proto::BlockPos at, const double pos[3]) {
    const double dx = (static_cast<double>(at.x) + 0.5) - pos[0], dy = (static_cast<double>(at.y) + 0.5) - pos[1],
                 dz = (static_cast<double>(at.z) + 0.5) - pos[2];
    return (dx * dx + dy * dy) + dz * dz < 4.0;
}

// A tenth of what its velocity is short of half a block a tick - up and down seven tenths - towards that place: the way counts,
// and not how far it is. (Math.signum: nought of nought.)
inline void fly(const double pos[3], double vel[3], proto::BlockPos to) {
    const double way[3] = {(static_cast<double>(to.x) + 0.5) - pos[0], (static_cast<double>(to.y) + 0.1) - pos[1],
                           (static_cast<double>(to.z) + 0.5) - pos[2]};
    static constexpr double kFast[3] = {0.5, 0.699999988079071, 0.5};
    for (u32 a = 0; a < 3; ++a) {
        const double sign = way[a] > 0.0 ? 1.0 : way[a] < 0.0 ? -1.0 : 0.0;
        vel[a] = vel[a] + (sign * kFast[a] - vel[a]) * 0.10000000149011612;
    }
}

// ...and it looks the way it goes: "setYRot(getYRot() + Mth.wrapDegrees(yRotD - getYRot()))".
inline float turned(float yaw, const double vel[3]) {
    const float wanted = static_cast<float>(phys::mth_atan2(vel[2], vel[0]) * 57.2957763671875) - 90.0f;
    return yaw + ai::wrap_degrees(wanted - yaw);
}

}  // namespace server::bats
