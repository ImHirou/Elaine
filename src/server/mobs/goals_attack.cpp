// SPDX-License-Identifier: GPL-3.0-or-later
// How a mob fights, and what it keeps away from (net.minecraft.world.entity.ai.goal, 26.3), each read from the jar:
//   MeleeAttackGoal                   it goes for its target and hits what is within its reach, once a second
//     ZombieAttackGoal                ...with its arms up while the blow is near
//     AbstractSkeleton's (anonymous)  ...with its arms up for as long as it runs
//     Spider.SpiderAttackGoal         ...and by day, one time in a hundred it looks, it lets its target be
//     PolarBear.PolarBearMeleeAttackGoal  ...standing up and heard to warn while its blow is near, with no swing
//   SwellGoal                         a creeper within three blocks of its target stands, and its fuse burns
//   AvoidEntityGoal                   it runs from the nearest of a class it sees within reach
//   LeapAtTargetGoal                  from two to four blocks off, on the ground, it jumps at its target
//   RangedBowAttackGoal               it draws on what it sees, shoots, and circles it
//   RangedAttackGoal                  it walks to within reach of what it sees and throws, once an interval (a snow golem)
//   RestrictSunGoal                   by day, bareheaded, its paths end where the sky begins
//   FleeSunGoal                       alight under the sky by day, it runs for a place in the dark
//   MoveTowardsTargetGoal             it walks to a place towards whom it is after, from up to `within` off (an iron golem)
// docs/conventions/mob-ai.md has the rules: a draw is made in the form vanilla makes it and as often, and where
// in a function it is made is vanilla's place.
//
// A path a goal asks for in its canUse is its navigation's from its start on, which follows in the same look of
// its selector (ai::nav_lend, nav_take: pathfinding.md, "A path, and whose it is").
//
// Where a mob goes is where what it steers goes (Mob.getNavigation, getMoveControl: MobTick::way, goer) - but for
// AvoidEntityGoal, which has the navigation its mob was made with.
#include <cmath>

#include "server/mobs/goals.hpp"

#include "ai/control.hpp"
#include "phys/mth.hpp"

#include PROTO_GEN_ITEMS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace cold = entity::cold;

namespace {

constexpr u32 kNone = entity::kNone;

ALWAYS_INLINE i32 floor_i(double v) { return static_cast<i32>(std::floor(v)); }

// The goal objects' fields (MeleeState, AvoidState, FleeSunState and others: goals.hpp).
struct SwellState {
    u64 target;  // target: whom it was after as it began (an entity handle)
};
struct LeapState {
    u64 target;
};
struct BowState {
    // (Each one more than the field it is, so that a state of noughts is a goal as its constructor makes it.)
    i32 attack_time1;           // attackTime + 1: -1 as it is made
    i32 strafing_time1;         // strafingTime + 1: -1 as it is made
    i32 see_time;               // seeTime
    bool clockwise, backwards;  // strafingClockwise, strafingBackwards
};
struct MoveTowardsState {
    u64 target;        // target: whom it was after as canUse last asked (an entity handle)
    double wanted[3];  // wantedX, wantedY, wantedZ
};

ALWAYS_INLINE double distance_sqr(const ai::Self& self, double x, double y, double z) {
    const double dx = self.x - x, dy = self.y - y, dz = self.z - z;
    return dx * dx + dy * dy + dz * dz;
}
// Entity.distanceToSqr(entity), and Entity.blockPosition() of another.
ALWAYS_INLINE double distance_sqr(const Game::MobTick& t, const entity::Store& e, u32 other) {
    return distance_sqr(t.self, e.x[other], e.y[other], e.z[other]);
}
ALWAYS_INLINE BlockPos block_of(const entity::Store& e, u32 row) {
    return {floor_i(e.x[row]), floor_i(e.y[row]), floor_i(e.z[row])};
}

}  // namespace

void Goals::look_at(double xd, double yd, double zd, float max, float& its_yaw, float& its_pitch) {
    const double sd = std::sqrt(xd * xd + zd * zd);
    const float yaw_wanted = static_cast<float>(phys::mth_atan2(zd, xd) * 57.2957763671875) - 90.0f;
    const float pitch_wanted = static_cast<float>(-(phys::mth_atan2(yd, sd) * 57.2957763671875));
    const float pitch = its_pitch + ai::clamp_f(ai::wrap_degrees(pitch_wanted - its_pitch), -max, max);
    if (std::isfinite(pitch)) its_pitch = phys::clamp_pitch(pitch);  // Entity.setXRot
    const float yaw = its_yaw + ai::clamp_f(ai::wrap_degrees(yaw_wanted - its_yaw), -max, max);
    if (std::isfinite(yaw)) its_yaw = yaw;  // Entity.setYRot
}

