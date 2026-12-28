// SPDX-License-Identifier: GPL-3.0-or-later
// How a cart runs (phys/minecart.cpp): what OldMinecartBehavior's lines come to, worked out by hand - and a replay of what
// tools/vanilla/physics_probe.py recorded of carts on a vanilla server (`record --only '^cart_'`, `emit` into
// data/physics_carts.bin), bit for bit, once that file is there.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

#include "entity/store.hpp"
#include "phys/minecart.hpp"
#include "proto/frame.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"

#include "recording.hpp"

#if __has_embed("data/physics_carts.bin")
#define HAS_CART_VECTORS 1
#else
#define HAS_CART_VECTORS 0
#endif

using namespace world;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr double kOnRail = -60 + 0.0625;  // where a cart stands on a rail of the flat world's ground

struct Yard {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    phys::World world{dim, scratch};

    Yard() {
        for (i32 x = -1; x <= 1; ++x)
            for (i32 z = -1; z <= 1; ++z) dim.ticking(x, z);
    }
    void put(i32 x, i32 y, i32 z, std::string_view block) { ASSERT_TRUE(dim.set_block(x, y, z, state_of(block))) << block; }
    void line(i32 x0, i32 x1, std::string_view block) {
        for (i32 x = x0; x <= x1; ++x) put(x, -60, 0, block);
    }
};

struct Cart {
    phys::Motion m{};
    phys::Body b{};
    phys::CartRun run{};
    float yaw = 0;
    bool flipped = false;

    Cart(double x, double y, double z, double vx, double vz) {
        m = {{x, y, z}, {vx, 0, vz}};
        b.first_tick = false;
    }
    // Game::tick_minecart, with nobody about.
    void tick(Yard& yard, u32 times = 1) {
        for (u32 i = 0; i < times; ++i) {
            const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};
            const float yaw0 = yaw;
            run.pricks = 0;
            ASSERT_EQ(phys::cart_begin(yard.world, m), phys::Fate::kStays);
            phys::cart_run(yard.world, m, b, run);
            phys::cart_settle(yard.world, m, b, run, from, yaw0, yaw, flipped);
            phys::cart_end(yard.world, m, b);
        }
    }
};

constexpr std::string_view kEastWest = "minecraft:rail[shape=east_west]", kNorthSouth = "minecraft:rail[shape=north_south]";

}  // namespace

TEST(Minecart, KeepsMostOfItsSpeedOnARail) {
    Yard yard;
    yard.line(0, 8, kEastWest);
    Cart cart(0.5, kOnRail, 0.5, 0.2, 0);
    cart.tick(yard);
    EXPECT_TRUE(cart.run.on_rails);
    EXPECT_EQ(cart.m.pos[0], 0.5 + 0.2);
    EXPECT_EQ(cart.m.pos[1], kOnRail);
    EXPECT_EQ(cart.m.pos[2], 0.5);
    EXPECT_EQ(cart.m.vel[0], 0.2 * 0.96);
    EXPECT_EQ(cart.m.vel[1], 0.0);
    // Somebody in it: three quarters as far a tick, and hardly slower for it.
    Cart ridden(0.5, kOnRail, 0.5, 0.2, 0);
    ridden.run.ridden = true;
    ridden.tick(yard);
    EXPECT_EQ(ridden.m.pos[0], 0.5 + 0.75 * 0.2);
    EXPECT_EQ(ridden.m.vel[0], 0.2 * 0.997);
    // What holds things: 0.98 of it, and a thousandth more for each signal it does not give.
    EXPECT_EQ(phys::hold_keep(false, 15), 0.98f);
    EXPECT_EQ(phys::hold_keep(false, 0), 0.98f + 15.0f * 0.001f);
    EXPECT_EQ(phys::hold_keep(true, 0), 0.98f);  // (nobody has rolled what is in it)
    Cart empty(0.5, kOnRail, 0.5, 0.2, 0);
    empty.run.sort = phys::CartSort::kHolds, empty.run.keep = phys::hold_keep(false, 0);
    empty.tick(yard);
    EXPECT_EQ(empty.m.vel[0], 0.2 * static_cast<double>(0.98f + 15.0f * 0.001f));
}

