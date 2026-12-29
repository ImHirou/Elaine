// SPDX-License-Identifier: GPL-3.0-or-later
// What only swims, with no game: SwimNodeEvaluator, WaterBoundPathNavigation, a turtle's TurtlePathNavigation,
// SmoothSwimmingLookControl, AbstractFish.FishMoveControl - and how a body goes in water whose class says so itself
// (travelInWater of a fish, a guardian, a turtle, a drowned; Squid.travel), what is said of one that is out of it, and a goal
// that moves its mob.
//
// The cases are worked by hand from the jar's code. What a vanilla server's fish does is tools/vanilla/mob_probe.py's to say.
#include <gtest/gtest.h>

#include <cmath>
#include <vector>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include PROTO_GEN_DAMAGE_HPP
#include PROTO_GEN_PHYSICS_HPP

#include "states.hpp"

using namespace world;
namespace mobs = proto::gen::mobs;
namespace path = proto::gen::path;
namespace entity_type = proto::gen::entity_type;
namespace gp = proto::gen::physics;
namespace gd = proto::gen::damage;

namespace {

// A cube of water in the air over a flat world: nine cells across, seven high, about (0, -53, 0) - its top cell is at -50.
constexpr i32 kMidY = -53;
struct Tank {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    ai::PathScratch scratch;
    ai::PathPool pool;
    phys::Scratch cells;
    Tank() {
        for (i32 cx = -2; cx <= 2; ++cx)
            for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
        const BlockState water = state_of("minecraft:water");
        for (i32 x = -4; x <= 4; ++x)
            for (i32 y = kMidY - 3; y <= kMidY + 3; ++y)
                for (i32 z = -4; z <= 4; ++z) dim.set_block(x, y, z, water);
    }
};

ai::Self swimmer(u32 type, double x, double y, double z, float width, float height) {
    ai::Self self{};
    self.x = x, self.y = y, self.z = z;
    self.width = width, self.height = height, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.movement_speed = 1.0;
    self.on_ground = false, self.in_water = true, self.eyes_in_water = true, self.max_fall = 3;
    self.malus = mobs::kMalus[mobs::kMalusRow[type]];
    self.who.somebody = true, self.who.bottom = y;
    return self;
}

struct Cell {
    i32 x, y, z;
    ai::PathType type;
    float malus;
    bool operator==(const Cell&) const = default;
};
// The neighbours of where the search begins, in the order they are given - asked for `times` over in one search.
std::vector<Cell> neighbours(Tank& tank, const ai::Self& self, u8 kind, u32 times = 1) {
    ai::Nav nav;
    nav.kind = kind;
    const ai::Walker who = ai::walker_of(self, nav);
    const i32 width = static_cast<i32>(std::floor(self.width + 1.0f)), height = static_cast<i32>(std::floor(self.height + 1.0f));
    tank.scratch.begin();
    ai::detail::Search q{ai::Cells(tank.dim), who, tank.scratch, width, height};
    const u32 from = ai::detail::swim_start(q);
    u32 out[32];
    u32 count = 0;
    for (u32 i = 0; i < times; ++i) count = ai::detail::swim_neighbors(q, from, out);
    std::vector<Cell> cells;
    for (u32 i = 0; i < count; ++i) {
        const ai::Node& n = tank.scratch.nodes[out[i]];
        cells.push_back({n.x, n.y, n.z, n.type, n.malus});
    }
    return cells;
}
constexpr Cell water(i32 x, i32 y, i32 z, float malus = 0.0f) { return {x, y, z, path::kWater, malus}; }

}  // namespace

