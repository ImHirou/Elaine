// SPDX-License-Identifier: GPL-3.0-or-later
// What of a tadpole is tables: that it has a Brain (tools/mcgen/mobs/tadpole.py) and a fish's goals besides, what it tries when
// it idles, how it turns, what it eats - each beside what the 26.3 jar says, written out here by hand. That it grows is
// tests/integration/scenarios/tadpole.py's; what it is one of, the frog's kinds, are bucketed_test.cpp's and frog_test.cpp's.
#include <gtest/gtest.h>

#include <algorithm>
#include <tuple>
#include <vector>

#include "../members.hpp"
#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

namespace {

namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;

const mobs::Mob& tadpole() { return mobs::kMobs[mobs::kMobOf[entity_type::kTadpole]]; }

}  // namespace

// Tadpole declares no registerGoals: "goalSelector.addGoal(0, new PanicGoal(this, 1.25)); addGoal(2, new AvoidEntityGoal<>(this,
// Player.class, 8.0f, 1.6, 1.4, ..)); addGoal(4, new AbstractFish.FishSwimGoal(this))" are AbstractFish's, and its makeBrain is
// its own.
TEST(Tadpole, HasTheGoalsOfAFishBesideItsBrain) {
    ASSERT_NE(mobs::kMobOf[entity_type::kTadpole], mobs::kNoMob);
    const mobs::Mob& type = tadpole();
    ASSERT_NE(type.brain, mobs::kNoBrain);
    std::vector<std::tuple<u32, u32, double>> goals;
    for (u32 i = 0; i < type.goal_count; ++i) {
        const mobs::GoalRow& row = mobs::kRows[type.goals + i];
        goals.push_back({row.priority, row.kind, row.speed});
    }
    std::sort(goals.begin(), goals.end());
    using Listed = std::vector<std::tuple<u32, u32, double>>;
    EXPECT_EQ(goals, (Listed{{0, mobs::kGoalPanic, 1.25}, {2, mobs::kGoalAvoidEntity, 1.6}, {4, mobs::kGoalFishSwim, 1.0}}));
    EXPECT_EQ(type.target_count, 0);
}

// "new SmoothSwimmingMoveControl(this, 85, 10, 0.02f, 0.1f, true)", "new SmoothSwimmingLookControl(this, 10)", a
// WaterBoundPathNavigation; and #frog_food, which is a slime ball. It is no Animal: it has no young.
TEST(Tadpole, IsMadeAsItsConstructorSays) {
    const mobs::Mob& type = tadpole();
    EXPECT_EQ(type.move_control, mobs::kControlSmooth);  // (and not a fish's)
    EXPECT_EQ(type.smooth.max_turn_x, 85);
    EXPECT_EQ(type.smooth.max_turn_y, 10);
    EXPECT_EQ(type.smooth.in_water, 0.02f);
    EXPECT_EQ(type.smooth.outside_water, 0.1f);
    EXPECT_TRUE(type.smooth.gravity);
    EXPECT_EQ(type.smooth_look, 10);
    EXPECT_EQ(type.nav, mobs::kNavWaterBound);
    EXPECT_EQ(type.ambient_sound, mobs::kNoSound);
    EXPECT_EQ(type.offspring, mobs::kNoOffspring);
    EXPECT_EQ(members_of(type.food), std::vector<u32>{proto::gen::item::kSlimeBall});
}

// initIdleActivity's last: "new GateBehavior<>(ImmutableMap.of(WALK_TARGET, VALUE_ABSENT), ImmutableSet.of(), ORDERED, TRY_ALL,
// ..)": to swim somewhere, to go to what it looks at, or, five to that, nothing while it is in water.
TEST(Tadpole, IdlesByAGateThatTriesAll) {
    const mobs::Brain& brain = mobs::kBrains[tadpole().brain];
    const mobs::BehaviorRow* rows = mobs::kBehaviorRows + brain.rows;
    u32 gates = 0;
    for (u32 r = 0; r < brain.top; ++r) {
        const mobs::BehaviorRow& gate = rows[r];
        if (gate.shape != mobs::kShapeGate) continue;
        ++gates;
        EXPECT_EQ(gate.activity, mobs::kActivityIdle);
        EXPECT_EQ(gate.bits & (mobs::kRowShuffled | mobs::kRowRunOne), 0);
        std::vector<std::pair<u32, u32>> children;  // (kind, weight)
        for (u32 i = 0; i < gate.child_count; ++i)
            children.push_back({rows[gate.children + i].kind, rows[gate.children + i].weight});
        using Listed = std::vector<std::pair<u32, u32>>;
        EXPECT_EQ(children, (Listed{{mobs::kBehaviorRandomSwim, 2},
                                    {mobs::kBehaviorSetWalkTargetFromLookTarget, 3},
                                    {mobs::kBehaviorTriggerIf, 5}}));
        EXPECT_EQ(rows[gate.children + 2].pre, mobs::kPreInWater);
    }
    EXPECT_EQ(gates, 1u);
}