// What Game::tick_minecart lets one rest by: its speed is never nought, and takes it nowhere long before it is as small as it
// gets.
TEST(Minecart, ItsLastSpeedTakesItNowhere) {
    Yard yard;
    yard.line(0, 8, kEastWest);
    Cart cart(0.5, kOnRail, 0.5, 0.2, 0);
    cart.tick(yard, 1000);
    const double at = cart.m.pos[0];
    EXPECT_NEAR(at, 5.5, 1e-9);  // 0.5 + 0.2 / 0.04
    EXPECT_GT(cart.m.vel[0], 0.0);
    EXPECT_LT(cart.m.vel[0], 1e-15);
    cart.tick(yard, 100);
    EXPECT_EQ(cart.m.pos[0], at);
    EXPECT_GT(cart.m.vel[0], 0.0);
}

// Entity.applyMovementEmissionAndPlaySound of a cart, which stands on nothing: a step whenever six tenths of its way are another
// whole number. What is told of is the block the rail lies on: moveAlongTrack puts it at the very foot of its rail to move it.
TEST(Minecart, TakesItsStepsOnTheRail) {
    Yard yard;
    yard.line(0, 8, kEastWest);
    Cart cart(0.5, kOnRail, 0.5, 0.4, 0);
    cart.run.sort = phys::CartSort::kHolds, cart.run.keep = 1.0f;  // (as fast all the way)
    u32 steps = 0;
    for (u32 i = 0; i < 17; ++i) {  // 6.8 blocks: 4.08 of moveDist
        cart.tick(yard);
        if (!cart.b.heard) continue;
        ++steps;
        EXPECT_EQ(cart.b.step_from, state_of("minecraft:grass_block"));
        cart.b.heard = 0;
    }
    EXPECT_FALSE(cart.b.on_ground);
    EXPECT_EQ(steps, 4u);
    EXPECT_NEAR(cart.b.move_dist, 4.08f, 1e-4f);
}

TEST(Minecart, IsPutOnTheMiddleOfItsRail) {
    Yard yard;
    yard.line(0, 8, kEastWest);
    Cart cart(1.2, -59.7, 0.85, 0.05, 0.2);  // over it and beside its middle: what it has sideways turns along
    cart.tick(yard);
    const double speed = std::sqrt(0.05 * 0.05 + 0.2 * 0.2);
    EXPECT_NEAR(cart.m.pos[0], 1.2 + speed, 1e-12);
    EXPECT_EQ(cart.m.pos[1], kOnRail);
    EXPECT_EQ(cart.m.pos[2], 0.5);
    EXPECT_NEAR(cart.m.vel[0], speed * 0.96, 1e-12);
    EXPECT_EQ(cart.m.vel[2], 0.0);
}

TEST(Minecart, GoesNoFasterThanItMay) {
    Yard yard;
    yard.line(0, 8, kEastWest);
    Cart cart(0.5, kOnRail, 0.5, 3.0, 0);
    cart.tick(yard);
    EXPECT_EQ(cart.m.pos[0], 0.5 + 0.4);
    EXPECT_EQ(cart.m.vel[0], 2.0 * 0.96);  // ("Math.min(2.0, horizontalDistance)": it keeps more than it goes)
    EXPECT_EQ(phys::cart_max_speed(phys::CartSort::kPlain, true), 0.2);
    EXPECT_EQ(phys::cart_max_speed(phys::CartSort::kFurnace, false), 0.4 * 0.5);
    EXPECT_EQ(phys::cart_max_speed(phys::CartSort::kFurnace, true), 0.2 * 0.75);
}

