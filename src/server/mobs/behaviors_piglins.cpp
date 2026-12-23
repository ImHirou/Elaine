// SPDX-License-Identifier: GPL-3.0-or-later
// What the Brains of a piglin and of a piglin brute have to themselves (net.minecraft.world.entity.ai.sensing, .ai.behavior and
// .monster.piglin, 26.3), each read from the jar - one-shots all of them:
//   PiglinSpecificSensor, PiglinBruteSpecificSensor
//       what repels it; whom it hunts, is hunted by and is among; which player wears no gold, and which holds some
//   StartAdmiringItemIfSeen, StopHoldingItemIfNoLongerAdmiring, StopAdmiringIfItemTooFarAway,
//   StopAdmiringIfTiredOfTryingToReachItem
//       it sees something it loves and is about it for six seconds: until it has it, is through with it, or cannot get to it
//   StartHuntingHoglin, RememberIfHoglinWasKilled, StartCelebratingIfTargetDead
//       the hunt, and the feast behind it
//   CopyMemoryWithExpiry
//       whom it sees now it is about for a while: it flees from them, it would ride them
//   BackUpIfTooClose
//       with a crossbow it keeps its distance
//   Mount, DismountOrSkipMounting
//       a young one gets on a young hoglin, and off it
// and what the rows of both ask by a word (gen::mobs: kPrePiglin*, kFinderPiglin*, ...). What they do about it all - the anger,
// what is in a hand and in the pocket - is mob_piglins.cpp's.
#include "server/mobs/piglin_ai.hpp"

#include "ai/control.hpp"
#include "base/among.hpp"
#include "item/combat.hpp"
#include "world/shapes.hpp"
#include "worldgen/random.hpp"

#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

using namespace proto;
namespace entity_type = proto::gen::entity_type;
namespace eq = item::equip;
namespace of = mobs::piglins;

namespace {

constexpr u32 kNone = entity::kNone;
constexpr i32 kTimeBetweenHunts[2] = {600, 2400};  // PiglinAi.TIME_BETWEEN_HUNTS
constexpr float kChanceOfDance = 0.1f;             // PiglinAi.PROBABILITY_OF_CELEBRATION_DANCE
constexpr double kCloseEnoughToRide = 1.0;         // Mount.CLOSE_ENOUGH_TO_START_RIDING_DIST

// Entity.distanceToSqr(entity), of the mob whose tick it is
double distance_sqr(const Game::MobTick& t, const entity::Store& e, u32 other) {
    const double dx = t.self.x - e.x[other], dy = t.self.y - e.y[other], dz = t.self.z - e.z[other];
    return dx * dx + dy * dy + dz * dz;
}

bool nemesis(u32 type) { return type == entity_type::kWitherSkeleton || type == entity_type::kWither; }

// "brain.setMemory(type, Optional)", of an entity: `row`, or nobody.
void remember_or_forget(Game::MobTick& t, const entity::Store& e, u32 memory, u32 row) {
    if (row != kNone)
        ai::set_entity(*t.brain, *t.def, memory, e.handle(row));
    else
        ai::erase_memory(*t.brain, *t.def, memory);
}

}  // namespace

// ---------------------------------------------------------------------------- the sensors

// PiglinSpecificSensor.isValidRepellent: soul fire, a soul torch, a soul lantern - and a soul campfire that burns.
bool ClassCode<Piglin>::repels(world::BlockState s) {
    const u32 block = world::block_of(s);
    if (LIKELY(!base::among(of::kRepellents, block))) return false;
    return block != world::block_of(gen::block::kSoulCampfire) ||
           world::shapes::flag(s, world::block_info_of(s), gen::props::campfire::kLitStride);
}

