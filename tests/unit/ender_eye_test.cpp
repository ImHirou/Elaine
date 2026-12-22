// SPDX-License-Identifier: GPL-3.0-or-later
// The eye of ender that shows the way: how it flies (phys/ender_eye.hpp: EyeOfEnder.signalTo, updateDeltaMovement and tick), held
// to numbers worked out from the 26.3 jar's expressions by themselves - in doubles, tick by tick, by a script that shares no code
// with this -, and where it flies to (worldgen::RingStarts), held to the search that `/locate` makes, which is held to a vanilla
// server's answers (structure_test.cpp, tools/vanilla/structure_probe.py).
#include <gtest/gtest.h>

#include <span>
#include <string_view>

#include "phys/ender_eye.hpp"
#include "worldgen/generator.hpp"
#include "worldgen/locate.hpp"

using namespace worldgen;

namespace {

struct Eye {
    double pos[3], vel[3] = {0, 0, 0}, target[3];
    Eye(double x, double y, double z, double tx, double ty, double tz) : pos{x, y, z} {
        const double to[3] = {tx, ty, tz};
        phys::ender_eye_target(pos, to, target);
    }
    // EyeOfEnder.tick, of what is in no fluid: "newPosition = position().add(getDeltaMovement())", then the way made anew.
    void tick() {
        for (u32 a = 0; a < 3; ++a) pos[a] = pos[a] + vel[a];
        phys::ender_eye_steer(vel, pos, target);
    }
};

struct At {
    u32 tick;
    double pos[3], vel[3];
};

void expect_flight(Eye eye, std::span<const At> way) {
    u32 ticks = 0;
    for (const At& at : way) {
        for (; ticks < at.tick; ++ticks) eye.tick();
        for (u32 a = 0; a < 3; ++a) {
            EXPECT_EQ(eye.pos[a], at.pos[a]) << "tick " << at.tick << ", axis " << a;
            EXPECT_EQ(eye.vel[a], at.vel[a]) << "tick " << at.tick << ", axis " << a;
        }
    }
}

u64 bit_of(std::string_view name) {
    EXPECT_NE(find_structure(name), ~0u) << name;
    return u64{1} << find_structure(name);
}

RingStarts found_by(NoiseGenerator& generator) {
    RingStarts rings;
    EXPECT_TRUE(structure_tag("eye_of_ender_located", rings.wanted));
    for (u32 steps = 0; !rings.done && steps < 1000; ++steps) generator.find_ring(rings);
    EXPECT_TRUE(rings.done);
    return rings;
}

}  // namespace

// To what is far off it goes twelve blocks along and eight up, and is there well before its time is over.
TEST(EnderEye, FliesTwelveBlocksAlongAndEightUp) {
    const Eye eye(8.5, 64.9, -3.5, -1464.0, 0.0, 880.0);
    EXPECT_EQ(eye.target[0], -1.7899151085505292);
    EXPECT_EQ(eye.target[1], 72.9);
    EXPECT_EQ(eye.target[2], 2.6739490651303175);
    static constexpr At kWay[] = {
        {1, {8.5, 64.9, -3.5}, {-0.025724787771376323, 0.015, 0.015434872662825795}},
        {2, {8.474275212228624, 64.915, -3.484565127337174}, {-0.05132095160389577, 0.029775, 0.030792570962337455}},
        {3, {8.422954260624728, 64.944775, -3.4537725563748367}, {-0.07672482264782417, 0.044328375, 0.0460348935886945}},
        {10,
         {7.370996173803104, 65.54869615060954, -2.822597704281863},
         {-0.24399267873030567, 0.14026955774085692, 0.1463956072381834}},
        {40,
         {-1.835235881769456, 72.56261588247972, 2.70114152906175},
         {0.05261911575917662, 0.09787505078601627, -0.031571469455594865}},
        {81,
         {-1.789914067435254, 72.97497918309865, 2.673948440461152},
         {-5.303414716106183e-06, -0.034545968945190686, 3.182048830794799e-06}},
    };
    expect_flight(eye, kWay);
}

// ...to what is within twelve blocks, into the ground over it: the stronghold's block is at the bottom of the count (y 0).
TEST(EnderEye, GoesDownToWhatIsUnderIt) {
    const Eye eye(100.25, 70.9, 20.75, 96.0, 0.0, 16.0);
    EXPECT_EQ(eye.target[0], 96.0);
    EXPECT_EQ(eye.target[1], 0.0);
    EXPECT_EQ(eye.target[2], 16.0);
    static constexpr At kWay[] = {
        {1, {100.25, 70.9, 20.75}, {-0.010625, -0.015, -0.011875}},
        {2, {100.239375, 70.885, 20.738125}, {-0.021196874999999983, -0.029775, -0.023690625000000007}},
        {10,
         {99.78369233752477, 70.25130384939047, 20.228832612527675},
         {-0.1007752613762691, -0.14026955774085692, -0.11263117447935939}},
        {40,
         {95.99732347375245, 63.536699868891105, 15.997008588311552},
         {0.01744689585106728, -0.09142160862290205, 0.019499471833575754}},
        {81,
         {95.99999832171915, 60.53827671319048, 15.999998124274232},
         {1.7614193458593939e-06, -0.0707558996143668, 1.96864526596721e-06}},
    };
    expect_flight(eye, kWay);
}

