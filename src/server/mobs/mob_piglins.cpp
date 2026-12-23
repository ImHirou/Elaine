// SPDX-License-Identifier: GPL-3.0-or-later
// The piglin and the piglin brute (net.minecraft.world.entity.monster.piglin: AbstractPiglin, Piglin, PiglinBrute, PiglinAi,
// PiglinBruteAi, 26.3). Their brains' rows are tools/mcgen/mobs/piglins.py's; the behaviours nobody else has and their two
// sensors are behaviors_piglins.cpp; what they do with a crossbow and with a spear is behaviors_weapons.cpp's. What is their
// classes' own is here, each function named for the method it follows:
//   PiglinAi     updateActivity, getSoundForActivity; setAngerTarget and who else is told of it (broadcastAngerTarget,
//                broadcastUniversalAnger, maybeRetaliate), broadcastRetreat, wasHurtBy, angerNearbyPiglins; pickUpItem,
//                wantsToPickup, holdInOffhand, admireGoldItem, stopHoldingOffHandItem - which is where it barters -,
//                putInInventory, throwItems, cancelAdmiring, mobInteract; findNearestValidAttackTarget, and what its rows ask
//   PiglinBruteAi  updateActivity, maybePlayActivitySound, wasHurtBy, initMemories, findNearestValidAttackTarget
//   AbstractPiglin, Piglin, PiglinBrute   what they are made as and hold, setBaby, their tags, hurtServer, mobInteract, what they
//                pick up and would rather hold, dropCustomDeathLoot; customServerAiStep, isConverting, finishConversion: fifteen
//                seconds outside the nether, and it is a zombified piglin
//
// A piglin holds what it admires in its off hand - six seconds of it - and what it keeps of that goes into eight slots nobody
// sees. A gold ingot it gives something for: to whom it sees, or anywhere.
//
// What is NOT here:
//   * PiglinArmPose, and that one shakes while it converts: its client works both out of what it is shown (Piglin.getArmPose:
//     that it dances, draws its crossbow, is aggressive, what is in its hands; the renderer: that it is not immune, and where it
//     is);
//   * a predicate on an entity's slots, which knows hands and what is worn (/item reaches its eight, from 300 on: `slots`);
//   * the world's own sequence for what it gives (the table's "random_sequence": what the first, the second ingot of a world
//   gives goes
//     by its seed): Game::mob_loot draws all that a mob gives by the game's source. The odds are the same;
//   * the advancements (THROWN_ITEM_PICKED_UP_BY_ENTITY, "distract_piglin" and its like).
#include "server/mobs/piglin_ai.hpp"

#include <algorithm>
#include <utility>

#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "base/among.hpp"
#include "item/codec.hpp"
#include "item/combat.hpp"
#include "item/container.hpp"
#include "nbt/nbt.hpp"
#include "server/dimensions.hpp"
#include "server/items/loot.hpp"
#include "server/mobs/pickup.hpp"
#include "server/mobs/piglins.hpp"
#include "server/save/tag_values.hpp"

#include PROTO_GEN_EFFECTS_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace attr = entity::attr;
namespace cold = entity::cold;
namespace ed = proto::gen::entity_data;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;
namespace it = proto::gen::item;
namespace of = mobs::piglins;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kConversionTime = 300;                       // AbstractPiglin.CONVERSION_TIME
constexpr i64 kAngerDuration = 600;                        // PiglinAi.ANGER_DURATION, and the brute's
constexpr i64 kAdmireDuration = 119;                       // ...ADMIRE_DURATION
constexpr i64 kEatCooldown = 200;                          // ...EAT_COOLDOWN
constexpr i64 kHitByPlayerTimeout = 400;                   // ...HIT_BY_PLAYER_MEMORY_TIMEOUT
constexpr i64 kBabyFleesFor = 100;                         // ...BABY_FLEE_DURATION_AFTER_GETTING_HIT
constexpr i32 kRetreatDuration[2] = {100, 400};            // ...RETREAT_DURATION: (5, 20)
constexpr double kPlayerAngerRange = 16.0;                 // ...PLAYER_ANGER_RANGE
constexpr double kDistanceFromZombified = 6.0;             // ...DESIRED_DISTANCE_FROM_ZOMBIFIED
constexpr double kDistanceWhenAvoiding = 12.0;             // ...DESIRED_DISTANCE_FROM_ENTITY_WHEN_AVOIDING
constexpr float kCrossbowPower = 1.6f;                     // Piglin.performRangedAttack
constexpr double kAngrySoundLikelihood = 0.0125;           // PiglinBruteAi.ACTIVITY_SOUND_LIKELIHOOD_PER_TICK
constexpr std::string_view kBabySpeed = "minecraft:baby";  // Piglin.SPEED_MODIFIER_BABY_ID

ALWAYS_INLINE PiglinOwn& state(ai::Mind& m) { return own<PiglinOwn>(m, mobs::kClassPiglin); }
ALWAYS_INLINE const PiglinOwn& state(const ai::Mind& m) { return own<PiglinOwn>(m, mobs::kClassPiglin); }
ALWAYS_INLINE AbstractPiglinOwn& any_state(ai::Mind& m) { return own<AbstractPiglinOwn>(m, mobs::kClassAbstractPiglin); }
ALWAYS_INLINE const AbstractPiglinOwn& any_state(const ai::Mind& m) {
    return own<AbstractPiglinOwn>(m, mobs::kClassAbstractPiglin);
}

bool loved(const ItemStack& s) { return !s.empty() && base::among(of::kLoved, s.item()); }

// Entity.distanceToSqr(entity)
double distance_sqr(const entity::Store& e, u32 from, u32 to) {
    const double dx = e.x[from] - e.x[to], dy = e.y[from] - e.y[to], dz = e.z[from] - e.z[to];
    return dx * dx + dy * dy + dz * dz;
}
bool closer_than(const entity::Store& e, u32 from, u32 to, double distance) {
    return distance_sqr(e, from, to) < distance * distance;
}

BlockPos block_position(const entity::Store& e, u32 row) {
    return {floor_int(e.x[row]), floor_int(e.y[row]), floor_int(e.z[row])};
}

}  // namespace

// ---------------------------------------------------------------------------- what is asked

u32 ClassCode<Piglin>::remembered(const T& t, u32 memory) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, memory);
    return m ? t.g.ents_.resolve(m->v.entity) : kNone;
}

i32 ClassCode<Piglin>::between(T& t, const i32 (&range)[2]) {
    return range[0] + static_cast<i32>(t.next_int(static_cast<u32>(range[1] - range[0] + 1)));
}

// AbstractPiglin.canHunt: "!cannotHunt" of a piglin, "return false" of a brute.
bool ClassCode<Piglin>::can_hunt(const Game& g, u32 row) {
    const ai::Mind* m = g.ents_.type[row] == entity_type::kPiglin ? g.mind_of(g.ents_.slot[row]) : nullptr;
    return m && !state(*m).cannot_hunt;
}

// Hoglin.canBeHunted: "isAdult() && !cannotBeHunted"
bool ClassCode<Piglin>::can_be_hunted(const Game& g, u32 row) {
    const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
    return adult(g, row) && !(m && own<HoglinOwn>(*m, mobs::kClassHoglin).cannot_be_hunted);
}

