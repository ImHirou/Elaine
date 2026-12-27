// SPDX-License-Identifier: GPL-3.0-or-later
// The ghast and the happy ghast, with no game: where they float to and how they are pushed there (Ghast.RandomFloatAroundGoal,
// GhastMoveControl), whether the way is free (canReach: phys::way_is_free), which way they are turned, and the rows of their
// classes. The cases are worked by hand from the jar's code.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "phys/physics.hpp"
#include "server/mobs/ghasts.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "../members.hpp"
#include "../states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_ITEMS_HPP
#include PROTO_GEN_MOBS_HPP
#include PROTO_GEN_SPAWNING_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace server;
namespace entity_type = proto::gen::entity_type;
namespace sp = proto::gen::spawning;
namespace tables = proto::gen::mobs::ghasts;

namespace {

constexpr i32 kHigh = 0;  // sixty blocks over the grass of a flat world (its highest block is at -61)

struct Sky {
    world::FlatGenerator gen{-64, 24, world::FlatGenerator::default_layers(), 39};
    world::Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch bodies;
    phys::World world{dim, bodies};
    Sky() {
        for (i32 cx = -3; cx <= 3; ++cx)
            for (i32 cz = -3; cz <= 3; ++cz) dim.ticking(cx, cz);
    }
    void put(i32 x, i32 y, i32 z, const char* block) { dim.set_block(x, y, z, state_of(block)); }
};

// Draws that were written down: the floats and the ints of `next...`, in turn and round again, and how many there were of each.
struct Written {
    std::vector<float> floats{0.5f};
    std::vector<u32> ints{0};
    u32 drawn_floats = 0, drawn_ints = 0;
    ai::Random random() {
        return {this, [](void* w, u32) { return static_cast<Written*>(w)->next_int(); },
                [](void* w) { return static_cast<Written*>(w)->next_float(); }, [](void*) { return 0.5; }};
    }
    float next_float() { return floats[drawn_floats++ % floats.size()]; }
    u32 next_int() { return ints[drawn_ints++ % ints.size()]; }
};

ai::Self at(double x, double y, double z) {
    ai::Self self{};
    self.x = x, self.y = y, self.z = z;
    self.width = 4.0f, self.height = 4.0f;
    return self;
}

struct Point {
    double x, y, z;
    bool operator==(const Point&) const = default;
};
Point target(Sky& sky, const ai::Self& self, i32 near, Written& draws) {
    double out[3];
    ghasts::float_target(sky.dim, self, near, draws.random(), out);
    return {out[0], out[1], out[2]};
}

const mobs::Mob& mob(u32 type) { return mobs::kMobs[mobs::kMobOf[type]]; }
std::vector<std::string> names(u32 first, u32 count) {
    std::vector<std::string> out;
    for (u32 i = first; i < first + count; ++i)
        out.push_back(std::to_string(mobs::kRows[i].priority) + " " + mobs::kRows[i].name);
    return out;
}

}  // namespace

// ---------------------------------------------------------------------------- which way they are turned

// Ghast.faceMovementDirection: "-(float) Mth.atan2(x, z) * 57.295776f" - south is nought, west ninety.
TEST(Ghasts, AreTurnedTheWayTheyGo) {
    EXPECT_NEAR(ghasts::facing(0.0, 1.0), 0.0f, 1e-3f);
    EXPECT_NEAR(ghasts::facing(-1.0, 0.0), 90.0f, 1e-3f);
    EXPECT_NEAR(ghasts::facing(1.0, 0.0), -90.0f, 1e-3f);
    EXPECT_NEAR(ghasts::facing(3.0, 3.0), -45.0f, 1e-3f);
    EXPECT_NEAR(std::fabs(ghasts::facing(0.0, -1.0)), 180.0f, 1e-3f);
}

// "getYRot() - Mth.wrapDegrees90(getYRot())": the half way is the next one's, below nought the one before's.
TEST(Ghasts, AStillOneIsSquaredUp) {
    for (const auto& [yaw, to] : std::initializer_list<std::pair<float, float>>{{0.0f, 0.0f},
                                                                                {44.0f, 0.0f},
                                                                                {45.0f, 90.0f},
                                                                                {100.0f, 90.0f},
                                                                                {-45.0f, 0.0f},
                                                                                {-46.0f, -90.0f},
                                                                                {359.0f, 360.0f},
                                                                                {-271.0f, -270.0f}})
        EXPECT_EQ(ghasts::squared_up(yaw), to) << yaw;
}