// getNeighbors: the six beside in Direction's order, then between north and east, east and south, south and west, west and north.
TEST(Swim, TheNeighboursAreSixAndFour) {
    Tank tank;
    const ai::Self self = swimmer(entity_type::kCod, 0.5, kMidY, 0.5, 0.5f, 0.3f);
    const std::vector<Cell> open = {water(0, kMidY - 1, 0), water(0, kMidY + 1, 0), water(0, kMidY, -1), water(0, kMidY, 1),
                                    water(-1, kMidY, 0),    water(1, kMidY, 0),     water(1, kMidY, -1), water(1, kMidY, 1),
                                    water(-1, kMidY, 1),    water(-1, kMidY, -1)};
    EXPECT_EQ(neighbours(tank, self, mobs::kNavWaterBound), open);

    // What is solid is no neighbour, nor is what lies between it and another.
    tank.dim.set_block(1, kMidY, 0, state_of("minecraft:stone"));
    const std::vector<Cell> walled = {open[0], open[1], open[2], open[3], open[4], open[8], open[9]};
    EXPECT_EQ(neighbours(tank, self, mobs::kNavWaterBound), walled);
}

// getPathTypeOfMob is of the mob's whole box: one of two blocks across does not go where one of them is no water.
TEST(Swim, AWideOneNeedsWaterAllThroughItsBox) {
    Tank tank;
    const ai::Self self = swimmer(entity_type::kGuardian, 0.5, kMidY, 0.5, 1.2f, 0.85f);  // (its corner is at -0.1: x -1, z -1)
    EXPECT_EQ(neighbours(tank, self, mobs::kNavWaterBound).size(), 10u);
    tank.dim.set_block(1, kMidY, -1, state_of("minecraft:stone"));
    // It begins at (-1, -1), and with its box at x 0 it is in 0 and 1: the cell to that side is none, and neither is a corner
    // that is reached by it. The three others beside it, the two above and below and the two corners of the far side are left.
    const std::vector<Cell> left = neighbours(tank, self, mobs::kNavWaterBound);
    EXPECT_EQ(left.size(), 7u);
    for (const Cell& c : left) EXPECT_NE(c.x, 0);
}

// A cell of air over water is BREACH: to a dolphin a neighbour, eight dearer each time it is looked at; to nobody else.
TEST(Swim, OverTheWaterOnlyADolphinGoes) {
    Tank tank;
    const i32 top = kMidY + 3;
    const ai::Self self = swimmer(entity_type::kDolphin, 0.5, top, 0.5, 0.9f, 0.6f);
    const auto over = [&](u8 kind, u32 times) {
        for (const Cell& c : neighbours(tank, self, kind, times))
            if (c.y == top + 1) return c;
        return Cell{};
    };
    EXPECT_EQ(over(mobs::kNavWaterBound, 1), Cell{});
    const float own = self.malus[path::kBreach];
    EXPECT_EQ(over(mobs::kNavBreaching, 1), (Cell{0, top + 1, 0, path::kBreach, own + 8.0f}));
    EXPECT_EQ(over(mobs::kNavBreaching, 3), (Cell{0, top + 1, 0, path::kBreach, own + 24.0f}));
}

// getStart: the corner of its box, half a block over its feet.
TEST(Swim, ASearchBeginsAtTheCornerOfTheBox) {
    Tank tank;
    const auto start = [&](double x, double y) {
        const ai::Self self = swimmer(entity_type::kCod, x, y, 0.5, 0.5f, 0.3f);
        ai::Nav nav;
        nav.kind = mobs::kNavWaterBound;
        const ai::Walker who = ai::walker_of(self, nav);
        tank.scratch.begin();
        ai::detail::Search q{ai::Cells(tank.dim), who, tank.scratch, 1, 1};
        return tank.scratch.nodes[ai::detail::swim_start(q)];
    };
    EXPECT_EQ(start(0.1, kMidY).x, -1);
    EXPECT_EQ(start(0.5, kMidY).x, 0);
    EXPECT_EQ(start(0.5, kMidY + 0.4).y, kMidY);
    EXPECT_EQ(start(0.5, kMidY + 0.5).y, kMidY + 1);
}

