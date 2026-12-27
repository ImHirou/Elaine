// SPDX-License-Identifier: GPL-3.0-or-later
// The bee, with no game: the rows its mind is made of, what its class hands over, its tables, what an operator is told of it.
// (How it flies, and its navigation: fly_test.cpp.) What it does is tests/integration/scenarios/bee.py's.
#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

#include "entity/damage.hpp"
#include "proto/packets.hpp"
#include "server/mobs/class_hooks.hpp"
#include "world/block.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace server;
namespace gen = proto::gen;
namespace bee = proto::gen::mobs::bee;
namespace entity_type = proto::gen::entity_type;

namespace {

const mobs::Mob& bee_row() { return mobs::kMobs[mobs::kMobOf[entity_type::kBee]]; }

}  // namespace

// Bee.registerGoals, in its order.
TEST(Bee, ItsGoals) {
    const mobs::Mob& m = bee_row();
    std::vector<std::string> goals, targets;
    for (u32 i = 0; i < m.goal_count; ++i) {
        const mobs::GoalRow& r = mobs::kRows[m.goals + i];
        goals.push_back(std::to_string(r.priority) + " " + r.name);
    }
    for (u32 i = 0; i < m.target_count; ++i) {
        const mobs::GoalRow& r = mobs::kRows[m.targets + i];
        targets.push_back(std::to_string(r.priority) + " " + r.name);
    }
    EXPECT_EQ(goals,
              (std::vector<std::string>{"0 BeeAttackGoal", "1 BeeEnterHiveGoal", "2 BreedGoal", "3 TemptGoal",
                                        "3 ValidateHiveGoal", "3 ValidateFlowerGoal", "4 BeePollinateGoal", "5 FollowParentGoal",
                                        "5 BeeLocateHiveGoal", "5 BeeGoToHiveGoal", "6 BeeGoToKnownFlowerGoal",
                                        "7 BeeGrowCropGoal", "8 BeeWanderGoal", "9 FloatGoal"}));
    EXPECT_EQ(targets, (std::vector<std::string>{"1 BeeHurtByOtherGoal", "2 BeeBecomeAngryTargetGoal",
                                                 "3 ResetUniversalAngerTargetGoal"}));
    // "super(bee)": a HurtByTargetGoal is of what must be seen, and calls its kind ("setAlertOthers()"); "super(bee,
    // Player.class, 10, true, false, bee::isAngryAt)".
    const mobs::GoalRow &hurt = mobs::kRows[m.targets], &angry = mobs::kRows[m.targets + 1];
    EXPECT_TRUE(hurt.opts & mobs::kOptMustSee);
    EXPECT_TRUE(hurt.opts & mobs::kOptAlert);
    ASSERT_EQ(hurt.type_count, 1);
    EXPECT_EQ(mobs::kTypes[hurt.types], entity_type::kBee);
    EXPECT_TRUE(angry.opts & mobs::kOptPlayers);
    EXPECT_TRUE(angry.opts & mobs::kOptMustSee);
    EXPECT_TRUE(angry.opts & mobs::kSelectAngryAt);
    EXPECT_EQ(angry.n, 10);
    // "new BeeAttackGoal(this, 1.4f, true)"
    EXPECT_EQ(mobs::kRows[m.goals].speed, 1.399999976158142);
    EXPECT_TRUE(mobs::kRows[m.goals].opts & mobs::kOptFollowUnseen);
    EXPECT_EQ(m.nav, mobs::kNavBee);
    EXPECT_EQ(m.nav_length, 48.0f);
}

TEST(Bee, WhatItsClassHandsOver) {
    const ClassHooks& own = hooks_of(entity_type::kBee);
    EXPECT_TRUE(own.neutral && own.attack && own.hurt && own.step && own.after && own.made && own.loaded && own.write &&
                own.removed);
    EXPECT_EQ(own.immobile, nullptr);
    EXPECT_EQ(hooks_of(entity_type::kCow).neutral, nullptr);
}

// Bee.attractsBees and what it grows, by the tags; FlowerBlock.getBeeInteractionEffect.
TEST(Bee, FlowersAndCrops) {
    const auto block = [](u32 state) { return world::block_of(static_cast<world::BlockState>(state)); };
    EXPECT_TRUE(has(bee::kAttractive, block(gen::block::kPoppy)));
    EXPECT_TRUE(has(bee::kAttractive, block(gen::block::kOpenEyeblossom)));
    EXPECT_FALSE(has(bee::kAttractive, block(gen::block::kClosedEyeblossom)));
    EXPECT_FALSE(has(bee::kAttractive, block(gen::block::kGrassBlock)));
    EXPECT_EQ(block(bee::kSunflowerLower), block(gen::block::kSunflower));
    EXPECT_TRUE(has(bee::kGrowables, block(gen::block::kWheat)));
    EXPECT_TRUE(has(bee::kGrowables, block(gen::block::kCaveVinesPlant)));
    EXPECT_FALSE(has(bee::kGrowables, block(gen::block::kNetherWart)));
    // (A shut eyeblossom has it from its class, and is no food as the jar has the tag: Bee.mobInteract asks that first.)
    ASSERT_EQ(std::size(bee::kFlowerEffects), 3u);
    for (const bee::FlowerEffect& f : bee::kFlowerEffects) {
        const bool rose = f.item == gen::item::kWitherRose, shut = f.item == gen::item::kClosedEyeblossom;
        EXPECT_TRUE(rose || shut || f.item == gen::item::kOpenEyeblossom) << f.item;
        EXPECT_EQ(f.ticks, rose ? 40 : 25);
        EXPECT_EQ(is_food(bee_row(), f.item), !shut);
    }
    EXPECT_LT(bee::kStayFrom, bee::kStayUntil);
}

// DebugBeeInfo.STREAM_CODEC: an optional block position twice, a VarInt, a list of block positions.
TEST(Bee, WhatAnOperatorIsTold) {
    const proto::BlockPos hive{-5, 70, 9}, given_up[2] = {{1, 2, 3}, {-1, -2, -3}};
    u8 buf[64];
    const proto::cb::DebugBee told{&hive, nullptr, 300, given_up};
    const usize n = static_cast<usize>(told.encode(buf) - buf);
    EXPECT_LE(n, told.bound());
    proto::Reader r(buf, n);
    EXPECT_EQ(r.u8v(), 1);
    EXPECT_EQ(proto::unpack_block_pos(r.be64()), hive);
    EXPECT_EQ(r.u8v(), 0);
    EXPECT_EQ(r.varint(), 300u);
    EXPECT_EQ(r.varint(), 2u);
    EXPECT_EQ(proto::unpack_block_pos(r.be64()), given_up[0]);
    EXPECT_EQ(proto::unpack_block_pos(r.be64()), given_up[1]);
    EXPECT_TRUE(r.done());
}

// The stings that stick in somebody keep who has them from rest, as arrows do.
TEST(Bee, AStingIsCounted) {
    entity::Vitals v;
    EXPECT_TRUE(v.at_rest());
    v.stingers = 1;
    EXPECT_FALSE(v.at_rest());
}