// ---------------------------------------------------------------------------- where they float to

// chooseRandomPosition: "(nextFloat() * 2.0f - 1.0f) * 16.0f" for x, y and z; a ghast's (`near` 0) is good wherever it is.
TEST(Ghasts, AGhastGoesAnywhereWithinSixteenBlocks) {
    Sky sky;
    Written draws{.floats = {0.75f, 0.5f, 0.25f}};
    EXPECT_EQ(target(sky, at(0.5, kHigh, 0.5), 0, draws), (Point{8.5, kHigh, -7.5}));
    EXPECT_EQ(draws.drawn_floats, 3u);
    // ...in a block and under the ground too: nothing is asked of it.
    Written down{.floats = {0.5f, 0.0f, 0.5f}};
    EXPECT_EQ(target(sky, at(0.5, -50.0, 0.5), 0, down), (Point{0.5, -66.0, 0.5}));
}

// isGoodTarget of a happy ghast (16): in the air, with something less than sixteen blocks from it along one of the axes.
TEST(Ghasts, AHappyGhastStaysNearSomething) {
    Sky sky;
    // The ground is 60 blocks down: no draw is any good, and the last of the 64 stands - but no higher than the ghast, for there
    // is ground in that column ("getY() - Math.abs(getY() - result.y())").
    Written up{.floats = {0.75f}};
    EXPECT_EQ(target(sky, at(0.5, kHigh, 0.5), 16, up), (Point{8.5, kHigh - 8.0, 8.5}));
    EXPECT_EQ(up.drawn_floats, 3u * 64u);
    // A block fifteen over where it would go is near enough, one sixteen over is not.
    sky.put(8, kHigh + 8 + 16, 8, "minecraft:stone");
    Written far{.floats = {0.75f}};
    target(sky, at(0.5, kHigh, 0.5), 16, far);
    EXPECT_EQ(far.drawn_floats, 3u * 64u);
    sky.put(8, kHigh + 8 + 15, 8, "minecraft:stone");
    Written near{.floats = {0.75f}};
    EXPECT_EQ(target(sky, at(0.5, kHigh, 0.5), 16, near), (Point{8.5, kHigh + 8.0, 8.5}));
    EXPECT_EQ(near.drawn_floats, 3u);
    // In a block: no, whatever is about that.
    sky.put(8, kHigh + 8, 8, "minecraft:stone");
    Written in{.floats = {0.75f}};
    target(sky, at(0.5, kHigh, 0.5), 16, in);
    EXPECT_EQ(in.drawn_floats, 3u * 64u);
}

// chooseRandomPositionWithRestriction: what is not within its home is no place at all - and where none of the 64 was, one more is
// drawn, which nobody asks about (result == null).
TEST(Ghasts, ItsHomeIsAsked) {
    Sky sky;
    ai::Self self = at(0.5, kHigh, 0.5);
    self.home_radius = 9;
    self.home_position[0] = 0, self.home_position[1] = kHigh, self.home_position[2] = 0;
    Written out{.floats = {0.75f}};  // (8.5, 8, 8.5): thirteen blocks from the middle of its home
    EXPECT_EQ(target(sky, self, 0, out), (Point{8.5, kHigh - 8.0, 8.5}));
    EXPECT_EQ(out.drawn_floats, 3u * 65u);
    Written in{.floats = {0.75f, 0.75f, 0.75f, 0.75f, 0.5f, 0.5f}};  // ...then (8.5, 0, 0.5): eight
    EXPECT_EQ(target(sky, self, 0, in), (Point{8.5, kHigh, 0.5}));
    EXPECT_EQ(in.drawn_floats, 6u);
}

// ---------------------------------------------------------------------------- how they are pushed there

struct Pushed {
    Sky sky;
    Written draws;
    ai::Mind mind{};
    double vel[3] = {0, 0, 0};
    i32 duration = 0;
    ai::Self self = at(0.5, kHigh, 0.5);
    void to(double x, double y, double z) {
        mind.move_op = ai::kMoveTo, mind.wanted[0] = x, mind.wanted[1] = y, mind.wanted[2] = z;
    }
    void tick(const phys::StraightWay& how = {}) {
        ghasts::push_on(mind, self, sky.world, phys::living_kind(entity_type::kGhast), how, 0.06, draws.random(), duration, vel);
    }
};