// PiglinAi.findNearbyAdultPiglins: of whoever lives near it, seen or not, the grown ones of either kind.
void ClassCode<Piglin>::remember_nearby_adults(T& t) {
    const entity::Store& e = t.g.ents_;
    const ai::Memory* near = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestLivingEntities);
    ai::EntityList* adults = ai::list_memory(*t.brain, *t.def, mobs::kMemoryNearbyAdultPiglins, near ? near->v.list.count : 0);
    if (!adults) return;
    for (u32 i = 0; near && i < near->v.list.count; ++i) {
        const u32 row = e.resolve(near->v.list.items[i]);
        if (row == kNone) continue;
        const u32 type = e.type[row];
        if (type == entity_type::kPiglinBrute || (type == entity_type::kPiglin && adult(t.g, row)))
            adults->items[adults->count++] = near->v.list.items[i];
    }
    ai::commit_list(*t.brain, *t.def, mobs::kMemoryNearbyAdultPiglins);
}

// PiglinSpecificSensor.doTick. (Its walk is "visibleLivingEntities.findAll(entity -> true)": whether it sees them is asked of
// everybody in the list now, and holds for the second until the list is another.)
void ClassCode<Piglin>::sense(T& t) {
    Game& g = t.g;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const entity::Store& e = g.ents_;
    if (BlockPos at;
        Behaviors::nearest_repellent(g.world_, {floor_int(t.self.x), floor_int(t.self.y), floor_int(t.self.z)}, repels, at))
        ai::set_pos(b, d, mobs::kMemoryNearestRepellent, at);
    else
        ai::erase_memory(b, d, mobs::kMemoryNearestRepellent);
    u32 its_nemesis = kNone, huntable = kNone, baby_hoglin = kNone, zombified_one = kNone, no_gold = kNone, holds_gold = kNone;
    u32 hoglins = 0, piglins = 0;
    ai::Memory* seen = ai::memory_of(b, d, mobs::kMemoryNearestVisibleLivingEntities);
    ai::EntityList* adults = ai::list_memory(b, d, mobs::kMemoryNearestVisibleAdultPiglins, seen ? seen->v.list.count : 0);
    for (u32 i = 0; seen && i < seen->v.list.count; ++i) {
        ai::EntityList& list = seen->v.list;
        const u32 row = e.resolve(list.items[i]);
        if (row == kNone || !Behaviors::visible_at(t, list, i, row)) continue;
        const auto first = [row](u32& of_them) {
            if (of_them == kNone) of_them = row;
        };
        const u32 type = e.type[row];
        if (type == entity_type::kHoglin) {
            if (!adult(g, row)) {
                first(baby_hoglin);
            } else {
                ++hoglins;
                if (huntable == kNone && can_be_hunted(g, row)) huntable = row;
            }
        } else if (type == entity_type::kPiglinBrute || type == entity_type::kPiglin) {
            if (type == entity_type::kPiglin && !adult(g, row)) continue;
            if (adults) adults->items[piglins] = list.items[i];
            ++piglins;
        } else if (row < g.players_.size()) {
            if (no_gold == kNone && !safe_armor(g, row) && g.can_attack(t.row, row)) no_gold = row;
            if (holds_gold == kNone && holds_loved(g, row)) holds_gold = row;  // (a spectator is not among whom it sees)
        } else if (nemesis(type) && its_nemesis == kNone) {
            its_nemesis = row;
        } else if (zombified(type)) {
            first(zombified_one);
        }
    }
    remember_nearby_adults(t);
    remember_or_forget(t, e, mobs::kMemoryNearestVisibleNemesis, its_nemesis);
    remember_or_forget(t, e, mobs::kMemoryNearestVisibleHuntableHoglin, huntable);
    remember_or_forget(t, e, mobs::kMemoryNearestVisibleBabyHoglin, baby_hoglin);
    remember_or_forget(t, e, mobs::kMemoryNearestVisibleZombified, zombified_one);
    remember_or_forget(t, e, mobs::kMemoryNearestTargetablePlayerNotWearingGold, no_gold);
    remember_or_forget(t, e, mobs::kMemoryNearestPlayerHoldingWantedItem, holds_gold);
    if (adults) adults->count = piglins;
    ai::commit_list(b, d, mobs::kMemoryNearestVisibleAdultPiglins);
    ai::set_number(b, d, mobs::kMemoryVisibleAdultPiglinCount, static_cast<i32>(piglins));
    ai::set_number(b, d, mobs::kMemoryVisibleAdultHoglinCount, static_cast<i32>(hoglins));
}