TEST(Minecart, APoweredRailDrivesItAndHoldsIt) {
    Yard yard;
    yard.line(0, 8, "minecraft:powered_rail[shape=east_west,powered=true]");
    Cart driven(1.5, kOnRail, 0.5, 0.2, 0);
    driven.tick(yard);
    EXPECT_NEAR(driven.m.vel[0], 0.2 * 0.96 + 0.06, 1e-15);
    // Standing it is sent off by the block it stands against, away from it; with none it stays.
    Cart lost(1.5, kOnRail, 0.5, 0, 0);
    lost.tick(yard);
    EXPECT_EQ(lost.m.vel[0], 0.0);
    yard.put(-1, -60, 0, "minecraft:stone");
    Cart east(0.5, kOnRail, 0.5, 0, 0);
    east.tick(yard);
    EXPECT_EQ(east.m.vel[0], 0.02);
    yard.put(9, -60, 0, "minecraft:stone");
    Cart west(8.5, kOnRail, 0.5, 0, 0);
    west.tick(yard);
    EXPECT_EQ(west.m.vel[0], -0.02);

    yard.line(0, 8, "minecraft:powered_rail[shape=east_west,powered=false]");
    Cart held(1.5, kOnRail, 0.5, 0.2, 0);
    held.tick(yard);
    EXPECT_EQ(held.m.pos[0], 1.5 + 0.1);
    EXPECT_EQ(held.m.vel[0], 0.1 * 0.96);
    Cart stopped(1.5, kOnRail, 0.5, 0.029, 0);
    stopped.tick(yard);
    EXPECT_EQ(stopped.m.pos[0], 1.5);
    EXPECT_EQ(stopped.m.vel[0], 0.0);
    // ...but not one whose rider pushes it off.
    Cart pushed(1.5, kOnRail, 0.5, 0, 0);
    pushed.run.ridden = true, pushed.run.intent[0] = 1.0;
    pushed.tick(yard);
    EXPECT_EQ(pushed.m.pos[0], 1.5 + 0.75 * 0.001);
    EXPECT_EQ(pushed.m.vel[0], 0.001 * 0.997);
    // An activator rail does nothing to its speed.
    yard.line(0, 8, "minecraft:activator_rail[shape=east_west,powered=false]");
    Cart over(1.5, kOnRail, 0.5, 0.2, 0);
    over.tick(yard);
    EXPECT_EQ(over.m.vel[0], 0.2 * 0.96);
}

TEST(Minecart, SlidesDownASlopeAndKeepsToIt) {
    Yard yard;
    yard.line(-6, -1, kEastWest);
    yard.put(0, -60, 0, "minecraft:rail[shape=ascending_east]");
    yard.put(1, -60, 0, "minecraft:stone");
    yard.put(1, -59, 0, kEastWest);
    Cart cart(0.5, -60 + 0.5625, 0.5, 0, 0);
    cart.tick(yard);
    EXPECT_EQ(cart.m.pos[0], 0.5 - 0.0078125);
    EXPECT_EQ(cart.m.pos[1], -60 + 0.0625 + cart.m.pos[0]);  // as high as it is far along
    EXPECT_LT(cart.m.vel[0], -0.0078125 * 0.96);             // it has gained by the height it lost
    for (u32 i = 0; i < 100 && cart.m.pos[0] > -1.0; ++i) cart.tick(yard);
    EXPECT_LT(cart.m.pos[0], -1.0);
    EXPECT_EQ(cart.m.pos[1], kOnRail);
    EXPECT_LT(cart.m.vel[0], -0.05);
    // And up, over the edge: a block higher.
    Cart up(-0.7, kOnRail, 0.5, 0.39, 0);
    for (u32 i = 0; i < 10 && up.m.pos[0] < 1.0; ++i) up.tick(yard);
    EXPECT_GT(up.m.pos[0], 1.0);
    EXPECT_EQ(up.m.pos[1], kOnRail + 1.0);
}

TEST(Minecart, GoesRoundACurve) {
    Yard yard;
    yard.line(1, 4, kEastWest);
    yard.put(0, -60, 0, "minecraft:rail[shape=south_east]");
    for (i32 z = 1; z <= 6; ++z) yard.put(0, -60, z, kNorthSouth);
    Cart cart(0.9, kOnRail, 0.5, -0.2, 0);
    cart.tick(yard);
    EXPECT_NEAR(cart.m.vel[0], -0.2 * 0.96 / std::sqrt(2.0), 1e-12);
    EXPECT_NEAR(cart.m.vel[2], 0.2 * 0.96 / std::sqrt(2.0), 1e-12);
    cart.tick(yard, 12);
    EXPECT_EQ(cart.m.pos[0], 0.5);
    EXPECT_GT(cart.m.pos[2], 1.5);
    EXPECT_NEAR(cart.m.vel[0], 0.0, 1e-12);
    EXPECT_GT(cart.m.vel[2], 0.05);
}

