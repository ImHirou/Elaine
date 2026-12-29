// SPDX-License-Identifier: GPL-3.0-or-later
#include "ai/control.hpp"

#include <cmath>

#include "ai/navigation.hpp"
#include "phys/mth.hpp"

namespace ai {

namespace {

constexpr double kDegrees = 57.2957763671875;  // (double) (180.0f / (float) Math.PI), as the controls have it

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// StandardLookControl.getYRotD and getXRotD: which way what it looks at lies - false for what is this near in both.
ALWAYS_INLINE bool yaw_to_look(const Mind& m, const Self& self, float& wanted) {
    const double xd = m.look[0] - self.x, zd = m.look[2] - self.z;
    if (!(std::fabs(zd) > 9.999999747378752E-6 || std::fabs(xd) > 9.999999747378752E-6)) return false;
    wanted = static_cast<float>(phys::mth_atan2(zd, xd) * kDegrees) - 90.0f;
    return true;
}
ALWAYS_INLINE bool pitch_to_look(const Mind& m, const Self& self, float& wanted) {
    const double xd = m.look[0] - self.x, yd = m.look[1] - self.eye_y(), zd = m.look[2] - self.z;
    const double sd = std::sqrt(xd * xd + zd * zd);
    if (!(std::fabs(yd) > 9.999999747378752E-6 || std::fabs(sd) > 9.999999747378752E-6)) return false;
    wanted = static_cast<float>(-(phys::mth_atan2(yd, sd) * kDegrees));
    return true;
}
ALWAYS_INLINE void set_pitch(Self& self, float pitch) {  // Entity.setXRot
    if (std::isfinite(pitch)) self.pitch = phys::clamp_pitch(pitch);
}

}  // namespace

float rotlerp(float a, float b, float max) {
    float result = a + clamp_f(wrap_degrees(b - a), -max, max);
    if (result < 0.0f)
        result += 360.0f;
    else if (result > 360.0f)
        result -= 360.0f;
    return result;
}

void turn_to(Mind& m, Self& self, double xd, double zd) {
    const float wanted = static_cast<float>(phys::mth_atan2(zd, xd) * kDegrees) - 90.0f;
    const float yaw = rotlerp(self.yaw, wanted, 90.0f);
    if (std::isfinite(yaw)) self.yaw = yaw;  // Entity.setYRot
    m.body_yaw = self.yaw;
}

void ease_speed(Mind& m, const Self& self) {
    const float wanted = static_cast<float>(m.speed_modifier * self.movement_speed);
    set_speed(m, m.steer.speed + 0.125f * (wanted - m.steer.speed));  // Mth.lerp: "start + alpha * (end - start)"
}

void move_control(Mind& m, Self& self, const world::Dimension& blocks) {
    if (m.move_op == kMoveStrafe) {
        const float speed = static_cast<float>(self.movement_speed);
        const float modified = static_cast<float>(m.speed_modifier) * speed;
        float xa = m.strafe_forwards, za = m.strafe_right;
        float dist = std::sqrt(xa * xa + za * za);  // Mth.sqrt
        if (dist < 1.0f) dist = 1.0f;
        dist = modified / dist;
        xa = xa * dist, za = za * dist;
        const float sin = phys::mth_sin(static_cast<double>(self.yaw * 0.017453292f));
        const float cos = phys::mth_cos(static_cast<double>(self.yaw * 0.017453292f));
        const float dx = xa * cos - za * sin, dz = za * cos + xa * sin;
        // isWalkable: "nodeEvaluator.getPathType(mob, BlockPos.containing(getX() + dx, getBlockY(), getZ() + dz)) != WALKABLE"
        const PathType there = cell_type(blocks, floor_i(self.x + static_cast<double>(dx)), floor_i(self.y),
                                         floor_i(self.z + static_cast<double>(dz)));
        if (there != path::kWalkable) m.strafe_forwards = 1.0f, m.strafe_right = 0.0f;
        set_speed(m, modified);
        m.steer.zza = m.strafe_forwards;
        m.steer.xxa = m.strafe_right;
        m.move_op = kMoveWait;
        return;
    }
    if (m.move_op == kMoveTo) {
        m.move_op = kMoveWait;
        const double xd = m.wanted[0] - self.x, zd = m.wanted[2] - self.z, yd = m.wanted[1] - self.y;
        const double dd = xd * xd + yd * yd + zd * zd;
        if (dd < 2.500000277905201E-7) {
            m.steer.zza = 0.0f;
            return;
        }
        if (LIKELY(!self.look_held)) {  // "if (mob.isLookControlActive())"
            const float yaw_wanted = static_cast<float>(phys::mth_atan2(zd, xd) * kDegrees) - 90.0f;
            const float yaw = rotlerp(self.yaw, yaw_wanted, 90.0f);
            if (std::isfinite(yaw)) self.yaw = yaw;  // Entity.setYRot
        }
        set_speed(m, static_cast<float>(m.speed_modifier * self.movement_speed));
        // "pos = mob.blockPosition(); shape = getBlockState(pos).getCollisionShape(level, pos)"
        const i32 bx = floor_i(self.x), by = floor_i(self.y), bz = floor_i(self.z);
        bool leap =
            yd > static_cast<double>(self.max_up_step) && xd * xd + zd * zd < static_cast<double>(std::max(1.0f, self.width));
        if (!leap) {
            const world::BlockState in = blocks.block(bx, by, bz);
            double top;
            leap = !world::is_air(in) && collision_top(blocks, bx, by, bz, in, top) && self.y < top &&
                   !(path::kWalk[in] & (path::kWalkDoors | path::kWalkFences));
        }
        if (leap) {
            jump(m);
            m.move_op = kMoveJumping;
        }
        return;
    }
    if (m.move_op == kMoveJumping) {
        set_speed(m, static_cast<float>(m.speed_modifier * self.movement_speed));
        // "if (mob.onGround() || mob.isInLiquid() && mob.isAffectedByFluids())"
        if (self.on_ground || self.in_water || self.in_lava) m.move_op = kMoveWait;
        return;
    }
    m.steer.zza = 0.0f;
}

void smooth_swim_control(Mind& m, Self& self, const proto::gen::mobs::SmoothSwim& how) {
    // "if (operation != MOVE_TO || mob.getNavigation().isDone())"
    if (m.move_op != kMoveTo || m.nav.done()) {
        set_speed(m, 0.0f);
        m.steer.xxa = 0.0f, m.steer.yya = 0.0f, m.steer.zza = 0.0f;
        return;
    }
    const double xd = m.wanted[0] - self.x, yd = m.wanted[1] - self.y, zd = m.wanted[2] - self.z;
    const double dd = xd * xd + yd * yd + zd * zd;
    if (dd < 2.500000277905201E-7) {
        m.steer.zza = 0.0f;
        return;
    }
    const float yaw_wanted = static_cast<float>(phys::mth_atan2(zd, xd) * kDegrees) - 90.0f;
    const float yaw = rotlerp(self.yaw, yaw_wanted, static_cast<float>(how.max_turn_y));
    if (std::isfinite(yaw)) self.yaw = yaw;  // Entity.setYRot
    m.body_yaw = self.yaw;
    self.head_yaw = self.yaw;
    const float speed = static_cast<float>(m.speed_modifier * self.movement_speed);
    if (self.in_water) {
        set_speed(m, speed * how.in_water);
        const double flat = std::sqrt(xd * xd + zd * zd);
        if (std::fabs(yd) > 9.999999747378752E-6 || std::fabs(flat) > 9.999999747378752E-6) {
            const float most = static_cast<float>(how.max_turn_x);
            const float wanted = clamp_f(wrap_degrees(-static_cast<float>(phys::mth_atan2(yd, flat) * kDegrees)), -most, most);
            const float pitch = rotate_towards(self.pitch, wanted, 5.0f);
            if (std::isfinite(pitch)) self.pitch = phys::clamp_pitch(pitch);  // Entity.setXRot
        }
        const float cos = phys::mth_cos(static_cast<double>(self.pitch * 0.017453292f));
        const float sin = phys::mth_sin(static_cast<double>(self.pitch * 0.017453292f));
        m.steer.zza = cos * speed;
        m.steer.yya = -sin * speed;
        return;
    }
    // (yya is what it was: what comes out of the water with its nose up keeps lifting until its path is done.)
    const float left = std::fabs(wrap_degrees(self.yaw - yaw_wanted));
    const float factor = 1.0f - clamp_f((left - 10.0f) / 50.0f, 0.0f, 1.0f);  // getTurningSpeedFactor
    set_speed(m, speed * how.outside_water * factor);
}

bool fly_control(Mind& m, Self& self, const proto::gen::mobs::FlyControl& how, double flying_speed, bool no_gravity) {
    if (m.move_op != kMoveTo) {
        m.steer.yya = 0.0f, m.steer.zza = 0.0f;
        return how.hovers && no_gravity;
    }
    m.move_op = kMoveWait;
    const double xd = m.wanted[0] - self.x, yd = m.wanted[1] - self.y, zd = m.wanted[2] - self.z;
    const double dd = xd * xd + yd * yd + zd * zd;
    if (dd < 2.500000277905201E-7) {
        m.steer.yya = 0.0f, m.steer.zza = 0.0f;
        return true;
    }
    const float yaw_wanted = static_cast<float>(phys::mth_atan2(zd, xd) * kDegrees) - 90.0f;
    const float yaw = rotlerp(self.yaw, yaw_wanted, 90.0f);
    if (std::isfinite(yaw)) self.yaw = yaw;  // Entity.setYRot
    const float speed = static_cast<float>(m.speed_modifier * (self.on_ground ? self.movement_speed : flying_speed));
    set_speed(m, speed);
    const double flat = std::sqrt(xd * xd + zd * zd);
    if (std::fabs(yd) > 9.999999747378752E-6 || std::fabs(flat) > 9.999999747378752E-6) {
        const float wanted = static_cast<float>(-(phys::mth_atan2(yd, flat) * kDegrees));
        // (rotlerp gives an angle between 0 and 360, and setXRot takes none over 90: what goes up looks straight down, until its
        // look control has its turn.)
        const float pitch = rotlerp(self.pitch, wanted, static_cast<float>(how.max_turn));
        if (std::isfinite(pitch)) self.pitch = phys::clamp_pitch(pitch);  // Entity.setXRot
        m.steer.yya = yd > 0.0 ? speed : -speed;
    }
    return true;
}

void look_control(Mind& m, Self& self, bool keeps_pitch, const Nav* way) {
    if (LIKELY(!keeps_pitch)) self.pitch = 0.0f;  // resetXRotOnTick
    if (m.look_cooldown > 0) {
        --m.look_cooldown;
        float wanted;
        if (yaw_to_look(m, self, wanted)) self.head_yaw = rotate_towards(self.head_yaw, wanted, m.look_yaw_speed);
        if (pitch_to_look(m, self, wanted)) set_pitch(self, rotate_towards(self.pitch, wanted, m.look_pitch_max));
    } else {
        self.head_yaw = rotate_towards(self.head_yaw, m.body_yaw, 10.0f);
    }
    // clampHeadRotationToBody
    if (!(way ? way : &m.nav)->done())
        self.head_yaw = rotate_if_necessary(self.head_yaw, m.body_yaw, static_cast<float>(self.max_head_y));
}

void smooth_look_control(Mind& m, Self& self, u8 from_center, const Nav* way) {
    if (m.look_cooldown > 0) {
        --m.look_cooldown;
        float wanted;
        if (yaw_to_look(m, self, wanted)) self.head_yaw = rotate_towards(self.head_yaw, wanted + 20.0f, m.look_yaw_speed);
        if (pitch_to_look(m, self, wanted)) set_pitch(self, rotate_towards(self.pitch, wanted + 10.0f, m.look_pitch_max));
    } else {
        if ((way ? way : &m.nav)->done()) set_pitch(self, rotate_towards(self.pitch, 0.0f, 5.0f));
        self.head_yaw = rotate_towards(self.head_yaw, m.body_yaw, m.look_yaw_speed);
    }
    const float off = wrap_degrees(self.head_yaw - m.body_yaw);
    if (off < -static_cast<float>(from_center))
        m.body_yaw = m.body_yaw - 4.0f;
    else if (off > static_cast<float>(from_center))
        m.body_yaw = m.body_yaw + 4.0f;
}

void fish_move_control(Mind& m, Self& self, double vel[3]) {
    if (self.eyes_in_water) vel[0] = vel[0] + 0.0, vel[1] = vel[1] + 0.005, vel[2] = vel[2] + 0.0;
    if (m.move_op != kMoveTo || m.nav.done()) {
        set_speed(m, 0.0f);
        return;
    }
    ease_speed(m, self);
    const double xd = m.wanted[0] - self.x, yd = m.wanted[1] - self.y, zd = m.wanted[2] - self.z;
    if (yd != 0.0) {
        const double dd = std::sqrt(xd * xd + yd * yd + zd * zd);
        vel[0] = vel[0] + 0.0, vel[1] = vel[1] + static_cast<double>(m.steer.speed) * (yd / dd) * 0.1, vel[2] = vel[2] + 0.0;
    }
    if (xd != 0.0 || zd != 0.0) turn_to(m, self, xd, zd);
}

void look_control_on_face(Mind& m, Self& self, const float forward[3], const float right[3]) {
    self.pitch = 0.0f;  // resetXRotOnTick
    if (m.look_cooldown > 0) {
        --m.look_cooldown;
        // getYRotD: "out = new Vector3f((float) xd, (float) yd, (float) zd); deltaRight = right.dot(out); deltaForward =
        // forward.dot(out)" (Vector3f.dot: "Math.fma(x, v.x, Math.fma(y, v.y, z * v.z))") - none for what is on its axis.
        const float out[3] = {static_cast<float>(m.look[0] - self.x), static_cast<float>(m.look[1] - self.eye_y()),
                              static_cast<float>(m.look[2] - self.z)};
        const float delta_right = std::fma(right[0], out[0], std::fma(right[1], out[1], right[2] * out[2]));
        const float delta_forward = std::fma(forward[0], out[0], std::fma(forward[1], out[1], forward[2] * out[2]));
        if (std::fabs(delta_right) > 1.0E-5f || std::fabs(delta_forward) > 1.0E-5f) {
            const float wanted = static_cast<float>(
                phys::mth_atan2(static_cast<double>(-delta_right), static_cast<double>(delta_forward)) * kDegrees);
            self.head_yaw = rotate_towards(self.head_yaw, wanted, m.look_yaw_speed);
        }
        // getXRotD: "Optional.of(0.0f)"
        const float pitch = rotate_towards(self.pitch, 0.0f, m.look_pitch_max);
        if (std::isfinite(pitch)) self.pitch = phys::clamp_pitch(pitch);
    } else {
        self.head_yaw = rotate_towards(self.head_yaw, m.body_yaw, 10.0f);
    }
    // (clampHeadRotationToBody: nothing.)
}

void body_rotation(Mind& m, Self& self, double xo, double zo, bool carries_mob) {
    const double xd = self.x - xo, zd = self.z - zo;
    const float most = static_cast<float>(self.max_head_y);
    if (xd * xd + zd * zd > 2.500000277905201E-7) {  // isMoving
        m.body_yaw = self.yaw;
        self.head_yaw = rotate_if_necessary(self.head_yaw, m.body_yaw, most);  // rotateHeadIfNecessary
        m.last_stable_head = self.head_yaw;
        m.head_stable_time = 0;
        return;
    }
    if (UNLIKELY(carries_mob)) return;  // notCarryingMobPassengers
    if (std::fabs(self.head_yaw - m.last_stable_head) > 15.0f) {
        m.head_stable_time = 0;
        m.last_stable_head = self.head_yaw;
        m.body_yaw = rotate_if_necessary(m.body_yaw, self.head_yaw, most);  // rotateBodyIfNecessary
        return;
    }
    if (++m.head_stable_time > 10) {
        // rotateHeadTowardsFront: the angle the head may be off shrinks to nothing over ten ticks.
        const float fraction = clamp_f(static_cast<float>(m.head_stable_time - 10) / 10.0f, 0.0f, 1.0f);
        m.body_yaw = rotate_if_necessary(m.body_yaw, self.head_yaw, most * (1.0f - fraction));
    }
}

}  // namespace ai
