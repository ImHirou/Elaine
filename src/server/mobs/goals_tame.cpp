// SPDX-License-Identifier: GPL-3.0-or-later
// The goals of what is tame (net.minecraft.world.entity.ai.goal and TamableAnimal, 26.3), each read from the jar:
//   SitWhenOrderedToGoal      told to, it sits - and so does one whose owner is not there
//   FollowOwnerGoal           it goes after its owner, and is there at once from twelve blocks off
//   OwnerHurtByTargetGoal     what hurt its owner is its target
//   OwnerHurtTargetGoal       ...and whom its owner hurt
//   NonTameRandomTargetGoal   a NearestAttackableTargetGoal of what is nobody's (goals_target.cpp has the search)
//   TamableAnimal.TamableAnimalPanicGoal   a PanicGoal (goals_idle.cpp) that does not lose its owner
// docs/conventions/taming.md has the rules; whose it is and how it gets to them is tame.cpp's.
#include "server/mobs/goals.hpp"

#include "ai/control.hpp"

#include PROTO_GEN_DAMAGE_HPP

namespace server {

using namespace proto;

namespace {

constexpr u32 kNone = entity::kNone;

struct FollowOwnerState {
    u64 owner;     // owner: an entity handle
    double at[4];  // where that one was when it was last here, and its eyes: a path to one who has just gone is walked to its end
    i32 time_to_recalc;  // timeToRecalcPath
};

// Entity.distanceToSqr(entity)
ALWAYS_INLINE double distance_sqr(const ai::Self& self, const double at[3]) {
    const double dx = self.x - at[0], dy = self.y - at[1], dz = self.z - at[2];
    return dx * dx + dy * dy + dz * dz;
}

}  // namespace

const u16 Goals::kFollowOwnerState = sizeof(FollowOwnerState);

// ---------------------------------------------------------------------------- SitWhenOrderedToGoal

// canUse: one that is told to, or is somebody's, on the ground and out of the water - "owner == null || owner.level() !=
// mob.level()": whoever has its owner nowhere near sits down by itself -; one whose owner is within twelve blocks and has been
// hurt by somebody does not, else it does as it is told.
bool Goals::sit_can_use(T& t, const Row&, void*) {
    Game& g = t.g;
    const bool told = g.told_to_sit(t.row);
    if (!told && LIKELY(!g.is_tame(t.row))) return false;
    if (t.self.in_water || !t.self.on_ground) return false;
    const u32 owner = g.owner_of(t.row);
    if (owner == kNone) return true;
    const double at[3] = {g.ents_.x[owner], g.ents_.y[owner], g.ents_.z[owner]};
    if (distance_sqr(t.self, at) < 144.0 && g.last_hurt_by_mob(owner) != kNone) return false;
    return told;
}

// "mob.isOrderedToSit()". One that nobody told, whose owner is not there, stops with every look in vanilla and starts again in
// the same: its flag goes down and up, and whoever sees it is told what it was, ten times a second. Here it goes on where it
// would start again, and nobody is told anything.
bool Goals::sit_can_continue(T& t, const Row& row, void* state) { return t.g.told_to_sit(t.row) || sit_can_use(t, row, state); }

void Goals::sit_start(T& t, const Row&, void*) {
    ai::nav_stop(t.way().nav, t.env.pool);
    t.g.set_sits(t.row, true);
}

void Goals::sit_stop(T& t, const Row&, void*) { t.g.set_sits(t.row, false); }

// ---------------------------------------------------------------------------- FollowOwnerGoal

// Where the one it follows is and how high its eyes are - or were, of one who has left since: `at` stays as it is.
void Goals::place_of(T& t, u64 who, double at[4]) {
    const Game& g = t.g;
    const u32 row = g.in_level(g.ents_.resolve(who));
    if (row == kNone) return;
    at[0] = g.ents_.x[row], at[1] = g.ents_.y[row], at[2] = g.ents_.z[row];
    at[3] = row < g.players_.size() ? g.eye_y(row) : at[1] + static_cast<double>(g.size_of(row).eyes);
}

// (`navigation` is the mob's own - "tamable.getNavigation()" as the goal was made -, whoever it sits on.)
bool Goals::follow_owner_can_use(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const u32 owner = g.owner_of(t.row);
    if (LIKELY(owner == kNone) || g.kept_from_owner(t.row)) return false;
    FollowOwnerState& s = *static_cast<FollowOwnerState*>(state);
    const u64 who = g.ents_.handle(owner);
    double at[4];
    place_of(t, who, at);
    if (distance_sqr(t.self, at) < static_cast<double>(row.f[0] * row.f[0])) return false;
    s.owner = who;
    std::copy_n(at, 4, s.at);
    return true;
}

bool Goals::follow_owner_can_continue(T& t, const Row& row, void* state) {
    if (t.mind.nav.done() || t.g.kept_from_owner(t.row)) return false;
    FollowOwnerState& s = *static_cast<FollowOwnerState*>(state);
    place_of(t, s.owner, s.at);
    return distance_sqr(t.self, s.at) > static_cast<double>(row.f[1] * row.f[1]);
}

// Game::malus_of goes by the flag; what the rest of this thought goes by is what it was made with, and is set with it. (Unless
// that is another's: of who sits on a strider.)
void Goals::wade(T& t, bool freely) {
    const float* const was = t.g.malus_of(t.row, &t.mind);
    own<TamableOwn>(t.mind, mobs::kClassTamableAnimal).water_free = freely;
    if (t.self.malus == was) t.self.malus = t.g.malus_of(t.row, &t.mind);
}

void Goals::follow_owner_start(T& t, const Row&, void* state) {
    static_cast<FollowOwnerState*>(state)->time_to_recalc = 0;
    wade(t, true);  // "oldWaterCost = getPathfindingMalus(WATER); setPathfindingMalus(WATER, 0.0f)"
}

void Goals::follow_owner_stop(T& t, const Row&, void* state) {
    static_cast<FollowOwnerState*>(state)->owner = 0;
    ai::nav_stop(t.mind.nav, t.env.pool);
    wade(t, false);  // "setPathfindingMalus(WATER, oldWaterCost)"
}

void Goals::follow_owner_tick(T& t, const Row& row, void* state) {
    FollowOwnerState& s = *static_cast<FollowOwnerState*>(state);
    Game& g = t.g;
    place_of(t, s.owner, s.at);
    const bool far = g.far_from_owner(t.row);
    // "getLookControl().setLookAt(owner, 10.0f, (float) getMaxHeadXRot())"
    if (!far) ai::set_look_at(t.mind, s.at[0], s.at[3], s.at[2], 10.0f, static_cast<float>(t.self.max_head_x));
    if (--s.time_to_recalc > 0) return;
    s.time_to_recalc = ai::adjusted_tick_delay(10, (row.bits & mobs::kRowEveryTick) != 0);
    if (far)
        g.teleport_to_owner(t);
    else  // "navigation.moveTo(owner, speedModifier)"
        ai::nav_move_to_entity(t.mind, t.self, t.env, {floor_int(s.at[0]), floor_int(s.at[1]), floor_int(s.at[2])}, row.speed);
}

// ---------------------------------------------------------------------------- whom its owner is at

// "canAttack(target, TargetingConditions.DEFAULT) && tameAnimal.wantsToAttack(target, owner)"
bool Goals::may_defend_owner(T& t, u32 target, u32 owner) {
    return may_attack(t, target) && t.g.wants_to_attack(t.row, target, owner);
}

// TargetGoal.canAttack(target, TargetingConditions.DEFAULT): that is forCombat(), however far, in sight; and within its home. (Of
// a goal that asks for no way to it, "mustReach": none that asks this does.)
bool Goals::may_attack(T& t, u32 target) {
    Game& g = t.g;
    if (target == kNone) return false;
    Game::Targeting how;
    how.combat = true;
    if (!g.can_target(t, target, how)) return false;
    const BlockPos at{floor_int(g.ents_.x[target]), floor_int(g.ents_.y[target]), floor_int(g.ents_.z[target])};
    return t.self.within_home(at);
}

// "if (!isTame() || isOrderedToSit()) return false; owner = getOwner(); if (owner == null) return false" - then what hurt its
// owner within a hundred ticks, unless that is of a kind no wolf minds (#no_wolf_retaliation), and who did: another hit than the
// one it answered last. (Which one that is is asked first: it is so in nearly every look.)
bool Goals::owner_hurt_by_can_use(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    if (LIKELY(!g.is_tame(t.row)) || g.told_to_sit(t.row)) return false;
    const u32 owner = g.owner_of(t.row);
    if (owner == kNone || g.vitals_of(owner).by_mob_tick == s.timestamp) return false;
    const gen::damage::Type* by_what = g.last_damage(owner, 100);
    if (!by_what || (by_what->tags & gen::damage::kTagNoWolfRetaliation)) return false;
    const u32 by = g.last_hurt_by_mob(owner);
    s.target = by == kNone ? 0 : g.ents_.handle(by);  // ownerLastHurtBy
    return may_defend_owner(t, by, owner);
}

void Goals::owner_hurt_by_start(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    g.set_target(t.row, t.mind, s.target ? g.ents_.resolve(s.target) : kNone);
    if (const u32 owner = g.owner_of(t.row); owner != kNone) s.timestamp = g.vitals_of(owner).by_mob_tick;
    s.unseen_ticks = 0;  // TargetGoal.start
}

// ...and whom its owner hurt last: another blow than the one it answered last.
bool Goals::owner_hurt_can_use(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    if (LIKELY(!g.is_tame(t.row)) || g.told_to_sit(t.row)) return false;
    const u32 owner = g.owner_of(t.row);
    if (owner == kNone || g.last_hurt_mob_tick(owner) == s.timestamp) return false;
    const u32 hurt = g.last_hurt_mob(owner);
    s.target = hurt == kNone ? 0 : g.ents_.handle(hurt);  // ownerLastHurt
    return may_defend_owner(t, hurt, owner);
}

void Goals::owner_hurt_start(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    g.set_target(t.row, t.mind, s.target ? g.ents_.resolve(s.target) : kNone);
    if (const u32 owner = g.owner_of(t.row); owner != kNone) s.timestamp = g.last_hurt_mob_tick(owner);
    s.unseen_ticks = 0;
}

// ---------------------------------------------------------------------------- NonTameRandomTargetGoal

bool Goals::non_tame_can_use(T& t, const Row& row, void* state) {
    return !t.g.is_tame(t.row) && nearest_target_can_use(t, row, state);
}

// "targetConditions.test(getServerLevel(mob), mob, target)", and nothing of TargetGoal's: whom it found is its target for as long
// as it might be found again - in sight, within its follow range -, tame by now or not.
bool Goals::non_tame_can_continue(T& t, const Row& row, void* state) {
    Game& g = t.g;
    const TargetState& s = *static_cast<const TargetState*>(state);
    const u32 target = s.target ? g.ents_.resolve(s.target) : kNone;
    if (target == kNone || !target_selected(t, row, target)) return false;
    Game::Targeting how;
    how.combat = true;
    how.range = g.ents_.attrs.value(t.slot, entity::attr::kFollowRange);
    return g.can_target(t, target, how);
}

// ---------------------------------------------------------------------------- TamableAnimal.TamableAnimalPanicGoal

// "if (!unableToMoveToOwner() && shouldTryTeleportToOwner()) tryToTeleportToOwner(); super.tick()"
void Goals::tame_panic_tick(T& t, const Row&, void*) {
    Game& g = t.g;
    if (LIKELY(!g.is_tame(t.row)) && !g.owner_ref(t.row).some) return;
    if (!g.kept_from_owner(t.row) && g.far_from_owner(t.row)) g.teleport_to_owner(t);
}

}  // namespace server