const u16 Goals::kMeleeState = sizeof(MeleeState);
static_assert(sizeof(MeleeState) == Goals::kMeleeBytes);
const u16 Goals::kSwellState = sizeof(SwellState);
const u16 Goals::kAvoidState = sizeof(AvoidState);
const u16 Goals::kLeapState = sizeof(LeapState);
const u16 Goals::kBowState = sizeof(BowState);
const u16 Goals::kFleeSunState = sizeof(FleeSunState);
const u16 Goals::kRangedState = sizeof(RangedState);
const u16 Goals::kMoveTowardsState = sizeof(MoveTowardsState);

// ---------------------------------------------------------------------------- MeleeAttackGoal

bool Goals::melee_can_use(T& t, const Row&, void* state) {
    MeleeState& s = *static_cast<MeleeState*>(state);
    Game& g = t.g;
    // COOLDOWN_BETWEEN_CAN_USE_CHECKS: asked once in twenty ticks of the game.
    const i64 time = t.env.game_time;
    if (time - s.last_can_use < 20) return false;
    s.last_can_use = time;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return false;  // (and "target.isAlive()": no other is a target)
    // "path = mob.getNavigation().createPath(target, 0)" - with none, it is used all the same from within reach.
    s.path = ai::nav_create_path(t.way(), t.goer(), t.env, block_of(g.ents_, target), 0);
    ai::nav_lend(t.way().nav, s.path);
    return s.path || g.within_melee_range(t, target);
}

bool Goals::melee_can_continue(T& t, const Row& row, void*) {
    const u32 target = t.g.target_of(t.row, t.mind);
    if (target == kNone) return false;
    // "if (!followingTargetEvenIfNotSeen) return !mob.getNavigation().isDone()" - else for as long as the target is
    // one and within its home (no player who has become a spectator or has everything: no target is).
    if (!(row.opts & mobs::kOptFollowUnseen)) return !t.way().nav.done();
    return t.self.within_home({floor_int(t.g.ents_.x[target]), floor_int(t.g.ents_.y[target]), floor_int(t.g.ents_.z[target])});
}

// Of a class whose canUse is "super.canUse() && ..." and that says no behind super's yes: super's looked for a way all the same,
// twenty ticks from the last time, which is nobody's now. False: what canUse answers.
bool Goals::melee_not_used(T& t, void* state) {
    MeleeState& s = *static_cast<MeleeState*>(state);
    ai::Nav& nav = t.way().nav;
    ai::nav_take(nav);
    if (s.path != nav.path) t.env.pool.drop(s.path);
    s.path = nullptr;
    return false;
}

// Spider.SpiderAttackGoal.canUse: "super.canUse() && !mob.isVehicle()": one that carries somebody - whoever that is - goes
// for nobody by itself.
bool Goals::spider_attack_can_use(T& t, const Row& row, void* state) {
    if (!melee_can_use(t, row, state)) return false;
    return LIKELY(!t.g.is_vehicle(t.row)) || melee_not_used(t, state);
}

// Spider.SpiderAttackGoal.canContinueToUse: in the light, one time in a hundred it is asked, the target is let be.
bool Goals::spider_attack_can_continue(T& t, const Row& row, void* state) {
    if (t.g.brightness_of(t.row) >= 0.5f && t.next_int(100) == 0) {
        t.g.set_target(t.row, t.mind, kNone);
        return false;
    }
    return melee_can_continue(t, row, state);
}

void Goals::melee_start(T& t, const Row& row, void* state) {
    MeleeState& s = *static_cast<MeleeState*>(state);
    ai::nav_take(t.way().nav);
    ai::nav_move_to(t.way(), t.goer(), t.env, s.path, row.speed);
    s.path = nullptr;
    t.g.set_aggressive(t.row, true);
    s.until_recalc = 0;
    s.until_attack = 0;
    s.raise_arm_ticks = 0;  // ZombieAttackGoal.start
}

