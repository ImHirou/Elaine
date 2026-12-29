// SPDX-License-Identifier: GPL-3.0-or-later
// What of a villager's mind needs no game: its three brains' rows, the day they go by, whom it is afraid of and what it gives a
// hero (tools/mcgen/mobs/villager_brain.py, held to VillagerGoalPackages of the 26.3 jar there; what is said here was read from
// it by hand), what it remembers of places (server/mobs/place_map.hpp), a way to any of several of them (ai/navigation.hpp), and
// a list that says that it is another (ai/brain.hpp). What it does in a game is the scenarios' (tests/integration/scenarios/
// villager_brain.py).
#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "ai/brain.hpp"
#include "ai/navigation.hpp"
#include "proto/frame.hpp"
#include "server/mobs/place_map.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_LOOT_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace world;
namespace blk = proto::gen::block;
namespace entity_type = proto::gen::entity_type;
namespace job = proto::gen::villager_profession;
namespace loot = proto::gen::loot;
namespace mobs = proto::gen::mobs;

namespace {

std::span<const mobs::BehaviorRow> rows_of(u32 brain) {
    return {mobs::kBehaviorRows + mobs::kBrains[brain].rows, mobs::kBrains[brain].row_count};
}
// Its rows of a kind, each as "<activity> <priority>" - or, of one that a gate chooses, "<activity> <priority> *<weight>".
std::vector<std::string> where(u32 brain, u32 kind) {
    std::vector<std::string> out;
    const auto rows = rows_of(brain);
    for (u32 r = 0; r < rows.size(); ++r)
        if (rows[r].kind == kind)
            out.push_back(std::string(mobs::kActivityNames[rows[r].activity]) + " " + std::to_string(rows[r].priority) +
                          (r < mobs::kBrains[brain].top ? "" : " *" + std::to_string(rows[r].weight)));
    return out;
}
using Rows = std::vector<std::string>;

constexpr u32 kGrown = mobs::kBrainVillager, kFarmer = mobs::kBrainVillagerFarmer, kYoung = mobs::kBrainVillagerBaby;

}  // namespace

// Villager.registerBrainGoals: "if (isBaby()) { setSchedule(BABY_VILLAGER_ACTIVITY); addActivity(PLAY, ..) } else {
// setSchedule(VILLAGER_ACTIVITY); addActivityWithConditions(WORK, .., JOB_SITE) }", and eight more that all of them have.
TEST(VillagerBrain, HasNineActivitiesAndAYoungOnePlays) {
    for (const u32 brain : {kGrown, kFarmer, kYoung}) {
        const mobs::Brain& b = mobs::kBrains[brain];
        std::map<std::string, std::string> asks;  // the activity, and which memories it asks for
        for (u32 i = 0; i < b.activity_count; ++i) {
            const mobs::ActivityRow& a = mobs::kActivityRows[b.activities + i];
            std::string of;
            for (u32 c = 0; c < a.condition_count; ++c) {
                EXPECT_EQ(mobs::kConditions[a.conditions + c].status, mobs::kStatusPresent);
                of += mobs::kMemoryNames[mobs::kConditions[a.conditions + c].memory];
            }
            EXPECT_EQ(a.erased_count, 0);
            asks[mobs::kActivityNames[a.activity]] = of;
        }
        std::map<std::string, std::string> expected{{"core", ""},  {"meet", "meeting_point"}, {"rest", ""}, {"idle", ""},
                                                    {"panic", ""}, {"pre_raid", ""},          {"raid", ""}, {"hide", ""}};
        if (brain == kYoung)
            expected["play"] = "";
        else
            expected["work"] = "job_site";
        EXPECT_EQ(asks, expected) << brain;
        EXPECT_EQ(b.schedule, brain == kYoung ? mobs::kScheduleBabyVillager : mobs::kScheduleVillager);
        EXPECT_EQ(b.update_count, 0) << "nothing of it chooses an activity by what it remembers: the day does";
    }
    EXPECT_EQ(mobs::kBrains[kGrown].of_class, 3) << "one class, which makes three";
}

