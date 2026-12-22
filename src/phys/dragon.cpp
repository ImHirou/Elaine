// SPDX-License-Identifier: GPL-3.0-or-later
#include "phys/dragon.hpp"

#include <algorithm>
#include <cmath>

#include "phys/mth.hpp"

namespace phys {

namespace {

constexpr float kRadians = 0.017453292f;  // (float) (Math.PI / 180.0)

// Mth.wrapDegrees(float)
float wrap_degrees(float angle) {
    float a = std::fmod(angle, 360.0f);
    if (a >= 180.0f) a -= 360.0f;
    if (a < -180.0f) a += 360.0f;
    return a;
}

// Vec3.normalize: nothing for what is shorter than 1.0E-5f.
void normalize(double v[3]) {
    const double length = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (length < 9.999999747378752E-6) {
        v[0] = v[1] = v[2] = 0.0;
        return;
    }
    v[0] = v[0] / length, v[1] = v[1] / length, v[2] = v[2] / length;
}

double dot(const double a[3], const double b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// tickPart: "part.setPos(getX() + x, getY() + y, getZ() + z)"
void place(DragonBody& d, u32 part, const double pos[3], double x, double y, double z) {
    d.part[part][0] = pos[0] + x, d.part[part][1] = pos[1] + y, d.part[part][2] = pos[2] + z;
}

}  // namespace

void dragon_fly(Motion& m, float& yaw, DragonBody& d, const double target[3], float fly_speed, DragonTurn turn) {
    const double xdd = target[0] - m.pos[0], zdd = target[2] - m.pos[2];
    double ydd = target[1] - m.pos[1];
    const double dist_to_target = xdd * xdd + ydd * ydd + zdd * zdd;
    const double horizontal = std::sqrt(xdd * xdd + zdd * zdd);
    if (horizontal > 0.0) {  // "ydd = Mth.clamp(ydd / horizontalDist, -max, max)"
        const double most = static_cast<double>(fly_speed), least = static_cast<double>(-fly_speed);
        ydd = ydd / horizontal;
        ydd = ydd < least ? least : std::min(ydd, most);
    }
    m.vel[0] = m.vel[0] + 0.0, m.vel[1] = m.vel[1] + ydd * 0.01, m.vel[2] = m.vel[2] + 0.0;
    yaw = wrap_degrees(yaw);
    double aim[3] = {target[0] + -m.pos[0], target[1] + -m.pos[1], target[2] + -m.pos[2]};
    normalize(aim);
    // (It looks along its nose, which is at the end its yaw says it has its tail at: a dragon's model is the wrong way round.)
    double dir[3] = {static_cast<double>(mth_sin(static_cast<double>(yaw * kRadians))), m.vel[1],
                     static_cast<double>(-mth_cos(static_cast<double>(yaw * kRadians)))};
    normalize(dir);
    const float ahead = std::max((static_cast<float>(dot(dir, aim)) + 0.5f) / 1.5f, 0.0f);
    if (std::fabs(xdd) > 9.999999747378752E-6 || std::fabs(zdd) > 9.999999747378752E-6) {
        float turned = wrap_degrees((180.0f - static_cast<float>(mth_atan2(xdd, zdd)) * 57.295776f) - yaw);
        turned = turned < -50.0f ? -50.0f : std::min(turned, 50.0f);
        d.yaw_speed = d.yaw_speed * 0.8f;
        // getTurnSpeed: AbstractDragonPhaseInstance's, and DragonLandingPhase's
        const float speed = static_cast<float>(std::sqrt(m.vel[0] * m.vel[0] + m.vel[2] * m.vel[2])) + 1.0f;
        const float capped = std::min(speed, 40.0f);
        d.yaw_speed = d.yaw_speed + turned * (turn == DragonTurn::kLanding ? capped / speed : 0.7f / capped / speed);
        yaw = yaw + d.yaw_speed * 0.1f;
    }
    const float span = static_cast<float>(2.0 / (dist_to_target + 1.0));
    // moveRelative(0.06f * (dot * span + (1.0f - span)), new Vec3(0.0, 0.0, -1.0)): getInputVector, of an input of one
    const double push = static_cast<double>(0.06f * (ahead * span + (1.0f - span)));
    const double in[3] = {0.0 * push, 0.0 * push, -1.0 * push};
    const double sin = static_cast<double>(mth_sin(static_cast<double>(yaw * kRadians))),
                 cos = static_cast<double>(mth_cos(static_cast<double>(yaw * kRadians)));
    m.vel[0] = m.vel[0] + (in[0] * cos - in[2] * sin);
    m.vel[1] = m.vel[1] + in[1];
    m.vel[2] = m.vel[2] + (in[2] * cos + in[0] * sin);
    // Entity.move, of what is noPhysics: there - and by four fifths of its velocity where something was in its way.
    const double scale = 0.800000011920929;
    for (u32 a = 0; a < 3; ++a) m.pos[a] = m.pos[a] + (d.in_wall ? m.vel[a] * scale : m.vel[a]);
    double actual[3] = {m.vel[0], m.vel[1], m.vel[2]};
    normalize(actual);
    const double slide = 0.8 + 0.15 * (dot(actual, dir) + 1.0) / 2.0;
    m.vel[0] = m.vel[0] * slide, m.vel[1] = m.vel[1] * 0.9100000262260437, m.vel[2] = m.vel[2] * slide;
}

void dragon_place_wings(const double pos[3], float yaw, DragonBody& d) {
    const float rot = yaw * kRadians;
    const float ss = mth_sin(static_cast<double>(rot)), cc = mth_cos(static_cast<double>(rot));
    place(d, 2, pos, static_cast<double>(ss * 0.5f), 0.0, static_cast<double>(-cc * 0.5f));
    place(d, 6, pos, static_cast<double>(cc * 4.5f), 2.0, static_cast<double>(ss * 4.5f));
    place(d, 7, pos, static_cast<double>(cc * -4.5f), 2.0, static_cast<double>(ss * -4.5f));
}

void dragon_place_rest(const double pos[3], float yaw, DragonBody& d, bool sits) {
    const FlightHistory& h = d.history;
    const float tilt = static_cast<float>(h.get(5).y - h.get(10).y) * 10.0f * kRadians;
    const float cc_tilt = mth_cos(static_cast<double>(tilt)), ss_tilt = mth_sin(static_cast<double>(tilt));
    const float rot1 = yaw * kRadians;
    const float ss1 = mth_sin(static_cast<double>(rot1)), cc1 = mth_cos(static_cast<double>(rot1));
    // The head and the neck, ahead of the turn it is in.
    const double rot2 = static_cast<double>(yaw * kRadians - d.yaw_speed * 0.01f);
    const float ss2 = mth_sin(rot2), cc2 = mth_cos(rot2);
    const float head_y = sits ? -1.0f : static_cast<float>(h.get(5).y - h.get(0).y);  // getHeadYOffset
    place(d, 0, pos, static_cast<double>(ss2 * 6.5f * cc_tilt), static_cast<double>(head_y + ss_tilt * 6.5f),
          static_cast<double>(-cc2 * 6.5f * cc_tilt));
    place(d, 1, pos, static_cast<double>(ss2 * 5.5f * cc_tilt), static_cast<double>(head_y + ss_tilt * 5.5f),
          static_cast<double>(-cc2 * 5.5f * cc_tilt));
    // The tail, where the dragon was twelve ticks ago, and two more a piece.
    const FlightHistory::Sample p1 = h.get(5);
    for (i32 i = 0; i < 3; ++i) {
        const FlightHistory::Sample p0 = h.get(12 + i * 2);
        // rotWrap: "(float) Mth.wrapDegrees(d)", of a double
        double off = std::fmod(static_cast<double>(p0.yaw - p1.yaw), 360.0);
        if (off >= 180.0) off -= 360.0;
        if (off < -180.0) off += 360.0;
        const float rot = yaw * kRadians + static_cast<float>(off) * kRadians;
        const float ss = mth_sin(static_cast<double>(rot)), cc = mth_cos(static_cast<double>(rot));
        const float dd = static_cast<float>(i + 1) * 2.0f;
        place(d, 3 + static_cast<u32>(i), pos, static_cast<double>(-(ss1 * 1.5f + ss * dd) * cc_tilt),
              p0.y - p1.y - static_cast<double>((dd + 1.5f) * ss_tilt) + 1.5,
              static_cast<double>((cc1 * 1.5f + cc * dd) * cc_tilt));
    }
}

}  // namespace phys