void Goals::melee_stop(T& t, const Row& row, void*) {
    // PolarBear.PolarBearMeleeAttackGoal.stop: "setStanding(false); super.stop()".
    if (row.kind == mobs::kGoalPolarBearMeleeAttack) t.g.set_standing(t.row, false);
    // ("if (!EntitySelector.NO_CREATIVE_OR_SPECTATOR.test(mob.getTarget())) mob.setTarget(null)": getTarget answers
    // no such player - nothing.)
    t.g.set_aggressive(t.row, false);
    ai::nav_stop(t.way().nav, t.env.pool);
}

bool Goals::melee_chase(T& t, const Row& row, void* state, u32& target) {
    MeleeState& s = *static_cast<MeleeState*>(state);
    Game& g = t.g;
    target = g.target_of(t.row, t.mind);
    if (target == kNone) return false;
    const double tx = g.ents_.x[target], ty = g.ents_.y[target], tz = g.ents_.z[target];
    // "mob.getLookControl().setLookAt(target, 30.0f, 30.0f)": at its eyes.
    ai::set_look_at(t.mind, tx, ty + static_cast<double>(g.size_of(target).eyes), tz, 30.0f, 30.0f);
    s.until_recalc = std::max(s.until_recalc - 1, 0);
    if (((row.opts & mobs::kOptFollowUnseen) || g.sees(t, target)) && s.until_recalc <= 0 &&
        ((s.pathed[0] == 0.0 && s.pathed[1] == 0.0 && s.pathed[2] == 0.0) ||
         (tx - s.pathed[0]) * (tx - s.pathed[0]) + (ty - s.pathed[1]) * (ty - s.pathed[1]) +
                 (tz - s.pathed[2]) * (tz - s.pathed[2]) >=
             1.0 ||
         t.next_float() < 0.05f)) {
        s.pathed[0] = tx, s.pathed[1] = ty, s.pathed[2] = tz;
        s.until_recalc = 4 + static_cast<i32>(t.next_int(7));
        const double far = distance_sqr(t.self, tx, ty, tz);
        if (far > 1024.0)
            s.until_recalc += 10;
        else if (far > 256.0)
            s.until_recalc += 5;
        // "if (!mob.getNavigation().moveTo(target, 0, speedModifier)) ticksUntilNextPathRecalculation += 15"
        if (!ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g.ents_, target), 0, row.speed)) s.until_recalc += 15;
        // (adjustedTickDelay: of a goal that asks for every tick, the count itself.)
    }
    s.until_attack = std::max(s.until_attack - 1, 0);
    return true;
}

void Goals::melee_tick(T& t, const Row& row, void* state) {
    MeleeState& s = *static_cast<MeleeState*>(state);
    Game& g = t.g;
    u32 target;
    if (!melee_chase(t, row, state, target)) return;
    const entity::Handle whom = g.ents_.handle(target);
    if (row.kind == mobs::kGoalPolarBearMeleeAttack) {
        polar_bear_attack(t, s.until_attack, target);
        return;
    }
    // checkAndPerformAttack: "isTimeToAttack() && mob.isWithinMeleeAttackRange(target) && sensing.hasLineOfSight(target)"
    if (s.until_attack <= 0 && g.within_melee_range(t, target) && g.sees(t, target)) {
        s.until_attack = 20;  // resetAttackCooldown: adjustedTickDelay(20)
        g.mob_swing(t.row);
        g.mob_attack(t, target);
        if (t.row == kNone) return;
        target = g.ents_.resolve(whom);
    }
    // ZombieAttackGoal.tick: its arms are up from its fifth tick on while its next blow is less than half its
    // interval away.
    if (row.kind == mobs::kGoalZombieAttack) {
        ++s.raise_arm_ticks;
        g.set_aggressive(t.row, s.raise_arm_ticks >= 5 && s.until_attack < 20 / 2);
    }
}

// ---------------------------------------------------------------------------- SwellGoal

bool Goals::swell_can_use(T& t, const Row&, void*) {
    Game& g = t.g;
    if (g.ents_.monster(t.row, cold::kSwelling)) return true;  // "creeper.getSwellDir() > 0"
    const u32 target = g.target_of(t.row, t.mind);
    return target != kNone && distance_sqr(t, g.ents_, target) < 9.0;
}