bool ClassCode<Piglin>::zombified(u32 type) { return type == entity_type::kZombifiedPiglin || type == entity_type::kZoglin; }

// isNearZombified. (One that has gone at once, through a portal or with its chunk, is nobody here: vanilla's memory is where it
// was until the sensor looks again.)
bool ClassCode<Piglin>::near_zombified(const T& t) {
    const u32 who = remembered(t, mobs::kMemoryNearestVisibleZombified);
    return UNLIKELY(who != kNone) && closer_than(t.g.ents_, t.row, who, kDistanceFromZombified);
}

bool ClassCode<Piglin>::dances(const Game& g, u32 row) { return g.ents_.shown(row, ed::piglin::kIsDancing) != 0; }
bool ClassCode<Piglin>::has_crossbow(const T& t) { return t.g.mob_holds(t.row, it::kCrossbow); }

// isWearingSafeArmor: gold in any of EquipmentSlotGroup.ARMOR - on a body too, which nobody who is asked has.
bool ClassCode<Piglin>::safe_armor(const Game& g, u32 row) {
    for (u32 slot = eq::kFeet; slot <= eq::kBody; ++slot)
        if (const ItemStack& worn = g.equipment(row, slot); !worn.empty() && base::among(of::kSafeArmor, worn.item()))
            return true;
    return false;
}

bool ClassCode<Piglin>::holds_loved(const Game& g, u32 who) {
    return who < g.players_.size() && (loved(g.equipment(who, eq::kMainhand)) || loved(g.equipment(who, eq::kOffhand)));
}

bool ClassCode<Piglin>::off_hand_free(const Game& g, u32 row) { return !loved(g.equipment(row, eq::kOffhand)); }

// AbstractPiglin.isConverting: "!isImmuneToZombification() && !isNoAi() && level().environmentAttributes().getValue(
// EnvironmentAttributes.PIGLINS_ZOMBIFY, position())" - which is its dimension's alone (Game::hoglin_converting).
bool ClassCode<Piglin>::converting(const Game& g, u32 row) {
    return type_of(kDimensions[g.dimension_]).piglins_zombify && !g.no_ai(row) &&
           !g.ents_.shown(row, ed::abstract_piglin::kImmuneToZombification);
}

// hoglinsOutnumberPiglins: the grown ones it sees of both, and itself.
bool ClassCode<Piglin>::hoglins_outnumber(const T& t) {
    const auto count = [&](u32 memory) {
        const ai::Memory* m = ai::memory_of(*t.brain, *t.def, memory);
        return m ? m->v.number : 0;
    };
    return count(mobs::kMemoryVisibleAdultHoglinCount) > count(mobs::kMemoryVisibleAdultPiglinCount) + 1;
}

// wantsToStopFleeing: of hoglins, when there are not too many; of the zombified, when that one is no more the nearest it sees; of
// anybody else, never - it is forgotten in its time. (Whether it is there still is not asked.)
bool ClassCode<Piglin>::wants_to_stop_fleeing(const T& t) {
    const ai::Memory* from = ai::memory_of(*t.brain, *t.def, mobs::kMemoryAvoidTarget);
    if (!from) return true;
    const u32 type = state(t.mind).flees_from;
    if (type == entity_type::kHoglin) return !hoglins_outnumber(t);
    const ai::Memory* nearest = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleZombified);
    return zombified(type) && !(nearest && nearest->v.entity == from->v.who.entity);
}

// findNearestValidAttackTarget: nobody while one of the zombified is near; else whom it is angry at, seen or not; any player it
// may attack, while it is angry at them all; who hunts piglins (its nemesis); and a player that wears no gold.
u32 ClassCode<Piglin>::find_target(T& t) {
    if (near_zombified(t)) return kNone;
    if (const u32 angry_at = Behaviors::living_named(t, mobs::kMemoryAngryAt);
        angry_at != kNone && Behaviors::attackable(t, angry_at, false))
        return angry_at;
    if (UNLIKELY(has(t, mobs::kMemoryUniversalAnger)))
        if (const u32 pi = remembered(t, mobs::kMemoryNearestVisibleAttackablePlayer); pi != kNone) return pi;
    if (const u32 nemesis = remembered(t, mobs::kMemoryNearestVisibleNemesis); nemesis != kNone) return nemesis;
    const u32 pi = remembered(t, mobs::kMemoryNearestTargetablePlayerNotWearingGold);
    return pi != kNone && Behaviors::attackable(t, pi) ? pi : kNone;
}

// ...and the brute's: gold is nothing to it, nor who stands about.
u32 ClassCode<Piglin>::find_brute_target(T& t) {
    if (const u32 angry_at = Behaviors::living_named(t, mobs::kMemoryAngryAt);
        angry_at != kNone && Behaviors::attackable(t, angry_at, false))
        return angry_at;
    const u32 pi = remembered(t, mobs::kMemoryNearestVisibleAttackablePlayer);
    return pi != kNone ? pi : remembered(t, mobs::kMemoryNearestVisibleNemesis);
}

// ---------------------------------------------------------------------------- whom it is angry at

// A tick of another one, which is told something.
Game::MobTick ClassCode<Piglin>::told(Game& g, u32 row, ai::Mind& m) {
    const u32 slot = g.ents_.slot[row];
    return g.tick_of(slot, row, m, g.kind_of(slot, row));
}

namespace {

// Each of the piglins a memory lists that is still there: `tell`, of a tick of it.
template <class F>
void each_piglin(Game::MobTick& t, const entity::Store& ents, u32 memory, F&& tell) {
    const ai::Memory* m = ai::memory_of(*t.brain, *t.def, memory);
    if (!m) return;
    const ai::EntityList& list = m->v.list;
    for (u32 i = 0; i < list.count; ++i)
        if (const u32 row = ents.resolve(list.items[i]); row != kNone) tell(row);
}

}  // namespace

// dontKillAnyMoreHoglinsForAWhile. (Of a brute, which remembers no such thing, the draw is made all the same.)
void ClassCode<Piglin>::dont_hunt_for_a_while(T& t, ai::Brain& b, const ai::BrainDef& d) {
    ai::set_flag(b, d, mobs::kMemoryHuntedRecently, true, between(t, kTimeBetweenHunts));
}

void ClassCode<Piglin>::set_anger_target(T& t, u32 target) {
    Game& g = t.g;
    if (!Behaviors::attackable(t, target, false)) return;  // Sensor.isEntityAttackableIgnoringLineOfSight
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    ai::erase_memory(b, d, mobs::kMemoryCantReachWalkTargetSince);
    ai::set_named(b, d, mobs::kMemoryAngryAt, g.ents_.uuid[target], g.ents_.handle(target), kAngerDuration);
    if (g.ents_.type[target] == entity_type::kHoglin && can_hunt(g, t.row)) dont_hunt_for_a_while(t);
    if (UNLIKELY(g.universal_anger_) && target < g.players_.size())
        ai::set_flag(b, d, mobs::kMemoryUniversalAnger, true, kAngerDuration);
}

