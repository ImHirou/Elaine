// SPDX-License-Identifier: GPL-3.0-or-later
// How a squid swims, as arithmetic (Squid of the 26.3 jar: aiStep, rotateVector, SquidFleeGoal.tick), with no game about it: what
// a mind of one does with it is server/mobs/mob_squid.cpp.
#pragma once

#include <cmath>

#include "base/types.hpp"
#include "phys/mth.hpp"

namespace ai::squid {

inline constexpr float kRadians = 0.017453292f, kDegrees = 57.295776f, kPi = 3.1415927f;
inline constexpr double kLeast = 9.999999747378752E-6;  // ((double) 1.0E-5f)

// Where it is in its stroke, and how it is turned.
struct Stroke {
    float at;            // tentacleMovement: nought to two pi - its arms close in the first half, and open in the second
    float speed;         // tentacleSpeed: what a tick adds to that, drawn
    float x_body_rot;    // xBodyRot: how far it is tipped over
    float x_body_rot_o;  // xBodyRotO: ...as its last tick began, and yBodyRotO: its ink goes by the two
    float body_yaw_o;
};

// "tentacleSpeed = (1.0f / (random.nextFloat() + 1.0f)) * 0.2f"
inline float drawn_speed(float drawn) { return 1.0f / (drawn + 1.0f) * 0.2f; }

// "tentacleMovement += tentacleSpeed". True: that was the end of a stroke, and it is in the next one.
inline bool goes_on(Stroke& s) {
    s.at = s.at + s.speed;
    if (!(static_cast<double>(s.at) > 6.283185307179586)) return false;
    s.at = s.at - 6.2831855f;
    return true;
}

// The velocity a tick in water leaves it with: for the last quarter of the half in which its arms close it is the way its goals
// gave it, and while they open a tenth goes with every tick.
inline void pushes(const Stroke& s, const double way[3], double v[3]) {
    if (s.at < kPi) {
        if (static_cast<double>(s.at / kPi) > 0.75) v[0] = way[0], v[1] = way[1], v[2] = way[2];
    } else {
        for (u32 a = 0; a < 3; ++a) v[a] = v[a] * 0.9;
    }
}

// It turns to where it goes, a tenth of the way there a tick: by the difference as it stands, which nothing wraps.
inline void turns(Stroke& s, const double v[3], float& body_yaw) {
    const double flat = std::sqrt(v[0] * v[0] + v[2] * v[2]);
    body_yaw = body_yaw + (-static_cast<float>(phys::mth_atan2(v[0], v[2])) * kDegrees - body_yaw) * 0.1f;
    s.x_body_rot = s.x_body_rot + (-static_cast<float>(phys::mth_atan2(flat, v[1])) * kDegrees - s.x_body_rot) * 0.1f;
}

// "vec.xRot(xBodyRotO * 0.017453292f)", then "v.yRot(-yBodyRotO * 0.017453292f)": Squid.rotateVector.
struct Turned {
    double x_cos, x_sin, y_cos, y_sin;
    explicit Turned(const Stroke& s) {
        const double x = static_cast<double>(s.x_body_rot_o * kRadians), y = static_cast<double>(-s.body_yaw_o * kRadians);
        x_cos = static_cast<double>(phys::mth_cos(x)), x_sin = static_cast<double>(phys::mth_sin(x));
        y_cos = static_cast<double>(phys::mth_cos(y)), y_sin = static_cast<double>(phys::mth_sin(y));
    }
    void operator()(double v[3]) const {
        const double y = v[1] * x_cos + v[2] * x_sin, z = v[2] * x_cos - v[1] * x_sin;
        const double x = v[0] * y_cos + z * y_sin;
        v[2] = z * y_cos - v[0] * y_sin;
        v[0] = x, v[1] = y;
    }
};

// SquidFleeGoal.tick: as far on as `to` - from who hurt it to it -, times three, less the further off that is beyond five blocks,
// and a twentieth of it a tick; level where that leads into the air. ("fleeTo.normalize()" gives a vector that nobody takes.)
inline void flees(const double to[3], bool air, double way[3]) {
    const double length = std::sqrt(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]);
    double fast = 1.0;
    if (length > 0.0) {
        double scale = 3.0;
        if (length > 5.0) scale = scale - (length - 5.0) / 5.0;
        if (scale > 0.0) fast = scale;
    }
    for (u32 a = 0; a < 3; ++a) way[a] = to[a] * fast / 20.0;
    if (air) way[1] = 0.0;
}

}  // namespace ai::squid