void Goals::swell_start(T& t, const Row&, void* state) {
    ai::nav_stop(t.way().nav, t.env.pool);
    const u32 target = t.g.target_of(t.row, t.mind);
    static_cast<SwellState*>(state)->target = target == kNone ? 0 : t.g.ents_.handle(target);
}

void Goals::swell_stop(T&, const Row&, void* state) { static_cast<SwellState*>(state)->target = 0; }

// Its fuse burns while what it was after as it began lives, is within seven blocks and is seen - else it burns back.
void Goals::swell_tick(T& t, const Row&, void* state) {
    const SwellState& s = *static_cast<const SwellState*>(state);
    Game& g = t.g;
    const u32 target = s.target ? g.ents_.resolve(s.target) : kNone;
    const bool swells =
        target != kNone && !g.dead_or_dying(target) && !(distance_sqr(t, g.ents_, target) > 49.0) && g.sees(t, target);
    g.set_swell_dir(t.row, swells);
}

// ---------------------------------------------------------------------------- AvoidEntityGoal

bool Goals::avoid_can_use(T& t, const Row& row, void* state) {
    AvoidState& s = *static_cast<AvoidState*>(state);
    Game& g = t.g;
    // "getNearestEntity(getEntitiesOfClass(avoidClass, mob.getBoundingBox().inflate(maxDist, 3.0, maxDist), e -> true),
    // avoidEntityTargeting, mob, mob.getX(), mob.getY(), mob.getZ())": forCombat().range(maxDist), and of a player
    // none who is a spectator or has everything - which forCombat asks already (canAttack): a fish whose goal is given
    // NO_SPECTATORS alone minds a creative player no more than another does, and nobody in peace.
    const double reach = static_cast<double>(row.f[0]);
    Game::Targeting how;
    how.combat = true;
    how.range = reach;
    world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
    area.min[0] -= reach, area.max[0] += reach, area.min[1] -= 3.0, area.max[1] += 3.0, area.min[2] -= reach,
        area.max[2] += reach;
    // kSelectNotScared - Spider's "!armadillo.isScared()": one that hides scares no spider.
    const bool not_scared = (row.opts & mobs::kSelectNotScared) != 0;
    const std::span<const unsigned short> types{mobs::kTypes + row.types, row.type_count};
    const auto minded = [&](u32 who) {
        return (!not_scared || g.ents_.state(who) == 0) && (LIKELY(row.select == 0) || named_select(t, row.select, who));
    };
    // (Of players there is a list, by the chunk they are near: most fish have none of them about, and ask every other tick.)
    const u32 found = types.size() == 1 && types[0] == entity_type::kPlayer
                          ? g.nearest_player(t, how, t.self.x, t.self.y, t.self.z,
                                             [&](u32 pi) { return world::intersects(area, g.box_of(pi)) && minded(pi); })
                          : g.nearest_of(t, types, area, how, t.self.x, t.self.y, t.self.z, minded);
    if (found == kNone) return false;
    s.to_avoid = g.ents_.handle(found);
    // "DefaultRandomPos.getPosAway(mob, 16, 7, toAvoid.position())" - and not a place nearer to it than the mob is.
    const double from[3] = {g.ents_.x[found], g.ents_.y[found], g.ents_.z[found]};
    double pos[3];
    if (!ai::default_random_pos_away(pos_ask(t), 16, 7, from, pos)) return false;
    const double dx = from[0] - pos[0], dy = from[1] - pos[1], dz = from[2] - pos[2];
    if (dx * dx + dy * dy + dz * dz < distance_sqr(t.self, from[0], from[1], from[2])) return false;
    s.path = ai::nav_create_path(t.mind, t.self, t.env, {floor_i(pos[0]), floor_i(pos[1]), floor_i(pos[2])}, 0);
    ai::nav_lend(t.mind.nav, s.path);
    return s.path != nullptr;
}

// Of a class whose canUse says no behind super's yes: the way that super's found is nobody's now (as melee_not_used). False: what
// canUse answers.
bool Goals::avoid_not_used(T& t, void* state) {
    AvoidState& s = *static_cast<AvoidState*>(state);
    ai::nav_take(t.mind.nav);
    if (s.path != t.mind.nav.path) t.env.pool.drop(s.path);
    s.path = nullptr;
    return false;
}

bool Goals::avoid_can_continue(T& t, const Row&, void*) { return !t.mind.nav.done(); }

