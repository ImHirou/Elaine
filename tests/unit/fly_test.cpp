// SPDX-License-Identifier: GPL-3.0-or-later
// What flies, with no game: FlyNodeEvaluator, FlyingPathNavigation and the two classes of it, FlyingMoveControl, the places
// a flying mob draws (AirAndWaterRandomPos, HoverRandomPos), and how such a body moves (LivingEntity.travelFlying, and what each
// class says of its own: gen::physics::kFlight).
//
// The cases are worked by hand from the jar's code. What a vanilla server's own do is for tools/vanilla/mob_probe.py to say.
#include <gtest/gtest.h>

#include <vector>

#include "ai/control.hpp"
#include "ai/navigation.hpp"
#include "ai/random_pos.hpp"
#include "phys/flight.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "states.hpp"

#include PROTO_GEN_ENTITIES_HPP
#include PROTO_GEN_PHYSICS_HPP

using namespace world;
namespace mobs = proto::gen::mobs;
namespace path = proto::gen::path;
namespace gp = proto::gen::physics;
namespace entity_type = proto::gen::entity_type;

namespace {

constexpr i32 kHigh = -50;  // ten blocks over the ground of a flat world (its grass is at -61)

struct Sky {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    ai::PathScratch scratch;
    ai::PathPool pool;
    phys::Scratch bodies;
    Sky() {
        for (i32 cx = -2; cx <= 2; ++cx)
            for (i32 cz = -2; cz <= 2; ++cz) dim.ticking(cx, cz);
    }
    void put(i32 x, i32 y, i32 z, const char* block) { dim.set_block(x, y, z, state_of(block)); }
};

// A parrot at a place: half a block wide, 0.9 high.
ai::Self parrot_at(double x, double y, double z) {
    ai::Self self{};
    self.x = x, self.y = y, self.z = z;
    self.width = 0.5f, self.height = 0.9f, self.max_up_step = 0.6f, self.follow_range = 16.0f;
    self.movement_speed = 0.25;
    self.on_ground = false, self.max_fall = 3;
    self.malus = mobs::kMalus[mobs::kMalusRow[entity_type::kParrot]];
    self.who.somebody = true, self.who.bottom = y;
    return self;
}
ai::Nav nav_of(u8 kind) {
    ai::Nav nav;
    nav.kind = kind;
    return nav;
}

struct Cell {
    i32 x, y, z;
    ai::PathType type;
    float malus;
    bool operator==(const Cell&) const = default;
};
// The neighbours of where the walker's search begins, in the order they are given - after they were asked for `times` times.
std::vector<Cell> neighbours(Sky& sky, const ai::Walker& who, u32 times = 1) {
    sky.scratch.begin();
    ai::detail::Search q{ai::Cells(sky.dim), who, sky.scratch, 1, 1};
    const u32 from = ai::detail::fly_start(q);
    u32 out[32];
    u32 count = 0;
    for (u32 i = 0; i < times; ++i) count = ai::detail::fly_neighbors(q, from, out);
    std::vector<Cell> cells;
    for (u32 i = 0; i < count; ++i) {
        const ai::Node& n = sky.scratch.nodes[out[i]];
        cells.push_back({n.x, n.y, n.z, n.type, n.malus});
    }
    return cells;
}
ai::Node start_of(Sky& sky, const ai::Walker& who) {
    sky.scratch.begin();
    ai::detail::Search q{ai::Cells(sky.dim), who, sky.scratch, 1, 1};
    return sky.scratch.nodes[ai::detail::fly_start(q)];
}

// Some generator: what is asked of these places holds of every draw.
struct Draws {
    u64 state = 42;
    u64 next() { return state = state * 6364136223846793005ull + 1442695040888963407ull, state >> 33; }
    ai::Random random() {
        return {this, [](void* d, u32 bound) { return static_cast<u32>(static_cast<Draws*>(d)->next() % bound); },
                [](void* d) { return static_cast<float>(static_cast<Draws*>(d)->next() & 0xFFFFFF) * 5.9604645E-8f; },
                [](void* d) { return static_cast<double>(static_cast<Draws*>(d)->next() & 0xFFFFFF) * 5.9604644775390625E-8; }};
    }
};

// One tick of a body that somebody steers, or that nobody does.
void tick(Sky& sky, const phys::Kind& kind, phys::Motion& m, phys::Body& b, phys::Steer steer = {}, float yaw = 0.0f) {
    phys::World world{sky.dim, sky.bodies};
    ASSERT_EQ(phys::living_begin(world, kind, m, b), phys::Fate::kStays);
    phys::living_move(world, kind, m, b, steer, yaw);
}

}  // namespace