TEST(Minecart, OffTheRailsItSlowsAndFalls) {
    Yard yard;
    Cart ground(0.5, -60, 0.5, 0.3, 0);
    ground.b.on_ground = true;
    ground.tick(yard);
    EXPECT_FALSE(ground.run.on_rails);
    EXPECT_EQ(ground.m.pos[0], 0.5 + 0.15);
    EXPECT_EQ(ground.m.pos[1], -60);
    Cart air(0.5, -50, 0.5, 0.9, 0);
    air.tick(yard);
    EXPECT_EQ(air.m.pos[0], 0.5 + 0.4);
    EXPECT_EQ(air.m.vel[0], 0.4 * static_cast<double>(0.95f));
    EXPECT_EQ(air.m.vel[1], -0.04 * static_cast<double>(0.95f));
    EXPECT_GT(air.b.fall_distance, 0.0);
    // On a rail nothing is left of a fall.
    yard.put(4, -60, 0, kEastWest);
    Cart lands(4.5, -59.5, 0.5, 0, 0);
    lands.b.fall_distance = 9.0, lands.b.report_landing = true;
    lands.tick(yard);
    EXPECT_EQ(lands.b.fall_distance, 0.0);
    EXPECT_FALSE(lands.b.landed);
    // Under the world it is gone.
    Cart lost(0.5, -128.5, 0.5, 0, 0);
    EXPECT_EQ(phys::cart_begin(yard.world, lost.m), phys::Fate::kGone);
}

TEST(Minecart, AFurnaceKeepsPushingTheWayItGoes) {
    Yard yard;
    yard.line(0, 12, kEastWest);
    Cart cart(0.5, kOnRail, 0.5, 0.1, 0);
    cart.run.sort = phys::CartSort::kFurnace, cart.run.push[0] = 0.6, cart.run.push[2] = 0.8;
    cart.tick(yard);
    // As hard as before (one), along the way it goes - which is a little down, too: a tick's gravity is in its velocity, and
    // Vec3.projectedOn asks for all three. And it goes 0.2 a tick, whatever its speed is by then.
    const double along = 0.1 / std::sqrt(0.1 * 0.1 + 0.04 * 0.04);
    EXPECT_NEAR(cart.run.push[0], along, 1e-12);
    EXPECT_LT(cart.run.push[1], 0.0);
    EXPECT_NEAR(cart.run.push[2], 0.0, 1e-12);
    EXPECT_NEAR(cart.m.vel[0], (0.1 * 0.8 + along) * 0.96, 1e-12);
    EXPECT_EQ(cart.m.vel[1], 0.0);
    const double x = cart.m.pos[0];
    cart.tick(yard);
    EXPECT_NEAR(cart.m.pos[0], x + 0.2, 1e-12);
    Cart cold(0.5, kOnRail, 0.5, 0.1, 0);
    cold.run.sort = phys::CartSort::kFurnace;
    cold.tick(yard);
    EXPECT_NEAR(cold.m.vel[0], 0.1 * 0.98 * 0.96, 1e-15);
}

TEST(Minecart, TurnsTheWayItGoesAndFlipsRatherThanTurnRound) {
    Yard yard;
    yard.line(-8, 8, kEastWest);
    Cart west(0.5, kOnRail, 0.5, -0.2, 0);
    west.tick(yard);
    EXPECT_NEAR(west.yaw, 0.0f, 0.01f);
    EXPECT_FALSE(west.flipped);
    Cart east(0.5, kOnRail, 0.5, 0.2, 0);
    east.tick(yard);
    EXPECT_NEAR(std::fabs(std::fmod(east.yaw + 180.0f, 360.0f) - 180.0f), 0.0f, 0.01f);
    EXPECT_TRUE(east.flipped);
    // So slow that nobody could say which way it goes, it stays as it is turned (0.001 of a block squared).
    Cart slow(0.5, kOnRail, 0.5, 0.03, 0);
    slow.yaw = 37.0f;
    slow.tick(yard);
    EXPECT_EQ(slow.yaw, 37.0f);
}

TEST(Minecart, WhatItIsInIsToldOnceAndPricksTwice) {
    Yard yard;
    yard.line(0, 3, "minecraft:detector_rail[shape=east_west,powered=false]");
    Cart cart(1.5, kOnRail, 0.5, 0, 0);
    cart.tick(yard);
    ASSERT_EQ(cart.b.told, 1);
    EXPECT_EQ(cart.b.told_at[0][0], 1);
    EXPECT_EQ(cart.b.told_at[0][1], -60);
    // Every look at the blocks is a prick (AbstractMinecart.move looks, and its behaviour's tick does).
    yard.put(5, -61, 5, "minecraft:sand");
    yard.put(5, -60, 5, "minecraft:cactus");
    Cart pricked(5.5, -59.0625, 5.5, 0, 0);
    pricked.tick(yard);
    EXPECT_EQ(pricked.run.pricks, 2);
    EXPECT_EQ(pricked.b.hurts, 0);
}

