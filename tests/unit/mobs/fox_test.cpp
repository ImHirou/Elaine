// SPDX-License-Identifier: GPL-3.0-or-later
// What of a fox asks no game: what it comes with in its mouth, whether its way to a hen is clear, how it is pitched as it jumps,
// and what its rows say - each beside what the 26.3 jar says (Fox, and its inner classes), written out here by hand. What it does
// is the scenarios' (tests/integration/scenarios/fox.py).
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <vector>

#include "../members.hpp"
#include "server/mobs/goals.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace {

namespace entity_type = proto::gen::entity_type;
namespace fox = server::fox;
namespace it = proto::gen::item;
namespace mobs = proto::gen::mobs;

struct Script {
    std::vector<float> floats;
    std::vector<bool> bools;
    usize float_at = 0, bool_at = 0;
    float next_float() { return floats.at(float_at++); }
    bool next_bool() { return bools.at(bool_at++); }
    bool over() const { return float_at == floats.size() && bool_at == bools.size(); }
};
u32 mouth(std::vector<float> floats, std::vector<bool> bools = {}) {
    Script s{std::move(floats), std::move(bools)};
    const u32 item = fox::mouthful(s);
    EXPECT_TRUE(s.over()) << "draws that were not made";
    return item;
}

const mobs::Mob& type() { return mobs::kMobs[mobs::kMobOf[entity_type::kFox]]; }
std::set<u32> types_of(const mobs::GoalRow& row) { return {mobs::kTypes + row.types, mobs::kTypes + row.types + row.type_count}; }

}  // namespace

TEST(Fox, OneInFiveComesWithSomethingInItsMouth) {
    // "if (random.nextFloat() < 0.2f) { float odds = random.nextFloat(); ..."
    EXPECT_EQ(mouth({0.2f}), 0u);
    EXPECT_EQ(mouth({0.19f, 0.0f}), it::kEmerald);
    EXPECT_EQ(mouth({0.0f, 0.05f}), it::kEgg);
    EXPECT_EQ(mouth({0.0f, 0.2f}, {true}), it::kRabbitFoot);
    EXPECT_EQ(mouth({0.0f, 0.39f}, {false}), it::kRabbitHide);
    EXPECT_EQ(mouth({0.0f, 0.4f}), it::kWheat);
    EXPECT_EQ(mouth({0.0f, 0.6f}), it::kLeather);
    EXPECT_EQ(mouth({0.0f, 0.8f}), it::kFeather);
}

TEST(Fox, AWayIsClearWhereNothingStandsAlongIt) {
    // Six places, a sixth of the way apart, the first where it stands; at each the blocks one to three over its feet.
    struct At {
        double x, z;
        i32 up;
    };
    const auto asked = [](double xd, double zd) {
        std::vector<At> all;
        EXPECT_TRUE(fox::path_clear(xd, zd, [&](double x, i32 up, double z) { return all.push_back({x, z, up}), true; }));
        return all;
    };
    const std::vector<At> aslant = asked(6.0, 3.0);
    ASSERT_EQ(aslant.size(), 18u);
    for (u32 i = 0; i < 6; ++i)
        for (u32 j = 0; j < 3; ++j) {
            const At& at = aslant[i * 3 + j];
            EXPECT_EQ(at.up, static_cast<i32>(j) + 1);
            EXPECT_NEAR(at.x, i, 1e-6);
            EXPECT_NEAR(at.z, i / 2.0, 1e-6);
        }
    // Along x the slope is nought: "slope == 0.0 ? xdiff * (i / 6.0f) : z / slope".
    const std::vector<At> east = asked(6.0, 0.0);
    EXPECT_NEAR(east.back().x, 5.0, 1e-6);
    EXPECT_EQ(east.back().z, 0.0);
    // Along z it is without end, and z / slope is nought. Right over it there is no slope: no number, which is asked about all
    // the same.
    EXPECT_EQ(asked(0.0, 6.0).back().x, 0.0);
    EXPECT_TRUE(std::isnan(asked(0.0, 0.0).back().x));
    // One block that is in the way is enough.
    u32 n = 0;
    EXPECT_FALSE(fox::path_clear(6.0, 0.0, [&](double x, i32 up, double) { return ++n, !(x > 2.5 && up == 3); }));
    EXPECT_EQ(n, 12u);
}