// setAngerTargetIfCloserThanCurrent: of two as near, the new one (BehaviorUtils.getNearestTarget) - and whom it is angry at
// already it is not angry at anew.
void ClassCode<Piglin>::set_anger_target_if_closer(T& t, u32 target) {
    const entity::Store& e = t.g.ents_;
    const u32 current = Behaviors::living_named(t, mobs::kMemoryAngryAt);
    if (current != kNone && (current == target || distance_sqr(e, t.row, current) < distance_sqr(e, t.row, target))) return;
    set_anger_target(t, target);
}

void ClassCode<Piglin>::set_anger_target_to_nearest_player(T& t, u32 otherwise) {
    const u32 pi = remembered(t, mobs::kMemoryNearestVisibleAttackablePlayer);
    set_anger_target(t, pi != kNone ? pi : otherwise);
}

// broadcastAngerTarget: every grown one of either kind that is near, seen or not (NEARBY_ADULT_PIGLINS) - of a hoglin only those
// that hunt, and only where that one may be hunted.
void ClassCode<Piglin>::broadcast_anger_target(T& t, u32 target) {
    Game& g = t.g;
    const bool hoglin = g.ents_.type[target] == entity_type::kHoglin;
    if (hoglin && !can_be_hunted(g, target)) return;
    each_piglin(t, g.ents_, mobs::kMemoryNearbyAdultPiglins, [&](u32 row) {
        if (hoglin && !can_hunt(g, row)) return;
        ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        if (!m) return;
        T other = told(g, row, *m);
        set_anger_target_if_closer(other, target);
    });
}

void ClassCode<Piglin>::broadcast_universal_anger(T& t) {
    Game& g = t.g;
    each_piglin(t, g.ents_, mobs::kMemoryNearbyAdultPiglins, [&](u32 row) {
        ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        if (!m) return;
        T other = told(g, row, *m);
        if (const u32 pi = remembered(other, mobs::kMemoryNearestVisibleAttackablePlayer); pi != kNone)
            set_anger_target(other, pi);
    });
}

// maybeRetaliate, of a piglin and of a brute: not while it flees, not at whom it may not attack, and not at one much further off
// than whom it is after already.
void ClassCode<Piglin>::maybe_retaliate(T& t, u32 attacker) {
    Game& g = t.g;
    if (ai::is_active(*t.brain, mobs::kActivityAvoid) || !Behaviors::attackable(t, attacker, false) ||
        Behaviors::much_further_than_target(g, t.row, *t.brain, *t.def, attacker))
        return;
    if (UNLIKELY(g.universal_anger_) && attacker < g.players_.size()) {
        set_anger_target_to_nearest_player(t, attacker);
        broadcast_universal_anger(t);
    } else {
        set_anger_target(t, attacker);
        broadcast_anger_target(t, attacker);
    }
}

// angerNearbyPiglins, of a player who opened or broke something of theirs. (Vanilla walks them by entity section: who is told
// first is nobody's to see.)
void ClassCode<Piglin>::anger_nearby(Game& g, u32 pi, bool only_if_they_see) {
    const world::Aabb box = world::inflated(g.box_of(pi), kPlayerAngerRange, kPlayerAngerRange, kPlayerAngerRange);
    const double reach = static_cast<double>(g.push_half_width_);
    std::vector<entity::Handle> near;
    g.push_grid_.for_each(
        g.push_cell_of(box.min[0] - reach), g.push_cell_of(box.min[2] - reach), g.push_cell_of(box.max[0] + reach),
        g.push_cell_of(box.max[2] + reach), [&](u32 slot) {
            const u32 row = g.ents_.by_slot(slot);
            if (row != kNone && g.ents_.type[row] == entity_type::kPiglin && world::intersects(box, g.box_of(row)))
                near.push_back(g.ents_.handle(row));
        });
    for (const entity::Handle who : near) {
        const u32 row = g.ents_.resolve(who);
        ai::Mind* m = row != kNone ? g.mind_of(g.ents_.slot[row]) : nullptr;
        if (!m || !ai::is_active(*brain_of(*m), mobs::kActivityIdle)) continue;  // isIdle
        T t = told(g, row, *m);
        if (only_if_they_see && !Behaviors::visible_contains(t, pi)) continue;  // BehaviorUtils.canSee
        if (UNLIKELY(g.universal_anger_))
            set_anger_target_to_nearest_player(t, pi);
        else
            set_anger_target(t, pi);
    }
}

void piglins::anger_nearby(Game& g, u32 pi, bool only_if_they_see) { ClassCode<Piglin>::anger_nearby(g, pi, only_if_they_see); }
bool piglins::guarded(u32 block) { return base::among(of::kGuarded, block); }

// ---------------------------------------------------------------------------- ...and whom it flees from

// AVOID_TARGET, wherever a piglin's is set: of one that is gone (nearest_to_flee: it was fled from already) the type stands.
void ClassCode<Piglin>::flee_from(T& t, const ai::Remembered& whom, i64 ttl) {
    if (const u32 row = t.g.ents_.resolve(whom.entity); row != kNone)
        state(t.mind).flees_from = static_cast<u16>(t.g.ents_.type[row]);
    ai::set_remembered(*t.brain, *t.def, mobs::kMemoryAvoidTarget, whom, ttl);
}

// setAvoidTargetAndDontHuntForAWhile
void ClassCode<Piglin>::avoid_and_dont_hunt(T& t, const ai::Remembered& whom) {
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    ai::erase_memory(b, d, mobs::kMemoryAngryAt);
    ai::erase_memory(b, d, mobs::kMemoryAttackTarget);
    ai::erase_memory(b, d, mobs::kMemoryWalkTarget);
    flee_from(t, whom, between(t, kRetreatDuration));
    dont_hunt_for_a_while(t);
}

// broadcastRetreat: every grown piglin it sees - no brute - flees from the nearest of this one, whom it flees from already and
// whom it is after (retreatFromNearestTarget).
void ClassCode<Piglin>::broadcast_retreat(T& t, u32 from) {
    Game& g = t.g;
    each_piglin(t, g.ents_, mobs::kMemoryNearestVisibleAdultPiglins, [&](u32 row) {
        ai::Mind* m = g.ents_.type[row] == entity_type::kPiglin ? g.mind_of(g.ents_.slot[row]) : nullptr;
        if (!m) return;
        T other = told(g, row, *m);
        avoid_and_dont_hunt(other, Behaviors::nearest_to_flee(g, row, *other.brain, *other.def, from));
    });
}