// getNeighbors: the six beside, the four over and the four under those, the four between, then the corners over and under -
// south, west, east, north.
TEST(Fly, AllTwentySixCellsAreNeighboursInTheJarsOrder) {
    Sky sky;
    const ai::Walker who = ai::walker_of(parrot_at(0.5, kHigh, 0.5), nav_of(mobs::kNavFlying));
    ASSERT_TRUE(who.flies);
    constexpr i32 kOrder[26][3] = {{0, 0, 1},  {-1, 0, 0},  {1, 0, 0},   {0, 0, -1},   {0, 1, 0},   {0, -1, 0}, {0, 1, 1},
                                   {-1, 1, 0}, {1, 1, 0},   {0, 1, -1},  {0, -1, 1},   {-1, -1, 0}, {1, -1, 0}, {0, -1, -1},
                                   {1, 0, -1}, {1, 0, 1},   {-1, 0, -1}, {-1, 0, 1},   {1, 1, -1},  {1, 1, 1},  {-1, 1, -1},
                                   {-1, 1, 1}, {1, -1, -1}, {1, -1, 1},  {-1, -1, -1}, {-1, -1, 1}};
    std::vector<Cell> want;
    for (const auto& d : kOrder) want.push_back({d[0], kHigh + d[1], d[2], path::kOpen, 0.0f});
    EXPECT_EQ(neighbours(sky, who), want);

    // A stone to the east: neither it nor any of the eight cells that it is between.
    sky.put(1, kHigh, 0, "minecraft:stone");
    std::erase_if(want, [](const Cell& c) { return c.x == 1; });
    EXPECT_EQ(want.size(), 17u);
    EXPECT_EQ(neighbours(sky, who), want);
}

// findAcceptedNode: "if (pathType == PathType.WALKABLE) best.costMalus++", every time a cell is asked for.
TEST(Fly, ACellToWalkOnIsDearerEveryTimeItIsAskedFor) {
    Sky sky;
    const ai::Walker who = ai::walker_of(parrot_at(0.5, -60.0, 0.5), nav_of(mobs::kNavFlying));
    for (const u32 times : {1u, 3u}) {
        const std::vector<Cell> cells = neighbours(sky, who, times);
        ASSERT_EQ(cells.size(), 17u);  // (none of the nine below: the ground)
        for (const Cell& c : cells) {
            EXPECT_EQ(c.type, c.y == -60 ? path::kWalkable : path::kOpen);
            EXPECT_EQ(c.malus, c.y == -60 ? static_cast<float>(times) : 0.0f);
        }
    }
}