// timeline/villager_schedule.json: when it is at what, at the tick of the day that begins it and the one before.
TEST(VillagerBrain, TheDayOfAVillager) {
    const auto at = [](bool young, i64 day) {
        return std::string_view(mobs::kActivityNames[ai::activity_at(
            young ? std::span<const mobs::ScheduleFrame>(mobs::kScheduleBabyVillagerActivityFrames)
                  : std::span<const mobs::ScheduleFrame>(mobs::kScheduleVillagerActivityFrames),
            day)]);
    };
    EXPECT_EQ(at(false, 9), "rest");
    EXPECT_EQ(at(false, 10), "idle");
    EXPECT_EQ(at(false, 1999), "idle");
    EXPECT_EQ(at(false, 2000), "work");
    EXPECT_EQ(at(false, 8999), "work");
    EXPECT_EQ(at(false, 9000), "meet");
    EXPECT_EQ(at(false, 11000), "idle");
    EXPECT_EQ(at(false, 12000), "rest");
    EXPECT_EQ(at(false, 24000 * 7 + 18000), "rest");
    EXPECT_EQ(at(true, 2999), "idle");
    EXPECT_EQ(at(true, 3000), "play");
    EXPECT_EQ(at(true, 6000), "idle");
    EXPECT_EQ(at(true, 10000), "play");
    EXPECT_EQ(at(true, 12000), "rest");
}

// Brain.availableBehaviorsByPriority: within one priority the activities are walked as a HashMap of sixteen buckets has them, and
// of two that share a bucket the one that was added later is first, for computeIfAbsent puts it ahead of what is there. (The list
// is what java.util.HashMap itself prints of the ten names, put in as Villager.BRAIN_PROVIDER lists them.) At night one asks for
// a bed to go to, or for a place in the village, before it asks for what lies about.
TEST(VillagerBrain, AsksRestBeforeCore) {
    constexpr std::string_view kAsJava[] = {"play", "rest", "core", "hide", "meet", "pre_raid", "idle", "work", "raid", "panic"};
    for (const u32 brain : {kGrown, kFarmer, kYoung}) {
        const auto rows = rows_of(brain);
        const auto at = [&](u32 r) { return std::ranges::find(kAsJava, mobs::kActivityNames[rows[r].activity]) - kAsJava; };
        u32 both = 0;  // priorities in which each of the two has something
        for (u32 r = 1; r < mobs::kBrains[brain].top; ++r) {
            EXPECT_GE(rows[r].priority, rows[r - 1].priority) << brain << " " << r;
            if (rows[r].priority != rows[r - 1].priority) continue;
            EXPECT_GE(at(r), at(r - 1)) << brain << " " << r;
            both += at(r) == 2 && at(r - 1) == 1;
        }
        EXPECT_EQ(both, 3u)
            << brain;  // the competitors and the walk home, who trades and the bed, what lies there and who has no bed
    }
}

