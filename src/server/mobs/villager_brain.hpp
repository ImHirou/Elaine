// SPDX-License-Identifier: GPL-3.0-or-later
// What a villager thinks (26.3: Villager.makeBrain and registerBrainGoals, VillagerGoalPackages, and the behaviours and sensors
// that nobody else has). Its packages are rows (tools/mcgen/mobs/villager_brain.py); here is what its kinds of them do, a
// function a method, by what they are about:
//
//   villager_places.cpp   a bed, a workplace, a bell: looked for, held, gone to, given up - and the way to a village
//   villager_work.cpp     what it does at its work
//   villager_sleep.cpp    its nights, and a young one on a bed
//   villager_raid.cpp     what frightens it, a bell that rings, a raid
//   villager_social.cpp   another villager, and a player
//   villager_senses.cpp   its sensors
//
// What it is and has - its trade, what it carries, what it thinks of whom - they ask of its class (server/mobs/villager.hpp),
// which includes this file. docs/conventions/mob-brains.md is the rule of both.
#pragma once

#include <span>

#include "server/mobs/class_hooks.hpp"
#include "server/mobs/place_map.hpp"
#include "world/poi.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace server {

// Which of its class's three brains one of this trade and age has: "if (isBaby()) PLAY else WORK", and in WORK "profession.is
// (FARMER)" (getWorkPackage). What else a package asks of the trade its behaviours ask of the villager as they run.
inline u32 villager_brain(u32 profession, bool baby) {
    if (baby) return mobs::kBrainVillagerBaby;
    return profession == proto::gen::villager_profession::kFarmer ? mobs::kBrainVillagerFarmer : mobs::kBrainVillager;
}

// ---- the fields of the behaviour objects that have any (nought, all of them, as the brain is made)
struct PlaceRetry {  // AcquirePoi.JitteredLinearRetry
    i64 last;        // previousAttemptTimestamp
    i64 next;        // nextScheduledAttemptTimestamp
    i32 delay;       // currentDelay
};
struct AcquireState {            // AcquirePoi
    i64 next_start;              // nextScheduledStart
    PlaceMap<PlaceRetry> tried;  // batchCache: places no way led to
};
struct CompetitorState {  // PoiCompetitorScan: what it last looked at (see there: vanilla keeps nothing)
    u32 list, jobs;
};
struct BedSearch {         // SetClosestHomeAsWalkTarget, NearestBedSensor
    i64 last_update;       // lastUpdate
    PlaceMap<i64> looked;  // batchCache: a bed that was looked at, until when
    i32 tried;             // triedCount
};
struct WorkState {   // WorkAtPoi
    i64 last_check;  // lastCheck
};
struct HarvestState {         // HarvestFarmland
    i64 next_ok;              // nextOkStartTime
    proto::BlockPos at;       // aboveFarmlandPos, if has_at
    i32 worked;               // timeWorkedSoFar
    proto::BlockPos all[27];  // validFarmlandAroundVillager
    u8 count;
    bool has_at;
};
struct BonemealState {   // UseBonemeal
    i64 next_cycle;      // nextWorkCycleTime
    i64 last_session;    // lastBonemealingSession: a tick of its own
    proto::BlockPos at;  // cropPos, if has_at
    i32 worked;          // timeWorkedSoFar
    bool has_at;
};
struct SleepState {  // SleepInBed
    i64 next_ok;     // nextOkStartTime
};
struct JumpOnBedState {   // JumpOnBed
    proto::BlockPos bed;  // targetBed, if has_bed
    i32 to_reach;         // remainingTimeToReachBed
    i32 jumps;            // remainingJumps
    i32 cooldown;         // remainingCooldownUntilNextJump
    bool has_bed;
    // ...and, in the first of a brain's: the fields of its NearestBedSensor, the one sensor there is that has any (a sensor has
    // no state of its own here).
    BedSearch sensor;
};
struct HiddenState {  // SetHiddenState
    i32 ticks;        // ticksHidden
};
struct CelebrateState {  // CelebrateVillagersSurvivedRaid
    i32 raid;            // currentRaid: its number
};
struct GiftState {    // GiveGiftToHero
    i64 since;        // timeSinceStart
    i32 next_beyond;  // timeUntilNextGift, less the six hundred it is made with
    bool given;       // giftGivenDuringThisRun
};
struct BarterState {  // TradeWithVillager
    u8 theirs, mine;  // trades: what a trade asks for and another does not - the two trades, as they were when it began
    bool any;
};
struct BirthState {  // VillagerMakeLove
    i64 at;          // birthTimestamp
};
struct ShowTradesState {   // ShowTradesToPlayer
    u16* shown;            // displayItems, as the places of their offers: on the heap, and given back with the brain
    entity::Handle whose;  // playerItemStack: who had it in the hand...
    u32 count, cap;
    i32 cycle;      // cycleCounter
    i32 index;      // displayIndex
    i32 look_time;  // lookTime
    u32 moved;      // ...how often that hand's had been put elsewhere by then (Inventory::hand_moved)
    u16 held;       // ...its item (nought, air, of one that is empty), if it has looked at all
    u8 hand;        // ...and in which place of the hotbar it was
    bool looked;
};