TEST(Fox, ItIsPitchedTheWayItJumps) {
    float pitch = 7.0f;
    // "signum(-y) * acos(ahead / length) * 57.2957763671875": down by as much as it goes down...
    const double down[3] = {0.3, -0.3, 0.4 * 0.0};
    ASSERT_TRUE(fox::pounce_pitch(down, false, pitch));
    EXPECT_NEAR(pitch, 45.0f, 1e-3f);
    // ...up likewise, and steeper by six and a half while it jumps
    const double up[3] = {0.65, 0.1, 0.0};
    ASSERT_TRUE(fox::pounce_pitch(up, true, pitch));
    EXPECT_NEAR(pitch, -45.0f, 1e-3f);
    ASSERT_TRUE(fox::pounce_pitch(up, false, pitch));
    EXPECT_NEAR(pitch, -static_cast<float>(std::atan2(0.1, 0.65) * 180.0 / 3.14159265358979), 1e-3f);
    // ...and what hardly moves stays as it is
    const double still[3] = {0.0, 0.000001, 0.0};
    pitch = 7.0f;
    EXPECT_FALSE(fox::pounce_pitch(still, false, pitch));
    EXPECT_EQ(pitch, 7.0f);
}

TEST(Fox, WhatItHuntsIsByItsColour) {
    // registerGoals adds one target goal, setTargetGoals three - of either colour, in its order.
    ASSERT_EQ(type().target_count, 7u);
    const mobs::GoalRow* rows = mobs::kRows + type().targets;
    EXPECT_EQ(rows[0].kind, mobs::kGoalDefendTrustedTarget);
    EXPECT_EQ(rows[0].priority, 3u);
    const std::set<u32> land{entity_type::kChicken, entity_type::kRabbit}, turtles{entity_type::kTurtle};
    const std::set<u32> fish{entity_type::kCod, entity_type::kSalmon,
                             entity_type::kTropicalFish};  // (AbstractSchoolingFish: no pufferfish)
    const struct {
        float colour;
        u32 priority;
        std::set<u32> whom;
        i32 interval;
    } want[] = {{fox::kAsRed, 4, land, 10},  {fox::kAsRed, 4, turtles, 10}, {fox::kAsRed, 6, fish, 20},
                {fox::kAsSnow, 4, fish, 20}, {fox::kAsSnow, 6, land, 10},   {fox::kAsSnow, 6, turtles, 10}};
    for (u32 i = 0; i < 6; ++i) {
        const mobs::GoalRow& row = rows[i + 1];
        EXPECT_EQ(row.kind, mobs::kGoalFoxHunts);
        EXPECT_EQ(row.f[0], want[i].colour) << i;
        EXPECT_EQ(row.priority, want[i].priority) << i;
        EXPECT_EQ(types_of(row), want[i].whom) << i;
        EXPECT_EQ(row.n, want[i].interval) << i;
        EXPECT_FALSE(row.opts & (mobs::kOptMustSee | mobs::kOptMustReach)) << i;
    }
}

TEST(Fox, WhatItsClassSaysOfIt) {
    EXPECT_EQ(type().goal_count, 21u);
    EXPECT_EQ(members_of(type().food).size(), 2u);
    EXPECT_TRUE(server::is_food(type(), it::kSweetBerries) && server::is_food(type(), it::kGlowBerries));
    // "EntityTypes.FOX.getDimensions().scale(0.6f).withEyeHeight(0.34375f)", of 0.6 by 0.7
    EXPECT_EQ(type().baby[0], 0.6f * 0.6f);
    EXPECT_EQ(type().baby[1], 0.7f * 0.6f);
    EXPECT_EQ(type().baby[2], 0.34375f);
    // A pounce is not interrupted; nothing else of a fox's is kept so.
    for (u32 i = 0; i < type().goal_count; ++i) {
        const mobs::GoalRow& row = mobs::kRows[type().goals + i];
        EXPECT_EQ((row.bits & mobs::kRowKept) != 0, row.kind == mobs::kGoalFoxPounce) << i;
    }
    // FoxAlertableEntitiesSelector: "target instanceof Chicken || Rabbit || Monster" - a slime, a phantom and a wolf are none
    const auto startles = [](u32 t) { return std::ranges::find(mobs::fox::kStartles, t) != std::end(mobs::fox::kStartles); };
    for (const u32 t : {entity_type::kChicken, entity_type::kRabbit, entity_type::kZombie, entity_type::kEnderman})
        EXPECT_TRUE(startles(t));
    for (const u32 t : {entity_type::kFox, entity_type::kWolf, entity_type::kSlime, entity_type::kPhantom, entity_type::kCow})
        EXPECT_FALSE(startles(t));
}
