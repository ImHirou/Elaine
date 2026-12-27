// SPDX-License-Identifier: GPL-3.0-or-later
// The wolf, of what asks no game: its rows and tables against what the 26.3 jar says
// (net.minecraft.world.entity.animal.wolf.Wolf: registerGoals; wolf_variant/, wolf_sound_variant/, the tags) - read there by
// hand, not by the generator -, and how worn its armor is where it cracks (Crackiness.WOLF_ARMOR).
#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <set>
#include <vector>

#include "../members.hpp"
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

namespace mobs = proto::gen::mobs;
namespace wolf = proto::gen::mobs::wolf;
namespace et = proto::gen::entity_type;
namespace reg = proto::reg;
namespace snd = proto::gen::sound;

const mobs::Mob& mob() { return mobs::kMobs[mobs::kMobOf[et::kWolf]]; }

struct Goal {
    int priority, kind;
    bool operator==(const Goal&) const = default;
};
std::vector<Goal> rows(u32 first, u32 count) {
    std::vector<Goal> of;
    for (u32 i = 0; i < count; ++i) of.push_back({mobs::kRows[first + i].priority, mobs::kRows[first + i].kind});
    return of;
}
std::set<u32> types(const mobs::GoalRow& row) { return {mobs::kTypes + row.types, mobs::kTypes + row.types + row.type_count}; }

TEST(Wolf, HasTheGoalsOfItsClass) {
    ASSERT_NE(mobs::kMobOf[et::kWolf], mobs::kNoMob);
    EXPECT_EQ(rows(mob().goals, mob().goal_count), (std::vector<Goal>{{1, mobs::kGoalFloat},
                                                                      {1, mobs::kGoalTamableAnimalPanic},
                                                                      {2, mobs::kGoalSitWhenOrderedTo},
                                                                      {3, mobs::kGoalWolfAvoidEntity},
                                                                      {4, mobs::kGoalLeapAtTarget},
                                                                      {5, mobs::kGoalMeleeAttack},
                                                                      {6, mobs::kGoalFollowOwner},
                                                                      {7, mobs::kGoalBreed},
                                                                      {8, mobs::kGoalWaterAvoidingRandomStroll},
                                                                      {9, mobs::kGoalBeg},
                                                                      {10, mobs::kGoalLookAtPlayer},
                                                                      {10, mobs::kGoalRandomLookAround}}));
    EXPECT_EQ(rows(mob().targets, mob().target_count), (std::vector<Goal>{{1, mobs::kGoalOwnerHurtByTarget},
                                                                          {2, mobs::kGoalOwnerHurtTarget},
                                                                          {3, mobs::kGoalHurtByTarget},
                                                                          {4, mobs::kGoalNearestAttackableTarget},
                                                                          {5, mobs::kGoalNonTameRandomTarget},
                                                                          {6, mobs::kGoalNonTameRandomTarget},
                                                                          {7, mobs::kGoalNearestAttackableTarget},
                                                                          {8, mobs::kGoalResetUniversalAngerTarget}}));
    const mobs::GoalRow* const at = mobs::kRows + mob().targets;
    EXPECT_EQ(types(at[4]), (std::set<u32>{et::kSheep, et::kRabbit, et::kFox}));  // PREY_SELECTOR
    EXPECT_EQ(types(at[5]), (std::set<u32>{et::kTurtle}));
    EXPECT_EQ(types(at[6]), (std::set<u32>{et::kSkeleton, et::kStray, et::kBogged, et::kParched, et::kWitherSkeleton}));
    // Llama.class: a trader's is one.
    EXPECT_EQ(types(mobs::kRows[mob().goals + 3]), (std::set<u32>{et::kLlama, et::kTraderLlama}));
}

// The `spawn_conditions` of wolf_variant/: each in a biome or a tag of them, and the pale one everywhere else.
TEST(Wolf, IsOfTheBiomeItIsMadeIn) {
    namespace biome = reg::worldgen_biome;
    namespace kind = reg::wolf_variant;
    static_assert(std::size(wolf::kVariantOf) == biome::kCount);
    std::vector<u32> of(biome::kCount, kind::kPale);
    of[biome::kSnowyTaiga] = kind::kAshen;
    of[biome::kOldGrowthPineTaiga] = kind::kBlack;
    of[biome::kOldGrowthSpruceTaiga] = kind::kChestnut;
    of[biome::kForest] = kind::kWoods;
    of[biome::kGrove] = kind::kSnowy;
    for (const u32 b : {biome::kBambooJungle, biome::kJungle, biome::kSparseJungle}) of[b] = kind::kRusty;
    for (const u32 b : {biome::kSavanna, biome::kSavannaPlateau, biome::kWindsweptSavanna}) of[b] = kind::kSpotted;
    for (const u32 b : {biome::kBadlands, biome::kErodedBadlands, biome::kWoodedBadlands}) of[b] = kind::kStriped;
    for (u32 b = 0; b < biome::kCount; ++b) EXPECT_EQ(wolf::kVariantOf[b], of[b]) << biome::kNames[b];
}

TEST(Wolf, HasAVoiceOfItsVariantAndAYoungOneItsOwn) {
    namespace voice = reg::wolf_sound_variant;
    ASSERT_EQ(std::size(wolf::kVoices), 2 * voice::count());
    const wolf::Voice& sad = wolf::kVoices[voice::kSad * 2];
    EXPECT_EQ(sad.growl, snd::kEntityWolfSadGrowl);
    EXPECT_EQ(sad.pant, snd::kEntityWolfSadPant);
    EXPECT_EQ(sad.whine, snd::kEntityWolfSadWhine);
    EXPECT_EQ(wolf::kVoices[voice::kClassic * 2].growl, snd::kEntityWolfGrowl);
    for (u32 v = 0; v < voice::kCount; ++v) {
        EXPECT_EQ(wolf::kVoices[v * 2 + 1].growl, snd::kEntityBabyWolfGrowl) << v;
        EXPECT_EQ(wolf::kVoices[v * 2 + 1].pant, snd::kEntityBabyWolfPant) << v;
        EXPECT_EQ(wolf::kVoices[v * 2 + 1].whine, snd::kEntityBabyWolfWhine) << v;
    }
}

TEST(Wolf, WearsEveryDyeAroundItsNeck) { EXPECT_EQ(members_of(wolf::kCollarDyes).size(), 16u); }

// "new Crackiness(0.95f, 0.69f, 0.32f)" of what is left of sixty-four: less than each.
TEST(Wolf, ArmorIsHeardToCrackThreeTimes) {
    std::vector<i32> at;
    for (i32 damage = 1; damage < 64; ++damage)
        if (server::wolf_armor_cracks(damage, 64) != server::wolf_armor_cracks(damage - 1, 64)) at.push_back(damage);
    EXPECT_EQ(at, (std::vector<i32>{4, 20, 44}));  // 60/64 = 0.9375, 44/64 = 0.6875, 20/64 = 0.3125
    EXPECT_EQ(server::wolf_armor_cracks(0, 64), 0u);
    EXPECT_EQ(server::wolf_armor_cracks(63, 64), 3u);
    // A stack whose components say another durability - nought, too: 0/0 is less than nothing.
    EXPECT_EQ(server::wolf_armor_cracks(0, 0), 0u);
    EXPECT_EQ(server::wolf_armor_cracks(1, 0), 3u);
}

}  // namespace