struct VillagerBrain;
template <>
struct ClassCode<VillagerBrain> {
    using Row = mobs::BehaviorRow;
    using T = Game::MobTick;

    // ---- what several of them ask
    static proto::BlockPos feet(const T& t) {  // blockPosition
        return {proto::floor_int(t.self.x), proto::floor_int(t.self.y), proto::floor_int(t.self.z)};
    }
    static proto::BlockPos block_of(const ai::Place& p) { return {p.pos[0], p.pos[1], p.pos[2]}; }
    static bool is_villager(const Game& g, u32 row) { return g.ents_.type[row] == proto::gen::entity_type::kVillager; }
    static double distance_sqr(const Game& g, u32 row, u32 to);
    static i32 manhattan(proto::BlockPos a, proto::BlockPos b);                 // Vec3i.distManhattan
    static bool closer(proto::BlockPos a, proto::BlockPos b, double distance);  // Vec3i.closerThan
    static ai::Memory* memory(T& t, u32 of) { return ai::memory_of(*t.brain, *t.def, of); }
    static void forget(T& t, u32 of) { ai::erase_memory(*t.brain, *t.def, of); }
    static void by_schedule(T& t);                                                 // Brain.updateActivityFromSchedule
    static u32 entity_in(T& t, u32 memory);                                        // whom a memory is of: kNone, nobody or gone
    static u32 valid_target(T& t, u32 memory, u32 type);                           // BehaviorUtils.targetIsValid
    static void walk_to(T& t, proto::BlockPos at, float speed, i32 close_enough);  // "new WalkTarget(pos, speed, close)"
    static bool no_blocks_above(T& t, proto::BlockPos at);                         // MoveToSkySeeingSpot.hasNoBlocksAbove

    // ---- villager_places.cpp
    static world::poi::Types places(const Game& g, u32 row, i32 kind);
    static bool sleeps_on(world::BlockState s);  // "is(BlockTags.VILLAGERS_CAN_SLEEP_ON_BED)"
    static bool taken(world::BlockState s);      // "getValue(AbstractBedBlock.OCCUPIED)"
    static void drop(T& t, ai::Path* path);
    static ai::Path* path_to(T& t, std::span<const world::poi::Record> places);  // AcquirePoi.findPathToPois
    static bool acquire(T& t, const Row& row, void* state);
    static void acquire_end(void* state);
    static bool validate(T& t, const Row& row, void* state);
    static bool compete(T& t, const Row& row, void* state);
    static bool wants_job_site(T& t, u32 other, proto::BlockPos at, u32 type);
    static bool yield(T& t, const Row& row, void* state);
    static bool to_potential_can_start(T& t, const Row& row, void* state);
    static bool to_potential_can_still_use(T& t, const Row& row, void* state);
    static void to_potential_tick(T& t, const Row& row, void* state);
    static void to_potential_stop(T& t, const Row& row, void* state);
    static bool assign(T& t, const Row& row, void* state);
    static bool reset(T& t, const Row& row, void* state);
    static bool walk_to_block(T& t, const Row& row, void* state);
    static bool to_village(T& t, const Row& row, void* state);
    static bool stroll(T& t, const Row& row, void* state);

    // ---- villager_work.cpp
    static bool at_job(T& t);
    static bool work_can_start(T& t, const Row& row, void* state);
    static void work_start(T& t, const Row& row, void* state);
    static bool work_can_still_use(T& t, const Row& row, void* state);
    static void bake(T& t);
    static void use_composter(T& t);
    static bool grown_crop(world::BlockState s);
    static bool growing_crop(world::BlockState s);
    static bool harvestable(T& t, proto::BlockPos at);
    static void pick_farmland(T& t, HarvestState& s);
    static void to_farmland(T& t, const HarvestState& s);
    static bool harvest_can_start(T& t, const Row& row, void* state);
    static void harvest_start(T& t, const Row& row, void* state);
    static bool harvest_can_still_use(T& t, const Row& row, void* state);
    static void harvest_tick(T& t, const Row& row, void* state);
    static void harvest_stop(T& t, const Row& row, void* state);
    static void pick_crop(T& t, BonemealState& s);
    static void to_crop(T& t, const BonemealState& s);
    static bool bonemeal_can_start(T& t, const Row& row, void* state);
    static void bonemeal_start(T& t, const Row& row, void* state);
    static bool bonemeal_can_still_use(T& t, const Row& row, void* state);
    static void bonemeal_tick(T& t, const Row& row, void* state);
    static void bonemeal_stop(T& t, const Row& row, void* state);

