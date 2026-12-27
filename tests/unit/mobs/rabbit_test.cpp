// SPDX-License-Identifier: GPL-3.0-or-later
// What a rabbit is by its tables (gen::mobs: tools/mcgen/mobs/rabbit.py), as far as that needs no game.
#include <gtest/gtest.h>

#include <span>

#include "../members.hpp"
#include "server/mobs/goals.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP

namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;
namespace biome = proto::reg::worldgen_biome;

namespace {
const mobs::Mob& rabbit() { return mobs::kMobs[mobs::kMobOf[et::kRabbit]]; }
}  // namespace

// Its goals in the order registerGoals adds them; and behind them what only the killer rabbit has, which are not there until
// setVariant says so (Mob::late, late_targets).
TEST(Rabbit, HasTheGoalsOfItsClassAndThoseOfAKiller) {
    const std::span<const mobs::GoalRow> goals{mobs::kRows + rabbit().goals, rabbit().goal_count};
    const std::span<const mobs::GoalRow> targets{mobs::kRows + rabbit().targets, rabbit().target_count};
    ASSERT_EQ(goals.size(), 12u);
    ASSERT_EQ(targets.size(), 3u);
    EXPECT_EQ(rabbit().late, 1);
    EXPECT_EQ(rabbit().late_targets, 3) << "any other rabbit is after nobody";
    constexpr u8 kKinds[] = {
        mobs::kGoalFloat,      mobs::kGoalClimbOnTopOfPowderSnow,    mobs::kGoalRabbitPanic,       mobs::kGoalBreed,
        mobs::kGoalTempt,      mobs::kGoalRabbitAvoidEntity,         mobs::kGoalRabbitAvoidEntity, mobs::kGoalRabbitAvoidEntity,
        mobs::kGoalRaidGarden, mobs::kGoalWaterAvoidingRandomStroll, mobs::kGoalLookAtPlayer,      mobs::kGoalMeleeAttack};
    constexpr u8 kPriorities[] = {1, 1, 1, 2, 3, 4, 4, 4, 5, 6, 11, 4};
    for (u32 i = 0; i < goals.size(); ++i) {
        EXPECT_EQ(goals[i].kind, kKinds[i]) << i;
        EXPECT_EQ(goals[i].priority, kPriorities[i]) << i;
    }
    // Whom it runs from, and how near: players within eight, wolves within ten, monsters within four.
    const auto from = [&](u32 i, u32 type) { return server::listed({mobs::kTypes + goals[i].types, goals[i].type_count}, type); };
    EXPECT_TRUE(from(5, et::kPlayer) && goals[5].f[0] == 8.0f && goals[5].speed == 2.2);
    EXPECT_TRUE(from(6, et::kWolf) && !from(6, et::kFox) && goals[6].f[0] == 10.0f);
    EXPECT_TRUE(from(7, et::kZombie) && from(7, et::kEnderman) && !from(7, et::kSlime) && goals[7].f[0] == 4.0f);
    EXPECT_EQ(goals[8].n, 1) << "RaidGardenGoal: verticalSearchRange";
    EXPECT_EQ(goals[8].speed, 0.699999988079071);
    EXPECT_EQ(goals[11].speed, 1.4);
    EXPECT_EQ(targets[0].kind, mobs::kGoalHurtByTarget);
    EXPECT_TRUE(targets[0].opts & mobs::kOptAlert);
    EXPECT_EQ(targets[1].kind, mobs::kGoalNearestAttackableTarget);
    EXPECT_TRUE(targets[1].opts & mobs::kOptPlayers);
    EXPECT_TRUE(server::listed({mobs::kTypes + targets[2].types, targets[2].type_count}, et::kWolf));
}

// BiomeTags.SPAWNS_WHITE_RABBITS, SPAWNS_GOLD_RABBITS; ItemTags.RABBIT_FOOD; BlockTags.SUPPORTS_CROPS.
TEST(Rabbit, HasTheCoatOfItsBiome) {
    EXPECT_TRUE(server::listed(mobs::rabbit::kWhiteBiomes, biome::kSnowyPlains));
    EXPECT_TRUE(server::listed(mobs::rabbit::kGoldBiomes, biome::kDesert));
    for (const u32 of : {biome::kPlains, biome::kFlowerForest, biome::kTaiga}) {
        EXPECT_FALSE(server::listed(mobs::rabbit::kWhiteBiomes, of));
        EXPECT_FALSE(server::listed(mobs::rabbit::kGoldBiomes, of));
    }
    namespace it = proto::gen::item;
    EXPECT_TRUE(server::is_food(rabbit(), it::kCarrot) && server::is_food(rabbit(), it::kDandelion));
    EXPECT_FALSE(server::is_food(rabbit(), it::kWheat));
    EXPECT_TRUE(server::listed(mobs::rabbit::kSupportsCrops, world::block_of(proto::gen::block::kFarmland)));
    EXPECT_EQ(members_of(mobs::rabbit::kSupportsCrops).size(), 1u);
}