// VillagerGoalPackages: what is where in them, of what a villager alone does.
TEST(VillagerBrain, WhatItDoesWhen) {
    for (const u32 brain : {kGrown, kFarmer, kYoung}) {
        EXPECT_EQ(where(brain, mobs::kBehaviorVillagerPanicTrigger), Rows{"core 0"});
        EXPECT_EQ(where(brain, mobs::kBehaviorWakeUp), Rows{"core 0"});
        EXPECT_EQ(where(brain, mobs::kBehaviorReactToBell), Rows{"core 0"});
        EXPECT_EQ(where(brain, mobs::kBehaviorSetRaidStatus), Rows{"core 0"});
        EXPECT_EQ(where(brain, mobs::kBehaviorPoiCompetitorScan), Rows{"core 2"});
        EXPECT_EQ(where(brain, mobs::kBehaviorAcquirePoi), (Rows{"core 6", "core 10", "core 10"}));
        EXPECT_EQ(where(brain, mobs::kBehaviorGoToPotentialJobSite), Rows{"core 7"});
        EXPECT_EQ(where(brain, mobs::kBehaviorYieldJobSite), Rows{"core 8"});
        EXPECT_EQ(where(brain, mobs::kBehaviorAssignProfessionFromJobSite), Rows{"core 10"});
        EXPECT_EQ(where(brain, mobs::kBehaviorResetProfession), Rows{"core 10"});
        EXPECT_EQ(where(brain, mobs::kBehaviorSleepInBed), Rows{"rest 3"});
        EXPECT_EQ(where(brain, mobs::kBehaviorTradeWithVillager), (Rows{"meet 3 *1", "idle 3 *1"}));
        EXPECT_EQ(where(brain, mobs::kBehaviorVillagerMakeLove), Rows{"idle 3 *1"});
        EXPECT_EQ(where(brain, mobs::kBehaviorVillagerCalmDown), Rows{"panic 0"});
        EXPECT_EQ(where(brain, mobs::kBehaviorRingBell), Rows{"pre_raid 0"});
        EXPECT_EQ(where(brain, mobs::kBehaviorSetHiddenState), Rows{"hide 0"});
        EXPECT_EQ(where(brain, mobs::kBehaviorCelebrateVillagersSurvivedRaid), Rows{"raid 0"});
        const Rows shows = where(brain, mobs::kBehaviorShowTradesToPlayer);
        EXPECT_EQ(shows, brain == kYoung ? (Rows{"idle 3", "meet 10"}) : (Rows{"idle 3", "meet 10", "work 10"})) << brain;
    }
    // getWorkPackage: a farmer works at a composter, and is at its field and its bone meal less often, by "is(FARMER) ? 2 : 5"
    // and "? 4 : 7" - of whom only a farmer does anything there.
    EXPECT_EQ(where(kGrown, mobs::kBehaviorWorkAtPoi), Rows{"work 5 *7"});
    EXPECT_EQ(where(kGrown, mobs::kBehaviorWorkAtComposter), Rows{});
    EXPECT_EQ(where(kGrown, mobs::kBehaviorHarvestFarmland), Rows{"work 5 *5"});
    EXPECT_EQ(where(kGrown, mobs::kBehaviorUseBonemeal), Rows{"work 5 *7"});
    EXPECT_EQ(where(kFarmer, mobs::kBehaviorWorkAtPoi), Rows{});
    EXPECT_EQ(where(kFarmer, mobs::kBehaviorWorkAtComposter), Rows{"work 5 *7"});
    EXPECT_EQ(where(kFarmer, mobs::kBehaviorHarvestFarmland), Rows{"work 5 *2"});
    EXPECT_EQ(where(kFarmer, mobs::kBehaviorUseBonemeal), Rows{"work 5 *4"});
    for (const u32 kind : {mobs::kBehaviorWorkAtPoi, mobs::kBehaviorWorkAtComposter, mobs::kBehaviorHarvestFarmland})
        EXPECT_EQ(where(kYoung, kind), Rows{});
    // getPlayPackage, and the bed that is idly jumped on: JumpOnBed asks for a bed that only a young one's sensor finds.
    EXPECT_EQ(where(kYoung, mobs::kBehaviorPlayTagWithOtherKids), Rows{"play 5"});
    EXPECT_EQ(where(kYoung, mobs::kBehaviorJumpOnBed), (Rows{"idle 2 *1", "play 5 *2"}));
    EXPECT_EQ(where(kGrown, mobs::kBehaviorPlayTagWithOtherKids), Rows{});
}

// VillagerHostilesSensor.ACCEPTABLE_DISTANCE_FROM_HOSTILES.
TEST(VillagerBrain, WhomItIsAfraidOf) {
    const std::map<u32, u32> far{{entity_type::kDrowned, 8},  {entity_type::kEvoker, 12},     {entity_type::kFrostbite, 8},
                                 {entity_type::kHusk, 8},     {entity_type::kIllusioner, 12}, {entity_type::kPillager, 15},
                                 {entity_type::kRavager, 12}, {entity_type::kVex, 8},         {entity_type::kVindicator, 10},
                                 {entity_type::kZoglin, 10},  {entity_type::kZombie, 8},      {entity_type::kZombieVillager, 8}};
    for (u32 type = 0; type < entity_type::kCount; ++type) {
        const auto it = far.find(type);
        EXPECT_EQ(mobs::villager_brain::kFears[type], it == far.end() ? 0u : it->second) << entity_type::kNames[type];
    }
}