// getPathType: over a fence is FENCE - but over the one it is in, which is where it stands.
TEST(Fly, WhatIsUnderACellSaysWhatItIs) {
    Sky sky;
    const auto type_at = [&](const ai::Walker& who, i32 x, i32 y, i32 z) {
        sky.scratch.begin();
        ai::detail::Search q{ai::Cells(sky.dim), who, sky.scratch, 1, 1};
        return ai::detail::fly_type(q, x, y, z);
    };
    sky.put(0, kHigh, 0, "minecraft:oak_fence");
    const ai::Walker away = ai::walker_of(parrot_at(5.5, kHigh, 0.5), nav_of(mobs::kNavFlying));
    const ai::Walker there = ai::walker_of(parrot_at(0.5, kHigh + 0.5, 0.5), nav_of(mobs::kNavFlying));
    EXPECT_EQ(type_at(away, 0, kHigh, 0), path::kFence);
    EXPECT_EQ(type_at(away, 0, kHigh + 1, 0), path::kFence);
    EXPECT_EQ(type_at(there, 0, kHigh + 1, 0), path::kOpen);
    // (Of all that is no air, water and nothing to walk on, the cell over it is one to walk on: over water there is none.)
    sky.put(3, kHigh, 0, "minecraft:stone");
    sky.put(3, kHigh, 3, "minecraft:water");
    EXPECT_EQ(type_at(away, 3, kHigh + 1, 0), path::kWalkable);
    EXPECT_EQ(type_at(away, 3, kHigh + 1, 3), path::kOpen);
    EXPECT_EQ(type_at(away, 3, kHigh, 3), path::kWater);
}

// getStart: from half a block over its feet; in water, of one that floats, from the first cell over it - and out of a cell it
// cannot be in, from one about it.
TEST(Fly, WhereASearchBegins) {
    Sky sky;
    EXPECT_EQ(start_of(sky, ai::walker_of(parrot_at(0.5, kHigh + 0.4, 0.5), nav_of(mobs::kNavFlying))).y, kHigh);
    EXPECT_EQ(start_of(sky, ai::walker_of(parrot_at(0.5, kHigh + 0.6, 0.5), nav_of(mobs::kNavFlying))).y, kHigh + 1);

    for (i32 y = kHigh; y < kHigh + 3; ++y) sky.put(0, y, 0, "minecraft:water");
    ai::Self self = parrot_at(0.5, kHigh, 0.5);
    self.in_water = true;
    ai::Nav nav = nav_of(mobs::kNavFlying);
    EXPECT_EQ(start_of(sky, ai::walker_of(self, nav)).y, kHigh);
    nav.can_float = true;
    EXPECT_EQ(start_of(sky, ai::walker_of(self, nav)).y, kHigh + 3);

    // In stone, a wide one looks at the corners of its box, the first of them first; without a generator to draw from a small one
    // begins where it is.
    sky.put(5, kHigh, 5, "minecraft:stone");
    ai::Self wide = parrot_at(5.5, kHigh, 5.5);
    wide.width = wide.height = 1.4f;  // (4.8 .. 6.2)
    const ai::Node corner = start_of(sky, ai::walker_of(wide, nav_of(mobs::kNavFlying)));
    EXPECT_EQ(corner.x, 4);
    EXPECT_EQ(corner.y, kHigh);
    EXPECT_EQ(corner.z, 4);
    ai::Walker small = ai::walker_of(parrot_at(5.5, kHigh, 5.5), nav_of(mobs::kNavFlying));
    EXPECT_EQ(start_of(sky, small).x, 5);
    Draws draws;
    const ai::Random random = draws.random();
    small.draws = &random;
    const ai::Node drawn = start_of(sky, small);
    EXPECT_FALSE(drawn.x == 5 && drawn.y == kHigh && drawn.z == 5);
}

