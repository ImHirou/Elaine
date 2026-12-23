// SPDX-License-Identifier: GPL-3.0-or-later
// The behaviours of a Brain that fight with a crossbow and with a spear (net.minecraft.world.entity.ai.behavior, 26.3), each read
// from the jar:
//   CrossbowAttack   at whom it is after, sees and has within its crossbow's range it loads, waits and shoots
//   SpearApproach    it comes near (SPEAR_STATUS: none, then APPROACH) ...
//   SpearAttack      ...holds its spear out and runs at them, past them and at them again (CHARGING) ...
//   SpearRetreat     ...and away, for five seconds at the most (RETREAT) - and begins anew
// As goals they are goals_weapons.cpp's; what the weapon does in its hand is server/mobs/item_use.cpp's.
//
// The brain that has a spear's needs four memories no behaviour of it asks for: SPEAR_FLEEING_TIME, SPEAR_FLEEING_POSITION,
// SPEAR_CHARGE_POSITION and SPEAR_ENGAGE_TIME are in the list its provider is given (Piglin.BRAIN_PROVIDER), and without them
// nothing of that is remembered (Brain.setMemory).
#include <algorithm>
#include <cmath>

#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "server/mobs/behaviors.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;

namespace {

constexpr u32 kNone = entity::kNone;
// SpearAttack.SpearStatus, by its ordinal
constexpr i32 kApproach = 0, kCharging = 1, kRetreat = 2;

struct CrossbowAttackState {
    enum Step : u8 { kUncharged, kCharging, kCharged, kReadyToAttack };  // CrossbowAttack.CrossbowState
    i32 attack_delay;                                                    // attackDelay
    u8 step;                                                             // crossbowState
};

BlockPos block_of(const entity::Store& e, u32 row) { return {floor_int(e.x[row]), floor_int(e.y[row]), floor_int(e.z[row])}; }

i32 number_or(const Game::MobTick& t, u32 memory, i32 otherwise) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, memory);
    return m ? m->v.number : otherwise;
}
// "setMemory(type, place)", of a Vec3 that may be null: then it is none.
void set_place(Game::MobTick& t, u32 memory, bool some, const double place[3]) {
    if (!some) return ai::erase_memory(*t.brain, *t.def, memory);
    if (ai::Memory* m = ai::set_memory(*t.brain, *t.def, memory)) std::copy_n(place, 3, m->v.place);
}

}  // namespace

// MoveControl.strafe(forwards, right): at a quarter of its speed. What BackUpIfTooClose steps back by - "strafe(-strafeSpeed,
// 0.0f)", then "setYRot(Mth.rotateIfNecessary(getYRot(), yHeadRot, 0.0f))".
void Behaviors::strafe(T& t, float forwards, float right) {
    ai::Mind& way = t.way();
    way.move_op = ai::kMoveStrafe;
    way.strafe_forwards = forwards, way.strafe_right = right;
    way.speed_modifier = 0.25;
}

// ---------------------------------------------------------------------------- CrossbowAttack

// "body.isHolding(Items.CROSSBOW) && BehaviorUtils.canSee(body, target) && BehaviorUtils.isWithinAttackRange(body, target, 0)" -
// and canStillUse, which asks for an ATTACK_TARGET first.
bool Behaviors::crossbow_can_start(T& t, const Row&, void*) {
    const u32 target = attack_target(t);
    return target != kNone && t.g.mob_holds(t.row, gen::item::kCrossbow) && visible_contains(t, target) &&
           t.g.within_attack_range(t, target, 0);
}

void Behaviors::crossbow_tick(T& t, const Row&, void* state) {
    CrossbowAttackState& s = *static_cast<CrossbowAttackState*>(state);
    Game& g = t.g;
    const u32 target = attack_target(t);
    if (target == kNone) return;
    set_look_target(t, entity_tracker(g, target, true));
    switch (s.step) {
        case CrossbowAttackState::kUncharged:
            g.mob_start_using(t.row, t.mind, g.holds_in_main(t.row, gen::item::kCrossbow) ? 0 : 1);
            s.step = CrossbowAttackState::kCharging;
            g.set_charging_crossbow(t.row, true);
            break;
        case CrossbowAttackState::kCharging:
            if (!g.mob_uses(t.row))
                s.step = CrossbowAttackState::kUncharged;  // (and on, with what it uses: nothing, for no time)
            if (t.mind.use_ticks < g.crossbow_charge(t.row, t.mind)) break;
            g.mob_release_using(t.row, t.mind);
            s.step = CrossbowAttackState::kCharged;
            s.attack_delay = 20 + static_cast<i32>(t.next_int(20));
            g.set_charging_crossbow(t.row, false);
            break;
        case CrossbowAttackState::kCharged:
            if (--s.attack_delay == 0) s.step = CrossbowAttackState::kReadyToAttack;
            break;
        default:
            s.step = CrossbowAttackState::kUncharged;
            g.perform_ranged_attack(t, target, 1.0f);  // (its row by the slot again behind it: kNone, and it is gone)
            break;
    }
}

