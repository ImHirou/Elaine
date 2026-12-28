// SPDX-License-Identifier: GPL-3.0-or-later
// What frightens a villager, a bell that rings, and a raid (server/mobs/villager_brain.hpp): when it runs, when it hides and
// where, how it knows of a raid (docs/conventions/raids.md, "What anybody asks"), and how it celebrates one that was won. That it
// has heard a bell is the bell's word (HEARD_BELL_TIME: server/blocks/bells.cpp).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows: VillagerPanicTrigger,
// VillagerCalmDown, ReactToBell, SetRaidStatus, ResetRaidStatus, RingBell, MoveToSkySeeingSpot, CelebrateVillagersSurvivedRaid,
// LocateHidingPlace, SetHiddenState, and the two questions of VillagerGoalPackages.getRaidPackage.
#include <optional>

#include "item/components.hpp"
#include "server/mobs/raids.hpp"
#include "server/mobs/villager.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_RECIPES_HPP

namespace server {

using namespace proto;
namespace poi = world::poi;

namespace {
constexpr u32 kNone = entity::kNone;
}

// ---------------------------------------------------------------------------- panic

bool VillagerMind::frightened(T& t) {  // VillagerPanicTrigger.isHurt, hasHostile
    return ai::has_memory(*t.brain, *t.def, mobs::kMemoryHurtBy) || ai::has_memory(*t.brain, *t.def, mobs::kMemoryNearestHostile);
}

// VillagerPanicTrigger, which begins whatever is: one that was hurt or sees whom it is afraid of leaves everything and panics.
void VillagerMind::panic_start(T& t, const Row&, void*) {
    if (!frightened(t)) return;
    if (!ai::is_active(*t.brain, mobs::kActivityPanic))
        for (const u32 of : {u32{mobs::kMemoryPath}, u32{mobs::kMemoryWalkTarget}, u32{mobs::kMemoryLookTarget},
                             u32{mobs::kMemoryBreedTarget}, u32{mobs::kMemoryInteractionTarget}})
            forget(t, of);
    ai::set_active_if_possible(*t.brain, *t.def, mobs::kActivityPanic);
}
bool VillagerMind::panic_can_still_use(T& t, const Row&, void*) { return frightened(t); }
void VillagerMind::panic_tick(T& t, const Row&, void*) {
    if (t.env.game_time % 100 == 0) Villagers::spawn_golem_if_needed(t, 3);
}
constinit const BehaviorOps kBehaviorOpsVillagerPanicTrigger = {
    .start = VillagerMind::panic_start, .can_still_use = VillagerMind::panic_can_still_use, .tick = VillagerMind::panic_tick};

// VillagerCalmDown.create(), its trigger: with nothing to be afraid of any more - and who hurt it more than six blocks off, or
// nobody - it goes back to what the time of day has for it.
bool VillagerMind::calm_down(T& t, const Row&, void*) {
    if (frightened(t)) return true;
    if (ai::Memory* const by = memory(t, mobs::kMemoryHurtByEntity)) {
        Behaviors::refresh(t.g, by->v.who);  // (one that is gone is where it last was)
        const double dx = by->v.who.at[0] - t.self.x, dy = by->v.who.at[1] - t.self.y, dz = by->v.who.at[2] - t.self.z;
        if (dx * dx + dy * dy + dz * dz <= 36.0) return true;
    }
    forget(t, mobs::kMemoryHurtBy);
    forget(t, mobs::kMemoryHurtByEntity);
    by_schedule(t);
    return true;
}
constinit const BehaviorOps kBehaviorOpsVillagerCalmDown = {.can_start = VillagerMind::calm_down};

// ---------------------------------------------------------------------------- the bell, a raid

// ReactToBell.create(), its trigger, of one that has heard a bell: it hides - but in a raid, where it knows what to do.
bool VillagerMind::react_to_bell(T& t, const Row&, void*) {
    if (!t.g.raid_at(feet(t))) ai::set_active_if_possible(*t.brain, *t.def, mobs::kActivityHide);
    return true;
}
constinit const BehaviorOps kBehaviorOpsReactToBell = {.can_start = VillagerMind::react_to_bell};

// SetRaidStatus.create(), its trigger, once in twenty looks: a raid about it is what it is at from now on - before its first wave
// and between two of them otherwise than in one.
bool VillagerMind::set_raid_status(T& t, const Row&, void*) {
    if (t.next_int(20) != 0) return false;
    if (const Raid* const raid = t.g.raid_at(feet(t))) {
        const u8 activity = !raid->first_wave_spawned() || raid->between_waves() ? mobs::kActivityPreRaid : mobs::kActivityRaid;
        t.brain->default_activity = activity;
        ai::set_active_if_possible(*t.brain, *t.def, activity);
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsSetRaidStatus = {.can_start = VillagerMind::set_raid_status};

// ResetRaidStatus.create(), its trigger, as seldom: no raid any more, or one that was stopped or lost.
bool VillagerMind::reset_raid_status(T& t, const Row&, void*) {
    if (t.next_int(20) != 0) return false;
    if (const Raid* const raid = t.g.raid_at(feet(t)); raid && !raid->stopped() && !raid->loss()) return true;
    t.brain->default_activity = mobs::kActivityIdle;
    by_schedule(t);
    return true;
}
constinit const BehaviorOps kBehaviorOpsResetRaidStatus = {.can_start = VillagerMind::reset_raid_status};

// RingBell.create(), its trigger, of one that has a bell to meet at: one time in twenty, three blocks from it, it rings it.
bool VillagerMind::ring_bell(T& t, const Row&, void*) {
    if (t.next_float() <= 0.95f) return false;  // BELL_RING_CHANCE
    const ai::Memory* const m = memory(t, mobs::kMemoryMeetingPoint);
    if (!m) return false;
    const BlockPos at = block_of(m->v.global);
    if (closer(at, feet(t), 3.0) && world::block_info_of(t.g.state_for_client(at)).kind == gen::block_kind::kBell)
        t.g.ring_bell(at, kNone, t.row);
    return true;
}
constinit const BehaviorOps kBehaviorOpsRingBell = {.can_start = VillagerMind::ring_bell};

// VillagerGoalPackages.raidExistsAndNotVictory, whose name says the contrary: "currentRaid != null && currentRaid.isVictory()";
// raidExistsAndActive: "currentRaid != null && currentRaid.isActive() && !currentRaid.isVictory() && !currentRaid.isLoss()".
bool VillagerMind::raid_won(T& t) {
    const Raid* const raid = t.g.raid_at(feet(t));
    return raid && raid->victory();
}
bool VillagerMind::raid_goes_on(T& t) {
    const Raid* const raid = t.g.raid_at(feet(t));
    return raid && raid->active && !raid->victory() && !raid->loss();
}
bool kPreFnRaidExistsAndNotVictory(Game::MobTick& t) { return VillagerMind::raid_won(t); }
bool kPreFnRaidExistsAndActive(Game::MobTick& t) { return VillagerMind::raid_goes_on(t); }

// ---------------------------------------------------------------------------- a raid that was won

// MoveToSkySeeingSpot.create(speedModifier), its trigger, of one that is under a roof: out, to the first of ten places drawn
// about it that have nothing over them.
bool VillagerMind::to_open_sky(T& t, const Row& row, void*) {
    const BlockPos me = feet(t);
    if (t.g.sees_sky(me)) return false;
    for (u32 i = 0; i < 10; ++i) {
        const i32 x = static_cast<i32>(t.next_int(20)) - 10, y = static_cast<i32>(t.next_int(6)) - 3;
        const BlockPos at{java_add(me.x, x), java_add(me.y, y), java_add(me.z, static_cast<i32>(t.next_int(20)) - 10)};
        if (!no_blocks_above(t, at)) continue;
        walk_to(t, at, row.f[0], 0);
        break;
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsMoveToSkySeeingSpot = {.can_start = VillagerMind::to_open_sky};

// CelebrateVillagersSurvivedRaid, under an open sky, for half a minute or until the raid is taken away: it cheers, and sends up
// rockets.
bool VillagerMind::celebrate_can_start(T& t, const Row&, void* state) {
    const BlockPos me = feet(t);
    const Raid* const raid = t.g.raid_at(me);
    static_cast<CelebrateState*>(state)->raid = raid ? raid->id : 0;
    return raid && raid->victory() && no_blocks_above(t, me);
}
bool VillagerMind::celebrate_can_still_use(T& t, const Row&, void* state) {
    const i32 id = static_cast<CelebrateState*>(state)->raid;
    const Raid* const raid = id != 0 ? t.g.raid_by_id(id) : nullptr;  // (null: it was stopped)
    return raid && !raid->stopped();
}
void VillagerMind::celebrate_tick(T& t, const Row&, void*) {
    Game& g = t.g;
    if (t.next_int(100) == 0) Villagers::play_celebrate_sound(g, t.row);
    if (t.next_int(200) != 0 || !no_blocks_above(t, feet(t))) return;
    const u32 colour = t.next_int(16), flight = t.next_int(3);
    // getFirework: "new Fireworks((byte) flightDuration, List.of(new FireworkExplosion(Shape.BURST, IntList.of(
    // FireworkExplosion.defaultFireworkTint(color)), IntList.of(), false, false)))", in the form of its codec
    constexpr u32 kBurst = 4;
    u8 bytes[32];
    u8* p = put_varint(put_varint(bytes, flight), 1);
    p = put_be32(put_varint(put_varint(p, kBurst), 1), gen::recipe::kDyeFirework[colour]);
    p = put_varint(p, 0);
    *p++ = 0, *p++ = 0;
    item::PatchBuilder patch;
    patch.set(item::component::kFireworks, {bytes, static_cast<usize>(p - bytes)});
    item::PatchId id = 0;
    if (patch.build(id) != item::Verdict::kOk || g.ents_.full()) return;
    const double from[3] = {t.self.x, t.self.y + static_cast<double>(t.self.eye_height), t.self.z};
    g.make_rocket(from, item::ItemStack(gen::item::kFireworkRocket, 1, id), t.row, false);
    t.row = g.ents_.by_slot(t.slot);
}
void VillagerMind::celebrate_stop(T& t, const Row&, void* state) {
    static_cast<CelebrateState*>(state)->raid = 0;
    by_schedule(t);
}
constinit const BehaviorOps kBehaviorOpsCelebrateVillagersSurvivedRaid = {.can_start = VillagerMind::celebrate_can_start,
                                                                          .can_still_use = VillagerMind::celebrate_can_still_use,
                                                                          .tick = VillagerMind::celebrate_tick,
                                                                          .stop = VillagerMind::celebrate_stop,
                                                                          .state_size = sizeof(CelebrateState)};

// ---------------------------------------------------------------------------- where it hides

// LocateHidingPlace.create(radius, speedModifier, closeEnoughDist), its trigger: by a bed - one it stands at, any within the
// radius, or its own.
bool VillagerMind::find_hiding_place(T& t, const Row& row, void*) {
    Game& g = t.g;
    const i32 radius = row.n[0], near = row.n[1];
    const BlockPos me = feet(t);
    const auto any = [](BlockPos) { return true; };
    std::optional<BlockPos> at = g.poi_.find(poi::only(poi::kHome), me, near + 1, poi::Occupancy::kAny, any);
    if (at && !Behaviors::near_center(*at, t, static_cast<double>(near))) at.reset();
    if (!at)
        at = g.poi_.random(poi::only(poi::kHome), me, radius, poi::Occupancy::kAny, any,
                           [&](u32 bound) { return t.next_int(bound); });
    if (!at)
        if (const ai::Memory* const home = memory(t, mobs::kMemoryHome)) at = block_of(home->v.global);
    if (!at) return true;
    for (const u32 of : {u32{mobs::kMemoryPath}, u32{mobs::kMemoryLookTarget}, u32{mobs::kMemoryBreedTarget},
                         u32{mobs::kMemoryInteractionTarget}})
        forget(t, of);
    ai::set_global(*t.brain, *t.def, mobs::kMemoryHidingPlace, {{at->x, at->y, at->z}, g.dimension_});
    if (!Behaviors::near_center(*at, t, static_cast<double>(near))) walk_to(t, *at, row.f[0], near);
    return true;
}
constinit const BehaviorOps kBehaviorOpsLocateHidingPlace = {.can_start = VillagerMind::find_hiding_place};

// SetHiddenState.create(seconds, closeEnoughDist), its trigger, of one that heard a bell and knows where to hide: when it has
// been there for so long, or fifteen seconds after the bell, that is over.
bool VillagerMind::hide(T& t, const Row& row, void* state) {
    HiddenState& s = *static_cast<HiddenState*>(state);
    const ai::Memory* const heard = memory(t, mobs::kMemoryHeardBellTime);
    const ai::Memory* const place = memory(t, mobs::kMemoryHidingPlace);
    if (!heard || !place) return false;
    if (s.ticks > row.n[0] || java_add(heard->v.time, i64{300}) <= t.env.game_time) {  // HIDE_TIMEOUT
        forget(t, mobs::kMemoryHeardBellTime);
        forget(t, mobs::kMemoryHidingPlace);
        by_schedule(t);
        s.ticks = 0;
    } else if (closer(block_of(place->v.global), feet(t), static_cast<double>(row.n[1]))) {
        ++s.ticks;
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsSetHiddenState = {.can_start = VillagerMind::hide, .state_size = sizeof(HiddenState)};

}  // namespace server