// GiveGiftToHero.GIFTS: a table a trade - "getOrDefault(profession, UNEMPLOYED_GIFT)" of who has none, and of a nitwit.
TEST(VillagerBrain, WhatItsTradeGivesAHero) {
    static constexpr unsigned short kGifts[] = {
#define OF_TRADE(who) loot::kGift##who,
        VILLAGER_GIFTS(OF_TRADE)
#undef OF_TRADE
    };
    ASSERT_EQ(std::size(kGifts), job::kCount);
    EXPECT_EQ(kGifts[job::kNone], loot::kGiftUnemployed);
    EXPECT_EQ(kGifts[job::kNitwit], loot::kGiftUnemployed);
    EXPECT_EQ(kGifts[job::kArmorer], loot::kGiftArmorer);
    EXPECT_EQ(kGifts[job::kLibrarian], loot::kGiftLibrarian);
    EXPECT_EQ(kGifts[job::kWeaponsmith], loot::kGiftWeaponsmith);
    std::vector<unsigned short> all(std::begin(kGifts), std::end(kGifts));
    std::sort(all.begin(), all.end());
    EXPECT_EQ(std::unique(all.begin(), all.end()) - all.begin(), 14) << "thirteen trades' and the one of who has none";
    EXPECT_FALSE(std::ranges::contains(all, loot::kGiftBaby));
}

TEST(VillagerBrain, PlacesAreRememberedByTheBlock) {
    server::PlaceMap<i64> map{};
    std::map<std::tuple<i32, i32, i32>, i64> model;
    EXPECT_EQ(map.find({0, 0, 0}), nullptr) << "nothing is in it, and nothing on the heap";
    EXPECT_EQ(map.entries, nullptr);
    map.remove_if([](i64) { return true; });
    map.clear();
    // Far apart, next to each other, and below nought.
    u32 at = 1;
    const auto draw = [&at](i32 from, i32 to) {
        at = at * 1664525u + 1013904223u;
        return from + static_cast<i32>((at >> 8) % static_cast<u32>(to - from + 1));
    };
    for (i64 i = 0; i < 400; ++i) {
        const bool far = i % 3 == 0;
        const proto::BlockPos p{draw(-8, 8) * (far ? 1000003 : 1), draw(-64, 100), draw(-8, 8) * (far ? -1000003 : 1)};
        if (map.find(p)) continue;
        map.add(p) = i;
        model[{p.x, p.y, p.z}] = i;
    }
    ASSERT_GT(model.size(), 350u);
    EXPECT_EQ(map.count, model.size());
    EXPECT_GE(map.size, 2 * map.count);
    const auto same = [&] {
        for (const auto& [p, v] : model) {
            const i64* found = map.find({std::get<0>(p), std::get<1>(p), std::get<2>(p)});
            ASSERT_NE(found, nullptr);
            EXPECT_EQ(*found, v);
        }
        EXPECT_EQ(map.count, model.size());
    };
    same();
    map.remove_if([](i64 v) { return v % 3 == 1; });
    std::erase_if(model, [](const auto& e) { return e.second % 3 == 1; });
    same();
    for (i64 v = 1; v < 400; v += 3)  // (what is gone is not found by what stood behind it)
        for (u32 i = 0; i < map.size; ++i) EXPECT_FALSE(map.entries[i].taken && map.entries[i].of == v) << v;
    map.clear();
    EXPECT_EQ(map.find({1, 2, 3}), nullptr);
    map.add({1, 2, 3});
    EXPECT_EQ(*map.find({1, 2, 3}), 0) << "a new one begins as nought";
    map.release();
    EXPECT_EQ(map.entries, nullptr);
    EXPECT_EQ(map.count, 0u);
}

namespace {

struct Meadow {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    ai::PathScratch scratch;
    ai::PathPool pool;
    ai::Mind mind;
    ai::Self self{};
    ai::NavEnv env{dim, scratch, pool, 100};
    Meadow() {
        for (i32 cx = -3; cx <= 3; ++cx)
            for (i32 cz = -3; cz <= 3; ++cz) dim.ticking(cx, cz);
        ai::nav_init(mind.nav, 16.0);  // Mob.createMobAttributes: FOLLOW_RANGE - and its way may be three times as long:
        ai::nav_set_required_length(mind.nav, 48.0f, 16.0f);  // Villager: "getNavigation().setRequiredPathLength(48.0f)"
        self.x = 0.5, self.y = -60.0, self.z = 0.5;
        self.width = 0.6f, self.height = 1.95f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
        self.on_ground = true, self.max_fall = 3;
        self.malus = mobs::kMalus[0];
        self.who.somebody = true, self.who.bottom = self.y;
    }
    void put(i32 x, i32 y, i32 z, u32 block) { dim.set_block(x, y, z, static_cast<BlockState>(block_info(block).default_state)); }
    // Where it goes, of these; {0, 0, 0}: nowhere.
    proto::BlockPos chosen(std::vector<proto::BlockPos> of, i32 reach, bool reaches = true) {
        mind.nav.has_target = false;
        ai::Path* path = ai::nav_create_path_to_any(mind, self, env, of, reach);
        if (!path) return {0, 0, 0};
        EXPECT_EQ(path->reached, reaches);
        const proto::BlockPos target = path->target;
        pool.drop(path);
        return target;
    }
};

}  // namespace