void Goals::avoid_start(T& t, const Row& row, void* state) {
    AvoidState& s = *static_cast<AvoidState*>(state);
    ai::nav_take(t.mind.nav);
    ai::nav_move_to(t.mind, t.self, t.env, s.path, row.speed);
    s.path = nullptr;
}

void Goals::avoid_stop(T&, const Row&, void* state) { static_cast<AvoidState*>(state)->to_avoid = 0; }

// Within seven blocks of it, it runs; further off, it walks.
void Goals::avoid_tick(T& t, const Row& row, void* state) {
    const AvoidState& s = *static_cast<const AvoidState*>(state);
    const u32 from = s.to_avoid ? t.g.ents_.resolve(s.to_avoid) : kNone;
    if (from == kNone) return;
    ai::nav_set_speed(t.way().nav, distance_sqr(t, t.g.ents_, from) < 49.0 ? row.speed2 : row.speed);
}

// ---------------------------------------------------------------------------- LeapAtTargetGoal

bool Goals::leap_can_use(T& t, const Row&, void* state) {
    LeapState& s = *static_cast<LeapState*>(state);
    Game& g = t.g;
    if (UNLIKELY(steered(t))) return false;  // "if (mob.hasControllingPassenger()) return false"
    const u32 target = g.target_of(t.row, t.mind);
    s.target = target == kNone ? 0 : g.ents_.handle(target);
    if (target == kNone) return false;
    const double d = distance_sqr(t, g.ents_, target);
    if (d < 4.0 || d > 16.0) return false;
    if (!t.self.on_ground) return false;
    return t.next_int(static_cast<u32>(ai::reduced_tick_delay(5))) == 0;
}

bool Goals::leap_can_continue(T& t, const Row&, void*) { return !t.self.on_ground; }

// "delta = (target - mob), flat; if (delta.lengthSqr() > 1.0E-7) delta = delta.normalize().scale(0.4).add(movement.scale(
// 0.2)); mob.setDeltaMovement(delta.x, yd, delta.z)" - of its velocity as this tick has left it so far.
void Goals::leap_start(T& t, const Row& row, void* state) {
    const LeapState& s = *static_cast<const LeapState*>(state);
    Game& g = t.g;
    const u32 target = s.target ? g.ents_.resolve(s.target) : kNone;
    double dx = target == kNone ? 0.0 : g.ents_.x[target] - t.self.x, dz = target == kNone ? 0.0 : g.ents_.z[target] - t.self.z;
    if (dx * dx + 0.0 * 0.0 + dz * dz > 1.0E-7) {
        const double length = std::sqrt(dx * dx + 0.0 * 0.0 + dz * dz);  // Vec3.normalize: nothing, of what is under 1e-5
        if (length < 9.999999747378752E-6)
            dx = dz = 0.0;
        else
            dx = dx / length, dz = dz / length;
        dx = dx * 0.4 + g.ents_.vx[t.row] * 0.2, dz = dz * 0.4 + g.ents_.vz[t.row] * 0.2;
    }
    g.ents_.vx[t.row] = dx, g.ents_.vy[t.row] = static_cast<double>(row.f[0]), g.ents_.vz[t.row] = dz;
}

// ---------------------------------------------------------------------------- RangedBowAttackGoal

bool Goals::bow_can_use(T& t, const Row&, void*) {
    return t.g.target_of(t.row, t.mind) != kNone && t.g.mob_holds(t.row, gen::item::kBow);
}

// "(canUse() || !mob.getNavigation().isDone()) && isHoldingBow()"
bool Goals::bow_can_continue(T& t, const Row& row, void* state) {
    return (bow_can_use(t, row, state) || !t.way().nav.done()) && t.g.mob_holds(t.row, gen::item::kBow);
}

void Goals::bow_start(T& t, const Row&, void*) { t.g.set_aggressive(t.row, true); }

void Goals::bow_stop(T& t, const Row&, void* state) {
    BowState& s = *static_cast<BowState*>(state);
    t.g.set_aggressive(t.row, false);
    s.see_time = 0;
    s.attack_time1 = 0;  // attackTime = -1
    t.g.mob_stop_using(t.row, t.mind);
}

