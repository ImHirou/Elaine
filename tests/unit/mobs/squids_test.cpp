// SPDX-License-Identifier: GPL-3.0-or-later
// What of a squid is tables and arithmetic: its two goals, its young's size, the strokes it goes by, how its ink is turned and
// where it flees to (ai/squid.hpp: Squid.aiStep, rotateVector and SquidFleeGoal.tick of the 26.3 jar) - worked out here by hand.
// What it does in a game is the integration suite's (tests/integration/scenarios/squids.py), what a vanilla server shows of the
// same tools/vanilla/mob_probe.py's, part squids.
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <string_view>

#include "ai/squid.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace {

namespace entity_type = proto::gen::entity_type;
namespace mobs = proto::gen::mobs;
namespace squid = ai::squid;

TEST(Squids, BothHaveTheTwoGoalsAndYoungOfTheirOwn) {
    for (const u32 type : {entity_type::kSquid, entity_type::kGlowSquid}) {
        ASSERT_NE(mobs::kMobOf[type], mobs::kNoMob);
        const mobs::Mob& m = mobs::kMobs[mobs::kMobOf[type]];
        ASSERT_EQ(m.goal_count, 2);
        EXPECT_EQ(m.target_count, 0);
        const mobs::GoalRow* const goals = mobs::kRows + m.goals;
        EXPECT_EQ(std::string_view(goals[0].name), "SquidRandomMovementGoal");
        EXPECT_EQ(std::string_view(goals[1].name), "SquidFleeGoal");
        // Neither has a flag: they run side by side. The one that flees asks for every tick, and the other gets one in two.
        EXPECT_EQ(goals[0].priority, 0);
        EXPECT_EQ(goals[1].priority, 1);
        EXPECT_EQ(goals[0].flags | goals[1].flags, 0);
        EXPECT_NE(goals[0].bits, goals[1].bits);
        EXPECT_EQ(m.offspring, type);
        EXPECT_EQ(m.baby[0], 0.5f);
        EXPECT_EQ(m.baby[1], 0.5f);
        EXPECT_EQ(m.baby[2], 0.37f);
        EXPECT_EQ(m.sound_volume, 0.4f);
    }
}

// "(1.0f / (random.nextFloat() + 1.0f)) * 0.2f": of a draw of nought 0.2, of one of a half 0.1333, and never less than 0.1.
TEST(Squids, AStrokeIsAsFastAsIsDrawn) {
    EXPECT_FLOAT_EQ(squid::drawn_speed(0.0f), 0.2f);
    EXPECT_FLOAT_EQ(squid::drawn_speed(0.5f), 0.4f / 3.0f);
    EXPECT_GT(squid::drawn_speed(std::nextafterf(1.0f, 0.0f)), 0.0999f);
}

// At 0.2 a tick a stroke is 32 ticks: 6.4 is the first beyond two pi. The ways of 2.4, 2.6, 2.8 and 3.0 are beyond three quarters
// of pi (2.356) and short of it: in these four it goes as its goals say. The sixteen of 3.2 to 6.2 leave nine tenths each. In the
// eleven before nothing is done to its velocity.
TEST(Squids, APushIsAQuarterOfHalfAStroke) {
    squid::Stroke s{0.0f, 0.2f, 0.0f, 0.0f, 0.0f};
    const double way[3] = {0.125, -0.0625, 0.25};
    double v[3] = {1.0, 1.0, 1.0};
    u32 untouched = 0, pushed = 0, slowed = 0, ends = 0;
    for (u32 tick = 0; tick < 32; ++tick) {
        const double before = v[0];
        ends += squid::goes_on(s);
        if (ends) break;
        squid::pushes(s, way, v);
        if (s.at < 2.3f) {
            EXPECT_EQ(v[0], 1.0);
            ++untouched;
        } else if (v[0] == way[0] && v[1] == way[1] && v[2] == way[2]) {
            ++pushed;
        } else {
            EXPECT_EQ(v[0], before * 0.9);
            ++slowed;
        }
    }
    EXPECT_EQ(untouched, 11u);
    EXPECT_EQ(pushed, 4u);
    EXPECT_EQ(slowed, 16u);
    EXPECT_EQ(ends, 1u);
    EXPECT_NEAR(s.at, 6.4 - 6.2831855, 1e-5);
    EXPECT_NEAR(v[2], 0.25 * std::pow(0.9, 16), 1e-12);
}