// PathNavigation.createPath(Set, reachRange), of the places AcquirePoi has found: the one the shortest way leads to, whatever the
// order they were found in - and one it is on its way to already is where it goes on going.
TEST(VillagerBrain, AWayToAnyOfThem) {
    Meadow m;
    EXPECT_EQ(m.chosen({{9, -60, 0}, {0, -60, -5}, {-20, -60, 3}}, 1), (proto::BlockPos{0, -60, -5}));
    EXPECT_EQ(m.chosen({{-20, -60, 3}, {0, -60, -5}, {9, -60, 0}}, 1), (proto::BlockPos{0, -60, -5}));
    EXPECT_EQ(m.chosen({}, 1), (proto::BlockPos{0, 0, 0}));
    // In a passage one block wide, a place in either of its walls: the same step is beside both, and which of them it is does not
    // hang on who was named first.
    for (i32 x = 0; x <= 8; ++x)
        for (const i32 z : {-1, 1})
            for (i32 y = -60; y <= -58; ++y) m.put(x, y, z, blk::kStone);
    const proto::BlockPos left{6, -60, 1}, right{6, -60, -1};
    const proto::BlockPos one = m.chosen({left, right}, 1);
    EXPECT_TRUE(one == left || one == right);
    EXPECT_EQ(m.chosen({right, left}, 1), one);
    // The place itself, not the ground under it: nothing leads to a bed ten blocks up, and the way ends below it.
    EXPECT_EQ(m.chosen({{4, -50, 0}}, 1, false), (proto::BlockPos{4, -50, 0}));

    ai::Path* path = ai::nav_create_path_to_any(m.mind, m.self, m.env, std::vector<proto::BlockPos>{{8, -60, 0}}, 1);
    ASSERT_NE(path, nullptr);
    ASSERT_TRUE(ai::nav_move_to(m.mind, m.self, m.env, path, 0.5));
    EXPECT_EQ(ai::nav_create_path_to_any(m.mind, m.self, m.env, std::vector<proto::BlockPos>{{1, -60, 0}, {8, -60, 0}}, 1), path)
        << "\"path != null && !path.isDone() && targets.contains(targetPos)\"";
    ai::nav_stop(m.mind.nav, m.pool);
}

// PoiCompetitorScan is through with a list when it has looked at it once: the list's stamp says that it is another.
TEST(VillagerBrain, AListSaysThatItIsAnother) {
    mobs::Brain type{};
    for (unsigned char& slot : type.slot_of) slot = mobs::kNoSlot;
    constexpr u32 kNear = mobs::kMemoryNearestLivingEntities;
    type.slot_of[kNear] = 0, type.memory_count = 1;
    ai::BrainDef def{};
    def.type = &type;
    alignas(8) u8 storage[sizeof(ai::Brain) + 16 + sizeof(ai::Memory)]{};
    def.memories_at = static_cast<u16>((sizeof(ai::Brain) + 7u) & ~usize{7});
    def.size = sizeof storage;
    ai::Brain& b = *reinterpret_cast<ai::Brain*>(storage);
    u32 before = 0;
    for (u32 i = 0; i < 3; ++i) {
        ai::EntityList* list = ai::list_memory(b, def, kNear, 4);
        ASSERT_NE(list, nullptr);
        list->items[list->count++] = 77;  // (the same one each time)
        ai::commit_list(b, def, kNear);
        const ai::Memory* m = ai::memory_of(b, def, kNear);
        ASSERT_NE(m, nullptr);
        EXPECT_NE(m->v.list.stamp, before);
        before = m->v.list.stamp;
    }
    ai::free_lists(b, def);
}