// PiglinBruteSpecificSensor.doTick
void ClassCode<Piglin>::sense_as_a_brute(T& t) {
    const entity::Store& e = t.g.ents_;
    const u32 its_nemesis = Behaviors::visible_closest(t, [&](u32 row) { return nemesis(e.type[row]); });
    remember_nearby_adults(t);
    remember_or_forget(t, e, mobs::kMemoryNearestVisibleNemesis, its_nemesis);
}

void kSensorFnPiglinSpecificSensor(Game::MobTick& t) { ClassCode<Piglin>::sense(t); }
void kSensorFnPiglinBruteSpecificSensor(Game::MobTick& t) { ClassCode<Piglin>::sense_as_a_brute(t); }

// ---------------------------------------------------------------------------- what it admires

// StartAdmiringItemIfSeen: the item it wants is one it loves.
bool ClassCode<Piglin>::start_admiring(T& t, const Row& row, void*) {
    const u32 item = remembered(t, mobs::kMemoryNearestVisibleWantedItem);
    if (item == kNone || !base::among(of::kLoved, t.g.ents_.item[item].item())) return false;
    ai::set_flag(*t.brain, *t.def, mobs::kMemoryAdmiringItem, true, row.n[0]);
    return true;
}

// StopHoldingItemIfNoLongerAdmiring: with something in its off hand - and no shield.
bool ClassCode<Piglin>::stop_holding(T& t, const Row&, void*) {
    const ItemStack& held = t.g.equipment(t.row, eq::kOffhand);
    if (LIKELY(held.empty()) || item::blocks_of(held)) return false;
    stop_holding_off_hand(t, true);
    return true;
}

// StopAdmiringIfItemTooFarAway: with nothing in its off hand, and no such item within nine blocks. (One that is gone is near
// until its sensor looks again: vanilla's memory is the object, which stays where it was.)
bool ClassCode<Piglin>::stop_admiring_far(T& t, const Row& row, void*) {
    if (!t.g.equipment(t.row, eq::kOffhand).empty()) return false;
    if (has(t, mobs::kMemoryNearestVisibleWantedItem)) {
        const double far = static_cast<double>(row.n[0]);
        const u32 item = remembered(t, mobs::kMemoryNearestVisibleWantedItem);
        if (item == kNone || distance_sqr(t, t.g.ents_, item) < far * far) return false;
    }
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryAdmiringItem);
    return true;
}

// StopAdmiringIfTiredOfTryingToReachItem: ten seconds on its way to it, and it lets it be for as long.
bool ClassCode<Piglin>::stop_admiring_tired(T& t, const Row& row, void*) {
    if (!t.g.equipment(t.row, eq::kOffhand).empty()) return false;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    const ai::Memory* tried = ai::memory_of(b, d, mobs::kMemoryTimeTryingToReachAdmireItem);
    if (!tried) {
        ai::set_number(b, d, mobs::kMemoryTimeTryingToReachAdmireItem, 0);
    } else if (tried->v.number > row.n[0]) {
        ai::erase_memory(b, d, mobs::kMemoryAdmiringItem);
        ai::erase_memory(b, d, mobs::kMemoryTimeTryingToReachAdmireItem);
        ai::set_flag(b, d, mobs::kMemoryDisableWalkToAdmireItem, true, row.n[1]);
    } else {
        ai::set_number(b, d, mobs::kMemoryTimeTryingToReachAdmireItem, java_add(tried->v.number, 1));  // (a tag's number is any)
    }
    return true;
}

// ---------------------------------------------------------------------------- the hunt