    // ---- villager_sleep.cpp
    static bool sleep_can_start(T& t, const Row& row, void* state);
    static void sleep_start(T& t, const Row& row, void* state);
    static bool sleep_can_still_use(T& t, const Row& row, void* state);
    static void sleep_stop(T& t, const Row& row, void* state);
    static void gets_up(T& t);  // stopSleeping, in the middle of its own thought
    static bool wake_up(T& t, const Row& row, void* state);
    static bool search_beds(T& t, BedSearch& s, proto::BlockPos& found);
    static bool to_closest_home(T& t, const Row& row, void* state);
    static void to_closest_home_end(void* state);
    static bool walk_inside(T& t, const Row& row, void* state);
    static bool jumpable(const T& t, proto::BlockPos at);
    static bool over_bed(const T& t);
    static bool jump_can_start(T& t, const Row& row, void* state);
    static void jump_start(T& t, const Row& row, void* state);
    static bool jump_can_still_use(T& t, const Row& row, void* state);
    static void jump_tick(T& t, const Row& row, void* state);
    static void jump_stop(T& t, const Row& row, void* state);
    static void jump_end(void* state);

    // ---- villager_raid.cpp
    static bool frightened(T& t);
    static void panic_start(T& t, const Row& row, void* state);
    static bool panic_can_still_use(T& t, const Row& row, void* state);
    static void panic_tick(T& t, const Row& row, void* state);
    static bool calm_down(T& t, const Row& row, void* state);
    static bool react_to_bell(T& t, const Row& row, void* state);
    static bool set_raid_status(T& t, const Row& row, void* state);
    static bool reset_raid_status(T& t, const Row& row, void* state);
    static bool ring_bell(T& t, const Row& row, void* state);
    static bool to_open_sky(T& t, const Row& row, void* state);
    static bool celebrate_can_start(T& t, const Row& row, void* state);
    static bool celebrate_can_still_use(T& t, const Row& row, void* state);
    static void celebrate_tick(T& t, const Row& row, void* state);
    static void celebrate_stop(T& t, const Row& row, void* state);
    static bool find_hiding_place(T& t, const Row& row, void* state);
    static bool hide(T& t, const Row& row, void* state);
    static bool raid_won(T& t);
    static bool raid_goes_on(T& t);

    // ---- villager_social.cpp
    static bool socialize(T& t, const Row& row, void* state);
    static bool barter_can_start(T& t, const Row& row, void* state);
    static void barter_start(T& t, const Row& row, void* state);
    static void barter_tick(T& t, const Row& row, void* state);
    static void barter_stop(T& t, const Row& row, void* state);
    template <class Pred>
    static void throw_half(T& t, u32 target_slot, Pred&& pred);  // throwHalfStack
    static bool breeding_possible(T& t);
    static bool love_can_start(T& t, const Row& row, void* state);
    static void love_start(T& t, const Row& row, void* state);
    static bool love_can_still_use(T& t, const Row& row, void* state);
    static void love_tick(T& t, const Row& row, void* state);
    static void love_stop(T& t, const Row& row, void* state);
    static void give_birth(T& t, u32 target_slot);
    static u64 chases(const Game& g, u32 row);
    static bool play_tag(T& t, const Row& row, void* state);
    static bool follow_can_start(T& t, const Row& row, void* state);
    static void follow(T& t, const Row& row, void* state);
    static void follow_stop(T& t, const Row& row, void* state);
    static void show(T& t, item::ItemStack stack, float chance);
    static void look_at_offers(T& t, ShowTradesState& s, u32 target);
    static bool show_can_start(T& t, const Row& row, void* state);
    static void show_start(T& t, const Row& row, void* state);
    static bool show_can_still_use(T& t, const Row& row, void* state);
    static void show_tick(T& t, const Row& row, void* state);
    static void show_stop(T& t, const Row& row, void* state);
    static void show_end(void* state);
    static u32 hero(T& t);
    static bool gift_can_start(T& t, const Row& row, void* state);
    static void gift_start(T& t, const Row& row, void* state);
    static bool gift_can_still_use(T& t, const Row& row, void* state);
    static void gift_tick(T& t, const Row& row, void* state);
    static void gift_stop(T& t, const Row& row, void* state);
    static void throw_gift(T& t, u32 target_slot);

    // ---- villager_senses.cpp
    static void sense_bed(T& t);
    static void sense_hostiles(T& t);
    static void sense_babies(T& t);
    static void sense_farmland(T& t);
    static void sense_golem(T& t);
};
using VillagerMind = ClassCode<VillagerBrain>;

}  // namespace server
