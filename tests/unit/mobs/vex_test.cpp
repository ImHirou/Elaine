// SPDX-License-Identifier: GPL-3.0-or-later
// How a vex steers and withers (server/mobs/vexes.hpp), with no game. The numbers were worked out once more, from the jar's
// expressions (26.3: Vex$VexMoveControl, Mth), by another program than the one under test.
#include "server/mobs/vexes.hpp"

#include <gtest/gtest.h>

#include <cstdint>

#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace vexes = server::vexes;
namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;

// Four ticks at full speed: a twentieth of a block a tick more each time, the way it wants to go, whatever way it went.
TEST(Vex, SteersStraightAtItsPlace) {
    double pos[3] = {0.5, 70.0, 0.5}, vel[3] = {0.1, 0.0, -0.05};
    const double wanted[3] = {3.5, 72.5, -3.5};
    const double want[4][3] = {{0x1.03c0ec5cf59fcp-3, 0x1.6e5b7d16657e2p-6, -0x1.5f57cba28eff4p-4},
                               {0x1.39b9ea21b1565p-3, 0x1.71595fb3a6f30p-5, -0x1.f26699fb84cf8p-4},
                               {0x1.6ea5deb0f2076p-3, 0x1.17554c6981db1p-4, -0x1.42fd958d39f0fp-3},
                               {0x1.a26b6737e24c4p-3, 0x1.77ae1d90ea9c4p-4, -0x1.8d0cc2646673cp-3}};
    const float turned[4] = {-124.0703353881836f, -128.46084594726562f, -131.37767028808594f, -133.49887084960938f};
    for (int tick = 0; tick < 4; ++tick) {
        ASSERT_TRUE(vexes::steer(pos, wanted, 1.0, 0.5333333359410359, vel));
        for (int a = 0; a < 3; ++a) {
            EXPECT_EQ(vel[a], want[tick][a]) << "tick " << tick << ", axis " << a;
            pos[a] = pos[a] + vel[a];
        }
        EXPECT_EQ(vexes::towards(vel[0], vel[2]), turned[tick]) << "tick " << tick;
    }
}

// Nearer than it is large it is there: it wants nothing more, and goes half as fast - and exactly as far off it is not.
TEST(Vex, IsThereWithinItsOwnSize) {
    const double pos[3] = {3.25, 72.5, -3.5}, wanted[3] = {3.5, 72.5, -3.5};
    double vel[3] = {0.1, 0.2, -0.3};
    EXPECT_FALSE(vexes::steer(pos, wanted, 1.0, 0.5, vel));
    EXPECT_EQ(vel[0], 0.05);
    EXPECT_EQ(vel[1], 0.1);
    EXPECT_EQ(vel[2], -0.15);
    EXPECT_TRUE(vexes::steer(pos, wanted, 1.0, 0.25, vel));
}

// Half a minute at the least, then a point a second.
TEST(Vex, WithersOnceItsTimeIsUp) {
    i32 life = 3;
    int hurt = 0;
    for (int tick = 1; tick <= 43; ++tick)
        if (vexes::withers(true, life)) {
            ++hurt;
            EXPECT_TRUE(tick == 3 || tick == 23 || tick == 43) << tick;
        }
    EXPECT_EQ(hurt, 3);
    // One that nobody called has no such time, whatever is written there; and a tag may say any int.
    life = 0;
    EXPECT_FALSE(vexes::withers(false, life));
    life = INT32_MIN;
    EXPECT_FALSE(vexes::withers(true, life));
    EXPECT_EQ(life, INT32_MAX);
}

TEST(Vex, ThinksAndIsNoRaider) {
    ASSERT_NE(mobs::kMobOf[et::kVex], mobs::kNoMob);
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[et::kVex]];
    EXPECT_TRUE(mob.classes & mobs::kClassVex);
    EXPECT_TRUE(mob.classes & mobs::kClassMonster);
    EXPECT_FALSE(mob.classes & mobs::kClassRaider);
}
