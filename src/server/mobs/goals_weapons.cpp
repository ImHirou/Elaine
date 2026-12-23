// SPDX-License-Identifier: GPL-3.0-or-later
// The goals of who fights with what is neither a fist nor a bow (net.minecraft.world.entity.ai.goal, 26.3), each read from the
// jar:
//   RangedCrossbowAttackGoal   it comes within reach of whom it sees, stands, loads, waits a second or two and shoots
//   SpearUseGoal               it comes near, holds its spear out and runs at its target, past it and at it again for as long as
//                              the spear is one that hurts - and then away, until it begins anew
// What a crossbow and a spear do in a mob's hand is server/mobs/item_use.cpp's; the same two of a Brain are
// behaviors_weapons.cpp.
#include <algorithm>
#include <cmath>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "item/ammo.hpp"
#include "item/combat.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;

namespace {

constexpr u32 kNone = entity::kNone;

struct CrossbowState {
    // RangedCrossbowAttackGoal.CrossbowState, which no stop() of it takes back: one that is begun again goes on from there
    enum Step : u8 { kUncharged, kCharging, kCharged, kReadyToAttack };
    i32 see_time;      // seeTime
    i32 attack_delay;  // attackDelay
    i32 path_delay;    // updatePathDelay
    u8 step;           // crossbowState
};
struct SpearState {    // SpearUseGoal.SpearUseState
    double away[3];    // awayPos, if has_away
    i32 engage_time;   // engageTime: -1 until it has come near enough
    i32 fleeing_time;  // fleeingTime: -1 until its spear is down
    bool there;        // state != null
    bool done, has_away;
};

BlockPos block_of(const entity::Store& e, u32 row) { return {floor_int(e.x[row]), floor_int(e.y[row]), floor_int(e.z[row])}; }

}  // namespace

// ---------------------------------------------------------------------------- RangedCrossbowAttackGoal

// "isValidTarget() && isHoldingCrossbow()"
bool Goals::crossbow_can_use(T& t, const Row&, void*) {
    return t.g.target_of(t.row, t.mind) != kNone && t.g.mob_holds(t.row, gen::item::kCrossbow);
}

// "isValidTarget() && (canUse() || !mob.getNavigation().isDone()) && isHoldingCrossbow()": which is canUse.
bool Goals::crossbow_can_continue(T& t, const Row& row, void* state) { return crossbow_can_use(t, row, state); }

// (Its last line, "mob.getUseItem().set(CHARGED_PROJECTILES, ChargedProjectiles.EMPTY)", unloads nothing: stopUsingItem has made
// that ItemStack.EMPTY. A crossbow it had loaded stays loaded.)
void Goals::crossbow_stop(T& t, const Row&, void* state) {
    CrossbowState& s = *static_cast<CrossbowState*>(state);
    Game& g = t.g;
    g.set_aggressive(t.row, false);
    g.set_target(t.row, t.mind, kNone);
    s.see_time = 0;
    if (g.mob_uses(t.row)) {
        g.mob_stop_using(t.row, t.mind);
        g.set_charging_crossbow(t.row, false);
    }
}