// GhastMoveControl.tick: "if (floatDuration-- <= 0) { floatDuration += nextInt(5) + 2; ... }", and "travel.normalize().scale(
// FLYING_SPEED * 5.0 / 3.0)" on top of what it goes by.
TEST(Ghasts, APushEveryFewTicks) {
    Pushed g;
    g.tick();
    EXPECT_EQ(g.draws.drawn_ints, 0u);  // (it wants to go nowhere)
    g.to(0.5, kHigh, 10.5);
    g.draws.ints = {0, 3};
    const double push = 0.06 * 5.0 / 3.0;
    g.tick();
    EXPECT_EQ(g.vel[2], push);
    EXPECT_EQ(g.vel[0], 0.0);
    EXPECT_EQ(g.duration, 1);  // (-1 and the two there are at least)
    g.tick();
    EXPECT_EQ(g.vel[2], push);
    g.tick();
    EXPECT_EQ(g.vel[2], push + push);  // (two ticks on: what was drawn is nought)
    EXPECT_EQ(g.duration, 4);          // (...and three)
    EXPECT_EQ(g.draws.drawn_ints, 2u);
    EXPECT_EQ(g.mind.move_op, ai::kMoveTo);
    // As the way is, in all three directions at once.
    g.duration = 0, g.vel[0] = g.vel[1] = g.vel[2] = 0;
    g.to(3.5, kHigh + 4.0, 0.5);
    g.tick();
    EXPECT_EQ(g.vel[0], 3.0 / 5.0 * push);
    EXPECT_EQ(g.vel[1], 4.0 / 5.0 * push);
}

// ...where something is in the way it wants to go there no more, and is not pushed. What it is in itself is not in its way.
TEST(Ghasts, NoPushAgainstABlock) {
    Pushed g;
    g.sky.put(0, kHigh + 1, 0, "minecraft:stone");
    g.to(0.5, kHigh, 10.5);
    g.tick();
    EXPECT_GT(g.vel[2], 0.0);
    g.sky.put(2, kHigh + 3, 9, "minecraft:stone");  // (the corner of the way: it is four wide and four high)
    g.duration = 0;
    const double had = g.vel[2];
    g.tick();
    EXPECT_EQ(g.vel[2], had);
    EXPECT_EQ(g.mind.move_op, ai::kMoveWait);
}

// A way that its goal gives up as it next looks (over sixty blocks: the square is over 3600) is not looked along.
TEST(Ghasts, TooFarIsNowhere) {
    Pushed g;
    g.to(0.5, kHigh, 60.0);
    g.tick();
    EXPECT_EQ(g.mind.move_op, ai::kMoveTo);
    g.duration = 0;
    g.to(1.0e9, kHigh, 0.5);
    g.tick();
    EXPECT_EQ(g.mind.move_op, ai::kMoveWait);
    // ...and so is no place at all.
    g.duration = 0;
    g.to(0.5, kHigh, std::numeric_limits<double>::quiet_NaN());
    g.tick();
    EXPECT_EQ(g.mind.move_op, ai::kMoveWait);
}

// ---------------------------------------------------------------------------- whether the way is free

struct Way {
    Sky sky;
    double from[3] = {0.5, kHigh, 0.5};
    bool free(double x, double y, double z, const phys::StraightWay& how = {}) {
        const double travel[3] = {x, y, z};
        return phys::way_is_free(sky.world, phys::living_kind(entity_type::kGhast), from, travel, how);
    }
};

