// SPDX-License-Identifier: GPL-3.0-or-later
// Whom a mob is after: the goals of its target selector (net.minecraft.world.entity.ai.goal.target, 26.3),
// each read from the jar:
//   TargetGoal                        what all of them are: a target is kept while it may be attacked, is within
//                                     the follow range and - of one that must be seen - has not been out of sight
//                                     for too long
//   NearestAttackableTargetGoal       now and then it looks for the nearest of a class it may attack
//   HurtByTargetGoal                  what hurt it is its target - and that of its kind about it, where its
//                                     class says so (setAlertOthers)
//   Spider.SpiderTargetGoal           a NearestAttackableTargetGoal that looks only in the dark
//   Vindicator.VindicatorJohnnyAttackGoal   one of whatever lives, with every look (mob_vindicator.cpp)
//   PolarBear.PolarBearHurtByTargetGoal, PolarBearAttackPlayersGoal   a polar bear's (mob_polar_bear.cpp); the second
//                                     looks half as far as its mob's follow range, and keeps a target as far
// docs/conventions/mob-ai.md has the rules: a draw is made in the form vanilla makes it and as often.
//
// What is NOT here: TargetGoal.mustReach (canReach: a path to the target must end beside it) - only TargetGoal.canAttack
// asks it, which of the goals ported here only HurtByTargetGoal.canUse calls (OwnerHurtByTargetGoal.canUse and
// OwnerHurtTargetGoal.canUse do too), and no HurtByTargetGoal is made with it (a polar bear's two
// NearestAttackableTargetGoals are: they never ask).
#include <cmath>

#include "server/mobs/goals.hpp"

