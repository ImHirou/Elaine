// SPDX-License-Identifier: GPL-3.0-or-later
// The behaviours of a Brain that fight (net.minecraft.world.entity.ai.behavior, 26.3), each read from the jar -
// one-shots all of them, asked again every tick their activity is the active one:
//   StartAttacking                                       whom its class finds, it is after (ATTACK_TARGET)
//   SetWalkTargetFromAttackTargetIfTargetOutOfReach      it walks to them, until it can reach them
//   MeleeAttack                                          ...and hits, and cools down
//   StopAttackingIfTargetInvalid                         one it may not attack, cannot get to, or that is dead, it lets be
// Whom a class finds is a finder the generator names (gen::mobs::kFinder*: the class's own lambda). The blow is
// Mob.doHurtTarget - Game::mob_attack, where a class's own is too.
#include <algorithm>

#include "server/mobs/behaviors.hpp"

namespace server {

using namespace proto;

namespace {

constexpr u32 kNone = entity::kNone;

}  // namespace

// The one it is after (ATTACK_TARGET), where that is still somebody. kNone: gone.
u32 Behaviors::attack_target(T& t) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAttackTarget);
    return m ? t.g.ents_.resolve(m->v.entity) : kNone;
}

// Its trigger: "targetFinderFunction.get(level, body)" - none: no; "body.canAttack(target)" - no: no; else it is
// after them, and since when it could not reach where it walks is forgotten.
bool Behaviors::start_attacking_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    u32 target = kNone;
    switch (row.n[0]) {
        case mobs::kFinderZoglin:
            // Zoglin.findNearestValidAttackTarget: the nearest it sees that is no zoglin and no creeper, and that it
            // may attack (Sensor.isEntityAttackable).
            target = visible_closest(t, [&](u32 who) {
                const u32 type = g.ents_.type[who];
                return type != gen::entity_type::kZoglin && type != gen::entity_type::kCreeper && attackable(t, who);
            });
            break;
        case mobs::kFinderHoglin:
            // HoglinAi.findNearestValidAttackTarget: nobody while it is passive or breeds, else the nearest player it may
            // attack, as its sensor last found them (NEAREST_VISIBLE_ATTACKABLE_PLAYER).
            if (ai::has_memory(*t.brain, *t.def, mobs::kMemoryPacified) ||
                ai::has_memory(*t.brain, *t.def, mobs::kMemoryBreedTarget))
                break;
            if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleAttackablePlayer))
                target = g.ents_.resolve(m->v.entity);
            break;
        case mobs::kFinderFrog:
            // FrogAi: "canAttack(body)" - "!BehaviorUtils.isBreeding(body)" - and its NEAREST_ATTACKABLE (its sensor's).
            if (ai::has_memory(*t.brain, *t.def, mobs::kMemoryBreedTarget)) return false;
            if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestAttackable))
                target = g.ents_.resolve(m->v.entity);
            break;
        case mobs::kFinderCreaking:
            // CreakingAi.initIdleActivity's two lambdas: "mob.isActive()" - and its NEAREST_VISIBLE_ATTACKABLE_PLAYER.
            if (!g.ents_.creaking(t.row, entity::creaking::kActive)) return false;
            if (const ai::Memory* m = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleAttackablePlayer))
                target = g.ents_.resolve(m->v.entity);
            break;
        default:
            if (row.n[0] >= mobs::kFirstNamedFinder) target = named_finder(t, row.n[0]);
            break;
    }
    if (target == kNone || !g.can_attack(t.row, target)) return false;
    ai::set_entity(*t.brain, *t.def, mobs::kMemoryAttackTarget, g.ents_.handle(target));
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryCantReachWalkTargetSince);
    return true;
}

// Its trigger: one it sees and that is within its reach (BehaviorUtils.isWithinAttackRange, a block short of what it shoots
// with: PROJECTILE_ATTACK_RANGE_BUFFER) is not walked to any more; another is looked at, and walked to.
bool Behaviors::walk_to_attack_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    const u32 target = attack_target(t);
    // (Gone, and not yet let be - that is asked behind this: it walks on to where it last knew them, as vanilla's
    // does to where what it still holds last was.)
    if (target == kNone) return true;
    if (visible_contains(t, target) && g.within_attack_range(t, target, 1)) {
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    } else {
        set_look_target(t, entity_tracker(g, target, true));
        set_walk_target(t, entity_tracker(g, target, false), row.f[0], 0);
    }
    return true;
}

// Its trigger: within its reach of one it sees, it looks at them and hits ("body.swingForAttack(MAIN_HAND);
// body.doHurtTarget(level, target)"), and does not hit again for its cooldown.
bool Behaviors::melee_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    const u32 target = attack_target(t);
    if (target == kNone) return false;
    // isHoldingUsableNonMeleeWeapon: "body.isHolding(body::canUseNonMeleeWeapon)"
    if (g.can_use_non_melee(t.row, g.equipment(t.row, item::equip::kMainhand)) ||
        g.can_use_non_melee(t.row, g.equipment(t.row, item::equip::kOffhand)))
        return false;
    if (!g.within_melee_range(t, target) || !visible_contains(t, target)) return false;
    set_look_target(t, entity_tracker(g, target, true));
    g.mob_swing(t.row);
    g.mob_attack(t, target);
    if (UNLIKELY(t.row == kNone)) return true;
    ai::set_flag(*t.brain, *t.def, mobs::kMemoryAttackCoolingDown, true, row.n[0]);
    return true;
}

// Its trigger: "if (!body.canAttack(target) || isTiredOfTryingToReachTarget || !target.isAlive() || target.level()
// != body.level() || stopAttackingWhen.test(level, target)) attackTarget.erase()" - tired: it could not reach where it walks for
// more than two hundred ticks. When a class lets one be besides is a word of the row (gen::mobs::kStop*).
bool Behaviors::stop_attacking_trigger(T& t, const Row& row, void*) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const u32 target = attack_target(t);
    const ai::Memory* since = ai::memory_of(b, d, mobs::kMemoryCantReachWalkTargetSince);
    const bool tired = since && t.env.game_time - since->v.time > 200;
    // CreakingAi.isAttackTargetStillValid: a player who is one of those it sees and may attack, as its sensor last found
    // them. (...and "creaking.canAttack(target)", which is asked below of any.)
    const auto out_of_reach = [&] {
        if (target >= g.players_.size()) return true;
        const ai::Memory* seen = ai::memory_of(b, d, mobs::kMemoryNearestVisibleAttackablePlayers);
        if (!seen) return true;
        const u64* const items = seen->v.list.items;
        return std::find(items, items + seen->v.list.count, g.ents_.handle(target)) == items + seen->v.list.count;
    };
    if (target == kNone || !g.can_attack(t.row, target) || tired || !(g.health(target) > 0.0f) ||
        (UNLIKELY(row.n[0] == mobs::kStopCreaking) && out_of_reach()) ||
        (UNLIKELY(row.n[0] >= mobs::kFirstNamedStop) && named_stop(t, row.n[0], target)))
        ai::erase_memory(b, d, mobs::kMemoryAttackTarget);
    return true;
}

}  // namespace server