// FlyingPathNavigation: it asks in the air, is handed the node itself, and goes for the next as soon as nothing is between.
TEST(Fly, ANavigationThatFlies) {
    Sky sky;
    ai::NavEnv env{sky.dim, sky.scratch, sky.pool, 100};
    ai::Self self = parrot_at(0.5, kHigh, 0.5);
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    mind.nav.kind = mobs::kNavFlying;
    EXPECT_FALSE(ai::nav_on_ground(mind.nav));
    EXPECT_TRUE(ai::nav_on_ground(nav_of(mobs::kNavGround)));
    ASSERT_TRUE(ai::nav_move_to_entity(mind, self, env, {4, kHigh, 0}, 0, 1.0));
    ASSERT_EQ(mind.nav.path->count, 5u);
    EXPECT_EQ(mind.nav.path->target.y, kHigh);
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 1u);  // it is at the first
    EXPECT_EQ(mind.wanted[0], 1.5);
    EXPECT_EQ(mind.wanted[1], static_cast<double>(kHigh));
    EXPECT_EQ(mind.wanted[2], 0.5);
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 2u);  // a block off, and nothing between
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 2u);  // two are too far

    // Water in the way is in the way of all but a ghastling. (A cell of it in front of the node, which is a block off.)
    const auto next_through_water = [&](u8 kind) {
        mind.nav.kind = kind;
        mind.nav.path->next = 1;
        self.x = -0.1;
        ai::nav_tick(mind, self, env);
        return mind.nav.path->next;
    };
    sky.put(0, kHigh, 0, "minecraft:water");
    EXPECT_EQ(next_through_water(mobs::kNavFlying), 1u);
    EXPECT_EQ(next_through_water(mobs::kNavBee), 1u);
    EXPECT_EQ(next_through_water(mobs::kNavGhastling), 2u);
    ai::nav_stop(mind.nav, sky.pool);

    // canUpdatePath: not on somebody's back - but in a liquid, if it floats.
    mind.nav.kind = mobs::kNavFlying;
    self = parrot_at(0.5, kHigh + 5, 0.5);
    self.rides = true;
    EXPECT_EQ(ai::nav_create_path(mind, self, env, {4, kHigh + 5, 0}, 0), nullptr);
    self.in_water = mind.nav.can_float = true;
    ai::Path* found = ai::nav_create_path(mind, self, env, {4, kHigh + 5, 0}, 0);
    EXPECT_NE(found, nullptr);
    sky.pool.drop(found);

    // setRequiredPathLength(48.0f): as many nodes as that length asks for, where the follow range is less.
    ai::nav_set_required_length(mind.nav, 48.0f, 16.0f);
    EXPECT_EQ(mind.nav.max_visited, 768);
    ai::nav_set_required_length(mind.nav, 48.0f, 64.0f);
    EXPECT_EQ(mind.nav.max_visited, 1024);
}

// Bee$1.tick: "if (!beePollinateGoal.isPollinating()) super.tick()" - the path it has is kept, and nobody is told of it.
TEST(Fly, ANavigationThatIsHeld) {
    Sky sky;
    ai::NavEnv env{sky.dim, sky.scratch, sky.pool, 100};
    const ai::Self self = parrot_at(0.5, kHigh, 0.5);
    ai::Mind mind;
    ai::nav_init(mind.nav, 16.0);
    mind.nav.kind = mobs::kNavBee;
    ASSERT_TRUE(ai::nav_move_to_entity(mind, self, env, {4, kHigh, 0}, 0, 1.0));
    ai::set_wanted_position(mind, 7.0, 8.0, 9.0, 0.35);  // where its goal has it hover
    mind.nav.held = true;
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 0u);
    EXPECT_EQ(mind.wanted[0], 7.0);
    mind.nav.held = false;
    ai::nav_tick(mind, self, env);
    EXPECT_EQ(mind.nav.path->next, 1u);
    EXPECT_EQ(mind.wanted[0], 1.5);
    ai::nav_stop(mind.nav, sky.pool);
}

// isStableDestination: the block itself has a whole top; a bee's: whatever is no air is under it.
TEST(Fly, WhereItMayStop) {
    Sky sky;
    const ai::Nav flies = nav_of(mobs::kNavFlying), bee = nav_of(mobs::kNavBee);
    sky.put(3, kHigh, 3, "minecraft:water");
    sky.put(5, kHigh, 5, "minecraft:scaffolding");
    EXPECT_TRUE(ai::nav_stable_destination(flies, sky.dim, {0, -61, 0}));
    EXPECT_FALSE(ai::nav_stable_destination(flies, sky.dim, {0, -60, 0}));
    EXPECT_FALSE(ai::nav_stable_destination(flies, sky.dim, {3, kHigh, 3}));
    EXPECT_TRUE(ai::nav_stable_destination(bee, sky.dim, {0, -60, 0}));
    EXPECT_FALSE(ai::nav_stable_destination(bee, sky.dim, {0, kHigh, 0}));
    EXPECT_TRUE(ai::nav_stable_destination(bee, sky.dim, {3, kHigh + 1, 3}));
    // Scaffolding is something to stand on to who is above it.
    EXPECT_TRUE(ai::nav_stable_destination(flies, sky.dim, {5, kHigh, 5}, kHigh + 1.0));
    EXPECT_FALSE(ai::nav_stable_destination(flies, sky.dim, {5, kHigh, 5}, kHigh + 0.5));
}