namespace server {

using namespace proto;
namespace attr = entity::attr;

namespace {

constexpr u32 kNone = entity::kNone;

constexpr u8 kAxisOfFace[] = {1, 1, 2, 2, 0, 0};  // Direction.getAxis: down and up, north and south, west and east

// TargetGoal.getFollowDistance: FOLLOW_RANGE - of PolarBearAttackPlayersGoal "super.getFollowDistance() * 0.5", of
// LlamaAttackWolfGoal "* 0.25".
ALWAYS_INLINE double follow_distance(double range, u32 kind) {
    if (UNLIKELY(kind == mobs::kGoalPolarBearAttackPlayers)) return range * 0.5;
    if (UNLIKELY(kind == mobs::kGoalLlamaAttackWolf)) return range * 0.25;
    return range;
}

}  // namespace

const u16 Goals::kTargetState = sizeof(TargetState);

// ---------------------------------------------------------------------------- TargetGoal

bool Goals::target_can_continue(T& t, const Row& row, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    u32 target = g.target_of(t.row, t.mind);
    if (target == kNone) target = s.target_mob ? g.ents_.resolve(s.target_mob) : kNone;
    if (target == kNone) return false;
    if (!g.can_attack(t.row, target)) return false;
    if (UNLIKELY(g.same_team(t.row, target))) return false;  // "mobTeam != null && target.getTeam() == mobTeam"
    const double within = follow_distance(g.ents_.attrs.value(t.slot, attr::kFollowRange), row.kind);
    if (distance_sqr(t.self, g.ents_.x[target], g.ents_.y[target], g.ents_.z[target]) > within * within) return false;
    if (row.opts & mobs::kOptMustSee) {
        // unseenMemoryTicks: sixty - three hundred of a HurtByTargetGoal, from its first start on, and of a goal that was told so
        // as it was made (setUnseenMemoryTicks: an evoker's, an illusioner's).
        const i32 memory = (row.opts & mobs::kOptLongMemory) || row.kind == mobs::kGoalHurtByTarget ||
                                   row.kind == mobs::kGoalPolarBearHurtByTarget || row.kind == mobs::kGoalLlamaHurtByTarget ||
                                   row.kind == mobs::kGoalBeeHurtByOther || row.kind == mobs::kGoalPandaHurtByTarget
                               ? 300
                               : 60;
        if (g.sees(t, target))
            s.unseen_ticks = 0;
        else if (++s.unseen_ticks > ai::reduced_tick_delay(memory))
            return false;
    }
    g.set_target(t.row, t.mind, target);
    return true;
}

void Goals::target_stop(T& t, const Row&, void* state) {
    t.g.set_target(t.row, t.mind, kNone);
    static_cast<TargetState*>(state)->target_mob = 0;
}

// ---------------------------------------------------------------------------- NearestAttackableTargetGoal

// TargetingConditions.selector, of whom a NearestAttackableTargetGoal's row names one that asks more than a type: kSelectAngryAt
// - a zombified piglin's "this::isAngryAt": only whom it is angry at (NeutralMob.isAngryAt) -, kSelectBabyOnLand -
// Turtle.BABY_ON_LAND_SELECTOR: "e.isBaby() && !e.isInWater()".
bool named_select(const Game::MobTick& t, u32 select, u32 who) {
    static constexpr bool (*kNamed[])(const Game::MobTick&, u32) = {
#define MOBS_SELECTOR(word) kSelectFn##word,
        MOBS_SELECTORS(MOBS_SELECTOR)
#undef MOBS_SELECTOR
            nullptr};
    return kNamed[select - 1](t, who);
}

bool Goals::target_selected(const T& t, const Row& row, u32 other) {
    Game& g = t.g;
    if (UNLIKELY(row.select != 0) && !named_select(t, row.select, other)) return false;
    if (row.opts & mobs::kSelectAngryAt) return g.angry_at(t.row, t.mind, other);
    if (row.opts & mobs::kSelectBabyOnLand) {
        const entity::Cold* c = g.ents_.cold(other);
        return c && c->age < 0 && !g.in_water(other);
    }
    return true;
}

bool Goals::nearest_target_can_use(T& t, const Row& row, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    // "randomInterval = reducedTickDelay(randomInterval)": one look of its selector's in half the row's number (in five
    // of a goal made with ten, in ten of a polar bear's of players, made with twenty).
    const i32 interval = ai::reduced_tick_delay(row.n);
    if (interval > 0 && t.next_int(static_cast<u32>(interval)) != 0) return false;
    // findTarget: "TargetingConditions.forCombat().range(getFollowDistance()).selector(selector)" - in sight, whether
    // or not the goal must go on seeing it.
    Game::Targeting how;
    how.combat = true;
    how.range = follow_distance(g.ents_.attrs.value(t.slot, attr::kFollowRange), row.kind);
    u32 found;
    if (row.opts & mobs::kOptPlayers) {
        found =
            g.nearest_player(t, how, t.self.x, t.self.eye_y(), t.self.z, [&](u32 who) { return target_selected(t, row, who); });
    } else {
        // "getEntitiesOfClass(targetType, getTargetSearchArea(getFollowDistance()), e -> true)": its box, wider by the
        // follow range every way.
        world::Aabb area = world::entity_box(t.self.x, t.self.y, t.self.z, t.self.width, t.self.height);
        for (u32 a = 0; a < 3; ++a) {
            // (ShulkerDefenseAttackGoal's: "inflate(4.0, followDistance, followDistance)", four along the axis of the face it
            // sits on)
            const bool flat = UNLIKELY(row.kind == mobs::kGoalShulkerDefenseAttack) && a == kAxisOfFace[g.ents_.attach(t.row)];
            const double wider = flat ? 4.0 : how.range;
            area.min[a] -= wider, area.max[a] += wider;
        }
        // kSelectGrown - a polar bear's of a fox: "!this.isBaby()", of the mob itself, the same for every one it asks of.
        if (UNLIKELY(row.opts & mobs::kSelectGrown) && g.age_of(t.row) < 0) {
            s.target = 0;
            return false;
        }
        if (UNLIKELY(row.opts & mobs::kOptLiving)) {
            // LivingEntity.class, and "target.attackable()": all of them but an armor stand (ArmorStand.attackable).
            found = g.nearest_where(
                t, [](u32 type) { return entity_type::kInfo[type].living && type != entity_type::kArmorStand; }, area, how,
                t.self.x, t.self.eye_y(), t.self.z, [&](u32 who) { return target_selected(t, row, who); });
        } else {
            found = g.nearest_of(t, {mobs::kTypes + row.types, row.type_count}, area, how, t.self.x, t.self.eye_y(), t.self.z,
                                 [&](u32 other) { return target_selected(t, row, other); });
        }
    }
    s.target = found == kNone ? 0 : g.ents_.handle(found);
    return found != kNone;
}

void Goals::nearest_target_start(T& t, const Row&, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    t.g.set_target(t.row, t.mind, s.target ? t.g.ents_.resolve(s.target) : kNone);
    s.unseen_ticks = 0;  // TargetGoal.start
}

// Spider.SpiderTargetGoal.canUse: "if (mob.getLightLevelDependentMagicValue() >= 0.5f) return false" - by day it is
// after nobody it was not after already.
bool Goals::spider_target_can_use(T& t, const Row& row, void* state) {
    if (t.g.brightness_of(t.row) >= 0.5f) return false;
    return nearest_target_can_use(t, row, state);
}

// ---------------------------------------------------------------------------- HurtByTargetGoal

bool Goals::hurt_by_can_use(T& t, const Row& row, void* state) {
    const TargetState& s = *static_cast<const TargetState*>(state);
    Game& g = t.g;
    const i32 timestamp = g.movers_[t.slot].vitals.by_mob_tick;  // getLastHurtByMobTimestamp
    if (timestamp == s.timestamp) return false;                  // (asked first: whoever it is, it has been answered)
    const u32 by = g.last_hurt_by_mob(t.row);
    if (by == kNone) return false;
    // "lastHurtByMob.is(EntityTypes.PLAYER) && getGameRules().get(UNIVERSAL_ANGER)": ResetUniversalAngerTargetGoal's to answer.
    if (UNLIKELY(g.universal_anger_) && by < g.players_.size()) return false;
    // toIgnoreDamage: "if (ignore.isAssignableFrom(
    // lastHurtByMob.getClass())) return false" - a shulker's is its own class (the row's first float).
    if (UNLIKELY(row.f[0] != 0.0f) && g.ents_.type[by] == g.ents_.type[t.row]) return false;
    // ...and a vindicator's is Raider's: whoever is of that class (kOptIgnoreRaiders).
    if (UNLIKELY(row.opts & mobs::kOptIgnoreRaiders) && listed(mobs::kRaiders, g.ents_.type[by])) return false;
    // ...and of a family's own what its selector says (a dolphin's: Guardian.class).
    if (UNLIKELY(row.select != 0) && !named_select(t, row.select, by)) return false;
    // "canAttack(lastHurtByMob, HURT_BY_TARGETING)": forCombat().ignoreLineOfSight().ignoreInvisibilityTesting().
    Game::Targeting how;
    how.combat = true, how.line_of_sight = false, how.test_invisible = false;
    // (...and "this.mob.isWithinHome(target.blockPosition())".)
    return g.can_target(t, by, how) &&
           t.self.within_home({floor_int(g.ents_.x[by]), floor_int(g.ents_.y[by]), floor_int(g.ents_.z[by])});
}

void Goals::hurt_by_start(T& t, const Row& row, void* state) {
    TargetState& s = *static_cast<TargetState*>(state);
    Game& g = t.g;
    const u32 by = g.last_hurt_by_mob(t.row);
    g.set_target(t.row, t.mind, by);
    const u32 target = g.target_of(t.row, t.mind);
    s.target_mob = target == kNone ? 0 : g.ents_.handle(target);  // "targetMob = mob.getTarget()"
    s.timestamp = g.movers_[t.slot].vitals.by_mob_tick;
    if ((row.opts & mobs::kOptAlert) && by != kNone)
        g.alert_others(t, {mobs::kTypes + row.types, row.type_count}, by);  // alertOthers (the setAlertOthers it was made with)
    s.unseen_ticks = 0;                                                     // TargetGoal.start
}

// HurtByTargetGoal.alertOthers - and ZombifiedPiglin.alertOthers, which is the same walk: whoever of `types` is about -
// within the follow range, ten blocks up and down - and is not this one, has no target yet and is no ally of `whom`
// ("!other.isAlliedTo(mob.getLastHurtByMob())": by its team, or by whose it is), is after `whom` too ("other.setTarget(...)":
// its class's setTarget). `grown_only`: a polar bear's alertOther, "!other.isBaby()" - a cub is not called; `only`: another
// class's alertOther (a panda's: "panda.isAggressive()"). Of what may be tame: only who is of the same owner
// ("tamableAnimal.getOwner() != ((TamableAnimal) other).getOwner()": HurtByTargetGoal's; ZombifiedPiglin's walk has no such test,
// and none is tame).
void Game::alert_others(MobTick& t, std::span<const unsigned short> types, u32 whom, bool grown_only,
                        bool (*only)(const Game& g, u32 other)) {
    if (count_of_types(types) <= 1) return;
    const double within = ents_.attrs.value(t.slot, attr::kFollowRange);
    // "AABB.unitCubeFromLowerCorner(mob.position()).inflate(within, 10.0, within)"
    const world::Aabb area{{t.self.x - within, t.self.y - 10.0, t.self.z - within},
                           {t.self.x + 1.0 + within, t.self.y + 1.0 + 10.0, t.self.z + 1.0 + within}};
    const double reach = static_cast<double>(push_half_width_);
    const bool tamable = (t.type.classes & mobs::kClassTamableAnimal) != 0;
    push_grid_.for_each(push_cell_of(area.min[0] - reach), push_cell_of(area.min[2] - reach), push_cell_of(area.max[0] + reach),
                        push_cell_of(area.max[2] + reach), [&](u32 slot) {
                            if (slot == t.slot) return;
                            const u32 other = ents_.by_slot(slot);
                            ai::Mind* mind = mind_of(slot);
                            if (other == kNone || !mind) return;  // (what does not think is after nobody)
                            bool of = false;
                            for (const unsigned short type : types) of |= type == ents_.type[other];
                            if (!of || !world::intersects(area, box_of(other))) return;
                            if (target_of(other, *mind) != kNone) return;
                            if (grown_only && age_of(other) < 0) return;
                            if (only && !only(*this, other)) return;
                            if (UNLIKELY(tamable) && !same_owner(t.row, other)) return;
                            if (UNLIKELY(allied(other, whom))) return;
                            set_target(other, *mind, whom);
                        });
}

}  // namespace server
