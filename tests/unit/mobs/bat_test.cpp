// SPDX-License-Identifier: GPL-3.0-or-later
// How a bat flies (server/mobs/bats.hpp), with no game: what of Bat.customServerAiStep is arithmetic. The numbers were worked out
// once more, from the jar's expressions (26.3), by another program than the one under test.
#include "server/mobs/bats.hpp"

#include <gtest/gtest.h>

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP

namespace bats = server::bats;
namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;
namespace sp = proto::gen::spawning;

// Five ticks towards a block that is up, east and north of it: a tenth of what it is short of its speed each, and it looks the
// way it goes.
TEST(Bat, FliesTowardsItsPlace) {
    double pos[3] = {0.5, 70.0, 0.5}, vel[3] = {0.1, 0.0, -0.05};
    float yaw = 10.0f;
    const double want[5][3] = {{0x1.1eb852p-3, 0x1.1eb851e147aep-4, -0x1.851eb88p-4},
                               {0x1.6872b045a1cacp-3, 0x1.10624dc5a1cabp-3, -0x1.1581064e56042p-3},
                               {0x1.aacd9eb5a8588p-3, 0x1.84816ee87fcb8p-3, -0x1.6027528c5d639p-3},
                               {0x1.e685dbb26bf88p-3, 0x1.ed03d984fa05p-3, -0x1.a3569728b9779p-3},
                               {0x1.0e22a2e3cee9ep-2, 0x1.2589698798c7dp-2, -0x1.dfcdee80918e4p-3}};
    const float turned[5] = {-124.15975952148438f, -127.5921630859375f, -129.52590942382812f, -130.75827026367188f,
                             -131.60769653320312f};
    for (int tick = 0; tick < 5; ++tick) {
        bats::fly(pos, vel, {3, 71, -4});
        yaw = bats::turned(yaw, vel);
        for (int a = 0; a < 3; ++a) {
            EXPECT_EQ(vel[a], want[tick][a]) << "tick " << tick << ", axis " << a;
            pos[a] = pos[a] + vel[a];
        }
        EXPECT_EQ(yaw, turned[tick]) << "tick " << tick;
    }
}

// Math.signum of nought is nought: right over the middle of its place it only slows down sideways.
TEST(Bat, IsDrawnNowhereSidewaysWhereItIsRightOverIt) {
    const double pos[3] = {3.5, 75.0, -3.5};
    double vel[3] = {0.25, 0.0, 0.0};
    bats::fly(pos, vel, {3, 71, -4});
    EXPECT_EQ(vel[0], 0.25 - 0.25 * 0.10000000149011612);
    EXPECT_LT(vel[1], 0.0);
    EXPECT_EQ(vel[2], 0.0);
}

// closerToCenterThan(2.0): to the middle of the block, and two blocks off is not closer.
TEST(Bat, IsThereWithinTwoBlocksOfTheMiddle) {
    const double near[3] = {4.5, 72.5, -3.5}, off[3] = {3.5, 73.5, -3.5}, inside[3] = {3.5, 73.4, -3.5};
    EXPECT_TRUE(bats::there({3, 71, -4}, near));
    EXPECT_FALSE(bats::there({3, 71, -4}, off));
    EXPECT_TRUE(bats::there({3, 71, -4}, inside));
}

// What the generator made of it: a mind with no goals, which is what lets it come by itself - and its category with it.
TEST(Bat, ThinksWithoutGoalsAndComesByItself) {
    ASSERT_NE(mobs::kMobOf[et::kBat], mobs::kNoMob);
    EXPECT_TRUE(mobs::kMobs[mobs::kMobOf[et::kBat]].classes & mobs::kClassBat);
    EXPECT_FALSE(sp::kTypes[et::kBat].flags & sp::kFireImmune);
    EXPECT_TRUE(sp::kTypes[et::kBat].flags & sp::kPeaceful);
}