TEST(Minecart, HardlyFallsInWater) {
    Yard yard;
    for (i32 y = -60; y <= -56; ++y) {
        for (i32 x = 0; x <= 4; ++x)
            for (i32 z = 0; z <= 4; ++z) yard.put(x, y, z, x % 4 == 0 || z % 4 == 0 ? "minecraft:stone" : "minecraft:water");
    }
    Cart cart(2.5, -58, 2.5, 0, 0);
    cart.tick(yard);
    EXPECT_TRUE(cart.b.in_water);  // (as of the look its tick ends with)
    const double falls = cart.m.vel[1];
    cart.tick(yard);
    EXPECT_NEAR(cart.m.vel[1], (falls - 0.005) * static_cast<double>(0.95f), 1e-12);
}

TEST(Minecart, WhatItsRiderPresses) {
    double at[3];
    phys::move_intent(1, 0.0f, at);  // forward, looking south
    EXPECT_NEAR(at[0], 0.0, 1e-6);
    EXPECT_NEAR(at[2], 1.0, 1e-6);
    phys::move_intent(1, 90.0f, at);  // ...looking west
    EXPECT_NEAR(at[0], -1.0, 1e-4);
    EXPECT_NEAR(at[2], 0.0, 1e-4);
    phys::move_intent(4, 0.0f, at);  // to its left: east
    EXPECT_NEAR(at[0], 1.0, 1e-6);
    phys::move_intent(1 | 8, 0.0f, at);  // no faster across
    EXPECT_NEAR(at[0], -std::sqrt(0.5), 1e-6);
    EXPECT_NEAR(at[2], std::sqrt(0.5), 1e-6);
    for (const u8 none : {u8{0}, u8{1 | 2}, u8{4 | 8}, u8{16 | 32 | 64}}) {
        phys::move_intent(none, 30.0f, at);
        EXPECT_TRUE(at[0] == 0 && at[1] == 0 && at[2] == 0) << u32{none};
    }
}

TEST(Minecart, WhatAPushComesTo) {
    constexpr double kHalf = 0.10000000149011612 * 0.5;
    const double here[3] = {0, 5, 0}, beside[3] = {1, 9, 0}, far[3] = {0, 5, -2}, inside[3] = {0.005, 5, 0.005};
    double xa, za;
    ASSERT_TRUE(phys::cart_push(here, beside, xa, za));
    EXPECT_EQ(xa, kHalf);
    EXPECT_EQ(za, 0.0);
    ASSERT_TRUE(phys::cart_push(here, far, xa, za));  // half as hard at twice the way
    EXPECT_EQ(za, -0.5 * 0.10000000149011612 * 0.5);
    EXPECT_FALSE(phys::cart_push(here, inside, xa, za));

    // Two in a row go on as one: a fifth of its own, half of both, and a little apart.
    const auto cart = [](double x, double z, double vx, bool furnace = false) {
        return phys::CartPush{{x, 5, z}, {vx, -0.3, 0}, 0.0f, furnace};
    };
    phys::CartPush a = cart(0, 0, 0.4), b = cart(1, 0, 0);
    ASSERT_TRUE(phys::cart_push_cart(a, b));
    EXPECT_NEAR(a.vel[0], 0.4 * 0.2 + 0.2 - kHalf, 1e-15);
    EXPECT_NEAR(b.vel[0], 0.2 + kHalf, 1e-15);
    EXPECT_EQ(a.vel[1], -0.3);
    // A furnace takes the other along, and loses little.
    a = cart(0, 0, 0), b = cart(1, 0, 0.4, true);
    ASSERT_TRUE(phys::cart_push_cart(a, b));
    EXPECT_NEAR(a.vel[0], 0.4 - kHalf, 1e-15);
    EXPECT_EQ(b.vel[0], 0.4 * 0.95);
    a = cart(0, 0, 0.4, true), b = cart(1, 0, 0);
    ASSERT_TRUE(phys::cart_push_cart(a, b));
    EXPECT_EQ(a.vel[0], 0.4 * 0.95);
    EXPECT_NEAR(b.vel[0], 0.4 + kHalf, 1e-15);
    // Side by side they leave each other alone.
    a = cart(0, 0, 0.4), b = cart(0.1, 1, 0);
    EXPECT_FALSE(phys::cart_push_cart(a, b));
    EXPECT_EQ(a.vel[0], 0.4);
}

// ---------------------------------------------------------------------------- the recording

