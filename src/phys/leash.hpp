// SPDX-License-Identifier: GPL-3.0-or-later
// How a lead pulls (net.minecraft.world.entity.Leashable, 26.3): where it is made fast to either of the two, how far it is
// stretched beyond what it gives, what that adds to the velocity of who is on it, and how it turns that one about. Pure, and in
// vanilla's order: what comes of it is held to vanilla's bits (tools/vanilla/mob_probe.py, part `leash`). The friction that ends
// the turning is physics.cpp's, which knows what lies under a body (angular_friction).
#pragma once

#include <cmath>
#include <span>

#include "base/types.hpp"
#include "phys/mth.hpp"

namespace phys {

// One of the two at the ends of a lead, as it is now.
struct LeashEnd {
    double at[3];         // position()
    double moves[3];      // Leashable.getHolderMovement: getKnownMovement() - and nothing, of a mob whose tag says NoAI
    float width, height;  // getBbWidth(), getBbHeight()
    float yaw;            // getYRot()
};

// ENTITY_ATTACHMENT_POINT, LEASHER_ATTACHMENT_POINT, SHARED_QUAD_ATTACHMENT_POINTS: in widths and heights, as one looks south.
inline constexpr double kLedAt[1][3] = {{0.0, 0.5, 0.5}};
inline constexpr double kHeldAt[1][3] = {{0.0, 0.5, 0.0}};
inline constexpr double kQuadAt[4][3] = {{-0.5, 0.5, 0.5}, {-0.5, 0.5, -0.5}, {0.5, 0.5, -0.5}, {0.5, 0.5, 0.5}};

// Leashable.checkElasticInteractions, with computeElasticInteraction and computeDampenedSpringInteraction: what the lead does to
// `led`, whose own getKnownMovement() is `known` (its velocity). `slack`: leashElasticDistance(); `quad`: four leads hold it.
// False: none of them is stretched, and nothing is changed. Else `add` is to be put on its velocity (addDeltaMovement), and
// `momentum` (LeashData.angularMomentum) has its part.
inline bool leash_pull(const LeashEnd& led, const double known[3], const LeashEnd& holder, double slack, bool quad, double add[3],
                       double& momentum) {
    const std::span<const double[3]> led_at = quad ? std::span<const double[3]>(kQuadAt) : std::span<const double[3]>(kLedAt);
    const std::span<const double[3]> held_at = quad ? std::span<const double[3]>(kQuadAt) : std::span<const double[3]>(kHeldAt);
    const auto turned = [](const double (&point)[3], const LeashEnd& e, float radians, double out[3]) {
        // "point.multiply(new Vec3(width, height, width)).yRot(-yRot)"
        const double x = point[0] * static_cast<double>(e.width), y = point[1] * static_cast<double>(e.height);
        const double z = point[2] * static_cast<double>(e.width);
        const float cos = mth_cos(static_cast<double>(radians)), sin = mth_sin(static_cast<double>(radians));
        out[0] = x * static_cast<double>(cos) + z * static_cast<double>(sin), out[1] = y;
        out[2] = z * static_cast<double>(cos) - x * static_cast<double>(sin);
    };
    const float led_turn = -(led.yaw * 0.017453292f), held_turn = -(holder.yaw * 0.017453292f);
    double force[3] = {0, 0, 0}, torque = 0;  // Wrench.accumulate
    bool any = false;
    for (usize i = 0; i < led_at.size(); ++i) {
        double arm[3], fast[3], from[3], to[3];
        turned(led_at[i], led, led_turn, arm);
        turned(held_at[i], holder, held_turn, fast);
        for (u32 a = 0; a < 3; ++a) from[a] = led.at[a] + arm[a], to[a] = holder.at[a] + fast[a];
        // computeDampenedSpringInteraction(leasherAttachPos, entityAttachPos, slackDistance, currentMovement, entityAttachVector)
        const double xd = to[0] - from[0], yd = to[1] - from[1], zd = to[2] - from[2];
        const double distance = std::sqrt(xd * xd + yd * yd + zd * zd);
        if (distance < slack) continue;
        any = true;
        double d[3] = {0, 0, 0};  // "pivotPoint.subtract(objectPosition).normalize().scale(distance - springSlack)"
        if (!(distance < 9.999999747378752e-6)) d[0] = xd / distance, d[1] = yd / distance, d[2] = zd / distance;
        for (double& v : d) v = v * (distance - slack);
        // Wrench.torqueFromForce(leverArm, displacement) - of all of it, whatever becomes of the force below
        const double turn = arm[2] * d[0] - arm[0] * d[2];
        // "objectMotion.dot(displacement) >= 0.0": it goes that way already, and is pulled by three tenths of it
        if (led.moves[0] * d[0] + led.moves[1] * d[1] + led.moves[2] * d[2] >= 0)
            for (double& v : d) v = v * 0.30000001192092896;
        for (u32 a = 0; a < 3; ++a) force[a] = force[a] + d[a];
        torque = torque + turn;
    }
    if (!any) return false;
    const double share = quad ? 0.25 : 1.0;
    momentum = momentum + 10.0 * (torque * share);  // TORSIONAL_ELASTICITY
    // "result.force().multiply(AXIS_SPECIFIC_ELASTICITY).add(relativeVelocityToLeasher.scale(0.11))"
    constexpr double kElasticity[3] = {0.8, 0.2, 0.8};
    for (u32 a = 0; a < 3; ++a) add[a] = force[a] * share * kElasticity[a] + (holder.moves[a] - known[a]) * 0.11;
    return true;
}

// Entity.distanceTo(entity), of two places: floats.
inline float distance_f(const double a[3], const double b[3]) {
    const float x = static_cast<float>(a[0] - b[0]), y = static_cast<float>(a[1] - b[1]), z = static_cast<float>(a[2] - b[2]);
    return std::sqrt(x * x + y * y + z * z);
}

// PathfinderMob.closeRangeLeashBehaviour: where who stays close to its holder walks to - two blocks short of it, and where it
// stands if it is no further than that: "new Vec3(holder - this).normalize().scale(Math.max(distanceTo - 2.0f, 0.0f))".
inline void close_range(const double at[3], const double holder[3], double to[3]) {
    double d[3] = {holder[0] - at[0], holder[1] - at[1], holder[2] - at[2]};
    const double length = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float away = distance_f(at, holder) - 2.0f;
    const double by = static_cast<double>(away > 0.0f ? away : 0.0f);
    for (u32 a = 0; a < 3; ++a) {
        d[a] = length < 9.999999747378752e-6 ? 0.0 : d[a] / length;
        to[a] = at[a] + d[a] * by;
    }
}

}  // namespace phys
