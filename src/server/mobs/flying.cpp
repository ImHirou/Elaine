// SPDX-License-Identifier: GPL-3.0-or-later
// What flies, to the game: the move control of most of it (FlyingMoveControl: ai::fly_control) with the gravity it takes off
// its mob, what a body that flies has to be told before its tick (phys::Kind has the rest: docs/conventions/physics.md, "What
// flies"), and how it wanders about - WaterAvoidingRandomFlyingGoal, over the ground or anywhere, and a Brain's RandomStroll.fly.
#include "ai/control.hpp"
#include "server/game.hpp"
#include "server/mobs/behaviors.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_PHYSICS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace gp = proto::gen::physics;

// Entity.setNoGravity, of what moves here: the flag that everybody is shown and that is saved, and what its body goes by.
void Game::set_no_gravity(u32 row, bool on) {
    ents_.set_no_gravity(row, on);
    movers_[ents_.slot[row]].body.no_gravity = on;
}

// FlyingMoveControl.tick, in the place of MoveControl's.
void Game::fly(MobTick& t, const gen::mobs::FlyControl& how) {
    const bool had_none = movers_[t.slot].body.no_gravity;
    const bool none = ai::fly_control(t.mind, t.self, how, ents_.attrs.value(t.slot, attr::kFlyingSpeed), had_none);
    if (UNLIKELY(none != had_none)) set_no_gravity(t.row, none);
}

// What physics cannot know of one that flies as its tick begins: whether it holds on to a ladder or a vine (LivingEntity.
// onClimbable, which asks the block its feet are in), and whether its wings are told of in this tick (isFlapping, by tickCount).
void Game::before_flight(u32 slot, u32 row) {
    const gp::Flight& how = gp::kFlight[ents_.type[row]];
    phys::Body& body = movers_[slot].body;
    if (how.grips) body.climbs = climbable({floor_int(ents_.x[row]), floor_int(ents_.y[row]), floor_int(ents_.z[row])});
    if (how.flap_every != 0)
        // "(getUniqueFlapTickOffset() + tickCount) % TICKS_PER_FLAP == 0", of a phantom: "getId() * 3"
        body.flap_due = (tick_count_in_turn(slot) + static_cast<u64>(slot + 1) * how.flap_ahead) % how.flap_every == 0;
}

// WaterAvoidingRandomFlyingGoal.canUse: RandomStrollGoal's, of the 120 ticks it is made with - and `position`, its class's
// getPosition.
bool Goals::fly_about(T& t, StrollState& s, bool (*position)(T& t, double out[3])) {
    if (UNLIKELY(steered(t))) return false;
    if (!s.force_trigger) {
        if (t.mind.no_action_time >= 100) return false;
        if (t.next_int(static_cast<u32>(ai::reduced_tick_delay(120))) != 0) return false;
    }
    if (!position(t, s.wanted)) return false;
    s.force_trigger = false;
    return true;
}

// WaterAvoidingRandomFlyingGoal.getPosition: ahead of where it looks ("mob.getViewVector(0.0f)"), a quarter turn to either side,
// over something to stand on by one to three blocks; else anywhere there, two blocks lower than drawn.
bool Goals::flown_position(T& t, double out[3]) {
    double ahead[3];
    looks_along(t.self, ahead);
    const ai::PosAsk ask = pos_ask(t);
    return ai::hover_random_pos(ask, 8, 7, ahead[0], ahead[2], 1.5707964f, 3, 1, out) ||
           ai::air_and_water_random_pos(ask, 8, 4, -2, ahead[0], ahead[2], 1.5707963705062866, out);
}

namespace {

bool wander_can_use(Game::MobTick& t, const GoalOps::Row&, void* state) {
    return Goals::fly_about(t, *static_cast<StrollState*>(state), Goals::flown_position);
}

}  // namespace

// Entity.getViewVector(0.0f) of a mob: by its head ("LivingEntity.getViewYRot"), as it was when its tick began - which it still
// is when its goals are asked.
void Goals::looks_along(const ai::Self& self, double out[3]) {
    const float pitch = self.pitch * 0.017453292f, yaw = -self.head_yaw * 0.017453292f;
    const float yaw_cos = phys::mth_cos(static_cast<double>(yaw)), yaw_sin = phys::mth_sin(static_cast<double>(yaw));
    const float pitch_cos = phys::mth_cos(static_cast<double>(pitch)), pitch_sin = phys::mth_sin(static_cast<double>(pitch));
    out[0] = static_cast<double>(yaw_sin * pitch_cos), out[1] = static_cast<double>(-pitch_sin);
    out[2] = static_cast<double>(yaw_cos * pitch_cos);
}

namespace {

// RandomStroll.fly(speedModifier), its trigger: getTargetFlyPos(body, 10, 7) - ahead of where it looks, a quarter turn to either
// side, two blocks lower than drawn, in the air or in water ("AirAndWaterRandomPos.getPos(body, 10, 7, -2, wanderDirection.x,
// wanderDirection.z, (float) Math.PI / 2)"). With no place found it has triggered all the same.
bool fly_trigger(Game::MobTick& t, const BehaviorOps::Row& row, void*) {
    double ahead[3], pos[3];
    Goals::looks_along(t.self, ahead);
    if (ai::air_and_water_random_pos(Goals::pos_ask(t), 10, 7, -2, ahead[0], ahead[2], 1.5707963705062866, pos))
        Behaviors::set_walk_target(t, Behaviors::block_tracker({floor_int(pos[0]), floor_int(pos[1]), floor_int(pos[2])}),
                                   row.f[0], 0);
    return true;
}

}  // namespace

constinit const BehaviorOps kBehaviorOpsRandomFly = {fly_trigger, nullptr, nullptr, nullptr, nullptr, 0};

constinit const GoalOps kGoalOpsWaterAvoidingRandomFlying = {
    wander_can_use, Goals::stroll_can_continue, Goals::stroll_start, Goals::stroll_stop, nullptr, sizeof(StrollState), nullptr};

}  // namespace server