#if HAS_CART_VECTORS

namespace {

constexpr unsigned char kCartVectors[] = {
#embed "data/physics_carts.bin"
};

// What the scenario's tag said of a cart that the file does not have (tools/vanilla/physics_probe.py, "carts").
struct Told {
    phys::CartSort sort = phys::CartSort::kPlain;
    float keep = 0.98f;
    bool ridden = false, flipped = false;
    double push[2] = {0, 0};
    i32 fuel = 0;
};
Told told_of(const recording::Scenario& sc) {
    const std::string_view name = std::string_view(sc.name).substr(5);  // ("cart_")
    Told t;
    t.ridden = name.ends_with("_ridden");
    t.flipped = name == "turned_flipped";
    if (sc.type == entity_type::kChestMinecart) {
        t.sort = phys::CartSort::kHolds;
        // Full: fifteen; a third: "floor(9 / 27 * 14) + 1", five; a loot table nobody has rolled.
        t.keep = phys::hold_keep(name == "chest_loot", name == "chest_full" ? 15 : name == "chest_some" ? 5 : 0);
    }
    if (sc.type == entity_type::kFurnaceMinecart) {
        t.sort = phys::CartSort::kFurnace;
        t.fuel = name == "furnace_cold" ? 0 : name == "furnace_burns_out" ? 4 : 3000;
        t.push[0] = name == "furnace_cold" ? 0.0 : name == "furnace_curve" ? 0.7 : name == "furnace_burns_out" ? 0.4 : 1.0;
        t.push[1] = name == "furnace_curve" ? 0.2 : 0.0;
    }
    return t;
}

}  // namespace