void Goals::bow_tick(T& t, const Row& row, void* state) {
    BowState& s = *static_cast<BowState*>(state);
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) return;
    const double tx = g.ents_.x[target], ty = g.ents_.y[target], tz = g.ents_.z[target];
    const double far = distance_sqr(t.self, tx, ty, tz);
    const bool sees = g.sees(t, target);
    if (sees != (s.see_time > 0)) s.see_time = 0;
    s.see_time += sees ? 1 : -1;
    const float radius_sqr = row.f[0] * row.f[0];  // attackRadiusSqr
    i32 strafing = s.strafing_time1 - 1;
    if (far > static_cast<double>(radius_sqr) || s.see_time < 20) {
        // "mob.getNavigation().moveTo(target, speedModifier)"
        ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g.ents_, target), row.speed);
        strafing = -1;
    } else {
        ai::nav_stop(t.way().nav, t.env.pool);
        ++strafing;
    }
    if (strafing >= 20) {
        if (static_cast<double>(t.next_float()) < 0.3) s.clockwise = !s.clockwise;
        if (static_cast<double>(t.next_float()) < 0.3) s.backwards = !s.backwards;
        strafing = 0;
    }
    const double eyes = ty + static_cast<double>(g.size_of(target).eyes);
    if (strafing > -1) {
        if (far > static_cast<double>(radius_sqr * 0.75f))
            s.backwards = false;
        else if (far < static_cast<double>(radius_sqr * 0.25f))
            s.backwards = true;
        // MoveControl.strafe(forwards, right): at a quarter of its speed - or of what it steers
        ai::Mind& way = t.way();
        way.move_op = ai::kMoveStrafe;
        way.strafe_forwards = s.backwards ? -0.5f : 0.5f;
        way.strafe_right = s.clockwise ? 0.5f : -0.5f;
        way.speed_modifier = 0.25;
        // "if (mob.getControlledVehicle() instanceof Mob vehicle) vehicle.lookAt(target, 30.0f, 30.0f); mob.lookAt(target,
        // 30.0f, 30.0f)"
        if (UNLIKELY(g.is_passenger(t.row)))
            if (const u32 on = g.controlled_vehicle(t.row); on != kNone && entity_type::kInfo[g.ents_.type[on]].mob)
                look_at(tx - g.ents_.x[on], eyes - (g.ents_.y[on] + static_cast<double>(g.size_of(on).eyes)), tz - g.ents_.z[on],
                        30.0f, g.ents_.yaw[on], g.ents_.pitch[on]);
        look_at(tx - t.self.x, eyes - t.self.eye_y(), tz - t.self.z, 30.0f, t.self.yaw, t.self.pitch);
    } else {
        ai::set_look_at(t.mind, tx, eyes, tz, 30.0f, 30.0f);
    }
    s.strafing_time1 = strafing + 1;
    if (g.mob_uses(t.row)) {
        if (!sees && s.see_time < -60) {
            g.mob_stop_using(t.row, t.mind);
        } else if (sees) {
            const i32 pulled = t.mind.use_ticks;  // getTicksUsingItem
            if (pulled >= 20) {
                g.mob_stop_using(t.row, t.mind);
                // BowItem.getPowerForTime
                float power = static_cast<float>(pulled) / 20.0f;
                power = (power * power + power * 2.0f) / 3.0f;
                if (power > 1.0f) power = 1.0f;
                g.perform_ranged_attack(t, target, power);
                if (t.row == kNone) return;
                // "attackTime = attackIntervalMin": as a skeleton's reassessWeaponGoal last set it, or as the goal was made
                s.attack_time1 =
                    1 + (is_a(t.mind, mobs::kClassAbstractSkeleton)
                             ? static_cast<i32>(own<SkeletonOwn>(t.mind, mobs::kClassAbstractSkeleton).attack_interval)
                             : i32{row.n});
            }
        }
    } else {
        const i32 attack_time = s.attack_time1 - 1 - 1;  // "--attackTime"
        s.attack_time1 = attack_time + 1;
        // "mob.startUsingItem(ProjectileUtil.getWeaponHoldingHand(mob, Items.BOW))": the main hand, if the bow is there
        if (attack_time <= 0 && s.see_time >= -60) {
            const ItemStack& main = g.equipment(t.row, item::equip::kMainhand);
            g.mob_start_using(t.row, t.mind, !main.empty() && main.item() == gen::item::kBow ? 0 : 1);
        }
    }
}

// ---------------------------------------------------------------------------- RangedAttackGoal

