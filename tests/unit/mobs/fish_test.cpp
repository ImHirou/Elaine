// SPDX-License-Identifier: GPL-3.0-or-later
// The fish, of what asks no game: their rows against what the 26.3 jar says (net.minecraft.world.entity.animal.fish:
// registerGoals, createNavigation, the sounds; tags/entity_type/not_scary_for_pufferfish.json) - read there by hand, not by the
// generator -, and that each class's code is behind its hooks.
#include <gtest/gtest.h>

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <vector>

#include "server/mobs/class_hooks.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;

const mobs::Mob& mob(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }

// The priorities of its goals, by the order they are added in.
std::vector<int> priorities(u32 type) {
    std::vector<int> of;
    const mobs::Mob& m = mob(type);
    for (u32 i = 0; i < m.goal_count; ++i) of.push_back(mobs::kRows[m.goals + i].priority);
    return of;
}

TEST(Fish, HaveTheGoalsOfTheirClasses) {
    // AbstractFish.registerGoals: 0 PanicGoal, 2 AvoidEntityGoal, 4 FishSwimGoal; AbstractSchoolingFish: "super", 5
    // FollowFlockLeaderGoal; Pufferfish: "super", 1 PufferfishPuffGoal.
    for (const u32 type : {et::kCod, et::kSalmon, et::kTropicalFish})
        EXPECT_EQ(priorities(type), (std::vector<int>{0, 2, 4, 5})) << type;
    EXPECT_EQ(priorities(et::kPufferfish), (std::vector<int>{0, 2, 4, 1}));
    for (const u32 type : {et::kCod, et::kSalmon, et::kTropicalFish, et::kPufferfish}) {
        const mobs::GoalRow& avoid = mobs::kRows[mob(type).goals + 1];
        EXPECT_EQ(avoid.f[0], 8.0f);
        EXPECT_EQ(avoid.speed, 1.6);
        EXPECT_EQ(avoid.speed2, 1.4);
        ASSERT_EQ(avoid.type_count, 1);
        EXPECT_EQ(mobs::kTypes[avoid.types], et::kPlayer);
        const mobs::GoalRow& swim = mobs::kRows[mob(type).goals + 2];
        EXPECT_EQ(swim.speed, 1.0);
        EXPECT_EQ(swim.n, 40);
        EXPECT_EQ(mob(type).ambient_interval, 120);  // WaterAnimal.getAmbientSoundInterval
    }
    EXPECT_EQ(mob(et::kPufferfish).ambient_sound, mobs::kNoSound);  // (it has none: Mob.getAmbientSound)
    EXPECT_NE(mob(et::kCod).ambient_sound, mobs::kNoSound);
}

TEST(Fish, ScareNoPufferfish) {
    std::set<u32> of(std::begin(mobs::fish::kNotScaryForPufferfish), std::end(mobs::fish::kNotScaryForPufferfish));
    EXPECT_EQ(of, (std::set<u32>{et::kTurtle, et::kGuardian, et::kElderGuardian, et::kCod, et::kPufferfish, et::kSalmon,
                                 et::kTropicalFish, et::kDolphin, et::kSquid, et::kGlowSquid, et::kTadpole, et::kNautilus,
                                 et::kZombieNautilus, et::kSulfurCube}));
}

TEST(Fish, HaveTheirCodeBehindTheirHooks) {
    for (const u32 type : {et::kCod, et::kSalmon, et::kTropicalFish, et::kPufferfish}) {
        const server::ClassHooks& h = server::hooks_of(type);
        EXPECT_TRUE(h.acts && h.stays && h.persists && h.interact) << type;
        EXPECT_EQ(h.touched != nullptr, type == et::kPufferfish) << type;
        EXPECT_EQ(h.before != nullptr, type == et::kPufferfish) << type;
        EXPECT_EQ(h.size != nullptr, type == et::kPufferfish) << type;  // (its tick changes how large it is)
        EXPECT_EQ(h.finalize != nullptr, type != et::kPufferfish) << type;
        EXPECT_EQ(h.made != nullptr, type != et::kPufferfish) << type;
        EXPECT_NE(h.after, nullptr) << type;
    }
    // (A salmon's size and a tropical fish's colours are drawn by their own.)
    EXPECT_NE(server::hooks_of(et::kSalmon).finalize, server::hooks_of(et::kCod).finalize);
    EXPECT_NE(server::hooks_of(et::kTropicalFish).finalize, server::hooks_of(et::kCod).finalize);
    EXPECT_EQ(server::hooks_of(et::kPig).acts, nullptr);
}

}  // namespace