// StartHuntingHoglin: a grown one of whom no other it sees has hunted of late - and none of them will again for a while. (Its row
// asks whether it hunts at all: Piglin.canHunt.)
bool ClassCode<Piglin>::start_hunting(T& t, const Row&, void*) {
    Game& g = t.g;
    const u32 hoglin = remembered(t, mobs::kMemoryNearestVisibleHuntableHoglin);
    if (hoglin == kNone || !adult(g, t.row)) return false;
    const ai::Memory* seen = ai::memory_of(*t.brain, *t.def, mobs::kMemoryNearestVisibleAdultPiglins);
    const u32 others = seen ? seen->v.list.count : 0;
    const auto brain_of_one = [&](u32 i, ai::Brain*& b, const ai::BrainDef*& d) {
        const u32 row = g.ents_.resolve(seen->v.list.items[i]);
        return row != kNone && Behaviors::brain_at(g, row, b, d);
    };
    for (u32 i = 0; i < others; ++i) {
        ai::Brain* b;
        const ai::BrainDef* d;
        if (brain_of_one(i, b, d) && ai::has_memory(*b, *d, mobs::kMemoryHuntedRecently)) return false;
    }
    set_anger_target(t, hoglin);
    dont_hunt_for_a_while(t);
    broadcast_anger_target(t, hoglin);
    for (u32 i = 0; i < others; ++i) {  // "nearestPiglins.forEach(PiglinAi::dontKillAnyMoreHoglinsForAWhile)"
        ai::Brain* b;
        const ai::BrainDef* d;
        if (brain_of_one(i, b, d)) ai::set_flag(*b, *d, mobs::kMemoryHuntedRecently, true, between(t, kTimeBetweenHunts));
    }
    return true;
}

// RememberIfHoglinWasKilled
bool ClassCode<Piglin>::remember_hoglin_killed(T& t, const Row&, void*) {
    const u32 target = Behaviors::attack_target(t);
    if (target != kNone && t.g.ents_.type[target] == entity_type::kHoglin && t.g.dead_or_dying(target)) dont_hunt_for_a_while(t);
    return true;
}

// PiglinAi.wantsToDance: over a hoglin, one time in ten - by the tick, and not by the piglin: those that see it die dance all of
// them or none ("RandomSource.createThreadLocalInstance(level.getGameTime()).nextFloat() < 0.1f").
bool ClassCode<Piglin>::wants_to_dance(const T& t, u32 killed) {
    if (t.g.ents_.type[killed] != entity_type::kHoglin) return false;
    worldgen::LegacyRandom random(t.env.game_time);
    return random.next_float() < kChanceOfDance;
}

// StartCelebratingIfTargetDead: whom it was after is dead: it is about that place for fifteen seconds, dancing or not, and angry
// no more - at a player for as long as the rule forgive_dead_players is on.
bool ClassCode<Piglin>::start_celebrating(T& t, const Row& row, void*) {
    Game& g = t.g;
    const u32 target = Behaviors::attack_target(t);
    if (target == kNone || !g.dead_or_dying(target)) return false;
    ai::Brain& b = *t.brain;
    const ai::BrainDef& d = *t.def;
    if (wants_to_dance(t, target)) ai::set_flag(b, d, mobs::kMemoryDancing, true, row.n[0]);
    if (ai::Memory* m = ai::set_memory(b, d, mobs::kMemoryCelebrateLocation, row.n[0]))
        m->v.pos = {floor_int(g.ents_.x[target]), floor_int(g.ents_.y[target]), floor_int(g.ents_.z[target])};
    if (target >= g.players_.size() || g.forgive_dead_players_) {
        ai::erase_memory(b, d, mobs::kMemoryAttackTarget);
        ai::erase_memory(b, d, mobs::kMemoryAngryAt);
    }
    return true;
}

// ---------------------------------------------------------------------------- what it sees it is about for a while