// What a tick asks the blocks about is every one that its box is in on the way, a leg along each axis - once. (Of a body this
// wide they are looked up by a bit each and not in a list: phys::blocks_between.)
TEST(Ghasts, EveryBlockOfTheirWayIsAskedOnce) {
    Sky sky;
    for (i32 x = -9; x <= 9; ++x)
        for (i32 y = kHigh - 6; y <= kHigh + 10; ++y)
            for (i32 z = -9; z <= 9; ++z)
                if (((x * 7 + y * 3 + z * 5) % 3 + 3) % 3 == 0) sky.put(x, y, z, "minecraft:cobweb");
    struct Flight {
        std::array<double, 3> from, to;
        bool z_first;
    };
    for (const Flight& way : {Flight{{0.3, 0.2, 0.4}, {2.7, -1.3, 3.6}, true}, Flight{{0.5, 1.0, 0.5}, {-2.0, 3.0, -0.75}, false},
                              Flight{{-1.0, 0.0, 2.0}, {-1.0, 0.0, 2.125}, true}}) {
        phys::Body b;
        b.finals = 1;
        b.last[0].ordered = true, b.last[0].z_first = way.z_first;
        std::copy_n(way.from.data(), 3, b.last[0].from), std::copy_n(way.to.data(), 3, b.last[0].to);
        std::set<std::array<i32, 3>> wanted;
        std::array<double, 3> at = way.from;
        for (const u32 axis : {1u, way.z_first ? 2u : 0u, way.z_first ? 0u : 2u}) {
            i32 lo[3], hi[3];
            for (u32 a = 0; a < 3; ++a) {
                const double end = a == axis ? way.to[a] : at[a], under = a == 1 ? 0.0 : 2.0, over = a == 1 ? 4.0 : 2.0;
                lo[a] = static_cast<i32>(std::floor(std::min(at[a], end) - under + 1.0e-5));
                hi[a] = static_cast<i32>(std::floor(std::max(at[a], end) + over - 1.0e-5));
            }
            for (i32 x = lo[0]; x <= hi[0]; ++x)
                for (i32 y = lo[1]; y <= hi[1]; ++y)
                    for (i32 z = lo[2]; z <= hi[2]; ++z)
                        if (!world::is_air(sky.dim.block(x, y, z))) wanted.insert({x, y, z});
            at[axis] = way.to[axis];
        }
        const auto found = phys::cells_passed(sky.world, phys::living_kind(entity_type::kGhast), b);
        EXPECT_EQ(found.size(), wanted.size()) << way.to[0];
        EXPECT_EQ((std::set<std::array<i32, 3>>(found.begin(), found.end())), wanted) << way.to[0];
    }
}

// Its box is from -1.5 to 2.5 across: a block in x 3 is beside a way along z, one in x 2 in it - and what is up to its middle
// alone in a cell, and lower than its feet, lets it by.
TEST(Ghasts, WhatIsInTheWay) {
    Way way;
    EXPECT_TRUE(way.free(0, 0, 12));
    way.sky.put(3, kHigh + 1, 6, "minecraft:stone");
    EXPECT_TRUE(way.free(0, 0, 12));
    way.sky.put(2, kHigh + 1, 6, "minecraft:stone");
    EXPECT_FALSE(way.free(0, 0, 12));
    EXPECT_TRUE(way.free(0, 0, 3));  // (as far as z 5.5)
    EXPECT_TRUE(way.free(0, 0, -12));
    EXPECT_TRUE(way.free(0, 12, 0));

    Way over;
    over.sky.put(0, kHigh, 6, "minecraft:stone_slab[type=bottom]");
    EXPECT_FALSE(over.free(0, 0, 12));
    over.from[1] = kHigh + 0.75;
    EXPECT_TRUE(over.free(0, 0, 12));
    over.sky.put(0, kHigh, 6, "minecraft:stone_slab[type=top]");
    EXPECT_FALSE(over.free(0, 0, 12));
}

// A ghast (`careful` no) goes through all that has no shape: water, lava, fire. A happy ghast goes through none of these, nor by
// what it avoids - but through the fluid that it is in.
TEST(Ghasts, ACarefulOneAvoids) {
    const phys::StraightWay careful{true, false, false, tables::kAvoids};
    const phys::StraightWay wet{true, true, false, tables::kAvoids}, hot{true, false, true, tables::kAvoids};
    for (const char* block : {"minecraft:water", "minecraft:lava", "minecraft:fire", "minecraft:wither_rose"}) {
        Way way;
        way.sky.put(0, kHigh + 1, 6, block);
        EXPECT_TRUE(way.free(0, 0, 12)) << block;
        EXPECT_FALSE(way.free(0, 0, 12, careful)) << block;
        EXPECT_EQ(way.free(0, 0, 12, wet), std::string(block) == "minecraft:water") << block;
        EXPECT_EQ(way.free(0, 0, 12, hot), std::string(block) == "minecraft:lava") << block;
    }
    // What is neither lets it by as it lets anybody by.
    Way way;
    way.sky.put(0, kHigh + 1, 6, "minecraft:short_grass");
    EXPECT_TRUE(way.free(0, 0, 12, careful));
}