// Going east it wants to be turned to -90 (atan2(1, 0) is a quarter of a circle, the sign the other way) and tipped over by as
// much: a tenth of that with the first tick, a tenth of the rest with the next.
TEST(Squids, ItTurnsToWhereItGoesByATenth) {
    squid::Stroke s{};
    float body_yaw = 0.0f;
    const double east[3] = {0.2, 0.0, 0.0};
    squid::turns(s, east, body_yaw);
    EXPECT_NEAR(body_yaw, -9.0f, 1e-3);
    EXPECT_NEAR(s.x_body_rot, -9.0f, 1e-3);
    squid::turns(s, east, body_yaw);
    EXPECT_NEAR(body_yaw, -17.1f, 1e-3);
    // Straight up it is upright (atan2(0, 1)), and down on its head.
    s = {}, body_yaw = 0.0f;
    const double up[3] = {0.0, 0.1, 0.0}, down[3] = {0.0, -0.1, 0.0};
    squid::turns(s, up, body_yaw);
    EXPECT_NEAR(s.x_body_rot, 0.0f, 1e-3);
    squid::turns(s, down, body_yaw);
    EXPECT_NEAR(s.x_body_rot, -18.0f, 1e-3);
    // Nothing wraps what it turns by: from 270 to -90, the same way, it goes all the way round.
    s = {}, body_yaw = 270.0f;
    squid::turns(s, east, body_yaw);
    EXPECT_NEAR(body_yaw, 234.0f, 1e-3);
}

// What leaves it leaves it where its arms are: below one that is upright, and behind one that lies in the water - south of it is
// yaw 0, so behind that is north; and west is yaw 90, behind that east.
TEST(Squids, InkLeavesItBehind) {
    const auto turned = [](float x_body_rot, float body_yaw) {
        std::array<double, 3> v{0.0, -1.0, 0.0};
        squid::Stroke s{};
        s.x_body_rot_o = x_body_rot, s.body_yaw_o = body_yaw;
        squid::Turned{s}(v.data());
        return v;
    };
    const auto near = [](const std::array<double, 3>& v, double x, double y, double z) {
        EXPECT_NEAR(v[0], x, 1e-4);
        EXPECT_NEAR(v[1], y, 1e-4);
        EXPECT_NEAR(v[2], z, 1e-4);
    };
    near(turned(0.0f, 0.0f), 0.0, -1.0, 0.0);
    near(turned(0.0f, 77.0f), 0.0, -1.0, 0.0);
    near(turned(-90.0f, 0.0f), 0.0, 0.0, -1.0);
    near(turned(-90.0f, 90.0f), 1.0, 0.0, 0.0);
    near(turned(-90.0f, 180.0f), 0.0, 0.0, 1.0);
}

// Three times as far on, a twentieth of it a tick - of five blocks: 0.75 -; of ten "3 - (10 - 5) / 5", twice; of twenty and more
// nothing is left of the three, and it is as far on once. In the air it stays level.
TEST(Squids, ItFleesTheSlowerTheFurtherOffItIs) {
    const auto flees = [](double x, double y, double z, bool air = false) {
        const double to[3] = {x, y, z};
        std::array<double, 3> way{};
        squid::flees(to, air, way.data());
        return way;
    };
    EXPECT_EQ(flees(4.0, 0.0, 3.0), (std::array<double, 3>{0.6, 0.0, 0.45}));
    EXPECT_EQ(flees(6.0, 0.0, 8.0), (std::array<double, 3>{0.6, 0.0, 0.8}));
    EXPECT_EQ(flees(0.0, 20.0, 0.0), (std::array<double, 3>{0.0, 1.0, 0.0}));
    EXPECT_EQ(flees(0.0, 4.0, 3.0, true), (std::array<double, 3>{0.0, 0.0, 0.45}));
    EXPECT_EQ(flees(0.0, 0.0, 0.0), (std::array<double, 3>{0.0, 0.0, 0.0}));
}

}  // namespace