// HoverRandomPos: one to three cells over what is solid. AirAndWaterRandomPos: anywhere there is room, ahead of it.
TEST(Fly, ThePlacesItDraws) {
    Sky sky;
    const ai::Self self = parrot_at(0.5, -58.0, 0.5);
    const ai::Nav nav = nav_of(mobs::kNavFlying);
    Draws draws;
    const ai::PosAsk ask{sky.dim, self, nav, draws.random(), [](void*, proto::BlockPos) { return 0.0f; }, nullptr};
    u32 found = 0, seen = 0;
    for (u32 i = 0; i < 200; ++i) {
        double at[3];
        if (!ai::hover_random_pos(ask, 8, 7, 1.0, 0.0, 1.5707964f, 3, 1, at)) continue;
        ++found;
        // (The first free cell is -60: the place is as many over that.)
        const i32 y = static_cast<i32>(at[1]);
        EXPECT_GE(y, -59);
        EXPECT_LE(y, -57);
        seen |= 1u << (y + 59);
        EXPECT_GE(at[0], 0.0);  // a quarter turn to either side of east
    }
    EXPECT_GT(found, 100u);
    EXPECT_EQ(seen, 7u);
    found = 0;
    for (u32 i = 0; i < 200; ++i) {
        double at[3];
        if (!ai::air_and_water_random_pos(ask, 8, 4, -2, 1.0, 0.0, 1.5707963705062866, at)) continue;
        ++found;
        EXPECT_GE(at[1], -60.0);  // (out of the ground, where it was drawn in it)
        EXPECT_LE(at[1], -58.0 + 4.0 - 2.0);
        EXPECT_GE(at[0], 0.0);
    }
    EXPECT_GT(found, 150u);
}

// FlyingMoveControl.tick, of a bee's (20, true) and a parrot's (10, false).
TEST(Fly, TheControlGoesStraightUpAndDownToo) {
    constexpr mobs::FlyControl kBees{20, true}, kParrots{10, false};
    ai::Mind mind;
    ai::Self self = parrot_at(0.0, 0.0, 0.0);
    ai::set_wanted_position(mind, 3.0, -4.0, 0.0, 1.5);
    EXPECT_TRUE(ai::fly_control(mind, self, kBees, 0.6, false));  // no gravity from here on
    EXPECT_EQ(mind.move_op, ai::kMoveWait);
    EXPECT_EQ(self.yaw, 270.0f);  // a quarter turn at once: east, -90
    const float speed = static_cast<float>(1.5 * 0.6);
    EXPECT_EQ(mind.steer.speed, speed);
    EXPECT_EQ(mind.steer.zza, speed);
    EXPECT_EQ(mind.steer.yya, -speed);
    EXPECT_EQ(self.pitch, 20.0f);  // of the 53 down, as many as it turns
    // Up: rotlerp says 340 for -20, of which setXRot leaves 90 - until its look control has its turn.
    self.pitch = 0.0f;
    ai::set_wanted_position(mind, 3.0, 4.0, 0.0, 1.0);
    EXPECT_TRUE(ai::fly_control(mind, self, kBees, 0.6, true));
    EXPECT_EQ(mind.steer.yya, static_cast<float>(0.6));
    EXPECT_EQ(self.pitch, 90.0f);
    // On the ground by its other speed.
    self.on_ground = true;
    ai::set_wanted_position(mind, 3.0, 4.0, 0.0, 1.0);
    ai::fly_control(mind, self, kBees, 0.6, true);
    EXPECT_EQ(mind.steer.speed, 0.25f);

    // There: it stops, and is still held up. Then it wants nothing: a bee stays where it is, a parrot falls.
    for (const mobs::FlyControl& how : {kBees, kParrots}) {
        ai::set_wanted_position(mind, 0.0004, 0.0, 0.0, 1.0);
        EXPECT_TRUE(ai::fly_control(mind, self, how, 0.6, true));
        EXPECT_EQ(mind.steer.yya, 0.0f);
        EXPECT_EQ(mind.steer.zza, 0.0f);
        mind.steer.yya = mind.steer.zza = 1.0f;
        EXPECT_EQ(ai::fly_control(mind, self, how, 0.6, true), how.hovers);
        EXPECT_EQ(mind.steer.yya, 0.0f);
        EXPECT_EQ(mind.steer.zza, 0.0f);
    }
    // (One that hovers and never went anywhere has the gravity it had.)
    EXPECT_FALSE(ai::fly_control(mind, self, kBees, 0.6, false));
}

