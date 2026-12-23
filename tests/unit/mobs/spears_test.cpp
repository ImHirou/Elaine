// SPDX-License-Identifier: GPL-3.0-or-later
// A mob with a spear, with no game: what the generated rows say of SpearUseGoal, and the place it goes off to
// (LandRandomPos.getPosAway with a least distance), worked by hand from the jar's code. What one does in the world is
// tests/integration/scenarios/spears.py's, and beside a vanilla server tools/vanilla/mob_steps/spears.py's.
#include <gtest/gtest.h>

#include <vector>

#include "../states.hpp"
#include "ai/mind.hpp"
#include "ai/random_pos.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_COMBAT_HPP
#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace combat = proto::gen::combat;
namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
using namespace world;

namespace {

// The draws of one try: an angle (a float), a distance (a double), a height (an int) - the same in each of the ten.
struct Same {
    float angle;
    double distance;
    u32 heights = 0;  // how many were drawn
    static u32 next_int(void* self, u32) { return ++static_cast<Same*>(self)->heights, 7u; }
    static float next_float(void* self) { return static_cast<Same*>(self)->angle; }
    static double next_double(void* self) { return static_cast<Same*>(self)->distance; }
    ai::Random random() { return {this, next_int, next_float, next_double}; }
};
float all_alike(void*, proto::BlockPos) { return 0.0f; }

}  // namespace

// Zombie.addBehaviourGoals, ZombifiedPiglin.addBehaviourGoals: "new SpearUseGoal(this, 1.0, 1.0, 10.0f, 2.0f)", ahead of the goal
// that hits.
TEST(Spears, ZombiesHaveAGoalForOne) {
    for (const u32 type : {entity_type::kZombie, entity_type::kHusk, entity_type::kZombifiedPiglin}) {
        const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[type]];
        const mobs::GoalRow *spear = nullptr, *fist = nullptr;
        for (u32 i = 0; i < mob.goal_count; ++i) {
            const mobs::GoalRow& row = mobs::kRows[mob.goals + i];
            if (row.kind == mobs::kGoalSpearUse) spear = &row;
            if (row.kind == mobs::kGoalZombieAttack) fist = &row;
        }
        ASSERT_TRUE(spear && fist) << type;
        EXPECT_FALSE(spear->bits & mobs::kRowLeftOut) << type;
        EXPECT_EQ(spear->flags, mobs::kFlagMove | mobs::kFlagLook);
        EXPECT_EQ(spear->priority + 1, fist->priority);
        EXPECT_EQ(spear->speed, 1.0);
        EXPECT_EQ(spear->speed2, 1.0);
        EXPECT_EQ(spear->f[0], 10.0f);
        EXPECT_EQ(spear->f[1], 2.0f);
    }
}

// "Mth.lerp(Math.sqrt(nextDouble()), min, max) * SQRT_OF_TWO", and nothing where that is outside the square of `max` about it.
TEST(Spears, APlaceAwayIsNoNearerThanItsLeast) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    for (i32 cx = -2; cx <= 2; ++cx)
        for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    ai::Mind mind;
    ai::Self self{};
    self.x = 0.5, self.y = -60.0, self.z = 0.5;
    self.malus = mobs::kMalus[0];
    const double target[3] = {2.5, -60.0, 0.5};  // two blocks east of it: "6 - distance, 7 - distance" is four and five
    double out[3];
    const auto away = [&](Same& draws, double least, double most) {
        const ai::PosAsk ask{dim, self, mind.nav, draws.random(), all_alike, nullptr};
        return ai::land_random_pos_away(ask, least, most, 7, target, out);
    };

    // An eighth of a turn from straight away, the least of the distances: 4 * sqrt(2) along the diagonal, which is four blocks
    // west and four north - of (0.5, 0.5), rounded down before and after it is added: -3.5.
    Same nearest{0.75f, 0.0};
    ASSERT_TRUE(away(nearest, 4.0, 5.0));
    EXPECT_EQ(nearest.heights, 10u);
    EXPECT_TRUE(out[0] == -3.5 || out[0] == -4.5) << out[0];  // (the sine of an eighth of a turn is no whole number's)
    EXPECT_EQ(out[1], -60.0);
    EXPECT_TRUE(out[2] == -3.5 || out[2] == -4.5) << out[2];
    // Half of the area: (4 + sqrt(0.5)) * sqrt(2) = 6.66, and 4.71 each way.
    Same middle{0.75f, 0.5};
    ASSERT_TRUE(away(middle, 4.0, 5.0));
    EXPECT_EQ(out[0], -4.5);
    EXPECT_EQ(out[2], -4.5);
    // Without a least one the same draws lead to 3.54 each way.
    Same none{0.75f, 0.5};
    ASSERT_TRUE(away(none, 0.0, 5.0));
    EXPECT_EQ(out[0], -3.5);
    EXPECT_EQ(out[2], -3.5);
    // Straight away 5.66 blocks are more than five: all ten tries come to nothing, and none draws a height.
    Same straight{0.5f, 0.0};
    EXPECT_FALSE(away(straight, 4.0, 5.0));
    EXPECT_EQ(straight.heights, 0u);
    // Further off than seven blocks the most is less than nought, and no place is within that ("moveTo(target)" goes on).
    Same far{0.75f, 0.5};
    EXPECT_FALSE(away(far, -3.0, -2.0));
    EXPECT_EQ(far.heights, 0u);
}

// AttackRange, KineticWeapon, as the scenarios count with them: a mob's reach is half of a player's.
TEST(Spears, AnIronOneIsWhatTheScenariosSay) {
    ASSERT_EQ(combat::kRangesCount, 1u);
    EXPECT_EQ(combat::kRanges[0].min_reach * combat::kRanges[0].mob_factor, 1.0f);
    EXPECT_EQ(combat::kRanges[0].max_reach * combat::kRanges[0].mob_factor, 2.25f);
    const combat::Kinetic* iron = nullptr;
    for (const combat::Kinetic& k : combat::kKinetics)
        if (k.damage_multiplier == 0.95f) iron = &k;
    ASSERT_TRUE(iron);
    EXPECT_EQ(iron->delay_ticks + iron->damage.max_duration_ticks, 237);
    EXPECT_EQ(iron->damage.min_relative_speed, 4.6f);
    EXPECT_EQ(iron->dismount.min_speed, 11.0f);
    EXPECT_EQ(iron->dismount.max_duration_ticks, 50);
}
