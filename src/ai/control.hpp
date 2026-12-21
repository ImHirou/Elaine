// SPDX-License-Identifier: GPL-3.0-or-later
// The four controls of a Mob (net.minecraft.world.entity.ai.control, 26.3): arithmetic over its mind, a
// tick each - MoveControl, LookControl, JumpControl in Mob.serverAiStep, in that order, and
// BodyRotationControl at the tail of LivingEntity.tick. What they write is the mind's Steer (what
// phys::living_move reads) and the three angles of Self.
//
// A class with a control of its own (a rabbit's, a slime's, a fish's, the swimmers' smooth ones) is not
// moved by these: gen_mobs.CONTROLS (docs/conventions/mob-ai.md, "Mind and body").
#pragma once

#include "ai/mind.hpp"

namespace ai {

// MoveControl.setWantedPosition
ALWAYS_INLINE void set_wanted_position(Mind& m, double x, double y, double z, double speed_modifier) {
    m.wanted[0] = x, m.wanted[1] = y, m.wanted[2] = z;
    m.speed_modifier = speed_modifier;
    if (m.move_op != kMoveJumping) m.move_op = kMoveTo;
}
// LookControl.setLookAt(x, y, z, yMaxRotSpeed, xMaxRotAngle) - and with the mob's own two for the last
// (getHeadRotSpeed, getMaxHeadXRot).
ALWAYS_INLINE void set_look_at(Mind& m, double x, double y, double z, float yaw_speed, float pitch_max) {
    m.look[0] = x, m.look[1] = y, m.look[2] = z;
    m.look_yaw_speed = yaw_speed, m.look_pitch_max = pitch_max;
    m.look_cooldown = 2;
}
ALWAYS_INLINE void set_look_at(Mind& m, const Self& self, double x, double y, double z) {
    set_look_at(m, x, y, z, static_cast<float>(self.head_rot_speed), static_cast<float>(self.max_head_x));
}
// Shulker.ShulkerLookControl's tick: the head turns in the plane of the face its mob sits on - `forward` and `right`
// of that plane, as its getYRotD has them - never up or down, and is not held to the body.
void look_control_on_face(Mind& m, Self& self, const float forward[3], const float right[3]);
ALWAYS_INLINE void jump(Mind& m) { m.bits |= kJumpWish; }  // JumpControl.jump

// Mob.setSpeed: LivingEntity's speed, and the input ahead.
ALWAYS_INLINE void set_speed(Mind& m, float speed) { m.steer.speed = speed, m.steer.zza = speed; }

// MoveControl.tick: towards the wanted place it turns - by at most 90 degrees a tick - and walks at its
// speed times the modifier, and jumps where the way goes up more than a step within reach, or the
// block it stands in is in the way.
void move_control(Mind& m, Self& self, const world::Dimension& blocks);
// LookControl.tick: the pitch is nought again; while it looks (two ticks a wish) the head goes to what
// it looks at, else back to the body, ten degrees a tick; while a path is followed it stays within
// getMaxHeadYRot of the body.
void look_control(Mind& m, Self& self);
// JumpControl.tick: the wish of this tick is LivingEntity.jumping, and is over.
ALWAYS_INLINE void jump_control(Mind& m) {
    m.steer.jumping = (m.bits & kJumpWish) != 0;
    m.bits &= static_cast<u8>(~kJumpWish);
}
// BodyRotationControl.clientTick (Mob.tickHeadTurn): the body follows yRot while the mob moves - it was at
// (xo, zo) as the tick began - and the head once that has been still for ten ticks.
void body_rotation(Mind& m, Self& self, double xo, double zo);

}  // namespace ai