// wasHurtBy, of whoever is no piglin (a brute is none): what it admires it puts away - and gives nothing for -, its dance and its
// feast are over, and a player that hit it need offer it nothing for twenty seconds. A young one flees and has the others
// angry; one that hoglins outnumber flees from them, with every piglin it sees; else it is angry, and they are.
void ClassCode<Piglin>::was_hurt_by(T& t, entity::Handle by) {
    Game& g = t.g;
    u32 attacker = g.ents_.resolve(by);
    if (attacker == kNone || g.ents_.type[attacker] == entity_type::kPiglin) return;
    if (!g.equipment(t.row, eq::kOffhand).empty()) {
        stop_holding_off_hand(t, false);
        if (t.row == kNone || (attacker = g.ents_.resolve(by)) == kNone) return;
    }
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const u32 type = g.ents_.type[attacker];
    ai::erase_memory(b, d, mobs::kMemoryCelebrateLocation);
    ai::erase_memory(b, d, mobs::kMemoryDancing);
    ai::erase_memory(b, d, mobs::kMemoryAdmiringItem);
    if (attacker < g.players_.size()) ai::set_flag(b, d, mobs::kMemoryAdmiringDisabled, true, kHitByPlayerTimeout);
    // getAvoidTarget: "if (avoidTarget.getType() != attacker.getType()) brain.eraseMemory(AVOID_TARGET)"
    if (state(t.mind).flees_from != type) ai::erase_memory(b, d, mobs::kMemoryAvoidTarget);
    if (!adult(g, t.row)) {
        flee_from(t, Behaviors::remember(g, attacker), kBabyFleesFor);
        if (Behaviors::attackable(t, attacker, false)) broadcast_anger_target(t, attacker);
        return;
    }
    if (type == entity_type::kHoglin && hoglins_outnumber(t)) {
        avoid_and_dont_hunt(t, Behaviors::remember(g, attacker));
        return broadcast_retreat(t, attacker);
    }
    maybe_retaliate(t, attacker);
}

// ---------------------------------------------------------------------------- what it holds, carries and gives

void ClassCode<Piglin>::stop_walking(T& t) {
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryWalkTarget);
    ai::nav_stop(t.way().nav, t.env.pool);
}

// (It is somewhere else now, and the rest of its thought goes on from there.)
void ClassCode<Piglin>::get_off(T& t) {
    Game& g = t.g;
    g.stop_riding(t.row);
    if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
    t.self.x = g.ents_.x[t.row], t.self.y = g.ents_.y[t.row], t.self.z = g.ents_.z[t.row];
    t.self.rides = g.is_passenger(t.row);
}

void ClassCode<Piglin>::admire(T& t) { ai::set_flag(*t.brain, *t.def, mobs::kMemoryAdmiringItem, true, kAdmireDuration); }

// holdInOffhand: what it had there falls. Piglin.holdInOffHand: it drops this one whatever becomes of it, and stays for it -
// unless it is what it barters for, which it does not keep.
void ClassCode<Piglin>::take_in_off_hand(T& t, ItemStack stack) {
    Game& g = t.g;
    if (const ItemStack had = g.equipment(t.row, eq::kOffhand); !had.empty()) {
        g.spawn_item(had, g.ents_.x[t.row], g.ents_.y[t.row], g.ents_.z[t.row], 10);  // spawnAtLocation
        t.row = g.ents_.by_slot(t.slot);
    }
    const bool barters = stack.item() == it::kGoldIngot;
    g.equip_in_world(t.row, eq::kOffhand, std::move(stack));
    entity::Cold& c = g.ents_.make_cold(t.row);
    c.drop_chance[eq::kOffhand] = pickup::kGuaranteedDrop;
    if (!barters) c.bits |= cold::kPersistent;
}

// stopHoldingOffHandItem: a grown one gives something for a gold ingot - or, `bartering` false, nothing: it is gone -, and wears
// or puts away anything else; a young one, which gives nothing for anything, has it in its hand, and puts away or throws away
// what that held.
void ClassCode<Piglin>::stop_holding_off_hand(T& t, bool bartering) {
    Game& g = t.g;
    const ItemStack held = g.equipment(t.row, eq::kOffhand);
    g.equip_in_world(t.row, eq::kOffhand, {});
    // (Mob.equipItemIfPossible. Of more than one of a piece of armour - a tag's - the rest is lost, as in vanilla.)
    const auto equips = [&] {
        const bool took = !held.empty() && g.equip_if_possible(t.slot, held, g.pickup_bases(t.slot)) != 0;
        t.row = g.ents_.by_slot(t.slot);
        return took;
    };
    if (adult(g, t.row)) {
        const bool ingot = held.item() == it::kGoldIngot;
        if (bartering && ingot) {
            loot::Drop drops[loot::kMaxDrops];  // getBarterResponseItems
            const u32 n = g.mob_loot(t.row, gen::loot::kPiglinBartering, nullptr, drops);
            ItemStack given[loot::kMaxDrops];
            for (u32 i = 0; i < n; ++i) given[i] = loot::stack_of(drops[i]).with_count(static_cast<u32>(drops[i].count));
            throw_items(t, {given, n});
        } else if (!ingot && !equips()) {
            put_in_inventory(t, held);
        }
        return;
    }
    if (equips()) return;
    const ItemStack main = g.equipment(t.row, eq::kMainhand);
    if (loved(main))
        put_in_inventory(t, main);
    else
        throw_items(t, {&main, 1});
    // Piglin.holdInMainHand
    g.equip_in_world(t.row, eq::kMainhand, held);
    g.keep_equipped(t.row, eq::kMainhand);
}

// cancelAdmiring: what it admires falls.
void ClassCode<Piglin>::cancel_admiring(T& t) {
    Game& g = t.g;
    if (!has(t, mobs::kMemoryAdmiringItem)) return;
    const ItemStack held = g.equipment(t.row, eq::kOffhand);
    if (held.empty()) return;
    g.equip_in_world(t.row, eq::kOffhand, {});
    g.spawn_item(held, g.ents_.x[t.row], g.ents_.y[t.row], g.ents_.z[t.row], 10);
    t.row = g.ents_.by_slot(t.slot);
}

// putInInventory: "throwItemsTowardRandomPos(body, Collections.singletonList(body.addToInventory(itemStack)))" - what it has no
// room for it throws away. Where it had room for all of it that is a list of one ItemStack.EMPTY, which it throws all the same.
void ClassCode<Piglin>::put_in_inventory(T& t, ItemStack stack) {
    const ItemStack rest = item::add_to(state(t.mind).inventory, std::move(stack));
    throw_somewhere(t, {&rest, 1});
}

// throwItems: to the player it sees - to where that stands -, else somewhere. (A player who left since its sensor looked is not
// thrown to: where they were last is not kept.)
void ClassCode<Piglin>::throw_items(T& t, std::span<const ItemStack> stacks) {
    const u32 pi = remembered(t, mobs::kMemoryNearestVisiblePlayer);
    if (pi == kNone) return throw_somewhere(t, stacks);
    const entity::Store& e = t.g.ents_;
    const double at[3] = {e.x[pi], e.y[pi], e.z[pi]};
    throw_to(t, stacks, at);
}

// throwItemsTowardRandomPos, getRandomNearbyPos: a place on land within four blocks, else right where it is.
void ClassCode<Piglin>::throw_somewhere(T& t, std::span<const ItemStack> stacks) {
    double at[3];
    if (!ai::land_random_pos(Goals::pos_ask(t), 4, 2, at)) at[0] = t.self.x, at[1] = t.self.y, at[2] = t.self.z;
    throw_to(t, stacks, at);
}