// WaterBoundPathNavigation: it asks in a liquid alone - a dolphin anywhere -, goes to the node itself, and half a block above or
// below one is not at it.
TEST(Swim, ANavigationThatOnlySwims) {
    Tank tank;
    ai::NavEnv env{tank.dim, tank.scratch, tank.pool, 100};
    env.sea_level = -63;
    ai::Self self = swimmer(entity_type::kCod, 0.5, kMidY, 0.5, 0.5f, 0.3f);
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    mind.nav.kind = mobs::kNavWaterBound;
    self.in_water = false;
    EXPECT_EQ(ai::nav_create_path(mind, self, env, {3, kMidY, 0}, 0), nullptr);
    mind.nav.kind = mobs::kNavBreaching;
    ai::Path* breaching = ai::nav_create_path(mind, self, env, {3, kMidY, 0}, 0);
    EXPECT_NE(breaching, nullptr);
    tank.pool.drop(breaching);
    mind.nav.kind = mobs::kNavWaterBound;
    self.in_water = true;
    ASSERT_TRUE(ai::nav_move_to_entity(mind, self, env, {4, kMidY, 0}, 0, 1.0));
    ASSERT_EQ(mind.nav.path->count, 5u);
    // (A node with fire by it is not cut past: only who is at it goes on - within a block of its height, of anything that walks.)
    mind.nav.path->nodes()[0].type = path::kFireInNeighbor;
    self.y = kMidY + 0.5;
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 0u);
    EXPECT_EQ(mind.wanted[0], 0.5);
    EXPECT_EQ(mind.wanted[1], static_cast<double>(kMidY));  // getGroundY: "target.y"
    self.y = kMidY + 0.25;
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 1u);
    EXPECT_EQ(mind.wanted[0], 1.5);
    ai::nav_stop(mind.nav, tank.pool);

    // canNavigateGround: not of what only swims - and of what walks and swims it is so.
    EXPECT_FALSE(ai::nav_on_ground(mind.nav));
    mind.nav.kind = mobs::kNavTurtle;
    EXPECT_TRUE(ai::nav_on_ground(mind.nav));
    mind.nav.kind = mobs::kNavWaterBound;

    // setCanFloat does nothing: what jumps in water goes up by 0.3 (Mob.jumpInLiquid), and by 0.04 what floats.
    ai::nav_set_can_float(mind);
    EXPECT_FALSE(mind.nav.can_float);
    EXPECT_FALSE(mind.steer.floats);
    mind.nav.kind = mobs::kNavGround;
    ai::nav_set_can_float(mind);
    EXPECT_TRUE(mind.nav.can_float);
    EXPECT_TRUE(mind.steer.floats);
}

// isStableDestination: of what only swims anything that is not solid all through; of a turtle that travels, a block of water.
TEST(Swim, WhereItMayStop) {
    Tank tank;
    const proto::BlockPos in_water{0, kMidY, 0}, over_water{0, kMidY + 4, 0}, in_air{0, -45, 0}, in_ground{0, -62, 0};
    ai::Nav swims, turtle;
    swims.kind = mobs::kNavWaterBound, turtle.kind = mobs::kNavTurtle;
    EXPECT_TRUE(ai::nav_stable_destination(swims, tank.dim, in_water));
    EXPECT_TRUE(ai::nav_stable_destination(swims, tank.dim, in_air));
    EXPECT_FALSE(ai::nav_stable_destination(swims, tank.dim, in_ground));
    EXPECT_TRUE(ai::nav_stable_destination(turtle, tank.dim, over_water));
    EXPECT_FALSE(ai::nav_stable_destination(turtle, tank.dim, in_air));
    turtle.only_water = true;
    EXPECT_FALSE(ai::nav_stable_destination(turtle, tank.dim, over_water));
    EXPECT_TRUE(ai::nav_stable_destination(turtle, tank.dim, in_water));
}

