// SPDX-License-Identifier: GPL-3.0-or-later
// What a parrot is by its tables (gen::mobs: tools/mcgen/mobs/parrot.py), as far as that needs no game.
#include <gtest/gtest.h>

#include <algorithm>
#include <span>

#include "../members.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;
namespace sound = proto::gen::sound;

namespace {
const mobs::Mob& parrot() { return mobs::kMobs[mobs::kMobOf[et::kParrot]]; }
}  // namespace

// Parrot.MOB_SOUND_MAP, read of the jar: some of it by hand - and what is not in it.
TEST(Parrot, SaysWhatTheMonstersSay) {
    const auto says = [](u32 type) { return u32{mobs::parrot::kImitates[type]}; };
    EXPECT_EQ(says(et::kZombie), sound::kEntityParrotImitateZombie);
    EXPECT_EQ(says(et::kBlaze), sound::kEntityParrotImitateBlaze);
    EXPECT_EQ(says(et::kEnderDragon), sound::kEntityParrotImitateEnderDragon);
    EXPECT_EQ(says(et::kCaveSpider), sound::kEntityParrotImitateSpider)
        << "EntityTypes.CAVE_SPIDER, SoundEvents.PARROT_IMITATE_SPIDER";
    EXPECT_EQ(says(et::kHappyGhast), sound::kIntentionallyEmpty) << "EntityTypes.HAPPY_GHAST, SoundEvents.EMPTY";
    for (const u32 type : {et::kParrot, et::kCow, et::kPlayer, et::kEnderman, et::kZombifiedPiglin, et::kArmorStand})
        EXPECT_EQ(says(type), u32{mobs::parrot::kNoImitation}) << type;
    usize can = 0;
    for (u32 type = 0; type < et::kCount; ++type) can += says(type) != mobs::parrot::kNoImitation;
    EXPECT_EQ(can, std::size(mobs::parrot::kImitated));
    EXPECT_TRUE(std::is_sorted(std::begin(mobs::parrot::kImitated), std::end(mobs::parrot::kImitated)));
}

// #parrot_food tames it and #parrot_poisonous_food kills it - and neither is food of an animal's: there are no two in love.
TEST(Parrot, EatsSeedsAndNoCookies) {
    namespace it = proto::gen::item;
    EXPECT_TRUE(server::listed(mobs::parrot::kFood, it::kWheatSeeds));
    EXPECT_TRUE(server::listed(mobs::parrot::kFood, it::kTorchflowerSeeds));
    EXPECT_FALSE(server::listed(mobs::parrot::kFood, it::kCookie));
    EXPECT_FALSE(server::listed(mobs::parrot::kFood, it::kWheat));
    EXPECT_TRUE(server::listed(mobs::parrot::kPoisonousFood, it::kCookie));
    EXPECT_EQ(members_of(mobs::parrot::kPoisonousFood).size(), 1u);
    EXPECT_FALSE(server::is_food(parrot(), it::kWheatSeeds));
    EXPECT_EQ(parrot().baby[0], 0.0f) << "canBeABaby: no";
}

// Its goals in the order registerGoals adds them, and what each was made with.
TEST(Parrot, HasTheGoalsOfItsClass) {
    const std::span<const mobs::GoalRow> rows{mobs::kRows + parrot().goals, parrot().goal_count};
    ASSERT_EQ(rows.size(), 8u);
    EXPECT_EQ(parrot().target_count, 0);
    const auto is = [&](u32 i, u32 kind, u32 priority, u32 flags) {
        return rows[i].kind == kind && rows[i].priority == priority && rows[i].flags == flags;
    };
    EXPECT_TRUE(is(0, mobs::kGoalTamableAnimalPanic, 0, ai::kFlagMove));
    EXPECT_TRUE(is(1, mobs::kGoalFloat, 0, ai::kFlagJump));
    EXPECT_TRUE(is(2, mobs::kGoalLookAtPlayer, 1, ai::kFlagLook));
    EXPECT_TRUE(is(3, mobs::kGoalSitWhenOrderedTo, 2, ai::kFlagJump | ai::kFlagMove));
    EXPECT_TRUE(is(4, mobs::kGoalFollowOwner, 2, ai::kFlagMove | ai::kFlagLook));
    EXPECT_TRUE(is(5, mobs::kGoalParrotWander, 2, ai::kFlagMove));
    EXPECT_TRUE(is(6, mobs::kGoalLandOnOwnersShoulder, 3, 0));
    EXPECT_TRUE(is(7, mobs::kGoalFollowMob, 3, ai::kFlagMove | ai::kFlagLook));
    EXPECT_EQ(rows[7].speed, 1.0);
    EXPECT_EQ(rows[7].f[0], 3.0f);  // stopDistance
    EXPECT_EQ(rows[7].f[1], 7.0f);  // areaSize
}