// LivingEntity.travelFlying: where it is steered at its speed, 0.91 of it left - and nothing pulls it down.
TEST(Fly, WhatTravelsFlyingDoesNotFall) {
    Sky sky;
    const phys::Kind allay = phys::living_kind(entity_type::kAllay);
    ASSERT_EQ(allay.air_travel, gp::kAirAtItsSpeed);
    phys::Motion m{{0.5, kHigh, 0.5}, {0, 0, 0}};
    phys::Body b;
    for (u32 i = 0; i < 20; ++i) tick(sky, allay, m, b);
    EXPECT_EQ(m.pos[1], static_cast<double>(kHigh));
    EXPECT_EQ(m.vel[1], 0.0);
    phys::Steer up;
    up.yya = up.speed = 0.1f;
    tick(sky, allay, m, b, up);
    const double step = static_cast<double>(0.1f) * static_cast<double>(0.1f);
    EXPECT_DOUBLE_EQ(m.pos[1], kHigh + step);
    EXPECT_EQ(m.vel[1], step * 0.9100000262260437);
    // A ghast's speed in the air is its own, whatever its mind walks at.
    const phys::Kind ghast = phys::living_kind(entity_type::kGhast);
    phys::Motion g{{0.5, kHigh, 0.5}, {0, 0, 0}};
    phys::Body gb;
    up.yya = 1.0f;
    tick(sky, ghast, g, gb, up);
    EXPECT_EQ(g.vel[1], static_cast<double>(0.02f) * 0.9100000262260437);
    // HappyGhast: FLYING_SPEED * 5 / 3.
    EXPECT_EQ(phys::living_kind(entity_type::kHappyGhast).air_speed, static_cast<float>(0.05) * 5.0f / 3.0f);
}

// omnidirectionalAirMover: the air holds a bee up as it does sideways. It falls like all others, unless it has no gravity - and
// how far is counted as of them (Entity.updateFallDistanceAndCheckFallDamage: that nothing comes of it is checkFallDamage's,
// which is empty).
TEST(Fly, ABeeFallsSlower) {
    Sky sky;
    const phys::Kind bee = phys::living_kind(entity_type::kBee), wither = phys::living_kind(entity_type::kWither);
    phys::Motion m{{0.5, kHigh, 0.5}, {0, 0, 0}}, w = m;
    phys::Body b, wb;
    tick(sky, bee, m, b), tick(sky, wither, w, wb);
    EXPECT_EQ(m.vel[1], -0.08 * static_cast<double>(0.91f));
    EXPECT_EQ(w.vel[1], -0.08 * static_cast<double>(0.98f));
    tick(sky, bee, m, b), tick(sky, wither, w, wb);
    EXPECT_EQ(b.fall_distance, kHigh - m.pos[1]);
    EXPECT_EQ(wb.fall_distance, kHigh - w.pos[1]);
    phys::Motion h{{0.5, kHigh, 0.5}, {0, 0, 0}};
    phys::Body hovers;
    hovers.no_gravity = true;
    for (u32 i = 0; i < 20; ++i) tick(sky, bee, h, hovers);
    EXPECT_EQ(h.pos[1], static_cast<double>(kHigh));
}