// "horizontalDistance > 12.0": what is exactly twelve off is flown to itself.
TEST(EnderEye, TwelveBlocksAreNotFar) {
    const Eye at(0.0, 64.0, 0.0, 12.0, 0.0, 0.0), over(0.0, 64.0, 0.0, 12.5, 0.0, 0.0);
    EXPECT_EQ(at.target[1], 0.0);
    EXPECT_EQ(over.target[0], 12.0);
    EXPECT_EQ(over.target[1], 72.0);
}

// Exactly over its target the way is nought long: no number comes of it, and Entity.setDeltaMovement takes none.
TEST(EnderEye, OverItsTargetItGoesOnAsItWent) {
    Eye eye(96.0, 70.0, 16.0, 96.0, 0.0, 16.0);
    for (u32 i = 0; i < 80; ++i) eye.tick();
    EXPECT_EQ(eye.pos[1], 70.0);
    EXPECT_EQ(eye.vel[1], 0.0);
    double vel[3] = {0.25, -0.5, 0.0};
    const double here[3] = {96.0, 70.0, 16.0};
    phys::ender_eye_steer(vel, here, eye.target);
    EXPECT_EQ(vel[0], 0.25);
    EXPECT_EQ(vel[1], -0.5);
}

// What an eye is sent to is what `/locate structure #eye_of_ender_located` names, wherever it is thrown.
TEST(EnderEye, FindsTheStrongholdThatLocateFinds) {
    NoiseGenerator generator(20261123, bit_of("stronghold"));
    const RingStarts rings = found_by(generator);
    ASSERT_EQ(rings.wanted.size(), 1u);  // (the tag is the stronghold alone: no set that is spread is asked)
    EXPECT_EQ(rings.wanted[0], find_structure("stronghold"));
    EXPECT_EQ(rings.places.size(), 128u);
    static constexpr i32 kFrom[][3] = {
        {0, 64, 0}, {8, 120, -3}, {-7100, -30, 5200}, {2500, 64, -2500}, {29'999'000, 200, -29'999'000}};
    for (const auto& from : kFrom) {
        Search search;
        search.wanted = rings.wanted;
        search.x = from[0], search.y = from[1], search.z = from[2];
        while (!search.done) generator.locate(search);
        i32 at[3] = {1, 2, 3};
        ASSERT_TRUE(search.found);
        ASSERT_TRUE(rings.nearest(from[0], from[1], from[2], at));
        EXPECT_EQ(at[0], search.at[0]) << from[0] << ' ' << from[2];
        EXPECT_EQ(at[1], search.at[1]);
        EXPECT_EQ(at[2], search.at[2]);
    }
}

// Of the places that have a start alone, the nearer - and of two as near the first in the rings' order.
TEST(EnderEye, PassesOverAPlaceWithoutAStart) {
    RingStarts rings;
    i32 at[3] = {0, 0, 0};
    EXPECT_FALSE(rings.nearest(0, 64, 0, at));
    rings.places = {{1, 0, false}, {-20, 0, true}, {19, 0, true}, {10, 0, false}, {40, 0, true}};
    ASSERT_TRUE(rings.nearest(0, 64, 0, at));  // (the middles: -312 and 312)
    EXPECT_EQ(at[0], -320);
    ASSERT_TRUE(rings.nearest(1, 64, 0, at));
    EXPECT_EQ(at[0], 304);
    rings.places = {{1, 0, false}};
    EXPECT_FALSE(rings.nearest(0, 64, 0, at));
}

// A world without strongholds, the nether and the end have none, and that is known with the first look.
TEST(EnderEye, HasNowhereToGoWhereNoStrongholdIs) {
    NoiseGenerator bare(20261123), villages(20261123, bit_of("village_plains"));
    NoiseGenerator nether(20261123, ~u64{0}, settings::preset::kNether), end(20261123, ~u64{0}, settings::preset::kEnd);
    for (NoiseGenerator* generator : {&bare, &villages, &nether, &end}) {
        EXPECT_EQ(generator->placements().ring_count(), 0u);
        RingStarts rings;
        ASSERT_TRUE(structure_tag("eye_of_ender_located", rings.wanted));
        generator->find_ring(rings);
        EXPECT_TRUE(rings.done);
        i32 at[3];
        EXPECT_FALSE(rings.nearest(0, 64, 0, at));
    }
}