// (What it unloads is ItemStack.EMPTY, as in RangedCrossbowAttackGoal.stop: a crossbow it had loaded stays loaded.)
void Behaviors::crossbow_stop(T& t, const Row&, void*) {
    Game& g = t.g;
    if (g.mob_uses(t.row)) g.mob_stop_using(t.row, t.mind);
    if (g.mob_holds(t.row, gen::item::kCrossbow)) g.set_charging_crossbow(t.row, false);
}

constinit const BehaviorOps kBehaviorOpsCrossbowAttack = {.can_start = Behaviors::crossbow_can_start,
                                                          .can_still_use = Behaviors::crossbow_can_start,
                                                          .tick = Behaviors::crossbow_tick,
                                                          .stop = Behaviors::crossbow_stop,
                                                          .state_size = sizeof(CrossbowAttackState)};

// ---------------------------------------------------------------------------- a spear

// ableToAttack: it is after somebody, and holds what is held out in its main hand.
bool Behaviors::able_to_stab(T& t) { return Goals::holds_kinetic(t) && attack_target(t) != kNone; }
// "getMemory(SPEAR_STATUS).orElse(SpearStatus.APPROACH)"
i32 Behaviors::spear_status(const T& t) { return number_or(t, mobs::kMemorySpearStatus, kApproach); }

bool Behaviors::spear_approach_can_start(T& t, const Row&, void*) { return able_to_stab(t) && !t.g.mob_uses(t.row); }

void Behaviors::spear_approach_start(T& t, const Row&, void*) {
    t.g.set_aggressive(t.row, true);
    ai::set_number(*t.brain, *t.def, mobs::kMemorySpearStatus, kApproach);
}

// "ableToAttack(body) && farEnough(body)": further than its approachDistance
bool Behaviors::spear_approach_can_still_use(T& t, const Row& row, void*) {
    if (!able_to_stab(t)) return false;
    const u32 target = attack_target(t);
    const entity::Store& e = t.g.ents_;
    const double dx = t.self.x - e.x[target], dy = t.self.y - e.y[target], dz = t.self.z - e.z[target];
    return dx * dx + dy * dy + dz * dz > static_cast<double>(row.f[1] * row.f[1]);
}

void Behaviors::spear_approach_tick(T& t, const Row& row, void*) {
    const u32 target = attack_target(t);
    if (target == kNone) return;
    set_look_target(t, entity_tracker(t.g, target, true));
    ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(t.g.ents_, target),
                           static_cast<double>(Goals::charge_speed(t)) * static_cast<double>(row.f[0]));
}

void Behaviors::spear_approach_stop(T& t, const Row&, void*) {
    ai::nav_stop(t.way().nav, t.env.pool);
    ai::set_number(*t.brain, *t.def, mobs::kMemorySpearStatus, kCharging);
}

bool Behaviors::spear_attack_can_start(T& t, const Row&, void*) {
    return spear_status(t) == kCharging && able_to_stab(t) && !t.g.mob_uses(t.row);
}

void Behaviors::spear_attack_start(T& t, const Row&, void*) {
    t.g.set_aggressive(t.row, true);
    ai::set_number(*t.brain, *t.def, mobs::kMemorySpearEngageTime, Goals::damage_use_duration(t));
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySpearChargePosition);
    t.g.mob_start_using(t.row, t.mind, 0);
}

bool Behaviors::spear_attack_can_still_use(T& t, const Row&, void*) {
    return number_or(t, mobs::kMemorySpearEngageTime, 0) > 0 && able_to_stab(t);
}

void Behaviors::spear_attack_tick(T& t, const Row& row, void*) {
    Game& g = t.g;
    const u32 target = attack_target(t);
    if (target == kNone) return;
    const double at[3] = {g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]};
    const double dx = t.self.x - at[0], dy = t.self.y - at[1], dz = t.self.z - at[2];
    const double far = dx * dx + dy * dy + dz * dz;
    const double charge = static_cast<double>(Goals::charge_speed(t));
    const double mount = g.is_passenger(t.row) ? 2.0 : 0.0;
    set_look_target(t, entity_tracker(g, target, true));
    // (A tag may have said how long: Integer.MIN_VALUE wraps, as Java's does.)
    ai::set_number(*t.brain, *t.def, mobs::kMemorySpearEngageTime, java_sub(number_or(t, mobs::kMemorySpearEngageTime, 0), 1));
    if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemorySpearChargePosition)) {
        const double away[3] = {m->v.place[0], m->v.place[1], m->v.place[2]};
        ai::nav_move_to(t.way(), t.goer(), t.env, away[0], away[1], away[2], 1, charge * static_cast<double>(row.f[1]));
        if (t.way().nav.done()) ai::erase_memory(*t.brain, *t.def, mobs::kMemorySpearChargePosition);
        return;
    }
    ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g.ents_, target), charge * static_cast<double>(row.f[0]));
    if (far < static_cast<double>(row.f[2] * row.f[2]) || t.way().nav.done()) {
        const double distance = std::sqrt(far);
        double away[3];
        const bool some =
            ai::land_random_pos_away(Goals::pos_ask(t), 6.0 + mount - distance, 7.0 + mount - distance, 7, at, away);
        set_place(t, mobs::kMemorySpearChargePosition, some, away);
    }
}