// throwItemsTowardPos: its off arm swings, and each goes the way of a block above the place (BehaviorUtils.throwItem).
void ClassCode<Piglin>::throw_to(T& t, std::span<const ItemStack> stacks, const double (&at)[3]) {
    Game& g = t.g;
    if (stacks.empty()) return;
    g.swing(t.row, cb::SwingAnimation::kOffHand, {}, false);  // "swing(OFF_HAND, SwingAnimation.DEFAULT)"
    const double above[3] = {at[0], at[1] + 1.0, at[2]};
    for (const ItemStack& stack : stacks) {
        if (!stack.empty()) {
            Behaviors::throw_item(g, t.slot, stack, above);
        } else if (!g.ents_.full()) {
            // "new ItemEntity(level, x, y, z, ItemStack.EMPTY)": an item of nothing, which whoever sees it is shown, and which is
            // gone with its first tick (ItemEntity.tick: "if (getItem().isEmpty()) discard()").
            const double from[3] = {g.ents_.x[t.row], g.ents_.y[t.row], g.ents_.z[t.row]};
            double v[3];
            pickup::throw_velocity(from, above, Behaviors::kThrow, v);
            const double hand = from[1] + static_cast<double>(g.size_of(t.row).eyes) - static_cast<double>(0.3f);
            const u32 row = g.ents_.by_slot(g.summon(entity_type::kItem, from[0], hand, from[2], g.random_float() * 360.0f));
            g.ents_.vx[row] = v[0], g.ents_.vy[row] = v[1], g.ents_.vz[row] = v[2];
            g.tracker_.created_with_velocity(row);
        }
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
    }
}

// Piglin.pickUpItem, PiglinAi.pickUpItem: a whole heap of nuggets, and one of anything else. What it loves it admires; food it
// eats, once in ten seconds; what is better than what it has it wears or holds; the rest it carries.
void ClassCode<Piglin>::pick_up_item(T& t, u32 lies) {
    Game& g = t.g;
    stop_walking(t);
    const ItemStack found = g.ents_.item[g.ents_.by_slot(lies)];
    const u32 count = found.item() == it::kGoldNugget ? found.count() : 1;
    g.take_item(t.row, lies, count);
    t.row = g.ents_.by_slot(t.slot);
    ItemStack taken = found.with_count(count);
    if (loved(taken)) {
        ai::erase_memory(*t.brain, *t.def, mobs::kMemoryTimeTryingToReachAdmireItem);
        take_in_off_hand(t, std::move(taken));
        return admire(t);
    }
    if (base::among(of::kFood, taken.item()) && !has(t, mobs::kMemoryAteRecently))
        return ai::set_flag(*t.brain, *t.def, mobs::kMemoryAteRecently, true, kEatCooldown);  // eat
    if (g.equip_if_possible(t.slot, taken, g.pickup_bases(t.slot)) == 0) {
        t.row = g.ents_.by_slot(t.slot);
        put_in_inventory(t, std::move(taken));
    }
}

// PiglinAi.wantsToPickup
bool ClassCode<Piglin>::wants_item(const Game& g, u32 row, const ai::Mind& m, const ItemStack& stack) {
    const ai::Brain& b = *brain_of(m);
    const ai::BrainDef& d = brain_def(b.def);
    const u32 item = stack.item();
    if (base::among(of::kIgnoredByBabies, item) && !adult(g, row)) return false;
    if (base::among(of::kRepellentItems, item)) return false;
    if (ai::has_memory(b, d, mobs::kMemoryAdmiringDisabled) && ai::has_memory(b, d, mobs::kMemoryAttackTarget)) return false;
    if (item == it::kGoldIngot) return off_hand_free(g, row);
    const bool room = item::can_add_to(state(m).inventory, stack);
    if (item == it::kGoldNugget) return room;
    if (base::among(of::kFood, item)) return room && !ai::has_memory(b, d, mobs::kMemoryAteRecently);
    if (base::among(of::kLoved, item)) return room && off_hand_free(g, row);
    // "canReplaceCurrentItem(itemStack)": in the slot it is made for, else in its hand (getEquipmentSlotForItem)
    u32 where = stack.equip_slot();
    if (where == item::kNoEquipSlot || !g.can_use_slot(row, where)) where = eq::kMainhand;
    const ItemStack& current = g.equipment(row, where);
    const Answer says = replaces(g, row, stack, current, where);
    return says == Answer::kSuper
               ? pickup::can_replace(stack, current, where, g.pickup_bases(g.ents_.slot[row]), preferred_weapon(g, row))
               : says == Answer::kYes;
}

// canAdmire: a grown one that admires nothing yet, and was not hit of late, takes a gold ingot out of a hand.
bool ClassCode<Piglin>::can_admire(const T& t, const ItemStack& held) {
    return !held.empty() && held.item() == it::kGoldIngot && !has(t, mobs::kMemoryAdmiringDisabled) &&
           !has(t, mobs::kMemoryAdmiringItem) && adult(t.g, t.row);
}

// "inventory.removeAllItems().forEach(itemStack -> spawnAtLocation(level, itemStack))"
void ClassCode<Piglin>::spill_inventory(Game& g, u32 row, ai::Mind& m) {
    const double x = g.ents_.x[row], y = g.ents_.y[row], z = g.ents_.z[row];
    for (ItemStack& stack : state(m).inventory)
        if (ItemStack gone = std::exchange(stack, {}); !gone.empty()) g.spawn_item(std::move(gone), x, y, z, 10);
}

// ---------------------------------------------------------------------------- AbstractPiglin

// Piglin.setBaby: a smaller body - to the server too: onSyncedDataUpdated, refreshDimensions - and a fifth faster
// ("speed.removeModifier(SPEED_MODIFIER_BABY.id()); if (baby) speed.addTransientModifier(SPEED_MODIFIER_BABY)"). One that is made
// grown in the world is moved to where that fits.
void ClassCode<Piglin>::set_baby(Game& g, u32 row, bool baby) {
    const u32 slot = g.ents_.slot[row];
    // (Whether this has been here: its flag may be a tag's, which is on it by now.)
    const bool was = g.ents_.attrs.has_modifier(slot, attr::kMovementSpeed, kBabySpeed);
    g.ents_.set_monster(row, cold::kBabyZombie, baby, ed::piglin::kBaby);  // (what Game::is_small goes by, of any monster)
    g.ents_.set_shown(row, ed::piglin::kBaby, baby);
    g.change_attribute(row, attr::kMovementSpeed, [&](entity::Attributes& at, u32 s) {
        at.remove_modifier(s, attr::kMovementSpeed, kBabySpeed);
        if (baby)
            at.add_modifier(s, attr::kMovementSpeed,
                            entity::make_modifier(kBabySpeed, 0.20000000298023224, attr::kAddMultipliedBase), false);
    });
    if (was && !baby && slot < g.movers_.size() && !g.movers_[slot].body.first_tick)
        g.grown(row, Game::young_size(entity_type::kPiglin));
    g.wake(slot);
}

// AbstractPiglin's constructor: "setCanPickUpLoot(true); applyOpenDoorsAbility()".
void ClassCode<Piglin>::made(Game& g, ai::Mind& m) {
    g.ents_.make_cold(g.ents_.by_slot(m.slot)).bits |= cold::kPickUpLoot;
    m.nav.can_open_doors = true;
}

// AbstractPiglin.playAmbientSound: "if (PiglinAi.isIdle(this)) super.playAmbientSound()"
u32 ClassCode<Piglin>::ambient_of_any(Game&, u32, const ai::Mind& m, u32 sound) {
    return ai::is_active(*brain_of(m), mobs::kActivityIdle) ? sound : u32{mobs::kNoSound};
}