// "LivingEntity target = mob.getTarget(); if (target == null || !target.isAlive()) return false; this.target = target"
bool Goals::ranged_can_use(T& t, const Row&, void* state) {
    const u32 target = t.g.target_of(t.row, t.mind);
    if (target == kNone) return false;
    static_cast<RangedState*>(state)->target = t.g.ents_.handle(target);
    return true;
}

// "canUse() || target.isAlive() && !mob.getNavigation().isDone()": the one it was after, while it walks on.
bool Goals::ranged_can_continue(T& t, const Row& row, void* state) {
    if (ranged_can_use(t, row, state)) return true;
    const u64 handle = static_cast<const RangedState*>(state)->target;
    const u32 target = handle ? t.g.ents_.resolve(handle) : kNone;
    return target != kNone && !t.g.dead_or_dying(target) && !t.way().nav.done();
}

void Goals::ranged_stop(T&, const Row&, void* state) {
    RangedState& s = *static_cast<RangedState*>(state);
    s.target = 0;
    s.see_time = 0;
    s.attack_time1 = 0;  // attackTime = -1
}

void Goals::ranged_tick(T& t, const Row& row, void* state) {
    RangedState& s = *static_cast<RangedState*>(state);
    Game& g = t.g;
    const u32 target = s.target ? g.ents_.resolve(s.target) : kNone;
    if (target == kNone) return;
    const double tx = g.ents_.x[target], ty = g.ents_.y[target], tz = g.ents_.z[target];
    const double far = distance_sqr(t.self, tx, ty, tz);
    const bool sees = g.sees(t, target);
    s.see_time = sees ? s.see_time + 1 : 0;
    const float radius = row.f[0];
    if (far > static_cast<double>(radius * radius) || s.see_time < 5)  // attackRadiusSqr
        // "mob.getNavigation().moveTo(target, speedModifier)"
        ai::nav_move_to_entity(t.way(), t.goer(), t.env, block_of(g.ents_, target), row.speed);
    else
        ai::nav_stop(t.way().nav, t.env.pool);
    ai::set_look_at(t.mind, tx, ty + static_cast<double>(g.size_of(target).eyes), tz, 30.0f, 30.0f);
    // attackIntervalMin and attackIntervalMax: the one interval the four-argument constructor is given
    const i32 least = static_cast<i32>(row.n), most = static_cast<i32>(row.n);
    const i32 attack_time = s.attack_time1 - 1 - 1;  // "--attackTime"
    s.attack_time1 = attack_time + 1;
    if (attack_time == 0) {
        if (!sees) return;
        const float dist = static_cast<float>(std::sqrt(far)) / radius;
        const float power = dist < 0.1f ? 0.1f : (dist > 1.0f ? 1.0f : dist);  // Mth.clamp(dist, 0.1f, 1.0f)
        g.perform_ranged_attack(t, target, power);
        if (t.row == kNone) return;
        s.attack_time1 =
            proto::floor_int(static_cast<double>(dist * static_cast<float>(most - least) + static_cast<float>(least))) + 1;
    } else if (attack_time < 0) {
        // Mth.lerp(Math.sqrt(targetDistSqr) / (double)attackRadius, (double)attackIntervalMin, (double)attackIntervalMax)
        const double delta = std::sqrt(far) / static_cast<double>(radius);
        s.attack_time1 =
            proto::floor_int(static_cast<double>(least) + delta * (static_cast<double>(most) - static_cast<double>(least))) + 1;
    }
}

// ---------------------------------------------------------------------------- RestrictSunGoal, FleeSunGoal

// "level.isBrightOutside() && mob.getItemBySlot(HEAD).isEmpty() && GoalUtils.hasGroundPathNavigation(mob)"
bool Goals::restrict_sun_can_use(T& t, const Row&, void*) {
    return t.g.bright_outside() && t.g.equipment(t.row, item::equip::kHead).empty();
}
void Goals::restrict_sun_start(T& t, const Row&, void*) { t.way().nav.avoid_sun = true; }
void Goals::restrict_sun_stop(T& t, const Row&, void*) { t.way().nav.avoid_sun = false; }

bool Goals::flee_sun_can_use(T& t, const Row&, void* state) {
    FleeSunState& s = *static_cast<FleeSunState*>(state);
    Game& g = t.g;
    if (g.target_of(t.row, t.mind) != kNone) return false;
    if (!g.bright_outside()) return false;
    const phys::Body& body = g.movers_[t.slot].body;
    if (!(body.fire_ticks > 0 && !body.fire_immune)) return false;  // isOnFire
    if (!g.sees_sky({floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)})) return false;
    if (!g.equipment(t.row, item::equip::kHead).empty()) return false;
    return set_wanted_pos(t, s);
}