// SmoothSwimmingLookControl.tick, of a dolphin's (10).
TEST(Swim, TheSmoothLookControlTurnsTheBodyWithTheHead) {
    ai::Mind mind;
    ai::Self self = swimmer(entity_type::kDolphin, 0.0, 0.0, 0.0, 0.9f, 0.6f);
    self.eye_height = 0.3f;
    // It looks east and level: -90 - and twenty past it, and ten down; by as much as it was told it may turn.
    ai::set_look_at(mind, 10.0, self.eye_y(), 0.0, 90.0f, 90.0f);
    self.head_yaw = mind.body_yaw = -90.0f;
    self.pitch = 0.0f;
    ai::smooth_look_control(mind, self, 10);
    EXPECT_NEAR(self.head_yaw, -70.0f, 1e-3f);
    EXPECT_NEAR(self.pitch, 10.0f, 1e-3f);
    EXPECT_EQ(mind.body_yaw, -86.0f);  // (twenty from its body: that comes four after it)
    ai::smooth_look_control(mind, self, 10);
    EXPECT_EQ(mind.body_yaw, -82.0f);
    // It looks no more: the head comes back by as fast as it last turned, and with no path the pitch by five.
    mind.look_yaw_speed = 3.0f;
    const float head = self.head_yaw;
    ai::smooth_look_control(mind, self, 10);
    EXPECT_EQ(self.head_yaw, head - 3.0f);
    EXPECT_NEAR(self.pitch, 5.0f, 1e-3f);
    EXPECT_EQ(mind.body_yaw, -82.0f);  // (nine from it now)
}

// AbstractFish.FishMoveControl.tick.
TEST(Swim, AFishComesUpToItsSpeed) {
    ai::PathPool pool;
    ai::Mind mind;
    mind.nav.kind = mobs::kNavWaterBound;
    ai::Self self = swimmer(entity_type::kCod, 0.0, 0.0, 0.0, 0.5f, 0.3f);
    double vel[3] = {0.0, 0.0, 0.0};
    ai::set_wanted_position(mind, 3.0, 4.0, 0.0, 1.0);
    mind.steer.speed = 1.0f;
    // With no path it wants nothing, and is lifted all the same: its eyes are in water.
    ai::fish_move_control(mind, self, vel);
    EXPECT_EQ(mind.steer.speed, 0.0f);
    EXPECT_EQ(vel[1], 0.005);
    self.eyes_in_water = false;
    ai::fish_move_control(mind, self, vel);
    EXPECT_EQ(vel[1], 0.005);
    // With one: an eighth of the way to its speed, up by what of its way is up - four of five -, and it faces east.
    mind.nav.path = pool.make(2);
    vel[1] = 0.0;
    ai::fish_move_control(mind, self, vel);
    EXPECT_EQ(mind.steer.speed, 0.125f);
    EXPECT_EQ(mind.steer.zza, 0.125f);  // Mob.setSpeed: "setZza(speed)"
    EXPECT_EQ(vel[1], 0.125 * (4.0 / 5.0) * 0.1);
    EXPECT_NEAR(self.yaw, 270.0f, 1e-2f);
    EXPECT_EQ(mind.body_yaw, self.yaw);
    ai::fish_move_control(mind, self, vel);
    EXPECT_EQ(mind.steer.speed, 0.125f + 0.125f * (1.0f - 0.125f));
    // Its control never goes back to waiting: by its path it is told whether it wants anything.
    EXPECT_FALSE(ai::move_control_idle(mind, mobs::kControlFish));
    pool.drop(mind.nav.path);
    mind.nav.path = nullptr;
    EXPECT_TRUE(ai::move_control_idle(mind, mobs::kControlFish));
}

// ---------------------------------------------------------------------------- its body

namespace {

// One tick of a body in the middle of the tank, that moves by `vel` and wants to go ahead - south, with a yaw of nought.
phys::Motion swims(Tank& tank, const phys::Kind& kind, phys::Body& b, float zza, float speed, double y = kMidY + 0.5) {
    phys::World world{tank.dim, tank.cells};
    phys::Motion m{{0.5, y, 0.5}, {0.0, 0.1, 0.0}};
    phys::Steer steer;
    steer.zza = zza, steer.speed = speed;
    EXPECT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
    phys::living_move(world, kind, m, b, steer, 0.0f);
    return m;
}

}  // namespace