// AbstractPiglin.customServerAiStep: for as long as it converts it counts - over three hundred it is heard, and is a zombified
// piglin (finishConversion: Mob.convertTo with ConversionParams.single(this, true, true) - what it wears and holds and whether it
// picks things up it keeps - and ten seconds of NAUSEA). A piglin's first drops what it admires and all it carries. In peace
// nobody can be made: it is not heard, and tries again with every tick, as vanilla's does.
void ClassCode<Piglin>::converts(T& t) {
    Game& g = t.g;
    i32& time = any_state(t.mind).time_in_overworld;
    if (LIKELY(!converting(g, t.row))) {
        time = 0;
        return;
    }
    time = java_add(time, 1);  // (a tag's number: any int, and Java's wraps)
    if (LIKELY(time <= kConversionTime)) return;
    const bool piglin = is_a(t.mind, mobs::kClassPiglin);
    if (g.difficulty_ != Difficulty::kPeaceful)
        g.make_sound(t.row,
                     piglin ? gen::sound::kEntityPiglinConvertedToZombified : gen::sound::kEntityPiglinBruteConvertedToZombified);
    if (piglin) {
        cancel_admiring(t);
        spill_inventory(g, t.row, t.mind);
        t.row = g.ents_.by_slot(t.slot);
    }
    if (const u32 made = g.convert_mob(t.row, entity_type::kZombifiedPiglin, true, true); made != kNone)
        g.add_effect(g.ents_.by_slot(made), entity::Effect{200, gen::effect::kNausea, 0});
    t.row = g.ents_.by_slot(t.slot);  // (kNone: it is another now)
}

// AbstractPiglin.readAdditionalSaveData. (CanPickUpLoot is Mob's key, which it reads once more: one that says nothing of it
// does.)
void ClassCode<Piglin>::any_loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
    entity::Cold& c = g.ents_.make_cold(row);
    c.bits = static_cast<u16>(bool_or(tag, "CanPickUpLoot", true) ? c.bits | cold::kPickUpLoot : c.bits & ~cold::kPickUpLoot);
    g.ents_.set_shown(row, ed::abstract_piglin::kImmuneToZombification, bool_or(tag, "IsImmuneToZombification", false));
    any_state(m).time_in_overworld = int_or(tag, "TimeInOverworld", 0);
}

void ClassCode<Piglin>::any_write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
    // (Mob's own word is written where it is so, which is not what a tag without it says of a piglin.)
    const entity::Cold* c = g.ents_.cold(row);
    if (!all && !(c && (c->bits & cold::kPickUpLoot))) w.put_byte("CanPickUpLoot", 0);
    const bool immune = g.ents_.shown(row, ed::abstract_piglin::kImmuneToZombification) != 0;
    if (all || immune) w.put_byte("IsImmuneToZombification", immune);
    if (const i32 time = any_state(m).time_in_overworld; all || time != 0) w.put_int("TimeInOverworld", time);
}

constinit const ClassHooks kHooksAbstractPiglin = {.ambient = ClassCode<Piglin>::ambient_of_any,
                                                   .made = ClassCode<Piglin>::made,
                                                   .loaded = ClassCode<Piglin>::any_loaded,
                                                   .write = ClassCode<Piglin>::any_write};

// ---------------------------------------------------------------------------- Piglin

// getSoundForActivity: angry in a fight; while it converts, flees from somebody near, or is near what repels it, it shies; it
// has a sound for what it admires, for its feast, and for a player it sees with gold in a hand.
u32 ClassCode<Piglin>::sound_of_activity(const Game& g, u32 row, const ai::Mind& m) {
    const ai::Brain& b = *brain_of(m);
    const ai::BrainDef& d = brain_def(b.def);
    const u8 activity = ai::active_non_core(b);
    if (activity == ai::kNoActivity) return mobs::kNoSound;
    if (activity == mobs::kActivityFight) return gen::sound::kEntityPiglinAngry;
    if (converting(g, row)) return gen::sound::kEntityPiglinRetreat;
    if (activity == mobs::kActivityAvoid) {
        if (const ai::Memory* from = ai::memory_of(b, d, mobs::kMemoryAvoidTarget)) {  // isNearAvoidTarget
            const u32 who = g.ents_.resolve(from->v.who.entity);
            const double* const was = from->v.who.at;
            const double dx = (who != kNone ? g.ents_.x[who] : was[0]) - g.ents_.x[row];
            const double dy = (who != kNone ? g.ents_.y[who] : was[1]) - g.ents_.y[row];
            const double dz = (who != kNone ? g.ents_.z[who] : was[2]) - g.ents_.z[row];
            if (dx * dx + dy * dy + dz * dz < kDistanceWhenAvoiding * kDistanceWhenAvoiding)
                return gen::sound::kEntityPiglinRetreat;
        }
    }
    if (activity == mobs::kActivityAdmireItem) return gen::sound::kEntityPiglinAdmiringItem;
    if (activity == mobs::kActivityCelebrate) return gen::sound::kEntityPiglinCelebrate;
    if (ai::has_memory(b, d, mobs::kMemoryNearestPlayerHoldingWantedItem)) return gen::sound::kEntityPiglinJealous;
    if (ai::has_memory(b, d, mobs::kMemoryNearestRepellent)) return gen::sound::kEntityPiglinRetreat;
    return gen::sound::kEntityPiglinAmbient;
}

u32 ClassCode<Piglin>::ambient(Game& g, u32 row, const ai::Mind& m, u32) {
    return ai::is_active(*brain_of(m), mobs::kActivityIdle) ? sound_of_activity(g, row, m) : u32{mobs::kNoSound};
}

// customServerAiStep, behind "getBrain().tick(level, this)": PiglinAi.updateActivity - and AbstractPiglin's.
void ClassCode<Piglin>::step(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    // (getActiveNonCoreActivity, before and behind: one is active beside the core ones, which always are.)
    const u32 old = b.active;
    ai::set_active_to_first_valid(b, d, {d.type->update, d.type->update_count});
    if (b.active != old)
        if (const u32 sound = sound_of_activity(g, t.row, t.mind); sound != mobs::kNoSound) g.make_sound(t.row, sound);
    g.set_aggressive(t.row, ai::has_memory(b, d, mobs::kMemoryAttackTarget));
    // "if (!hasMemoryValue(RIDE_TARGET) && isBabyRidingBaby(body)) stopRiding()"
    if (UNLIKELY(g.is_passenger(t.row)) && !ai::has_memory(b, d, mobs::kMemoryRideTarget) && !adult(g, t.row)) {
        const u32 on = g.vehicle_of(t.row), type = g.ents_.type[on];
        if ((type == entity_type::kPiglin || type == entity_type::kHoglin) && !adult(g, on)) {
            get_off(t);
            if (UNLIKELY(t.row == kNone)) return;
        }
    }
    if (!ai::has_memory(b, d, mobs::kMemoryCelebrateLocation)) ai::erase_memory(b, d, mobs::kMemoryDancing);
    g.ents_.set_shown(t.row, ed::piglin::kIsDancing, ai::has_memory(b, d, mobs::kMemoryDancing));
    converts(t);
}

