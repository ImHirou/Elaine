// SPDX-License-Identifier: GPL-3.0-or-later
// How a phantom flies, as pure functions: Phantom.PhantomMoveControl.tick, the way its PhantomCircleAroundAnchorGoal goes round,
// and how large one of a size is (26.3). server/mobs/mob_phantom.cpp has the rest.
#pragma once

#include <algorithm>
#include <cmath>

#include "ai/mind.hpp"
#include "base/types.hpp"
#include "phys/mth.hpp"
#include "phys/physics.hpp"
#include "proto/wire.hpp"

namespace server::phantoms {

constexpr i32 kMaxSize = 64;  // setPhantomSize: "Math.clamp(size, 0, 64)"

// Phantom.getDefaultDimensions: "originalDimensions.scale(1 + 0.15f * (float)size)".
constexpr float scale_of(i32 size) { return 1.0f + 0.15f * static_cast<float>(size); }

// Mth.approach(current, target, increment), and approachDegrees: the same the short way round.
inline float approach(float current, float target, float increment) {
    increment = std::fabs(increment);
    if (current < target) return std::min(std::max(current + increment, current), target);
    return std::min(std::max(current - increment, target), current);
}
inline float approach_degrees(float current, float target, float increment) {
    return approach(current, current + ai::wrap_degrees(target - current), increment);
}

// What its move control reads and writes of it.
struct Flight {
    double pos[3];
    double vel[3];
    float yaw, pitch;
    float speed;  // PhantomMoveControl.speed: what it has come up to, 1.8 at the most
};

// PhantomMoveControl.tick, on its way `to`: it turns by four degrees a tick, is the faster the straighter it goes, and is pitched
// along its way - and a fifth of what its velocity is short of that is made up. `ran_into`: horizontalCollision, and it turns
// round, as slow as it began. False: it is over or under that place, and nothing but that was done.
inline bool steer(Flight& f, const double to[3], bool ran_into) {
    if (ran_into) f.yaw = f.yaw + 180.0f, f.speed = 0.1f;
    double dx = to[0] - f.pos[0], dz = to[2] - f.pos[2];
    const double dy = to[1] - f.pos[1];
    double flat = std::sqrt(dx * dx + dz * dz);
    if (!(std::fabs(flat) > 9.999999747378752E-6)) return false;
    const double less = 1.0 - std::fabs(dy * 0.699999988079071) / flat;  // yRelativeScale
    dx = dx * less, dz = dz * less;
    flat = std::sqrt(dx * dx + dz * dz);
    const double far = std::sqrt((dx * dx + dz * dz) + dy * dy);
    const float was = f.yaw;
    const float angle = static_cast<float>(phys::mth_atan2(dz, dx));
    const float from = ai::wrap_degrees(f.yaw + 90.0f), wanted = ai::wrap_degrees(angle * 57.295776f);
    f.yaw = approach_degrees(from, wanted, 4.0f) - 90.0f;
    if (std::fabs(ai::wrap_degrees(f.yaw - was)) < 3.0f)
        f.speed = approach(f.speed, 1.8f, 0.005f * (1.8f / f.speed));
    else
        f.speed = approach(f.speed, 0.2f, 0.025f);
    const float pitch = static_cast<float>(-(phys::mth_atan2(-dy, flat) * 57.2957763671875));
    f.pitch = phys::clamp_pitch(pitch);
    const float ahead = f.yaw + 90.0f;
    const double way[3] = {
        static_cast<double>(f.speed * phys::mth_cos(static_cast<double>(ahead * 0.017453292f))) * std::fabs(dx / far),
        static_cast<double>(f.speed * phys::mth_sin(static_cast<double>(pitch * 0.017453292f))) * std::fabs(dy / far),
        static_cast<double>(f.speed * phys::mth_sin(static_cast<double>(ahead * 0.017453292f))) * std::fabs(dz / far)};
    for (u32 a = 0; a < 3; ++a) f.vel[a] = f.vel[a] + (way[a] - f.vel[a]) * 0.2;
    return true;
}

// The fields of a PhantomCircleAroundAnchorGoal.
struct Circle {
    float angle, distance, height;
    float clockwise;  // 1, or -1
};

// selectNext: fifteen degrees further round, that far from `anchor` and that high over what is four blocks under it.
inline void next_on(Circle& c, proto::BlockPos anchor, double to[3]) {
    c.angle = c.angle + c.clockwise * 15.0f * 0.017453292f;
    to[0] = static_cast<double>(anchor.x) + static_cast<double>(c.distance * phys::mth_cos(static_cast<double>(c.angle)));
    to[1] = static_cast<double>(anchor.y) + static_cast<double>(-4.0f + c.height);
    to[2] = static_cast<double>(anchor.z) + static_cast<double>(c.distance * phys::mth_sin(static_cast<double>(c.angle)));
}

}  // namespace server::phantoms