// CopyMemoryWithExpiry: whom one memory is of, another is from now on, for a time that is drawn. What it is asked first is the
// row's `pre` - and, where the row says how often (f), SetEntityLookTargetSometimes.Ticker.tickDownAndCheck: it counts only
// while all else would have it, from the start of an interval that is drawn as the last one ends.
bool ClassCode<Piglin>::copy_memory(T& t, const Row& row, void* state) {
    if (row.f[1] != 0.0f) {
        i32& until = static_cast<LookSometimesState*>(state)->until;
        if (until == 0) {
            until = between(t, {static_cast<i32>(row.f[0]), static_cast<i32>(row.f[1])}) - 1;
            return false;
        }
        if (--until != 0) return false;
    }
    const u32 whom = remembered(t, row.memory);
    const i64 duration = between(t, {row.n[0], row.n[1]});
    if (whom == kNone) return true;  // (gone since its sensor looked: nobody is copied, and the draw is made)
    if (row.memory2 == mobs::kMemoryAvoidTarget)
        flee_from(t, Behaviors::remember(t.g, whom), duration);
    else
        ai::set_entity(*t.brain, *t.def, row.memory2, t.g.ents_.handle(whom), duration);
    return true;
}

// BackUpIfTooClose: whom it is after and sees, nearer than that: it steps back, and looks at them.
bool ClassCode<Piglin>::back_up(T& t, const Row& row, void*) {
    const u32 target = Behaviors::attack_target(t);
    const double close = static_cast<double>(row.n[0]);
    if (target == kNone || !(distance_sqr(t, t.g.ents_, target) < close * close) || !Behaviors::visible_contains(t, target))
        return false;
    Behaviors::set_look_target(t, Behaviors::entity_tracker(t.g, target, true));
    Behaviors::strafe(t, -row.f[0], 0.0f);
    t.self.yaw = ai::rotate_if_necessary(t.self.yaw, t.self.head_yaw, 0.0f);
    return true;
}

// ---------------------------------------------------------------------------- a ride

// Mount: a block from it, it gets on; else it looks at it and goes there.
bool ClassCode<Piglin>::mount(T& t, const Row& row, void*) {
    Game& g = t.g;
    if (g.is_passenger(t.row)) return false;
    const u32 ride = remembered(t, mobs::kMemoryRideTarget);
    if (ride == kNone) return true;  // (gone: let be within the tick, by `dismount`)
    if (distance_sqr(t, g.ents_, ride) < kCloseEnoughToRide * kCloseEnoughToRide) {
        g.start_riding(t.row, ride);
        t.row = g.ents_.by_slot(t.slot);
        return true;
    }
    Behaviors::set_look_target(t, Behaviors::entity_tracker(g, ride, true));
    Behaviors::set_walk_target(t, Behaviors::entity_tracker(g, ride, false), row.f[0], 1);
    return true;
}

// PiglinAi.wantsToStopRiding: of what is a mob and is grown or dead, once either was hurt of late, and of a piglin that sits on
// nothing itself.
bool ClassCode<Piglin>::wants_to_stop_riding(const T& t, u32 ridden) {
    Game& g = t.g;
    const u32 type = g.ents_.type[ridden];
    if (!entity_type::kInfo[type].mob) return false;
    const auto was_hurt = [&](u32 row) {
        ai::Brain* b;
        const ai::BrainDef* d;
        return Behaviors::brain_at(g, row, b, d) && ai::has_memory(*b, *d, mobs::kMemoryHurtBy);
    };
    return adult(g, ridden) || !g.alive(ridden) || was_hurt(t.row) || was_hurt(ridden) ||
           (type == entity_type::kPiglin && !g.is_passenger(ridden));
}

// DismountOrSkipMounting: what it sits on - or, on foot, what it would - is not to be ridden any more: dead, eight blocks away,
// or for what wantsToStopRiding says.
bool ClassCode<Piglin>::dismount(T& t, const Row& row, void*) {
    Game& g = t.g;
    const u32 on = g.vehicle_of(t.row);
    if (on == kNone && !has(t, mobs::kMemoryRideTarget)) return false;
    const u32 vehicle = on != kNone ? on : remembered(t, mobs::kMemoryRideTarget);
    const double far = static_cast<double>(row.n[0]);
    if (vehicle != kNone && g.alive(vehicle) && distance_sqr(t, g.ents_, vehicle) < far * far &&
        !wants_to_stop_riding(t, vehicle))
        return false;
    if (on != kNone) get_off(t);
    ai::erase_memory(*t.brain, *t.def, mobs::kMemoryRideTarget);
    return true;
}