bool Goals::set_wanted_pos(T& t, FleeSunState& s) {
    Game& g = t.g;
    const BlockPos at{floor_i(t.self.x), floor_i(t.self.y), floor_i(t.self.z)};
    // getHidePos: ten tries at a place within ten blocks - three up or down - that the sky is not over and that
    // it likes ("mob.getWalkTargetValue(randomPos) < 0": in the light).
    for (u32 i = 0; i < 10; ++i) {
        const i32 dx = static_cast<i32>(t.next_int(20)) - 10, dy = static_cast<i32>(t.next_int(6)) - 3;
        const i32 dz = static_cast<i32>(t.next_int(20)) - 10;
        const BlockPos pos{at.x + dx, at.y + dy, at.z + dz};
        if (g.sees_sky(pos) || !(walk_value(&t, pos) < 0.0f)) continue;
        s.wanted[0] = static_cast<double>(pos.x) + 0.5, s.wanted[1] = static_cast<double>(pos.y);
        s.wanted[2] = static_cast<double>(pos.z) + 0.5;
        return true;
    }
    return false;
}

bool Goals::flee_sun_can_continue(T& t, const Row&, void*) { return !t.way().nav.done(); }

void Goals::flee_sun_start(T& t, const Row& row, void* state) {
    const FleeSunState& s = *static_cast<const FleeSunState*>(state);
    ai::nav_move_to(t.way(), t.goer(), t.env, s.wanted[0], s.wanted[1], s.wanted[2], 1, row.speed);
}

// ---------------------------------------------------------------------------- MoveTowardsTargetGoal

// canUse: "target = mob.getTarget()"; within "(double)(within * within)" of it, a place drawn towards it -
// "DefaultRandomPos.getPosTowards(mob, 16, 7, target.position(), 1.5707963705062866d)" - is where it goes.
bool Goals::move_towards_can_use(T& t, const Row& row, void* state) {
    MoveTowardsState& s = *static_cast<MoveTowardsState*>(state);
    Game& g = t.g;
    const u32 target = g.target_of(t.row, t.mind);
    s.target = target == kNone ? 0 : g.ents_.handle(target);
    if (target == kNone) return false;
    const double within = static_cast<double>(row.f[0] * row.f[0]);
    const double at[3] = {g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]};
    const double dx = at[0] - t.self.x, dy = at[1] - t.self.y, dz = at[2] - t.self.z;  // target.distanceToSqr(mob)
    if (!(dx * dx + dy * dy + dz * dz <= within)) return false;
    return ai::default_random_pos_towards(pos_ask(t), 16, 7, at, 1.5707963705062866, s.wanted);
}

// canContinueToUse: "!mob.getNavigation().isDone() && target.isAlive() && target.distanceToSqr(mob) < (double)(within *
// within)" - of whom canUse found, whether or not it is still the one it is after.
bool Goals::move_towards_can_continue(T& t, const Row& row, void* state) {
    const MoveTowardsState& s = *static_cast<const MoveTowardsState*>(state);
    Game& g = t.g;
    if (t.way().nav.done()) return false;
    const u32 target = s.target ? g.ents_.resolve(s.target) : kNone;
    if (target == kNone || !g.alive(target)) return false;  // (one that is gone is not alive: isRemoved)
    const double dx = g.ents_.x[target] - t.self.x, dy = g.ents_.y[target] - t.self.y, dz = g.ents_.z[target] - t.self.z;
    return dx * dx + dy * dy + dz * dz < static_cast<double>(row.f[0] * row.f[0]);
}

void Goals::move_towards_start(T& t, const Row& row, void* state) {  // "getNavigation().moveTo(wantedX, wantedY, wantedZ, speed)"
    const MoveTowardsState& s = *static_cast<const MoveTowardsState*>(state);
    ai::nav_move_to(t.way(), t.goer(), t.env, s.wanted[0], s.wanted[1], s.wanted[2], 1, row.speed);
}

void Goals::move_towards_stop(T&, const Row&, void* state) { static_cast<MoveTowardsState*>(state)->target = 0; }

}  // namespace server
