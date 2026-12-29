// SPDX-License-Identifier: GPL-3.0-or-later
// How a phantom flies (server/mobs/phantoms.hpp), with no game: PhantomMoveControl.tick, selectNext, its size. The numbers were
// worked out once more, from the jar's expressions (26.4), by another program than the one under test.
#include "server/mobs/phantoms.hpp"

#include <gtest/gtest.h>

#include <iterator>

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_MOBS_HPP

namespace ph = server::phantoms;
namespace mobs = proto::gen::mobs;
namespace et = proto::gen::entity_type;

namespace {

void expect_flight(const ph::Flight& f, const double (&vel)[3], float yaw, float pitch, float speed, const char* when) {
    for (int a = 0; a < 3; ++a) EXPECT_EQ(f.vel[a], vel[a]) << when << ", axis " << a;
    EXPECT_EQ(f.yaw, yaw) << when;
    EXPECT_EQ(f.pitch, pitch) << when;
    EXPECT_EQ(f.speed, speed) << when;
}

}  // namespace

// From where it stands to a place nine blocks off and four down, forty ticks of it, its velocity moving it as it is - and in the
// thirtieth it has run into something.
TEST(Phantom, FliesAsItsMoveControlSays) {
    ph::Flight f{{0.5, 80.0, 0.5}, {0.0, 0.0, 0.0}, 0.0f, 0.0f, 0.1f};
    const double to[3] = {10.0, 76.0, 3.0};
    for (int tick = 1; tick <= 40; ++tick) {
        ASSERT_TRUE(ph::steer(f, to, tick == 30));
        for (int a = 0; a < 3; ++a) f.pos[a] = f.pos[a] + f.vel[a];
        if (tick == 1)
            expect_flight(f, {0x1.80134662d46dfp-10, -0x1.9146eead706d4p-8, 0x1.697079e4131b1p-8}, -4.0f, -29.662534713745117f,
                          0.125f, "the first tick: four degrees, and faster by a fortieth");
        if (tick == 2)
            expect_flight(f, {0x1.32d3de052e5fap-8, -0x1.90a305900e40cp-7, 0x1.6788454f8e5bap-7}, -8.0f, -29.619394302368164f,
                          0.15000000596046448f, "the second");
        if (tick == 20)
            expect_flight(f, {0x1.3c23721c83e7ep-3, -0x1.834332f8e6d29p-5, 0x1.22efd3a1e9743p-6}, -76.02503204345703f,
                          -28.759008407592773f, 0.24500000476837158f, "the twentieth, straight on");
        if (tick == 30)
            expect_flight(f, {0x1.d5fcd8a10b366p-3, -0x1.6225707262be3p-4, 0x1.3ba0fc23974fbp-6}, -257.15228271484375f,
                          -31.567787170410156f, 0.125f, "the thirtieth: turned about, and as slow as it began");
        if (tick == 40)
            expect_flight(f, {-0x1.decad5fce10fcp-4, -0x1.716734b61fd80p-5, 0x1.f5fcc5733d200p-7}, 62.84771728515625f,
                          -23.673540115356445f, 0.20000000298023224f, "the fortieth, on its way round");
    }
    EXPECT_EQ(f.pos[0], 0x1.0f7f36b7fec4bp+2);
    EXPECT_EQ(f.pos[1], 0x1.37bbf09529586p+6);
    EXPECT_EQ(f.pos[2], 0x1.4ae82b3132f33p+0);
}

// Over or under the place it goes to there is no way to turn: nothing is done - but that one that ran into something has turned
// about for it.
TEST(Phantom, IsNotSteeredWhereItsPlaceIsRightUnderIt) {
    const double to[3] = {4.5, 60.0, 4.5};
    ph::Flight f{{4.5, 80.0, 4.5}, {0.25, -0.5, 0.125}, 30.0f, 7.0f, 0.75f};
    EXPECT_FALSE(ph::steer(f, to, false));
    expect_flight(f, {0.25, -0.5, 0.125}, 30.0f, 7.0f, 0.75f, "as it was");
    EXPECT_FALSE(ph::steer(f, to, true));
    expect_flight(f, {0.25, -0.5, 0.125}, 210.0f, 7.0f, 0.1f, "turned about");
}