// hurtServer: a hit that came through, with something alive behind it - whether the piglin has lived through it or not.
bool ClassCode<Piglin>::hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
    const entity::Handle self = g.ents_.handle(row);
    if (!g.hurt_living(row, source, damage)) return false;
    const u32 by = source.cause == entity::kNoEntity ? kNone : g.ents_.by_slot(source.cause);
    if ((row = g.ents_.resolve(self)) == kNone || by == kNone || !g.living(by)) return true;
    if (ai::Mind* m = g.mind_of(g.ents_.slot[row])) {
        T t = told(g, row, *m);
        was_hurt_by(t, g.ents_.handle(by));
    }
    return true;
}

// dropCustomDeathLoot, behind Mob's: all it carries - which goes with it where the rule mob_drops is off (shouldDropLoot).
void ClassCode<Piglin>::drops(Game& g, u32 row, const entity::DamageSource&) {
    if (ai::Mind* m = g.mind_of(g.ents_.slot[row]); m && g.mob_drops_) spill_inventory(g, row, *m);
}

// finalizeSpawn: one in five is a baby, and any other has a weapon in its hand (createSpawnWeapon: every other a crossbow, else a
// golden sword - or, one time in ten, a golden spear); how long until its first hunt (PiglinAi.initMemories); its armour, and the
// enchantments of both; then Mob's. (What a structure makes is finalized with its chunk: worldgen/mobs.cpp.)
void ClassCode<Piglin>::finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
    u32 row = g.ents_.by_slot(slot);
    if (reason != SpawnReason::kStructure) {
        if (g.random_float() < 0.2f) {
            set_baby(g, row, true);
        } else if (adult(g, row)) {
            const u32 weapon = static_cast<double>(g.random_float()) < 0.5 ? it::kCrossbow
                               : g.random_int(10) == 0                     ? it::kGoldenSpear
                                                                           : it::kGoldenSword;
            g.set_mob_item(row, eq::kMainhand, ItemStack(weapon, 1));
            row = g.ents_.by_slot(slot);
        }
    }
    ai::Mind& m = *g.mind_of(slot);
    {
        T t = told(g, row, m);
        dont_hunt_for_a_while(t);
    }
    const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[m.type]].classes;
    const float special = g.special_multiplier(block_position(g.ents_, row));
    if (!g.populate_equipment(slot, classes, special) || !g.enchant_spawn_equipment(slot, classes, special)) return;
    g.finalize_shared(slot, group, reason);
}

// populateDefaultEquipmentSlots, maybeWearArmor: a grown one wears each of four golden pieces one time in ten.
bool ClassCode<Piglin>::equip(Game& g, u32 slot, float) {
    static constexpr struct {
        u32 slot, item;
    } kGolden[] = {{eq::kHead, it::kGoldenHelmet},
                   {eq::kChest, it::kGoldenChestplate},
                   {eq::kLegs, it::kGoldenLeggings},
                   {eq::kFeet, it::kGoldenBoots}};
    if (!adult(g, g.ents_.by_slot(slot))) return true;
    for (const auto& piece : kGolden) {
        if (!(g.random_float() < 0.1f)) continue;
        g.set_mob_item(g.ents_.by_slot(slot), piece.slot, ItemStack(piece.item, 1));
        if (g.ents_.by_slot(slot) == kNone) return false;
    }
    return true;
}

// readAdditionalSaveData. ("input.list("Inventory", ItemStack.CODEC).ifPresent(this::fromItemList)": each that is a stack is put
// in as it would be were it picked up; of a tag with no such list nothing changes.)
void ClassCode<Piglin>::loaded(Game& g, u32 row, ai::Mind& m, const nbt::Tag& tag) {
    any_loaded(g, row, m, tag);
    PiglinOwn& s = state(m);
    set_baby(g, row, bool_or(tag, "IsBaby", false));
    s.cannot_hunt = bool_or(tag, "CannotHunt", false);
    const nbt::Tag list = tag.get("Inventory");
    if (list.type != nbt::kList) return;
    for (ItemStack& slot : s.inventory) slot = {};
    for (const nbt::Tag e : list.elements()) {
        ItemStack stack;
        if (item::stack_from_nbt(e, stack, true) == item::Verdict::kOk) item::add_to(s.inventory, std::move(stack));
    }
}

void ClassCode<Piglin>::write(const Game& g, u32 row, const ai::Mind& m, nbt::Writer& w, bool all) {
    any_write(g, row, m, w, all);
    const PiglinOwn& s = state(m);
    const bool baby = !adult(g, row);
    if (all || baby) w.put_byte("IsBaby", baby);
    if (all || s.cannot_hunt) w.put_byte("CannotHunt", s.cannot_hunt);
    u32 carried = 0;
    for (const ItemStack& stack : s.inventory) carried += !stack.empty();
    if (!all && carried == 0) return;
    w.begin_list("Inventory", carried ? nbt::kCompound : nbt::kEnd, carried);  // writeInventoryToTag: storeAsItemList
    for (const ItemStack& stack : s.inventory) {
        if (stack.empty()) continue;
        w.begin_compound();
        item::stack_to_nbt(stack, w);
        w.end_compound();
    }
}

// mobInteract, PiglinAi.mobInteract: it takes a gold ingot out of the hand, admires it - and gives something for it when it has.
bool ClassCode<Piglin>::interact(Game& g, u32 pi, u32 row, u32 hand, Game::Used& used) {
    ai::Mind* m = g.mind_of(g.ents_.slot[row]);
    if (!m) return false;
    const Inventory& inv = g.players_[pi].menu.inv;
    const ItemStack held = hand == cb::SwingAnimation::kMainHand ? inv.selected_item() : inv.items[inv::kOffhand];
    T t = told(g, row, *m);
    if (!can_admire(t, held)) return false;
    g.consume(pi, hand);  // "playerHeldItemStack.consumeAndReturn(1, player)"
    take_in_off_hand(t, held.with_count(1));
    admire(t);
    stop_walking(t);
    used = Game::Used::kSuccess;
    return true;
}

// wantsToPickUp: "gameRules.get(MOB_GRIEFING) && canPickUpLoot() && PiglinAi.wantsToPickup(this, itemStack)"
Answer ClassCode<Piglin>::wants(const Game& g, u32 row, const ItemStack& stack) {
    const entity::Cold* c = g.ents_.cold(row);
    const ai::Mind* m = g.mind_of(g.ents_.slot[row]);
    return answer(g.mob_griefing_ && c && (c->bits & cold::kPickUpLoot) && m && wants_item(g, row, *m, stack));
}

// canReplaceCurrentItem(newItemStack, currentItemStack, slot): gold, and the weapons it prefers, before anything else - and what
// is bound to it stays on, in a hand too.
Answer ClassCode<Piglin>::replaces(const Game& g, u32 row, const ItemStack& found, const ItemStack& current, u32) {
    if (UNLIKELY(current.enchantment_level(reg::enchantment::kBindingCurse) != 0)) return Answer::kNo;  // PREVENT_ARMOR_CHANGE
    const std::span<const unsigned short> preferred = preferred_weapon(g, row);
    const auto wanted = [&](const ItemStack& s) {
        return !s.empty() && (loved(s) || std::find(preferred.begin(), preferred.end(), static_cast<unsigned short>(s.item())) !=
                                              preferred.end());
    };
    const bool is_wanted = wanted(found), has_wanted = wanted(current);
    return is_wanted == has_wanted ? Answer::kSuper : answer(is_wanted);
}