// travelInWater of what swims: its input by a number of its class, nine tenths of what it goes by, and 0.005 down - unless it is
// after somebody.
TEST(Swim, WhatSwimsGlidesAndSinks) {
    Tank tank;
    const phys::Kind cod = phys::living_kind(entity_type::kCod);
    EXPECT_EQ(cod.water_travel, gp::kWaterGlide);
    EXPECT_FALSE(cod.pushed_by_fluid);
    phys::Body idle, after;
    after.keeps_up = true;
    const phys::Motion sinks = swims(tank, cod, idle, 1.0f, 0.7f), keeps = swims(tank, cod, after, 1.0f, 0.7f);
    EXPECT_EQ(sinks.pos[2], 0.5 + static_cast<double>(0.01f));  // (moveRelative(0.01f, input), whatever its speed is)
    EXPECT_EQ(keeps.vel[1], 0.1 * 0.9);
    EXPECT_EQ(sinks.vel[1], 0.1 * 0.9 - 0.005);
    EXPECT_EQ(sinks.vel[2], static_cast<double>(0.01f) * 0.9);

    // An axolotl's: by its own speed, and it does not sink.
    const phys::Kind axolotl = phys::living_kind(entity_type::kAxolotl);
    phys::Body b;
    const phys::Motion glides = swims(tank, axolotl, b, 1.0f, 0.25f);
    EXPECT_EQ(glides.pos[2], 0.75);
    EXPECT_EQ(glides.vel[1], 0.1 * 0.9);
}

// Turtle.travelInWater: "getTarget() == null && (!goingHome || !homePos.closerToCenterThan(position(), 20.0))".
TEST(Swim, ATurtleNearItsHomeDoesNotSink) {
    Tank tank;
    const phys::Kind turtle = phys::living_kind(entity_type::kTurtle);
    const auto fall = [&](bool goes_home, i32 home_x) {
        phys::Body b;
        b.has_berth = goes_home;
        b.berth[0] = home_x, b.berth[1] = kMidY, b.berth[2] = 0;
        return swims(tank, turtle, b, 0.0f, 0.0f).vel[1];
    };
    EXPECT_EQ(fall(false, 0), 0.1 * 0.9 - 0.005);
    EXPECT_EQ(fall(true, 19), 0.1 * 0.9);
    EXPECT_EQ(fall(true, 21), 0.1 * 0.9 - 0.005);
}

// Drowned.travelInWater: "if (isUnderWater() && wantsToSwim())" - its eyes are in water, as this tick found it -, else as a
// zombie does; and isSwimming, by which no current carries it.
TEST(Swim, ADrownedSwimsWhereItWantsTo) {
    Tank tank;
    const phys::Kind drowned = phys::living_kind(entity_type::kDrowned);
    const auto tick = [&](bool wants, bool under) {
        phys::Body b;
        b.wants_to_swim = wants, b.eyes_in_water = !under;  // (what the last tick found is no matter)
        // (The water ends three blocks over the middle; it is 1.74 to its eyes.)
        const double fell = swims(tank, drowned, b, 0.0f, 0.0f, under ? kMidY - 1.0 : kMidY + 3.0).vel[1];
        EXPECT_EQ(b.swimming, wants && under);
        return fell;
    };
    EXPECT_EQ(tick(true, true), 0.1 * 0.9);
    EXPECT_NE(tick(true, false), 0.1 * 0.9);
    EXPECT_EQ(tick(false, true), tick(true, false));
}

// Squid.travel: "move(MoverType.SELF, getDeltaMovement())" - no input, no drag, no fall.
TEST(Swim, ASquidGoesByItsVelocityAlone) {
    Tank tank;
    const phys::Kind squid = phys::living_kind(entity_type::kSquid);
    phys::Body wet, dry;
    phys::Motion m = swims(tank, squid, wet, 1.0f, 0.7f);
    EXPECT_EQ(m.pos[1], kMidY + 0.5 + 0.1);
    EXPECT_EQ(m.vel[1], 0.1);
    EXPECT_EQ(m.pos[2], 0.5);
    m = swims(tank, squid, dry, 1.0f, 0.7f, -45.0);
    EXPECT_EQ(m.pos[1], -45.0 + 0.1);
    EXPECT_EQ(m.vel[1], 0.1);
}

