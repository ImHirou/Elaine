// SPDX-License-Identifier: GPL-3.0-or-later
// A camel husk, with no game: what the generated rows say of it beside a camel's. What it does is
// tests/integration/scenarios/camel_husk.py's.
#include <gtest/gtest.h>

#include "../members.hpp"
#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

TEST(CamelHusk, IsACamelButForWhatItSays) {
    ASSERT_NE(mobs::kMobOf[entity_type::kCamelHusk], mobs::kNoMob);
    const mobs::Mob &husk = mobs::kMobs[mobs::kMobOf[entity_type::kCamelHusk]],
                    &camel = mobs::kMobs[mobs::kMobOf[entity_type::kCamel]];
    EXPECT_TRUE(husk.classes & mobs::kClassCamel);
    EXPECT_TRUE(husk.classes & mobs::kClassCamelHusk);
    EXPECT_FALSE(camel.classes & mobs::kClassCamelHusk);
    // One Brain, and no goals of either.
    EXPECT_NE(camel.brain, mobs::kNoBrain);
    EXPECT_EQ(husk.brain, camel.brain);
    EXPECT_EQ(husk.goal_count, 0);
    EXPECT_EQ(husk.target_count, 0);
    // removeWhenFarAway: "return true"; what AbstractHorse says of its voice, and Camel of its neck, is both's.
    EXPECT_FALSE(husk.stays);
    EXPECT_TRUE(camel.stays);
    EXPECT_EQ(husk.ambient_interval, camel.ambient_interval);
    EXPECT_EQ(husk.ambient_sound, proto::gen::sound::kEntityCamelHuskAmbient);
    EXPECT_EQ(husk.max_head_y, camel.max_head_y);
    // #camel_husk_food; getBreedOffspring: "return null"; canBeABaby: "return false" - and so no size of a young one's.
    EXPECT_EQ(members_of(husk.food), std::vector<u32>{proto::gen::item::kRabbitFoot});
    EXPECT_EQ(husk.offspring, mobs::kNoOffspring);
    EXPECT_EQ(husk.baby[0], 0.0f);
    EXPECT_NE(camel.baby[0], 0.0f);
}

// canFallInLove, canMate: "return false" - and a camel's class has nothing to say to either.
TEST(CamelHusk, LovesNobody) {
    const server::ClassHooks &husk = server::hooks_of(entity_type::kCamelHusk), &camel = server::hooks_of(entity_type::kCamel);
    EXPECT_TRUE(husk.may_love && husk.may_mate);
    EXPECT_FALSE(camel.may_love || camel.may_mate);
}