void Goals::crossbow_tick(T& t, const Row& row, void* state) {
    CrossbowState& s = *static_cast<CrossbowState*>(state);
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return;
    const bool sees = g.sees(t, target);
    if (sees != (s.see_time > 0)) s.see_time = 0;
    s.see_time += sees ? 1 : -1;
    const double tx = g.ents_.x[target], ty = g.ents_.y[target], tz = g.ents_.z[target];
    const double dx = t.self.x - tx, dy = t.self.y - ty, dz = t.self.z - tz;
    const float radius_sqr = row.f[0] * row.f[0];  // attackRadiusSqr
    const bool needs_to_move =
        (dx * dx + dy * dy + dz * dz > static_cast<double>(radius_sqr) || s.see_time < 5) && s.attack_delay == 0;
    if (needs_to_move) {
        if (--s.path_delay <= 0) {
            // "getNavigation().moveTo(target, canRun() ? speedModifier : speedModifier * 0.5)" - it runs while it is unloaded -,
            // and PATHFINDING_DELAY_RANGE.sample: twenty to forty ticks
            ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g.ents_, target),
                                   s.step == CrossbowState::kUncharged ? row.speed : row.speed * 0.5);
            s.path_delay = static_cast<i32>(t.next_int(21)) + 20;
        }
    } else {
        s.path_delay = 0;
        ai::nav_stop(t.way().nav, t.env.pool);
    }
    ai::set_look_at(t.mind, tx, ty + static_cast<double>(g.size_of(target).eyes), tz, 30.0f, 30.0f);
    switch (s.step) {
        case CrossbowState::kUncharged:
            if (needs_to_move) break;
            g.mob_start_using(t.row, t.mind, g.holds_in_main(t.row, gen::item::kCrossbow) ? 0 : 1);
            s.step = CrossbowState::kCharging;
            g.set_charging_crossbow(t.row, true);
            break;
        case CrossbowState::kCharging: {
            if (!g.mob_uses(t.row)) s.step = CrossbowState::kUncharged;  // (and on, with what it uses: nothing, for no time)
            if (t.mind.use_ticks < g.crossbow_charge(t.row, t.mind)) break;
            g.mob_release_using(t.row, t.mind);
            s.step = CrossbowState::kCharged;
            s.attack_delay = 20 + static_cast<i32>(t.next_int(20));
            g.set_charging_crossbow(t.row, false);
            break;
        }
        case CrossbowState::kCharged:
            if (--s.attack_delay == 0) s.step = CrossbowState::kReadyToAttack;
            break;
        default:
            if (!sees) break;
            s.step = CrossbowState::kUncharged;
            g.perform_ranged_attack(t, target, 1.0f);  // (its row by the slot again behind it: kNone, and it is gone)
            break;
    }
}

constinit const GoalOps kGoalOpsRangedCrossbowAttack = {.can_use = Goals::crossbow_can_use,
                                                        .can_continue = Goals::crossbow_can_continue,
                                                        .stop = Goals::crossbow_stop,
                                                        .tick = Goals::crossbow_tick,
                                                        .state_size = sizeof(CrossbowState)};

// ---------------------------------------------------------------------------- SpearUseGoal

// Mob.chargeSpeedModifier: "return 1.0f" - ZombieHorse "1.4f", CamelHusk "4.0f" -, of what is under all that it sits on, if that
// is a mob ("mob.getRootVehicle()": itself, of one on its own feet).
float Goals::charge_speed(const T& t) {
    if (LIKELY(!t.g.is_passenger(t.row))) return 1.0f;
    const u32 type = t.g.ents_.type[t.g.ents_.by_slot(t.g.ents_.riding.root(t.slot))];
    return type == gen::entity_type::kCamelHusk ? 4.0f : type == gen::entity_type::kZombieHorse ? 1.4f : 1.0f;
}

bool Goals::holds_kinetic(const T& t) {
    const ItemStack& held = t.g.equipment(t.row, item::equip::kMainhand);
    return !held.empty() && item::kinetic_of(held) != nullptr;
}

// KineticWeapon.computeDamageUseDuration: "delayTicks + damageConditions.map(Condition::maxDurationTicks).orElse(0)"
i32 Goals::damage_use_duration(const T& t) {
    const ItemStack& held = t.g.equipment(t.row, item::equip::kMainhand);
    const gen::combat::Kinetic* const k = held.empty() ? nullptr : item::kinetic_of(held);
    return k ? static_cast<i32>(k->delay_ticks) + std::max(k->damage.max_duration_ticks, 0) : 0;
}

// "ableToAttack() && !mob.isUsingItem()", ableToAttack: it is after somebody, and holds what is held out in its main hand.
bool Goals::spear_can_use(T& t, const Row&, void*) {
    return holds_kinetic(t) && t.g.target_of(t.row, t.mind) != kNone && !t.g.mob_uses(t.row);
}