void Behaviors::spear_attack_stop(T& t, const Row&, void*) {
    ai::nav_stop(t.way().nav, t.env.pool);
    t.g.mob_stop_using(t.row, t.mind);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySpearChargePosition);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySpearEngageTime);
    ai::set_number(*t.brain, *t.def, mobs::kMemorySpearStatus, kRetreat);
}

// (It draws: a place nine to eleven blocks from whom it is after - thirteen, of a rider -, and without one it does not begin.)
bool Behaviors::spear_retreat_can_start(T& t, const Row&, void*) {
    if (!able_to_stab(t) || t.g.mob_uses(t.row) || spear_status(t) != kRetreat) return false;
    const entity::Store& e = t.g.ents_;
    const u32 target = attack_target(t);
    const double at[3] = {e.x[target], e.y[target], e.z[target]};
    const double dx = t.self.x - at[0], dy = t.self.y - at[1], dz = t.self.z - at[2];
    const double mount = t.g.is_passenger(t.row) ? 2.0 : 0.0, distance = std::sqrt(dx * dx + dy * dy + dz * dz);
    double away[3];
    if (!ai::land_random_pos_away(Goals::pos_ask(t), std::max(0.0, 9.0 + mount - distance),
                                  std::max(1.0, 11.0 + mount - distance), 7, at, away))
        return false;
    set_place(t, mobs::kMemorySpearFleeingPosition, true, away);
    return true;
}

void Behaviors::spear_retreat_start(T& t, const Row&, void*) {
    t.g.set_aggressive(t.row, true);
    ai::set_number(*t.brain, *t.def, mobs::kMemorySpearFleeingTime, 0);
}

bool Behaviors::spear_retreat_can_still_use(T& t, const Row&, void*) {
    return number_or(t, mobs::kMemorySpearFleeingTime, 100) < 100 &&
           ai::has_memory(*t.brain, *t.def, mobs::kMemorySpearFleeingPosition) && !t.way().nav.done() && able_to_stab(t);
}

void Behaviors::spear_retreat_tick(T& t, const Row& row, void*) {
    const u32 target = attack_target(t);
    if (target == kNone) return;
    set_look_target(t, entity_tracker(t.g, target, true));
    ai::set_number(*t.brain, *t.def, mobs::kMemorySpearFleeingTime, java_add(number_or(t, mobs::kMemorySpearFleeingTime, 0), 1));
    if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemorySpearFleeingPosition)) {
        const double away[3] = {m->v.place[0], m->v.place[1], m->v.place[2]};
        ai::nav_move_to(t.way(), t.goer(), t.env, away[0], away[1], away[2], 1,
                        static_cast<double>(Goals::charge_speed(t)) * static_cast<double>(row.f[0]));
    }
}

void Behaviors::spear_retreat_stop(T& t, const Row&, void*) {
    ai::nav_stop(t.way().nav, t.env.pool);
    t.g.set_aggressive(t.row, false);
    t.g.mob_stop_using(t.row, t.mind);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySpearFleeingTime);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySpearFleeingPosition);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemorySpearStatus);
}

constinit const BehaviorOps kBehaviorOpsSpearApproach = {.can_start = Behaviors::spear_approach_can_start,
                                                         .start = Behaviors::spear_approach_start,
                                                         .can_still_use = Behaviors::spear_approach_can_still_use,
                                                         .tick = Behaviors::spear_approach_tick,
                                                         .stop = Behaviors::spear_approach_stop};
constinit const BehaviorOps kBehaviorOpsSpearAttack = {.can_start = Behaviors::spear_attack_can_start,
                                                       .start = Behaviors::spear_attack_start,
                                                       .can_still_use = Behaviors::spear_attack_can_still_use,
                                                       .tick = Behaviors::spear_attack_tick,
                                                       .stop = Behaviors::spear_attack_stop};
constinit const BehaviorOps kBehaviorOpsSpearRetreat = {.can_start = Behaviors::spear_retreat_can_start,
                                                        .start = Behaviors::spear_retreat_start,
                                                        .can_still_use = Behaviors::spear_retreat_can_still_use,
                                                        .tick = Behaviors::spear_retreat_tick,
                                                        .stop = Behaviors::spear_retreat_stop};

}  // namespace server
