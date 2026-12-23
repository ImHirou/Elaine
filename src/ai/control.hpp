// SPDX-License-Identifier: GPL-3.0-or-later
// The four controls of a Mob (net.minecraft.world.entity.ai.control, 26.3): arithmetic over its mind, a
// tick each - MoveControl, LookControl, JumpControl in Mob.serverAiStep, in that order, and
// BodyRotationControl at the tail of LivingEntity.tick. What they write is the mind's Steer (what
// phys::living_move reads) and the three angles of Self.
//
// A class with a control of its own (a slime's, a guardian's) is not moved by these - a rabbit is, once its own have said how
// fast (docs/conventions/mob-ai.md, "Mind and body"); what swims smoothly - a frog, a dolphin - has SmoothSwimmingMoveControl in
// MoveControl's place, and most of that SmoothSwimmingLookControl in LookControl's; a fish has AbstractFish.FishMoveControl, and
// what flies FlyingMoveControl.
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
// SmoothSwimmingMoveControl.tick, of a mob whose class makes one (`how`: gen::mobs::Mob::smooth): it turns by no more
// than so much a tick, and its head and its body with it; in water it goes the way it is pitched, on land the
// slower the more it has to turn. With no path it wants nothing at all - and it never forgets where it was last
// told to go (its operation stays MOVE_TO: a path that is taken behind the navigation's tick goes there for a tick).
// (What it adds to the velocity of one in water is the caller's: a mind has none.)
void smooth_swim_control(Mind& m, Self& self, const proto::gen::mobs::SmoothSwim& how);
// FlyingMoveControl.tick, of a mob whose class makes one (`how`: gen::mobs::Mob::fly): straight for the place it is told to go
// to - up or down at its speed as well as ahead, whatever is in the way -, and what goes somewhere is not pulled down: from its
// first tick on the way it has no gravity, and one that does not `hover` has it back where it wants nothing. `flying_speed`:
// getAttributeValue(FLYING_SPEED), its speed off the ground. Is it without gravity now (`no_gravity`: was it)? That is the
// entity's, which everybody is shown, and the body's: Game::fly.
bool fly_control(Mind& m, Self& self, const proto::gen::mobs::FlyControl& how, double flying_speed, bool no_gravity);
// Does its move control leave it be? (Game::tick_living: what wants nothing may come to rest.)
// `control`: gen::mobs::Mob::move_control - any other than Mob's never goes back to waiting, and is asked by its path.
ALWAYS_INLINE bool move_control_idle(const Mind& m, u8 control) {
    return UNLIKELY(control != proto::gen::mobs::kControlMove) ? m.nav.done() : m.move_op == kMoveWait;
}
// LookControl.tick: the pitch is nought again; while it looks (two ticks a wish) the head goes to what
// it looks at, else back to the body, ten degrees a tick; while a path is followed it stays within
// getMaxHeadYRot of the body. `keeps_pitch`: resetXRotOnTick says no (a frog's, while its tongue is out). `way`: whose path that
// is, where it is not its own: of a mob that steers what it sits on ("mob.getNavigation()").
void look_control(Mind& m, Self& self, bool keeps_pitch = false, const Nav* way = nullptr);
// SmoothSwimmingLookControl.tick, of a mob whose class makes one (`from_center`: gen::mobs::Mob::smooth_look): the head goes to
// what it looks at, twenty degrees past it and ten below, by as fast as it was last told to look; with nothing to look at
// back to the body, and the pitch to nought by five where no path is followed. A head that is further than that from the body
// turns the body by four. (`way`: look_control's.)
void smooth_look_control(Mind& m, Self& self, u8 from_center, const Nav* way = nullptr);
// AbstractFish.FishMoveControl.tick: with its eyes in water it is lifted by 0.005; where it wants to go somewhere and has a
// path it comes up to its speed by an eighth of the way a tick, rises or sinks by what of the way there is up, and turns by
// at most ninety. It does not come to rest, and it swims ahead of itself, whichever way it is pitched. `vel`: its mob's.
void fish_move_control(Mind& m, Self& self, double vel[3]);
// MoveControl.rotlerp: `a` turned towards `b` by at most `max`, and kept between 0 and 360. And what every control of a
// swimmer's own is made of: yRot towards the place it is sent to, and the body with it ("setYRot(rotlerp(getYRot(), (float)
// (Mth.atan2(zd, xd) * 57.2957763671875) - 90.0f, 90.0f)); yBodyRot = getYRot()"), and "setSpeed(Mth.lerp(0.125f, getSpeed(),
// (float) (speedModifier * getAttributeValue(MOVEMENT_SPEED))))".
float rotlerp(float a, float b, float max);
void turn_to(Mind& m, Self& self, double xd, double zd);
void ease_speed(Mind& m, const Self& self);
// JumpControl.tick: the wish of this tick is LivingEntity.jumping, and is over.
ALWAYS_INLINE void jump_control(Mind& m) {
    m.steer.jumping = (m.bits & kJumpWish) != 0;
    m.bits &= static_cast<u8>(~kJumpWish);
}
// BodyRotationControl.clientTick (Mob.tickHeadTurn): the body follows yRot while the mob moves - it was at
// (xo, zo) as the tick began - and the head once that has been still for ten ticks, unless a mob sits on it in front
// (`carries_mob`: "!notCarryingMobPassengers()").
void body_rotation(Mind& m, Self& self, double xo, double zo, bool carries_mob = false);

}  // namespace ai
