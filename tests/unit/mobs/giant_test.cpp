// SPDX-License-Identifier: GPL-3.0-or-later
// A giant, with no game: a Monster with nothing to do (net.minecraft.world.entity.monster.Giant). What it does not do is
// tests/integration/scenarios/giant.py's.
#include <gtest/gtest.h>

#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

TEST(Giant, IsAMonsterThatWantsNothing) {
    ASSERT_NE(mobs::kMobOf[entity_type::kGiant], mobs::kNoMob);
    const mobs::Mob& giant = mobs::kMobs[mobs::kMobOf[entity_type::kGiant]];
    EXPECT_TRUE(giant.classes & mobs::kClassMonster);
    EXPECT_EQ(giant.goal_count + giant.target_count + giant.late, 0);
    EXPECT_EQ(giant.brain, mobs::kNoBrain);
    // "level.getPathfindingCostFromLightLevels(pos)": the light, where any other monster has the dark.
    EXPECT_EQ(giant.walk_value, mobs::kWalkValueGiant);
    EXPECT_FALSE(giant.stays);
    EXPECT_FALSE(giant.peaceful);
    EXPECT_FALSE(giant.in_part);
    EXPECT_EQ(giant.ambient_sound, mobs::kNoSound);
}