// getPreferredWeaponType: "isBaby() ? null : ItemTags.PIGLIN_PREFERRED_WEAPONS"
std::span<const unsigned short> ClassCode<Piglin>::preferred_weapon(const Game& g, u32 row) {
    if (!adult(g, row)) return {};
    return of::kPreferredWeapons;
}

bool ClassCode<Piglin>::pick_up(Game& g, u32 slot, u32 lies) {
    T t = told(g, g.ents_.by_slot(slot), *g.mind_of(slot));
    pick_up_item(t, lies);
    return true;
}

// InventoryCarrier.getInventory
std::span<const ItemStack> ClassCode<Piglin>::inventory(const Game& g, u32 row) {
    const ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
    return m ? std::span<const ItemStack>{state(*m).inventory} : std::span<const ItemStack>{};
}
// getSlot
std::span<ItemStack> ClassCode<Piglin>::slots(Game& g, u32 row) {
    ai::Mind* const m = g.mind_of(g.ents_.slot[row]);
    return m ? std::span<ItemStack>{state(*m).inventory} : std::span<ItemStack>{};
}

// performRangedAttack: "performCrossbowAttack(this, 1.6f)"
void ClassCode<Piglin>::ranged(T& t, u32, float) { t.g.perform_crossbow_attack(t, kCrossbowPower); }

// canUseNonMeleeWeapon: "item.getItem() == Items.CROSSBOW || item.has(DataComponents.KINETIC_WEAPON)"
bool ClassCode<Piglin>::non_melee(const Game&, u32, const ItemStack& stack) {
    return stack.item() == it::kCrossbow || item::kinetic_of(stack) != nullptr;
}

void ClassCode<Piglin>::charging(Game& g, u32 row, bool charging) {
    g.ents_.set_shown(row, ed::piglin::kIsChargingCrossbow, charging);
}

constinit const ClassHooks kHooksPiglin = {.step = ClassCode<Piglin>::step,
                                           .ambient = ClassCode<Piglin>::ambient,
                                           .ranged = ClassCode<Piglin>::ranged,
                                           .non_melee = ClassCode<Piglin>::non_melee,
                                           .charging = ClassCode<Piglin>::charging,
                                           .hurt = ClassCode<Piglin>::hurt,
                                           .drops = ClassCode<Piglin>::drops,
                                           .finalize = ClassCode<Piglin>::finalize,
                                           .equip = ClassCode<Piglin>::equip,
                                           .set_baby = ClassCode<Piglin>::set_baby,
                                           .loaded = ClassCode<Piglin>::loaded,
                                           .write = ClassCode<Piglin>::write,
                                           .interact = ClassCode<Piglin>::interact,
                                           .replaces = ClassCode<Piglin>::replaces,
                                           .wants = ClassCode<Piglin>::wants,
                                           .preferred_weapon = ClassCode<Piglin>::preferred_weapon,
                                           .pick_up = ClassCode<Piglin>::pick_up,
                                           .inventory = ClassCode<Piglin>::inventory,
                                           .slots = ClassCode<Piglin>::slots};

// ---------------------------------------------------------------------------- PiglinBrute

struct PiglinBrute;
template <>
struct ClassCode<PiglinBrute> {
    using T = Game::MobTick;

    // PiglinBruteAi.playActivitySound: "if (activity == Activity.FIGHT) body.playAngrySound()"
    static void activity_sound(T& t) {
        if (ai::is_active(*t.brain, mobs::kActivityFight)) t.g.make_sound(t.row, gen::sound::kEntityPiglinBruteAngry);
    }

    // customServerAiStep, behind its brain's tick: updateActivity, and maybePlayActivitySound - in a fight it is heard some once
    // in four seconds -, then AbstractPiglin's.
    static void step(T& t) {
        ai::Brain& b = *t.brain;
        const ai::BrainDef& d = *t.def;
        const u32 old = b.active;
        ai::set_active_to_first_valid(b, d, {d.type->update, d.type->update_count});
        if (b.active != old) activity_sound(t);
        t.g.set_aggressive(t.row, ai::has_memory(b, d, mobs::kMemoryAttackTarget));
        if (static_cast<double>(t.next_float()) < kAngrySoundLikelihood) activity_sound(t);
        ClassCode<Piglin>::converts(t);
    }

    // hurtServer, PiglinBruteAi.wasHurtBy: it hits back at whoever is no piglin and no brute, and tells the others.
    static bool hurt(Game& g, u32 row, const entity::DamageSource& source, float damage) {
        const entity::Handle self = g.ents_.handle(row);
        if (!g.hurt_living(row, source, damage)) return false;
        const u32 by = source.cause == entity::kNoEntity ? kNone : g.ents_.by_slot(source.cause);
        if ((row = g.ents_.resolve(self)) == kNone || by == kNone || !g.living(by)) return true;
        ai::Mind* m = g.mind_of(g.ents_.slot[row]);
        if (m && g.ents_.type[by] != entity_type::kPiglin && g.ents_.type[by] != entity_type::kPiglinBrute) {
            T t = ClassCode<Piglin>::told(g, row, *m);
            ClassCode<Piglin>::maybe_retaliate(t, by);
        }
        return true;
    }

    // finalizeSpawn: the place it is made in is the one it keeps to (PiglinBruteAi.initMemories: HOME), its axe, and Mob's.
    static void finalize(Game& g, u32 slot, SpawnGroup& group, SpawnReason reason) {
        const u32 row = g.ents_.by_slot(slot);
        const BlockPos at = block_position(g.ents_, row);
        ai::Mind& m = *g.mind_of(slot);
        ai::Brain& b = *brain_of(m);
        ai::set_global(b, brain_def(b.def), mobs::kMemoryHome, {{at.x, at.y, at.z}, g.dimension_});
        const mobs::ClassMask classes = mobs::kMobs[mobs::kMobOf[m.type]].classes;
        if (g.populate_equipment(slot, classes, g.special_multiplier(at))) g.finalize_shared(slot, group, reason);
    }

    static bool equip(Game& g, u32 slot, float) {
        g.set_mob_item(g.ents_.by_slot(slot), eq::kMainhand, ItemStack(it::kGoldenAxe, 1));
        return g.ents_.by_slot(slot) != kNone;
    }

    // wantsToPickUp: "itemStack.is(Items.GOLDEN_AXE) ? super.wantsToPickUp(level, itemStack) : false"
    static Answer wants(const Game&, u32, const ItemStack& stack) {
        return stack.item() == it::kGoldenAxe ? Answer::kSuper : Answer::kNo;
    }
};

constinit const ClassHooks kHooksPiglinBrute = {.step = ClassCode<PiglinBrute>::step,
                                                .hurt = ClassCode<PiglinBrute>::hurt,
                                                .finalize = ClassCode<PiglinBrute>::finalize,
                                                .equip = ClassCode<PiglinBrute>::equip,
                                                .wants = ClassCode<PiglinBrute>::wants};

}  // namespace server
