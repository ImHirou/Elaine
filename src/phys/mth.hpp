// SPDX-License-Identifier: GPL-3.0-or-later
// Mth.sin / Mth.cos: vanilla's sines are a table of 65536 floats, and what is computed from them
// (which way a thrown item flies) is a float off that table, not the processor's sine.
#pragma once

#include <cmath>

#include "base/types.hpp"

namespace phys {

// Mth.SIN: (float) Math.sin(i / 10430.378350470453), and at the four quarters of a turn what a sine is there: 0, 1, 0, -1. The C
// library's sine rounds to the same floats as the JVM's for all of them (tests/unit/physics_test.cpp holds the table's checksum).
// A function and not a lambda: a lambda is constexpr by itself, and GCC then runs all 65536 sines
// at compile time to see whether the table could be a constant - 3.9 s of every file that includes
// this one, before it gives up (gcc 16.2, 2026-11-22).
inline float* make_sin_table() {
    float* t = new float[65536];
    for (u32 i = 0; i < 65536; ++i) t[i] = static_cast<float>(std::sin(static_cast<double>(i) / 10430.378350470453));
    t[0] = 0.0f, t[16384] = 1.0f, t[32768] = 0.0f, t[49152] = -1.0f;
    return t;
}
inline const float* sin_table() {
    static const float* const table = make_sin_table();
    return table;
}
// Mth.sin(double), Mth.cos(double): the nearest step of the table - "(long) (i * 10430.378350470453 + 0.5) & 65535" -, and of an
// angle under nought that of the angle the other way about, so that the two sides are each other's to the bit. (long) truncates,
// & 65535 wraps. (And (long) of what no long holds is the nearest that does, nought of no number: a tag may turn an entity by
// 1e30 degrees.)
inline u32 sin_index(double v) {
    if (UNLIKELY(!(std::fabs(v) < 0x1p63))) return v > 0.0 ? 65535 : 0;
    return static_cast<u32>(static_cast<i64>(v) & 65535);
}
inline float mth_sin(double v) {
    const float s = sin_table()[sin_index(std::fabs(v) * 10430.378350470453 + 0.5)];
    return v < 0.0 ? -s : s;
}
inline float mth_cos(double v) { return sin_table()[sin_index(std::fabs(v) * 10430.378350470453 + 16384.0 + 0.5)]; }
// Vec3.directionFromRotation(xRot, yRot): the way these two angles look (Entity.getForward) - not to the bit what
// Entity.calculateViewVector makes of them.
inline void direction_from_rotation(float pitch, float yaw, double out[3]) {
    const float y_cos = mth_cos(static_cast<double>(-yaw * 0.017453292f - 3.1415927f));
    const float y_sin = mth_sin(static_cast<double>(-yaw * 0.017453292f - 3.1415927f));
    const float x_cos = -mth_cos(static_cast<double>(-pitch * 0.017453292f));
    const float x_sin = mth_sin(static_cast<double>(-pitch * 0.017453292f));
    out[0] = static_cast<double>(y_sin * x_cos), out[1] = static_cast<double>(x_sin), out[2] = static_cast<double>(y_cos * x_cos);
}

// Mth.ASIN_TAB / COS_TAB: asin(i / 256) and its cosine, by the C library where vanilla has
// Math.asin and Math.cos - a table entry may be the JVM's neighbouring double; what is made of
// an angle from here is rounded to a float.
struct AtanTables {
    double asin[257], cos[257];
};
inline AtanTables* make_atan_tables() {
    AtanTables* t = new AtanTables;
    for (u32 i = 0; i < 257; ++i) {
        const double a = std::asin(static_cast<double>(i) / 256.0);
        t->cos[i] = std::cos(a);
        t->asin[i] = a;
    }
    return t;
}
inline const AtanTables& atan_tables() {
    static const AtanTables* const tab = make_atan_tables();
    return *tab;
}
// Mth.atan2(y, x): not the library's arc tangent but a table and one step of correction, as
// written - an entity that is turned to look at a place (Entity.lookAt) gets these angles.
inline double mth_atan2(double y, double x) {
    const AtanTables* const tab = &atan_tables();
    const double d2 = x * x + y * y;
    if (d2 != d2) return d2;
    const bool neg_y = y < 0.0;
    if (neg_y) y = -y;
    const bool neg_x = x < 0.0;
    if (neg_x) x = -x;
    const bool steep = y > x;
    if (steep) {
        const double t = x;
        x = y;
        y = t;
    }
    // Mth.fastInvSqrt
    double rinv = __builtin_bit_cast(double, 6910469410427058090LL - (__builtin_bit_cast(i64, d2) >> 1));
    rinv = rinv * (1.5 - 0.5 * d2 * rinv * rinv);
    x = x * rinv;
    y = y * rinv;
    constexpr double kFracBias = __builtin_bit_cast(double, 4805340802404319232LL);
    const double yp = kFracBias + y;
    const u32 index = static_cast<u32>(__builtin_bit_cast(u64, yp));  // (int) of the raw bits: the low 32
    const double phi = tab->asin[index];
    const double c_phi = tab->cos[index];
    const double s_phi = yp - kFracBias;
    const double sd = y * c_phi - x * s_phi;
    const double d = (6.0 + sd * sd) * sd * 0.16666666666666666;
    double theta = phi + d;
    if (steep) theta = 1.5707963267948966 - theta;
    if (neg_x) theta = 3.141592653589793 - theta;
    if (neg_y) theta = -theta;
    return theta;
}
// Entity.lookAt: how something is turned to look along a way - "setXRot(Mth.wrapDegrees((float) -(Mth.atan2(yd, sd) *
// 57.2957763671875)))", which keeps it within a quarter turn, and "setYRot(Mth.wrapDegrees((float) (Mth.atan2(zd, xd) *
// 57.2957763671875) - 90.0f))", of which that one is less than a turn already.
struct Turned {
    float yaw, pitch;
};
inline Turned turned_along(double xd, double yd, double zd) {
    const double sd = std::sqrt(xd * xd + zd * zd);
    const float pitch = static_cast<float>(-(mth_atan2(yd, sd) * 57.2957763671875));
    const float yaw = static_cast<float>(mth_atan2(zd, xd) * 57.2957763671875) - 90.0f;
    return {yaw < -180.0f ? yaw + 360.0f : yaw, pitch < -90.0f ? -90.0f : pitch > 90.0f ? 90.0f : pitch};
}

}  // namespace phys