// ---------------------------------------------------------------------------- what the rows are made of

constinit const BehaviorOps kBehaviorOpsStartAdmiringItemIfSeen = {.can_start = ClassCode<Piglin>::start_admiring};
constinit const BehaviorOps kBehaviorOpsStopHoldingItemIfNoLongerAdmiring = {.can_start = ClassCode<Piglin>::stop_holding};
constinit const BehaviorOps kBehaviorOpsStopAdmiringIfItemTooFarAway = {.can_start = ClassCode<Piglin>::stop_admiring_far};
constinit const BehaviorOps kBehaviorOpsStopAdmiringIfTiredOfTryingToReachItem = {.can_start =
                                                                                      ClassCode<Piglin>::stop_admiring_tired};
constinit const BehaviorOps kBehaviorOpsStartHuntingHoglin = {.can_start = ClassCode<Piglin>::start_hunting};
constinit const BehaviorOps kBehaviorOpsRememberIfHoglinWasKilled = {.can_start = ClassCode<Piglin>::remember_hoglin_killed};
constinit const BehaviorOps kBehaviorOpsStartCelebratingIfTargetDead = {.can_start = ClassCode<Piglin>::start_celebrating};
constinit const BehaviorOps kBehaviorOpsCopyMemoryWithExpiry = {.can_start = ClassCode<Piglin>::copy_memory,
                                                                .state_size = sizeof(LookSometimesState)};
constinit const BehaviorOps kBehaviorOpsBackUpIfTooClose = {.can_start = ClassCode<Piglin>::back_up};
constinit const BehaviorOps kBehaviorOpsMount = {.can_start = ClassCode<Piglin>::mount};
constinit const BehaviorOps kBehaviorOpsDismountOrSkipMounting = {.can_start = ClassCode<Piglin>::dismount};

bool kPreFnPiglinHunts(Game::MobTick& t) { return ClassCode<Piglin>::can_hunt(t.g, t.row); }
bool kPreFnPiglinNearZombified(Game::MobTick& t) { return ClassCode<Piglin>::near_zombified(t); }
bool kPreFnPiglinHasCrossbow(Game::MobTick& t) { return ClassCode<Piglin>::has_crossbow(t); }
bool kPreFnPiglinDances(Game::MobTick& t) { return ClassCode<Piglin>::dances(t.g, t.row); }
bool kPreFnPiglinDoesNotDance(Game::MobTick& t) { return !ClassCode<Piglin>::dances(t.g, t.row); }
bool kPreFnPiglinOffHandFree(Game::MobTick& t) { return ClassCode<Piglin>::off_hand_free(t.g, t.row); }
bool kPreFnPiglinSeesNoGold(Game::MobTick& t) { return !ClassCode<Piglin>::has(t, mobs::kMemoryNearestPlayerHoldingWantedItem); }
bool kPreFnPiglinRides(Game::MobTick& t) { return ClassCode<Piglin>::rides(t); }
u32 kFinderFnPiglin(Game::MobTick& t) { return ClassCode<Piglin>::find_target(t); }
u32 kFinderFnPiglinBrute(Game::MobTick& t) { return ClassCode<Piglin>::find_brute_target(t); }
bool kStopFnPiglin(Game::MobTick& t, u32 target) { return ClassCode<Piglin>::find_target(t) != target; }
bool kStopFnPiglinBrute(Game::MobTick& t, u32 target) { return ClassCode<Piglin>::find_brute_target(t) != target; }
bool kForgetFnPiglinNearZombified(Game::MobTick& t) { return ClassCode<Piglin>::near_zombified(t); }
bool kForgetFnPiglinStopsFleeing(Game::MobTick& t) { return ClassCode<Piglin>::wants_to_stop_fleeing(t); }
bool kLookFnPiglinLovedItem(const Game& g, u32 who) { return ClassCode<Piglin>::holds_loved(g, who); }

}  // namespace server
