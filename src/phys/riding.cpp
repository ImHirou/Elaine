// SPDX-License-Identifier: GPL-3.0-or-later
#include "phys/riding.hpp"

#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"
#include "world/block.hpp"

namespace phys {

namespace {
constexpr float kRadians = 0.017453292f;  // (float)(Math.PI / 180)
}

void turned(const double point[3], float yaw, double out[3]) {
    const double radians = static_cast<double>(-yaw * kRadians);
    const float cos = mth_cos(radians), sin = mth_sin(radians);
    const double x = point[0], z = point[2];
    out[0] = x * static_cast<double>(cos) + z * static_cast<double>(sin);
    out[1] = point[1];
    out[2] = z * static_cast<double>(cos) - x * static_cast<double>(sin);
}

// EntityDimensions.scale: "if (fixed || widthScaleFactor == 1.0f && heightScaleFactor == 1.0f) return this", else each point
// times it, as doubles.
void passenger_point(const gr::Seats& seats, i32 index, float scale, float yaw, double out[3]) {
    const double* const p = gr::kPoints[seats.first + std::clamp(index, 0, static_cast<i32>(seats.count) - 1)];
    const double by = static_cast<double>(scale);
    const double at[3] = {p[0] * by, p[1] * by, p[2] * by};
    turned(at, yaw, out);
}

// "sum = sum.add(point)" from Vec3.ZERO, and "sum.scale((double)(1.0f / (float)points.size()))".
void mean_point(const gr::Seats& seats, double out[3]) {
    const double by = static_cast<double>(1.0f / static_cast<float>(seats.count));
    for (u32 a = 0; a < 3; ++a) {
        double sum = 0.0;
        for (u32 i = 0; i < seats.count; ++i) sum += gr::kPoints[seats.first + i][a];
        out[a] = sum * by;
    }
}

void vehicle_point(const gr::Seats& seats, float scale, float yaw, double out[3]) {
    const double by = static_cast<double>(scale);
    const double at[3] = {seats.vehicle[0] * by, seats.vehicle[1] * by, seats.vehicle[2] * by};
    turned(at, yaw, out);
}

namespace {

float lerp(float part, float from, float to) { return from + part * (to - from); }  // Mth.lerp

// Camel.getBodyAnchorAnimationYOffset(isFront, 0.0f, dimensions, scale)
double camel_anchor(const CamelBack& b, bool front) {
    const double sit_offset = b.baby ? 0.09375 : 0.375;
    double offset = static_cast<double>(b.height) - sit_offset;
    const float difference = b.scale * 1.43f;
    const float drop = difference - b.scale * 0.2f;
    const float bottom = difference - drop;
    if (b.in_transition) {
        const i32 duration = b.sits ? 40 : 52;
        const i32 half = b.sits ? 28 : front ? 24 : 32;
        const float flex_part = b.sits ? (front ? 0.5f : 0.1f) : (front ? 0.6f : 0.35f);
        const float time = std::clamp(static_cast<float>(b.pose_time) + 0.0f, 0.0f, static_cast<float>(duration));
        const bool first = time < static_cast<float>(half);
        const float part =
            first ? time / static_cast<float>(half) : (time - static_cast<float>(half)) / static_cast<float>(duration - half);
        const float flex = difference - flex_part * drop;
        offset +=
            b.sits ? static_cast<double>(lerp(part, first ? difference : flex, first ? flex : bottom))
                   : static_cast<double>(lerp(part, first ? bottom - difference : bottom - flex, first ? bottom - flex : 0.0f));
    }
    if (b.sits && !b.in_transition) offset += static_cast<double>(bottom);
    return offset;
}

}  // namespace

void camel_point(const CamelBack& b, float yaw, double out[3]) {
    const bool driver = std::max(b.index, 0) == 0;
    float ahead = 0.5f;
    const float height = static_cast<float>(camel_anchor(b, driver));
    if (b.on > 1) {
        if (!driver) ahead = -0.7f;
        if (b.animal) ahead += 0.2f;
    }
    const double at[3] = {0.0, static_cast<double>(height), static_cast<double>(ahead * b.scale)};
    turned(at, yaw, out);
}

void escape_vector(double collider, double colliding, float direction_degrees, double out[3]) {
    const double distance = (collider + colliding + 9.999999747378752E-6) / 2.0;
    const float x = -mth_sin(static_cast<double>(direction_degrees * kRadians));
    const float z = mth_cos(static_cast<double>(direction_degrees * kRadians));
    const float scale = std::max(std::abs(x), std::abs(z));
    out[0] = static_cast<double>(x) * distance / static_cast<double>(scale);
    out[1] = 0.0;
    out[2] = static_cast<double>(z) * distance / static_cast<double>(scale);
}

void dismount_offsets(u32 forward, i32 out[8][2]) {
    const i32 fx = world::kStepX[forward], fz = world::kStepZ[forward];
    const i32 rx = -fz, rz = fx;  // Direction.getClockWise: north, east, south, west
    const i32 all[8][2] = {{rx, rz},           {-rx, -rz},         {-fx + rx, -fz + rz}, {-fx - rx, -fz - rz},
                           {fx + rx, fz + rz}, {fx - rx, fz - rz}, {-fx, -fz},           {fx, fz}};
    for (u32 i = 0; i < 8; ++i) out[i][0] = all[i][0], out[i][1] = all[i][1];
}

}  // namespace phys