// Bat.tick: 0.6 of its velocity up and down behind every tick - and one that hangs is under the block over it, and still.
TEST(Fly, ABatHangs) {
    Sky sky;
    const phys::Kind bat = phys::living_kind(entity_type::kBat);
    phys::Motion m{{0.5, kHigh + 0.1, 0.5}, {0, 0.5, 0}};  // (two ticks up from there it is in the same block still)
    phys::Body b;
    tick(sky, bat, m, b);
    EXPECT_EQ(m.vel[1], (0.5 - 0.08) * static_cast<double>(0.98f) * 0.6);
    b.hangs = true;
    m.vel[0] = 0.4;
    tick(sky, bat, m, b);
    EXPECT_EQ(m.vel[0], 0.0);
    EXPECT_EQ(m.vel[1], 0.0);
    EXPECT_EQ(m.pos[1], static_cast<double>(kHigh) + 1.0 - static_cast<double>(bat.height));
}

// Vex.tick: "noPhysics = true; super.tick(); noPhysics = false".
TEST(Fly, AVexGoesThroughWalls) {
    Sky sky;
    for (i32 y = kHigh - 1; y <= kHigh + 2; ++y) sky.put(1, y, 0, "minecraft:stone");
    const phys::Kind vex = phys::living_kind(entity_type::kVex), zombie = phys::living_kind(entity_type::kZombie);
    phys::Motion m{{0.5, kHigh, 0.5}, {1.0, 0, 0}}, z = m;
    phys::Body b, zb;
    b.no_gravity = true;
    tick(sky, vex, m, b), tick(sky, zombie, z, zb);
    EXPECT_EQ(m.pos[0], 1.5);
    EXPECT_FALSE(b.no_physics);
    EXPECT_LT(z.pos[0], 0.8);
}

// WitherBoss.makeStuckInBlock does nothing.
TEST(Fly, NoWebHoldsAWither) {
    Sky sky;
    sky.put(0, kHigh, 0, "minecraft:cobweb");
    for (const u32 type : {entity_type::kWither, entity_type::kZombie}) {
        phys::Motion m{{0.5, kHigh, 0.5}, {0, 0, 0}};
        phys::Body b;
        tick(sky, phys::living_kind(type), m, b);
        EXPECT_EQ(b.stuck[0], type == entity_type::kWither ? 0.0 : 0.25) << type;
    }
}

// LivingEntity.onClimbable, which a bee has and a ghast has not: a ladder holds it.
TEST(Fly, WhoHoldsOnToALadder) {
    EXPECT_TRUE(phys::living_kind(entity_type::kBee).grips);
    EXPECT_FALSE(phys::living_kind(entity_type::kGhast).grips);
    EXPECT_FALSE(phys::living_kind(entity_type::kZombie).grips);  // (not ported of what walks)
    Sky sky;
    const phys::Kind bee = phys::living_kind(entity_type::kBee);
    phys::Motion m{{0.5, kHigh, 0.5}, {0, -1.0, 0}};
    phys::Body b;
    b.climbs = true;
    tick(sky, bee, m, b);
    EXPECT_DOUBLE_EQ(m.pos[1], kHigh - 0.15000000596046448);
}

