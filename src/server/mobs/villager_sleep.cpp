// SPDX-License-Identifier: GPL-3.0-or-later
// A villager's nights, and what a young one does on a bed (server/mobs/villager_brain.hpp). How one lies in a bed and gets up is
// the bed's (server/blocks/beds.cpp: Game::lie_down, get_up; docs/conventions/beds-and-sleep.md).
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows: SleepInBed, WakeUp,
// SetClosestHomeAsWalkTarget (and what NearestBedSensor does as it does), InsideBrownianWalk, JumpOnBed.
#include <cmath>
#include <utility>

#include "base/among.hpp"
#include "server/mobs/villager.hpp"
#include "world/shapes.hpp"

namespace server {

using namespace proto;
namespace of_brain = proto::gen::mobs::villager_brain;
namespace poi = world::poi;

namespace {
constexpr u32 kNone = entity::kNone;
constexpr i32 kScanRange = 48;  // AcquirePoi.SCAN_RANGE
}  // namespace

// ---------------------------------------------------------------------------- SleepInBed

// checkExtraStartConditions: its bed is here and free, not two blocks off, and it was not woken in the last five seconds.
bool VillagerMind::sleep_can_start(T& t, const Row&, void*) {
    Game& g = t.g;
    const ai::Memory* const home = memory(t, mobs::kMemoryHome);
    if (g.is_passenger(t.row) || !home || home->v.global.dimension != g.dimension_) return false;
    if (const ai::Memory* const woken = memory(t, mobs::kMemoryLastWoken)) {
        const i64 since = java_sub(t.env.game_time, woken->v.time);
        if (since > 0 && since < 100) return false;  // COOLDOWN_AFTER_BEING_WOKEN
    }
    const BlockPos bed = block_of(home->v.global);
    if (!Behaviors::near_center(bed, t, 2.0)) return false;
    const world::BlockState state = g.state_for_client(bed);
    return sleeps_on(state) && !taken(state);
}

// start: the doors it has come through are shut behind it, and it lies down.
void VillagerMind::sleep_start(T& t, const Row&, void* state) {
    Game& g = t.g;
    if (t.env.game_time <= static_cast<SleepState*>(state)->next_ok) return;
    if (ai::has_memory(*t.brain, *t.def, mobs::kMemoryDoorsToClose)) Behaviors::close_doors(t, nullptr, nullptr);
    if (const ai::Memory* const home = memory(t, mobs::kMemoryHome)) {
        g.store_self(t.row, t.self);
        const bool lies = g.lie_down(t.row, block_of(home->v.global));
        if ((t.row = g.ents_.by_slot(t.slot)) == kNone) return;
        t.self = g.self_of(t.slot, t.row, g.kind_of(t.slot, t.row));  // (it is elsewhere, and small)
        if (lies) ai::set_time(*t.brain, *t.def, mobs::kMemoryLastSlept, t.env.game_time);
    }
    forget(t, mobs::kMemoryWalkTarget);
    forget(t, mobs::kMemoryCantReachWalkTargetSince);
}

// canStillUse: while it is time to rest, and it is on its bed.
bool VillagerMind::sleep_can_still_use(T& t, const Row&, void*) {
    const ai::Memory* const home = memory(t, mobs::kMemoryHome);
    if (!home || !ai::is_active(*t.brain, mobs::kActivityRest)) return false;
    const BlockPos bed = block_of(home->v.global);
    return t.self.y > static_cast<double>(bed.y) + 0.4 && Behaviors::near_center(bed, t, 1.14);
}

void VillagerMind::sleep_stop(T& t, const Row&, void* state) {
    if (!t.g.sleeping(t.row)) return;
    static_cast<SleepState*>(state)->next_ok = t.env.game_time + 40;
    gets_up(t);
}
constinit const BehaviorOps kBehaviorOpsSleepInBed = {.can_start = VillagerMind::sleep_can_start,
                                                      .start = VillagerMind::sleep_start,
                                                      .can_still_use = VillagerMind::sleep_can_still_use,
                                                      .stop = VillagerMind::sleep_stop,
                                                      .state_size = sizeof(SleepState)};

// (Behind it `t.row` is kNone if it is gone.)
void VillagerMind::gets_up(T& t) {
    Game& g = t.g;
    g.store_self(t.row, t.self);
    g.get_up(t.row);
    if ((t.row = g.ents_.by_slot(t.slot)) != kNone) t.self = g.self_of(t.slot, t.row, g.kind_of(t.slot, t.row));
}

// WakeUp.create(), its trigger, of one that sleeps when it is no longer time to: who sleeps through a panic, a raid, the bell.
bool VillagerMind::wake_up(T& t, const Row&, void*) {
    if (ai::is_active(*t.brain, mobs::kActivityRest) || !t.g.sleeping(t.row)) return false;
    gets_up(t);
    return true;
}
constinit const BehaviorOps kBehaviorOpsWakeUp = {.can_start = VillagerMind::wake_up};

// ---------------------------------------------------------------------------- the beds about it

// What SetClosestHomeAsWalkTarget and NearestBedSensor both do: of the beds within 48 blocks, whoever holds them, four are looked
// at that were not in the last two or three seconds, and the one it can get to is the answer. When nearly all have been, and none
// can be got to, the looking begins anew.
bool VillagerMind::search_beds(T& t, BedSearch& s, BlockPos& found) {
    Game& g = t.g;
    s.tried = 0;
    s.last_update = t.env.game_time + t.next_int(20);
    std::vector<poi::Record>& beds = g.poi_found_;
    g.poi_.find_all(poi::only(poi::kHome), feet(t), kScanRange, poi::Occupancy::kAny, beds, [&](BlockPos at) {
        if (s.looked.find(at) || ++s.tried >= 5) return false;
        s.looked.add(at) = s.last_update + 40;
        return true;
    });
    ai::Path* const path = path_to(t, beds);
    const bool reached = path && path->reached;
    if (path) found = path->target;
    drop(t, path);
    if (reached) return g.poi_.type_at(found) != poi::kNoType;
    if (s.tried < 5) s.looked.remove_if([&](i64 until) { return until < s.last_update; });
    return false;
}

// SetClosestHomeAsWalkTarget.create(speedModifier), its trigger, of one that has no bed and is not two blocks from any: it goes
// to one all the same, once in one to two seconds.
bool VillagerMind::to_closest_home(T& t, const Row& row, void* state) {
    BedSearch& s = *static_cast<BedSearch*>(state);
    if (java_sub(t.env.game_time, s.last_update) < 20) return false;
    const BlockPos me = feet(t);
    const auto nearest = t.g.poi_.find_closest(poi::only(poi::kHome), me, kScanRange, poi::Occupancy::kAny);
    if (!nearest) return false;
    const double dx = static_cast<double>(nearest->pos.x - me.x), dy = static_cast<double>(nearest->pos.y - me.y);
    const double dz = static_cast<double>(nearest->pos.z - me.z);
    if (dx * dx + dy * dy + dz * dz <= 4.0) return false;  // "distSqr(body.blockPosition()) <= 4.0"
    if (BlockPos bed; search_beds(t, s, bed)) walk_to(t, bed, row.f[0], 1);
    return true;
}
void VillagerMind::to_closest_home_end(void* state) { static_cast<BedSearch*>(state)->looked.release(); }
constinit const BehaviorOps kBehaviorOpsSetClosestHomeAsWalkTarget = {
    .can_start = VillagerMind::to_closest_home, .end = VillagerMind::to_closest_home_end, .state_size = sizeof(BedSearch)};

// InsideBrownianWalk.create(speedModifier), its trigger, of one that is under a roof: to one of the 27 blocks about it, itself
// among them, that is under one too and can be stood on.
bool VillagerMind::walk_inside(T& t, const Row& row, void*) {
    Game& g = t.g;
    const BlockPos me = feet(t);
    if (g.sees_sky(me)) return false;
    // "level.noCollision(body)": it is asked of each place, and is about where it stands
    if (!g.no_collision(g.box_of(t.row), t.row, t.self.who)) return true;
    i8 order[27];
    for (i32 i = 0; i < 27; ++i) order[i] = static_cast<i8>(i);
    for (u32 i = 27; i > 1; --i) std::swap(order[i - 1], order[t.next_int(i)]);  // Collections.shuffle
    for (const i8 i : order) {                                                   // (betweenClosed: x first, then y, then z)
        const BlockPos at{java_add(me.x, i % 3 - 1), java_add(me.y, i / 3 % 3 - 1), java_add(me.z, i / 9 - 1)};
        // loadedAndEntityCanStandOn: the top of its collision shape is whole
        if (g.sees_sky(at) || !world::collision_face_full(g.world_.block(at.x, at.y, at.z), world::kUp)) continue;
        walk_to(t, at, row.f[0], 0);
        break;
    }
    return true;
}
constinit const BehaviorOps kBehaviorOpsInsideBrownianWalk = {.can_start = VillagerMind::walk_inside};

// ---------------------------------------------------------------------------- JumpOnBed

bool VillagerMind::jumpable(const T& t, BlockPos at) {  // isJumpable: "is(BlockTags.VILLAGER_BABIES_CAN_JUMP_ON_BED)"
    return base::among(of_brain::kJumpsOn, world::block_of(t.g.state_for_client(at)));
}
bool VillagerMind::over_bed(const T& t) {  // onOrOverBed
    const BlockPos me = feet(t);
    return jumpable(t, me) || jumpable(t, {me.x, java_sub(me.y, 1), me.z});
}

// checkExtraStartConditions: "body.isBaby() && nearBed(level, body)" - near one it is, for it remembers one (its entry
// condition).
bool VillagerMind::jump_can_start(T& t, const Row&, void*) { return Behaviors::is_baby(t.g, t.row); }

void VillagerMind::jump_start(T& t, const Row& row, void* state) {
    JumpOnBedState& s = *static_cast<JumpOnBedState*>(state);
    const ai::Memory* const bed = memory(t, mobs::kMemoryNearestBed);
    if (!bed) return;
    s.bed = bed->v.pos, s.has_bed = true;
    s.to_reach = 100;
    s.jumps = 3 + static_cast<i32>(t.next_int(4));
    s.cooldown = 0;
    walk_to(t, s.bed, row.f[0], 0);
}

// canStillUse: it is young, the bed is one still, and it is tired neither of the way there nor of jumping.
bool VillagerMind::jump_can_still_use(T& t, const Row&, void* state) {
    const JumpOnBedState& s = *static_cast<JumpOnBedState*>(state);
    if (!Behaviors::is_baby(t.g, t.row) || !s.has_bed || !jumpable(t, s.bed)) return false;
    return over_bed(t) ? s.jumps > 0 : s.to_reach > 0;
}
void VillagerMind::jump_tick(T& t, const Row&, void* state) {
    JumpOnBedState& s = *static_cast<JumpOnBedState*>(state);
    if (!over_bed(t)) {
        --s.to_reach;
    } else if (s.cooldown > 0) {
        --s.cooldown;
    } else if (jumpable(t, feet(t))) {  // onBedSurface
        t.mind.bits |= ai::kJumpWish;   // getJumpControl().jump()
        --s.jumps;
        s.cooldown = 5;
    }
}
void VillagerMind::jump_stop(T&, const Row&, void* state) {
    JumpOnBedState& s = *static_cast<JumpOnBedState*>(state);
    s.has_bed = false;
    s.to_reach = s.jumps = s.cooldown = 0;
}
void VillagerMind::jump_end(void* state) { static_cast<JumpOnBedState*>(state)->sensor.looked.release(); }
constinit const BehaviorOps kBehaviorOpsJumpOnBed = {.can_start = VillagerMind::jump_can_start,
                                                     .start = VillagerMind::jump_start,
                                                     .can_still_use = VillagerMind::jump_can_still_use,
                                                     .tick = VillagerMind::jump_tick,
                                                     .stop = VillagerMind::jump_stop,
                                                     .end = VillagerMind::jump_end,
                                                     .state_size = sizeof(JumpOnBedState)};

}  // namespace server