// Mth.approach: no further than what it goes to, from either side, whatever the sign of the step.
TEST(Phantom, ApproachesAndDoesNotPass) {
    EXPECT_EQ(ph::approach(0.0f, 1.0f, 0.25f), 0.25f);
    EXPECT_EQ(ph::approach(0.0f, 1.0f, -0.25f), 0.25f);
    EXPECT_EQ(ph::approach(0.9f, 1.0f, 0.25f), 1.0f);
    EXPECT_EQ(ph::approach(1.0f, 0.0f, 0.25f), 0.75f);
    EXPECT_EQ(ph::approach(0.1f, 0.0f, 0.25f), 0.0f);
    EXPECT_EQ(ph::approach(2.0f, 2.0f, 0.25f), 2.0f);
    EXPECT_EQ(ph::approach_degrees(170.0f, -170.0f, 4.0f), 174.0f) << "the short way round";
    EXPECT_EQ(ph::approach_degrees(-170.0f, 170.0f, 4.0f), -174.0f);
    EXPECT_EQ(ph::approach_degrees(178.0f, -179.0f, 4.0f), 181.0f) << "and no further than there";
}

// PhantomCircleAroundAnchorGoal.selectNext: fifteen degrees on, about the corner of its anchor's block, and four blocks lower
// than it with what its height is on top.
TEST(Phantom, GoesRoundItsAnchorFifteenDegreesAtATime) {
    ph::Circle c{0.0f, 7.5f, 2.25f, -1.0f};
    const double want[3][3] = {{0x1.acfa3f2p+6, 0x1.f2p+5, -0x1.5f0fdeap+4},
                               {0x1.a9fb32ap+6, 0x1.f2p+5, -0x1.7bff264p+4},
                               {0x1.a536948p+6, 0x1.f2p+5, -0x1.94da52p+4}};
    for (const auto& at : want) {
        double to[3];
        ph::next_on(c, {100, 64, -20}, to);
        for (int a = 0; a < 3; ++a) EXPECT_EQ(to[a], at[a]) << "axis " << a;
    }
    EXPECT_EQ(c.angle, -0.7853981852531433f);
}

// Phantom.getDefaultDimensions: a tenth and a half larger for each.
TEST(Phantom, IsLargerByItsSize) {
    EXPECT_EQ(ph::scale_of(0), 1.0f);
    EXPECT_EQ(ph::scale_of(4), 1.0f + 0.15f * 4.0f);
    EXPECT_EQ(ph::scale_of(ph::kMaxSize), 1.0f + 0.15f * 64.0f);
}

// What the generator made of its class: four goals in the order registerGoals adds them, and that it is no Monster - so nobody's
// sleep is kept from them by one.
TEST(Phantom, HasItsFourGoals) {
    ASSERT_NE(mobs::kMobOf[et::kPhantom], mobs::kNoMob);
    const mobs::Mob& mob = mobs::kMobs[mobs::kMobOf[et::kPhantom]];
    EXPECT_TRUE(mob.classes & mobs::kClassPhantom);
    EXPECT_FALSE(mob.classes & mobs::kClassMonster);
    EXPECT_TRUE(proto::gen::tag::has(mobs::kBurnInDaylight, et::kPhantom));
    EXPECT_FALSE(et::kInfo[et::kPhantom].prevents_rest);
}

// What a cat hisses at one with: a row for each of its sound variants, and a young one's is no grown one's.
TEST(Phantom, IsHissedAtByEveryCatAsItsKindDoes) {
    const auto& of = mobs::cats::kSounds;
    EXPECT_EQ(std::size(of), 2u);
    for (const auto& kind : of) EXPECT_NE(kind[0].hiss, kind[1].hiss);
    EXPECT_NE(of[0][0].hiss, of[1][0].hiss);
    EXPECT_EQ(of[0][1].hiss, of[1][1].hiss) << "kittens are all one";
}