// WaterAnimal.handleAirSupply asks "isInWater()", in every tick; of what breathes air nothing is said.
TEST(Swim, OutOfWaterItIsDry) {
    Tank tank;
    phys::World world{tank.dim, tank.cells};
    const auto said = [&](u32 type, double y) {
        phys::Motion m{{0.5, y, 0.5}, {0.0, 0.0, 0.0}};
        phys::Body b;
        EXPECT_EQ(phys::living_begin(world, phys::living_kind(type), m, b), phys::Fate::kStays);
        return b.hurts & phys::kDry;
    };
    for (const u32 type : {entity_type::kCod, entity_type::kSquid, entity_type::kAxolotl, entity_type::kNautilus}) {
        EXPECT_NE(gd::kEntity[type].gills, gd::kGillsNone);
        EXPECT_EQ(said(type, kMidY), 0);
        EXPECT_EQ(said(type, -45.0), phys::kDry);
    }
    EXPECT_EQ(gd::kEntity[entity_type::kDolphin].gills, gd::kLungsAtOnce);
    for (const u32 type : {entity_type::kDolphin, entity_type::kTurtle, entity_type::kZombieNautilus, entity_type::kCow})
        EXPECT_EQ(said(type, -45.0), 0);
}

// BreathAirGoal.tick moves its mob, and then the tick does: two moves, from the first of which what the blocks are asked about
// begins.
TEST(Swim, AGoalMovesItsMobBeforeItsTickDoes) {
    Tank tank;
    phys::World world{tank.dim, tank.cells};
    const phys::Kind dolphin = phys::living_kind(entity_type::kDolphin);
    phys::Motion m{{0.5, kMidY, 0.5}, {0.0, 0.25, 0.0}};
    phys::Body b;
    b.keeps_up = true;
    phys::Steer steer;
    ASSERT_EQ(phys::living_begin(world, dolphin, m, b), phys::Fate::kStays);
    phys::stroke(world, dolphin, m, b, steer, 0.02f, 0.0f);
    EXPECT_EQ(m.pos[1], kMidY + 0.25);
    EXPECT_EQ(m.vel[1], 0.25);  // (a move takes nothing of it: travel does)
    EXPECT_TRUE(b.stroked);
    phys::living_move(world, dolphin, m, b, steer, 0.0f);
    EXPECT_EQ(m.pos[1], kMidY + 0.5);
    EXPECT_EQ(m.vel[1], 0.25 * 0.9);
    EXPECT_FALSE(b.stroked);
    ASSERT_EQ(b.finals, 2);
    EXPECT_EQ(b.last[0].from[1], static_cast<double>(kMidY));
    EXPECT_EQ(b.last[0].to[1], kMidY + 0.25);
    EXPECT_EQ(b.last[1].to[1], kMidY + 0.5);
}

// ...and three of them - up for air (BreathAirGoal), behind a boat and behind a nautilus that somebody steers
// (FollowPlayerRiddenEntityGoal, twice: it has no flag) -: four moves, and none is forgotten (Entity.movementThisTick: a list).
TEST(Swim, EveryMoveOfATickIsKept) {
    Tank tank;
    phys::World world{tank.dim, tank.cells};
    const phys::Kind dolphin = phys::living_kind(entity_type::kDolphin);
    phys::Motion m{{0.5, kMidY - 0.5, 0.5}, {0.0, 0.25, 0.0}};
    phys::Body b;
    b.keeps_up = true;
    const phys::Steer steer;
    ASSERT_EQ(phys::living_begin(world, dolphin, m, b), phys::Fate::kStays);
    for (u32 goal = 0; goal < 3; ++goal) phys::stroke(world, dolphin, m, b, steer, 0.02f, 0.0f);
    EXPECT_EQ(b.moves, 3);
    phys::Steer own;
    phys::living_move(world, dolphin, m, b, own, 0.0f);
    ASSERT_EQ(b.finals, 4);
    for (u32 i = 0; i < 4; ++i) {
        EXPECT_EQ(b.last[i].from[1], kMidY - 0.5 + 0.25 * i) << i;
        EXPECT_EQ(b.last[i].to[1], kMidY - 0.25 + 0.25 * i) << i;
    }
    // The next tick has one move, in the place of the first.
    ASSERT_EQ(phys::living_begin(world, dolphin, m, b), phys::Fate::kStays);
    phys::living_move(world, dolphin, m, b, own, 0.0f);
    EXPECT_EQ(b.finals, 1);
    EXPECT_EQ(b.last[0].from[1], kMidY + 0.5);
}