// ..."BlockPos.betweenClosed(aabbAtDestination.inflate(1.0))": and it wants a block's room about where it comes to, with no fluid
// there, whatever it is in.
TEST(Ghasts, ACarefulOneWantsRoom) {
    const phys::StraightWay careful{true, false, false, tables::kAvoids}, wet{true, true, false, tables::kAvoids};
    // Twelve on along z its box is from 10.5 to 14.5, and a block more is as far as cell 15; across, to 3.5.
    for (const auto& [x, z, block] :
         std::initializer_list<std::tuple<i32, i32, const char*>>{{3, 12, "minecraft:stone"},
                                                                  {0, 15, "minecraft:stone"},
                                                                  {3, 12, "minecraft:water"},
                                                                  {-3, 12, "minecraft:magma_block"}}) {
        Way way;
        way.sky.put(x, kHigh + 1, z, block);
        EXPECT_TRUE(way.free(0, 0, 12)) << block << " " << x << " " << z;
        EXPECT_FALSE(way.free(0, 0, 12, careful)) << block << " " << x << " " << z;
        EXPECT_FALSE(way.free(0, 0, 12, wet)) << block << " " << x << " " << z;
    }
    Way way;
    way.sky.put(4, kHigh + 1, 12, "minecraft:stone");
    way.sky.put(0, kHigh + 1, 16, "minecraft:stone");
    EXPECT_TRUE(way.free(0, 0, 12, careful));
}

// ---------------------------------------------------------------------------- their rows

TEST(Ghasts, TheirGoalsAreTheJars) {
    const mobs::Mob& ghast = mob(entity_type::kGhast);
    EXPECT_EQ(names(ghast.goals, ghast.goal_count),
              (std::vector<std::string>{"5 RandomFloatAroundGoal", "7 GhastLookGoal", "7 GhastShootFireballGoal"}));
    EXPECT_EQ(names(ghast.targets, ghast.target_count), (std::vector<std::string>{"1 NearestAttackableTargetGoal"}));
    EXPECT_EQ(mobs::kRows[ghast.goals].n, 0);
    EXPECT_FALSE(ghast.peaceful);
    EXPECT_EQ(ghast.brain, mobs::kNoBrain);

    const mobs::Mob& happy = mob(entity_type::kHappyGhast);
    EXPECT_EQ(names(happy.goals, happy.goal_count),
              (std::vector<std::string>{"3 HappyGhastFloatGoal", "4 ForNonPathfinders", "5 RandomFloatAroundGoal"}));
    EXPECT_EQ(happy.target_count, 0);
    EXPECT_EQ(mobs::kRows[happy.goals + 2].n, 16);
    EXPECT_EQ(mobs::kRows[happy.goals + 1].f[0], 7.0f);
    EXPECT_EQ(members_of(mobs::kRows[happy.goals + 1].items).size(), 17u);  // a snowball, and a harness of each colour
    EXPECT_EQ(members_of(happy.food), std::vector<u32>{proto::gen::item::kSnowball});
    EXPECT_TRUE(happy.stays);
    EXPECT_EQ(happy.offspring, entity_type::kHappyGhast);
    // "getDimensions().scale(0.2375f).withEyeHeight(0.46875f)", of a mob four blocks wide and high.
    EXPECT_EQ(happy.baby[0], 4.0f * 0.2375f);
    EXPECT_EQ(happy.baby[1], 4.0f * 0.2375f);
    EXPECT_EQ(happy.baby[2], 0.46875f);
    EXPECT_NE(happy.brain, mobs::kNoBrain);
}

// What makes a type come by itself is that it has a mind and that its rule is entered: a ghast in the nether, by itself
// (getMaxSpawnClusterSize 1) and never in peace. No biome has a happy ghast.
TEST(Ghasts, AGhastComesByItself) {
    const sp::Type& ghast = sp::kTypes[entity_type::kGhast];
    EXPECT_NE(mobs::kMobOf[entity_type::kGhast], mobs::kNoMob);
    EXPECT_TRUE(ghast.flags & sp::kNatural);
    EXPECT_FALSE(ghast.flags & sp::kPeaceful);
    EXPECT_EQ(ghast.rule, sp::kRuleGhast);
    EXPECT_EQ(ghast.cluster, 1);
}