TEST(Minecart, ReplaysWhatAVanillaServerRecorded) {
    using namespace recording;
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kCartVectors);
    ASSERT_GE(scenarios.size(), 80u);
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    phys::Scratch scratch;
    u32 states = 0, failed = 0;
    for (const Scenario& sc : scenarios) {
        for (const BlockAtPos& b : sc.blocks) put(dim, b);
        struct Live {
            phys::Motion m;
            phys::Body b;
            phys::CartRun run;
            i32 fuel;
            float yaw;
            bool flipped;
        };
        std::vector<Live> carts;
        const Told told = told_of(sc);
        usize ticks = 0;
        for (const Entity& e : sc.entities) {
            const State& s = e.states[0];
            Live l{{{s.pos[0], s.pos[1], s.pos[2]}, {s.vel[0], s.vel[1], s.vel[2]}}, {}, {}, told.fuel, s.rot[0], told.flipped};
            l.b.on_ground = s.on_ground, l.b.first_tick = false, l.b.fire_ticks = s.fire;
            l.b.no_gravity = sc.name.find("no_gravity") != std::string::npos;
            l.run.sort = told.sort, l.run.keep = told.keep, l.run.ridden = told.ridden;
            l.run.push[0] = told.push[0], l.run.push[2] = told.push[1];
            carts.push_back(l);
            ticks = std::max(ticks, e.states.size());
        }
        const auto box = [](const Live& l) {
            return entity_box(l.m.pos[0], l.m.pos[1], l.m.pos[2], phys::kMinecart.width, phys::kMinecart.height);
        };
        // Who stands in its way (AbstractBoat.canVehicleCollide): the other one.
        struct Others {
            const std::vector<Live>* carts;
            decltype(box)* box_of;
        } others{&carts, &box};
        phys::World w{dim, scratch};
        w.level = &others;
        w.walls_in = [](void* of, const Aabb& area, u32 but, std::vector<Aabb>& out) {
            const Others& all = *static_cast<const Others*>(of);
            for (u32 i = 0; i < all.carts->size(); ++i)
                if (i != but && intersects(inflated(area, 1.0E-7, 1.0E-7, 1.0E-7), (*all.box_of)((*all.carts)[i])))
                    out.push_back((*all.box_of)((*all.carts)[i]));
        };
        std::string differs;
        for (usize t = 1; t < ticks && differs.empty(); ++t) {
            for (u32 i = 0; i < carts.size(); ++i) {
                Live& l = carts[i];
                const double from[3] = {l.m.pos[0], l.m.pos[1], l.m.pos[2]};
                w.mover = i;
                l.run.pricks = 0;
                phys::cart_run(w, l.m, l.b, l.run);
                phys::cart_settle(w, l.m, l.b, l.run, from, l.yaw, l.yaw, l.flipped);
                for (u32 k = 0; k < carts.size(); ++k) {  // Game::cart_takes_in: "entity.push(minecart)"
                    if (k == i || !intersects(inflated(box(l), 0.20000000298023224, 0.0, 0.20000000298023224), box(carts[k])))
                        continue;
                    const auto as = [&](const Live& c) {
                        return phys::CartPush{{c.m.pos[0], c.m.pos[1], c.m.pos[2]},
                                              {c.m.vel[0], c.m.vel[1], c.m.vel[2]},
                                              c.yaw,
                                              told.sort == phys::CartSort::kFurnace};
                    };
                    phys::CartPush a = as(carts[k]), b = as(l);
                    if (!phys::cart_push_cart(a, b)) continue;
                    for (u32 x = 0; x < 3; ++x) carts[k].m.vel[x] = a.vel[x], l.m.vel[x] = b.vel[x];
                }
                phys::cart_end(w, l.m, l.b);
                if (told.sort == phys::CartSort::kFurnace) {
                    if (l.fuel > 0) --l.fuel;
                    if (l.fuel <= 0) l.run.push[0] = l.run.push[1] = l.run.push[2] = 0.0;
                }
            }
            for (u32 i = 0; i < carts.size(); ++i) {
                if (t >= sc.entities[i].states.size()) continue;
                const State& s = sc.entities[i].states[t];
                const Live& l = carts[i];
                ++states;
                bool same = !s.gone && s.on_ground == l.b.on_ground && same_double(l.b.fall_distance, s.fall) &&
                            s.fire == l.b.fire_ticks && (l.yaw == s.rot[0]);
                for (u32 a = 0; a < 3; ++a) same &= same_double(l.m.pos[a], s.pos[a]) && same_double(l.m.vel[a], s.vel[a]);
                if (same || !differs.empty()) continue;
                char text[640];
                std::snprintf(
                    text, sizeof text,
                    "cart %u, tick %zu: at %.17g %.17g %.17g going %.17g %.17g %.17g turned %g ground %d fall %.17g fire %d, "
                    "vanilla %.17g %.17g %.17g going %.17g %.17g %.17g turned %g ground %d fall %.17g fire %d gone %d",
                    i, t, l.m.pos[0], l.m.pos[1], l.m.pos[2], l.m.vel[0], l.m.vel[1], l.m.vel[2], static_cast<double>(l.yaw),
                    l.b.on_ground, l.b.fall_distance, l.b.fire_ticks, s.pos[0], s.pos[1], s.pos[2], s.vel[0], s.vel[1], s.vel[2],
                    static_cast<double>(s.rot[0]), s.on_ground, s.fall, s.fire, s.gone);
                differs = text;
            }
        }
        if (differs.empty()) continue;
        ++failed;
        ADD_FAILURE() << sc.name << ": " << differs;
    }
    std::printf("            %zu scenarios, %u recorded states, %u scenarios differ\n", scenarios.size(), states, failed);
}

#else

TEST(Minecart, ReplaysWhatAVanillaServerRecorded) {
    GTEST_SKIP() << "not recorded yet: tools/vanilla/physics_probe.py record --only '^cart_', then emit into physics_carts.bin";
}

#endif

TEST(Minecart, ComesDownTwice) {
    // AbstractMinecart.move: applyEffectsFromBlocks counts a fall of no way at all where the move ended - which on the ground is
    // as high as it fell before -, and "updateFallDistanceAndCheckFallDamage(position().y - oldPosition.y, ...)" as high as that
    // move took it. A cart of TNT asks each of the two whether it was three blocks (MinecartTNT.causeFallDamage).
    Yard yard;
    Cart cart(0.5, -58.0, 0.5, 0, 0);
    cart.b.report_landing = true;
    double fell = 0, last = 0;
    while (!cart.b.landed && fell < 10) {
        const double y = cart.m.pos[1];
        cart.tick(yard);
        last = y - cart.m.pos[1];
        if (!cart.b.landed) fell += last;
    }
    ASSERT_TRUE(cart.b.landed);
    EXPECT_EQ(cart.m.pos[1], -60.0);
    EXPECT_NEAR(cart.b.landed_before, fell, 1.0e-9);
    EXPECT_NEAR(cart.b.landed_distance, last, 1.0e-9);
    EXPECT_GT(last, 0.0);
    EXPECT_EQ(cart.b.fall_distance, 0.0);
}