bool Goals::spear_can_continue(T& t, const Row&, void* state) {
    const SpearState& s = *static_cast<const SpearState*>(state);
    return s.there && !s.done && holds_kinetic(t) && t.g.target_of(t.row, t.mind) != kNone;
}

void Goals::spear_start(T& t, const Row&, void* state) {
    t.g.set_aggressive(t.row, true);
    SpearState& s = *static_cast<SpearState*>(state);
    s = {};
    s.engage_time = s.fleeing_time = -1;
    s.there = true;
}

void Goals::spear_stop(T& t, const Row&, void* state) {
    ai::nav_stop(t.way().nav, t.env.pool);
    t.g.set_aggressive(t.row, false);
    static_cast<SpearState*>(state)->there = false;
    t.g.mob_stop_using(t.row, t.mind);
}

void Goals::spear_tick(T& t, const Row& row, void* state) {
    SpearState& s = *static_cast<SpearState*>(state);
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    if (!s.there || target == kNone) return;
    const double at[3] = {g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]};
    const double dx = t.self.x - at[0], dy = t.self.y - at[1], dz = t.self.z - at[2];
    const double far = dx * dx + dy * dy + dz * dz;  // targetDistSqr
    const double charge = static_cast<double>(charge_speed(t));
    const double mount = g.is_passenger(t.row) ? 2.0 : 0.0;  // mountDistance
    const double eyes = at[1] + static_cast<double>(g.size_of(target).eyes);
    look_at(at[0] - t.self.x, eyes - t.self.eye_y(), at[2] - t.self.z, 30.0f, t.self.yaw, t.self.pitch);
    ai::set_look_at(t.mind, at[0], eyes, at[2], 30.0f, 30.0f);
    if (s.engage_time < 0) {                                   // notEngagedYet
        if (far > static_cast<double>(row.f[0] * row.f[0])) {  // approachDistanceSq
            ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g.ents_, target), charge * row.speed2);
            return;
        }
        s.engage_time = ai::reduced_tick_delay(damage_use_duration(t));
        g.mob_start_using(t.row, t.mind, 0);
    }
    if (s.engage_time > 0 && --s.engage_time == 0) {  // tickAndCheckEngagement
        g.mob_stop_using(t.row, t.mind);
        const double distance = std::sqrt(far);
        s.has_away = ai::land_random_pos_away(pos_ask(t), std::max(0.0, 9.0 + mount - distance),
                                              std::max(1.0, 11.0 + mount - distance), 7, at, s.away);
        s.fleeing_time = 1;
    }
    // tickAndCheckFleeing: "fleeingTime++" - and past MAX_FLEEING_TIME, reducedTickDelay(100), it is done
    if (s.fleeing_time > 0 && ++s.fleeing_time > ai::reduced_tick_delay(100)) {
        s.done = true;
        return;
    }
    if (s.has_away) {
        ai::nav_move_to(t.way(), t.goer(), t.env, s.away[0], s.away[1], s.away[2], 1, charge * row.speed2);
        if (!t.way().nav.done()) return;
        if (s.fleeing_time > 0) {
            s.done = true;
            return;
        }
        s.has_away = false;
    } else {
        ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g.ents_, target), charge * row.speed);
        if (far < static_cast<double>(row.f[1] * row.f[1]) || t.way().nav.done()) {  // targetInRangeRadiusSq
            const double distance = std::sqrt(far);
            s.has_away = ai::land_random_pos_away(pos_ask(t), 6.0 + mount - distance, 7.0 + mount - distance, 7, at, s.away);
        }
    }
}

constinit const GoalOps kGoalOpsSpearUse = {.can_use = Goals::spear_can_use,
                                            .can_continue = Goals::spear_can_continue,
                                            .start = Goals::spear_start,
                                            .stop = Goals::spear_stop,
                                            .tick = Goals::spear_tick,
                                            .state_size = sizeof(SpearState)};

}  // namespace server