// ...and asked again where the move has ended: "if ((horizontalCollision || jumping) && (onClimbable() || ...)) movement = new
// Vec3(movement.x, 0.2, movement.z)". Against a wall a bee goes up as long as it ends beside a vine; one that has come out of the
// topmost cell of it keeps what the move left it, and one that has come into the lowest is lifted at once.
TEST(Fly, AHoldIsLookedForWhereAMoveEnds) {
    Sky sky;
    for (i32 y = kHigh - 2; y <= kHigh + 4; ++y) sky.put(1, y, 0, "minecraft:stone");
    static constexpr i32 kTop = kHigh + 1;  // (the vine is in two cells)
    const phys::Kind bee = phys::living_kind(entity_type::kBee);
    struct Went {
        double up;
        bool holds;
    };
    const auto goes_up = [&](double y, bool held) {
        phys::Motion m{{1.0 - static_cast<double>(bee.width) / 2 - 0.01, y, 0.5}, {0.1, 0.1, 0}};
        phys::Body b;
        b.climbs = held, b.no_gravity = true;
        phys::World w{sky.dim, sky.bodies};
        w.climbs_at = [](void*, i32, i32 at, i32) { return at >= kHigh && at <= kTop; };
        phys::Steer still;
        EXPECT_EQ(phys::living_begin(w, bee, m, b), phys::Fate::kStays);
        phys::living_move(w, bee, m, b, still, 0.0f);
        EXPECT_TRUE(b.horizontal_collision) << y;
        return Went{m.vel[1], b.climbs};
    };
    // (0.91 of it is left up and down as sideways: omnidirectionalAirMover.)
    const double kept = 0.1 * static_cast<double>(0.91f), lifted = 0.2 * static_cast<double>(0.91f);
    const Went inside = goes_up(kTop - 0.5, true), out = goes_up(kTop + 0.95, true), in = goes_up(kHigh - 0.05, false);
    EXPECT_DOUBLE_EQ(inside.up, lifted);
    EXPECT_TRUE(inside.holds);
    EXPECT_DOUBLE_EQ(out.up, kept);
    EXPECT_FALSE(out.holds);
    EXPECT_DOUBLE_EQ(in.up, lifted);
    EXPECT_TRUE(in.holds);
}

// WitherBoss.aiStep before LivingEntity's.
TEST(Fly, AWitherRisesOverWhomItIsAfter) {
    float yaw = 12.0f;
    phys::Motion m{{0, 0, 0}, {0, -1.0, 0}};
    phys::wither_heads(m, yaw, nullptr, false);
    EXPECT_EQ(m.vel[1], -0.6);
    EXPECT_EQ(yaw, 12.0f);
    // Ten blocks east and as high: it comes up, goes there, and looks where it goes.
    const double east[3] = {10.0, 0.0, 0.0};
    phys::Motion after{{0, 0, 0}, {0, -1.0, 0}};
    phys::wither_heads(after, yaw, east, false);
    EXPECT_EQ(after.vel[0], 0.3);
    EXPECT_EQ(after.vel[1], 0.3);
    EXPECT_NEAR(yaw, -90.0f, 1e-3f);
    // Powered it comes no higher than the other is; within three blocks it goes nowhere.
    const double near[3] = {3.0, 0.0, 0.0};
    phys::Motion powered{{0, 0, 0}, {0, -1.0, 0}};
    phys::wither_heads(powered, yaw, near, true);
    EXPECT_EQ(powered.vel[0], 0.0);
    EXPECT_EQ(powered.vel[1], -0.6);
}

// gen::physics::kFlight says it of what flies, and nothing of anything else.
TEST(Fly, WhoFlies) {
    u32 flies = 0;
    for (u32 type = 0; type < entity_type::kCount; ++type) {
        const gp::Flight& f = gp::kFlight[type];
        flies += f.flies;
        if (f.flies) continue;
        EXPECT_EQ(f.travel, gp::kAirLiving) << type;
        EXPECT_FALSE(f.all_ways || f.grips || f.never_held || f.passes_walls || f.acts_first || f.never_pushed) << type;
        EXPECT_EQ(f.pushes, gp::kPushesEverybody) << type;
        EXPECT_EQ(f.liquid_jump, 0.0) << type;
        EXPECT_EQ(f.tick_keeps, 1.0) << type;
        EXPECT_EQ(f.flaps, type == entity_type::kChicken ? gp::kFlapsByWay : gp::kFlapsNever) << type;
    }
    EXPECT_EQ(flies, 9u);
}
