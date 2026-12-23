// SPDX-License-Identifier: GPL-3.0-or-later
// What of a dolphin is tables: its goals and in which order, whose hit it lets be, what it is fed, what is in the way of its
// leap, its young's size - each beside what the 26.3 jar says, written out here by hand. What it does in a game is the
// integration suite's (tests/integration/scenarios/dolphin.py), what a vanilla server shows of the same
// tools/vanilla/mob_probe.py's, part dolphin.
#include <gtest/gtest.h>

#include <algorithm>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "world/block.hpp"

#include "../states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace entity_type = proto::gen::entity_type;
namespace item_id = proto::gen::item;
namespace mobs = proto::gen::mobs;
namespace tables = proto::gen::mobs::dolphin;

const mobs::Mob& dolphin() { return mobs::kMobs[mobs::kMobOf[entity_type::kDolphin]]; }

// Dolphin.registerGoals, line by line.
TEST(Dolphin, ItsGoalsAreInTheirOrder) {
    ASSERT_NE(mobs::kMobOf[entity_type::kDolphin], mobs::kNoMob);
    const mobs::Mob& m = dolphin();
    const std::pair<u32, std::string_view> want[] = {{0, "BreathAirGoal"},
                                                     {0, "TryFindLiquidGoal"},
                                                     {1, "DolphinSwimToTreasureGoal"},
                                                     {2, "DolphinSwimWithPlayerGoal"},
                                                     {4, "RandomSwimmingGoal"},
                                                     {4, "RandomLookAroundGoal"},
                                                     {5, "LookAtPlayerGoal"},
                                                     {5, "DolphinJumpGoal"},
                                                     {6, "MeleeAttackGoal"},
                                                     {7, "MoveToItemGoal"},
                                                     {8, "PlayWithItemsGoal"},
                                                     {8, "FollowPlayerRiddenEntityGoal"},
                                                     {8, "FollowPlayerRiddenEntityGoal"},
                                                     {9, "AvoidEntityGoal"}};
    ASSERT_EQ(m.goal_count, std::size(want));
    for (u32 i = 0; i < m.goal_count; ++i) {
        const mobs::GoalRow& row = mobs::kRows[m.goals + i];
        EXPECT_EQ(row.priority, want[i].first) << i;
        EXPECT_EQ(std::string_view(row.name), want[i].second) << i;
    }
    // new DolphinJumpGoal(this, 10); FollowPlayerRiddenEntityGoal(this, AbstractBoat.class): the twenty-two boats and rafts, and
    // (this, AbstractNautilus.class): the two of those.
    EXPECT_EQ(mobs::kRows[m.goals + 7].n, 10);
    EXPECT_EQ(mobs::kRows[m.goals + 11].type_count, 22);
    EXPECT_EQ(mobs::kRows[m.goals + 12].type_count, 2);
}

// "new HurtByTargetGoal(this, Guardian.class).setAlertOthers()": a guardian's hit is let be, and an elder one's; the other
// dolphins hear of anybody else's.
TEST(Dolphin, AGuardiansHitIsLetBe) {
    const mobs::Mob& m = dolphin();
    ASSERT_EQ(m.target_count, 1);
    const mobs::GoalRow& row = mobs::kRows[m.targets];
    EXPECT_EQ(std::string_view(row.name), "HurtByTargetGoal");
    EXPECT_NE(row.select, 0);  // (kSelectFnNoGuardian, by its place in MOBS_SELECTORS)
    EXPECT_NE(row.opts & mobs::kOptAlert, 0);
    std::vector<u32> guardians(std::begin(tables::kGuardians), std::end(tables::kGuardians));
    std::vector<u32> both{entity_type::kElderGuardian, entity_type::kGuardian};
    std::sort(guardians.begin(), guardians.end()), std::sort(both.begin(), both.end());
    EXPECT_EQ(guardians, both);
}

TEST(Dolphin, IsFedFishRawAndCooked) {
    std::vector<u32> fed(std::begin(tables::kFishes), std::end(tables::kFishes));
    std::vector<u32> want{item_id::kCod,          item_id::kCookedCod,  item_id::kSalmon,
                          item_id::kCookedSalmon, item_id::kPufferfish, item_id::kTropicalFish};
    std::sort(fed.begin(), fed.end()), std::sort(want.begin(), want.end());
    EXPECT_EQ(fed, want);
}

// #blocks_dolphin_jump: a fence that holds water is in the way, and a slab; water is not, nor what grows in it.
TEST(Dolphin, WhatIsInTheWayOfALeap) {
    const auto in_the_way = [](std::string_view what) {
        const u32 block = world::block_of(state_of(what));
        return block / 64 < std::size(tables::kBlocksJump) && (tables::kBlocksJump[block / 64] >> (block % 64) & 1) != 0;
    };
    for (const char* what : {"minecraft:stone", "minecraft:oak_fence", "minecraft:stone_slab", "minecraft:tube_coral_block"})
        EXPECT_TRUE(in_the_way(what)) << what;
    for (const char* what :
         {"minecraft:water", "minecraft:air", "minecraft:kelp", "minecraft:seagrass", "minecraft:bubble_column"})
        EXPECT_FALSE(in_the_way(what)) << what;
}

// "EntityTypes.DOLPHIN.getDimensions().scale(0.65f).withEyeHeight(0.09375f)": of 0.9 by 0.6.
TEST(Dolphin, AYoungOneIsTwoThirdsOfIt) {
    EXPECT_FLOAT_EQ(dolphin().baby[0], 0.9f * 0.65f);
    EXPECT_FLOAT_EQ(dolphin().baby[1], 0.6f * 0.65f);
    EXPECT_FLOAT_EQ(dolphin().baby[2], 0.09375f);
    EXPECT_EQ(dolphin().offspring, entity_type::kDolphin);
    EXPECT_EQ(dolphin().max_head_x, 1);
    EXPECT_EQ(dolphin().max_head_y, 1);
}

}  // namespace
