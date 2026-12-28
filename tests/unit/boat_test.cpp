// SPDX-License-Identifier: GPL-3.0-or-later
// How a boat goes that nobody rows (phys/boat.hpp): against what the physics probe recorded of a vanilla server's, bit for bit
// (tests/unit/data/physics_boats.bin: `physics_probe.py record <json> --only '^boat_'`, then `emit`), and by hand - what it is
// in, how smooth its ground is, how it comes out of the air into water, who is dry in it.
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <limits>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "entity/store.hpp"
#include "phys/boat.hpp"
#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"
#include "world/generator.hpp"

#include "recording.hpp"
#include "states.hpp"

#include PROTO_GEN_BLOCK_INFO_HPP

using namespace world;
using namespace recording;
using phys::BoatStatus;
using phys::BoatWay;

namespace {

constexpr unsigned char kBoatVectors[] = {
#embed "data/physics_boats.bin"
};

constexpr float kLevel = 0.8888889f;  // FlowingFluid.getOwnHeight of a source with nothing wet above it: 8 / 9.0f

// A flat world whose ground ends at y = -60, one chunk of it.
struct Pond {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    phys::Motion m{};
    phys::Body b;
    BoatWay way;

    Pond() { dim.ticking(0, 0); }
    void fill(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1, std::string_view block) {
        const BlockState s = state_of(block);
        for (i32 y = y0; y <= y1; ++y)
            for (i32 x = x0; x <= x1; ++x)
                for (i32 z = z0; z <= z1; ++z)
                    if (dim.block(x, y, z) != s) {
                        ASSERT_TRUE(dim.set_block(x, y, z, s)) << block;
                    }
        dim.update_light();
        dim.end_tick();
    }
    void put_boat(double x, double y, double z) { m = {{x, y, z}, {0, 0, 0}}, b = {}, way = {}; }
    phys::World world() { return {dim, scratch}; }
    BoatStatus status() {
        phys::World w = world();
        return way.status = phys::boat_status(w, m.pos, way);
    }
    phys::Fate tick() {
        phys::World w = world();
        return phys::boat_tick(w, m, b, way);
    }
    float friction() {
        phys::World w = world();
        return phys::boat_ground_friction(w, m.pos);
    }
};

// What is recorded of a boat, run as Game::tick_boat runs one with nobody near it: the tick of phys::boat_tick, the lily pads it
// is in that break (Game::entity_inside), what fire, lava and a cactus take of it (VehicleEntity.hurtServer: ten times the
// damage, and one less with every tick; more than forty, and it is broken), and the column of bubbles under it. `at_rest`: one
// whose tick changed nothing is not ticked again until a block is set beside it.
void replay_boats(const std::vector<Scenario>& scenarios, const Ticking& ticking, bool at_rest, std::vector<std::string>& diffs,
                  u64& rested) {
    FlatGenerator gen(-64, 24, FlatGenerator::default_layers(), 39);
    Dimension dim(proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression);
    phys::Scratch scratch;
    phys::World world{dim, scratch};
    diffs.assign(scenarios.size(), {});
    for (const Scenario& sc : scenarios)
        for (const BlockAtPos& b : sc.blocks) put(dim, b);
    for (usize si = 0; si < scenarios.size(); ++si) {  // (each alone in its plot: which is ticked first is nobody's concern)
        const Scenario& sc = scenarios[si];
        ASSERT_EQ(sc.entities.size(), 1u) << sc.name;
        const std::vector<State>& states = sc.entities[0].states;
        phys::Motion m;
        phys::Body b;
        BoatWay way;
        for (u32 a = 0; a < 3; ++a) m.pos[a] = states[0].pos[a], m.vel[a] = states[0].vel[a];
        b.no_gravity = sc.name.find("no_gravity") != std::string::npos;  // (NoGravity:1b in the summon)
        b.fire_ticks = states[0].fire;
        float damage = 0.0f;
        i32 bubble_time = 0;
        bool asleep = false;
        for (u32 t = 1; t < states.size(); ++t) {
            for (const Event& e : sc.events) {
                if (e.tick != t - 1) continue;
                put(dim, e.block);
                if (phys::block_in_reach(m, phys::kBoat.width, phys::kBoat.height, e.block.x, e.block.y, e.block.z))
                    asleep = false;
            }
            if (!ticking.at(m.pos[0], m.pos[2])) break;
            bool gone = false;
            if (asleep) {
                ++rested;
            } else {
                const phys::Motion before = m;
                const phys::Body body_before = b;
                const BoatWay way_before = way;
                if (damage > 0.0f) damage -= 1.0f;
                gone = phys::boat_tick(world, m, b, way) == phys::Fate::kGone;
                if (b.told) {
                    const Aabb in = entity_box(m.pos[0], m.pos[1], m.pos[2], phys::kBoat.width, phys::kBoat.height);
                    const i32 y = proto::floor_int(in.min[1]);
                    for (i32 x = proto::floor_int(in.min[0]); x <= proto::floor_int(in.max[0]); ++x)
                        for (i32 z = proto::floor_int(in.min[2]); z <= proto::floor_int(in.max[2]); ++z)
                            if (dim.block(x, y, z) == state_of("minecraft:lily_pad")) put(dim, {x, y, z, "minecraft:air"});
                }
                float hits = b.burned ? 1.0f : 0.0f;
                for (u32 i = 0; i < b.fire_hurts; ++i) hits += (b.soul_fire >> i & 1) ? 2.0f : 1.0f;
                hits += 4.0f * static_cast<float>(b.lava_hurts) + static_cast<float>(b.cacti);
                damage += 10.0f * hits;
                gone |= damage > 40.0f;
                const u8 over = b.over_bubbles;
                bubble_time = over == 0 ? 0 : (bubble_time == 0 ? 60 : bubble_time) - 1;
                if (over != 0 && bubble_time == 0) m.vel[1] = over == 2 ? m.vel[1] + -0.7 : 0.6;  // tickBubbleColumn
                b.burned = b.extinguished = b.ignited = b.stepped = false, b.melted = 0, b.told = 0;
                b.splashed = 0, b.splash_volume = 0, b.lava_hurts = 0, b.fire_hurts = 0, b.soul_fire = 0;
                b.hurts = 0, b.cacti = 0, b.over_bubbles = 0, b.freezes = 0;
                asleep = at_rest && !gone && damage == 0.0f && bubble_time == 0 && way.status == way_before.status &&
                         way_before.status == way_before.before && bits(way.last_yd) == bits(way_before.last_yd) &&
                         phys::same_state(before, body_before, m, b);
            }
            const State& want = states[t];
            char text[512];
            if (want.gone || gone) {
                if (want.gone != gone) {
                    std::snprintf(text, sizeof text, "tick %u: %s", t, gone ? "broken here only" : "vanilla's broke");
                    diffs[si] = text;
                }
                break;
            }
            bool same = b.on_ground == want.on_ground && same_double(b.fall_distance, want.fall) && b.fire_ticks == want.fire;
            for (u32 a = 0; a < 3; ++a) same = same && same_double(m.pos[a], want.pos[a]) && same_double(m.vel[a], want.vel[a]);
            if (same) continue;
            std::snprintf(text, sizeof text,
                          "tick %u (status %u, before %u):\n"
                          "      vanilla pos (%.17g, %.17g, %.17g) vel (%.17g, %.17g, %.17g) ground %d fall %.17g fire %d\n"
                          "      here    pos (%.17g, %.17g, %.17g) vel (%.17g, %.17g, %.17g) ground %d fall %.17g fire %d",
                          t, static_cast<u32>(way.status), static_cast<u32>(way.before), want.pos[0], want.pos[1], want.pos[2],
                          want.vel[0], want.vel[1], want.vel[2], want.on_ground, want.fall, want.fire, m.pos[0], m.pos[1],
                          m.pos[2], m.vel[0], m.vel[1], m.vel[2], b.on_ground, b.fall_distance, b.fire_ticks);
            diffs[si] = text;
            break;
        }
    }
}

void replay_recording(bool at_rest) {
    Ticking ticking;
    const std::vector<Scenario> scenarios = load_vectors(ticking, kBoatVectors);
    EXPECT_GT(scenarios.size(), 50u);
    std::vector<std::string> diffs;
    u64 rested = 0;
    replay_boats(scenarios, ticking, at_rest, diffs, rested);
    for (usize i = 0; i < scenarios.size(); ++i)
        if (!diffs[i].empty()) ADD_FAILURE() << scenarios[i].name << ": " << diffs[i];
    if (at_rest) {
        EXPECT_GT(rested, 100u) << "nothing came to rest: the test tests nothing";
    }
}

}  // namespace

TEST(Boat, ReplaysWhatAVanillaServerRecorded) { replay_recording(false); }
TEST(Boat, AtRestOrNotItComesOutTheSame) { replay_recording(true); }

TEST(Boat, IsInOrOnWhatIsAboutIt) {
    Pond p;
    p.fill(5, -60, 5, 11, -59, 11, "minecraft:water");
    // Over the water, over the ground, and on it: a source a boat's bottom is in is as high as it is, and nothing else counts.
    p.put_boat(8.5, -50.0, 8.5);
    EXPECT_EQ(p.status(), BoatStatus::kInAir);
    p.put_boat(8.5, -58.5, 8.5);
    EXPECT_EQ(p.status(), BoatStatus::kInWater);
    EXPECT_EQ(p.way.water_level, static_cast<double>(-59.0f + kLevel));
    // Its bottom above the water that is in the same cell: in the air, though it is known how high that stands.
    p.put_boat(8.5, -58.1, 8.5);
    EXPECT_EQ(p.status(), BoatStatus::kInAir);
    EXPECT_EQ(p.way.water_level, static_cast<double>(-59.0f + kLevel));
    // With its top in it, and that a thousandth of a block deep: under water, and the water is as high as the boat.
    p.put_boat(8.5, -60.0, 8.5);
    EXPECT_EQ(p.status(), BoatStatus::kUnderWater);
    EXPECT_EQ(p.way.water_level, -60.0 + static_cast<double>(phys::kBoat.height));
    EXPECT_TRUE(p.way.under_water());
    // One cell of what runs is enough: it is dragged along, and does not come up.
    p.fill(9, -60, 9, 9, -60, 9, "minecraft:water[level=1]");
    EXPECT_EQ(p.status(), BoatStatus::kUnderFlowingWater);
    EXPECT_TRUE(p.way.under_water());
    p.put_boat(2.5, -60.0, 2.5);
    EXPECT_EQ(p.status(), BoatStatus::kOnLand);
    EXPECT_EQ(p.way.land_friction, (0.6f + 0.6f + 0.6f + 0.6f + 0.6f + 0.6f + 0.6f + 0.6f + 0.6f) / 9.0f);
    EXPECT_FALSE(p.way.under_water());
    // Lava is no water: a boat lies in it as on land - or, with no ground under it, as in the air.
    p.fill(1, -60, 1, 4, -58, 4, "minecraft:lava");
    EXPECT_EQ(p.status(), BoatStatus::kOnLand);
    p.put_boat(3.0, -59.0, 3.0);
    EXPECT_EQ(p.status(), BoatStatus::kInAir);
    // A place that is none is asked about no cell.
    for (const double none : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -3.0e9}) {
        p.put_boat(none, -58.5, 8.5);
        EXPECT_EQ(p.status(), BoatStatus::kInAir) << none;
    }
}

TEST(Boat, ItsGroundIsAsSmoothAsWhatItLiesOnIsTogether) {
    // getGroundFriction: the mean over the blocks whose shape is under its floor - three by three, where it lies.
    Pond p;
    const float grass = 0.6f, ice = 0.98f;
    p.put_boat(8.5, -60.0, 8.5);
    p.fill(7, -61, 5, 7, -61, 11, "minecraft:ice");  // its west side
    EXPECT_NEAR(p.friction(), (3.0f * ice + 6.0f * grass) / 9.0f, 1.0e-6f);
    // What stands beside it is not under it; and a block it is not above is none.
    p.fill(10, -60, 8, 10, -60, 8, "minecraft:blue_ice");
    EXPECT_NEAR(p.friction(), (3.0f * ice + 6.0f * grass) / 9.0f, 1.0e-6f);
    // A carpet lies between: the ground under it is out of its reach.
    p.fill(5, -60, 5, 9, -60, 11, "minecraft:white_carpet");
    p.put_boat(8.5, -59.9375, 8.5);
    EXPECT_NEAR(p.friction(), grass, 1.0e-6f);
    // Lily pads do not count, and there is nothing else: no number, and the boat that lies on them is in the air.
    p.fill(5, -60, 5, 9, -60, 11, "minecraft:lily_pad");
    p.put_boat(8.5, -60.0 + 0.09375, 8.5);
    EXPECT_TRUE(std::isnan(p.friction()));
    EXPECT_EQ(p.status(), BoatStatus::kInAir);
    // Over nothing likewise.
    p.put_boat(8.5, -40.0, 8.5);
    EXPECT_TRUE(std::isnan(p.friction()));
}

TEST(Boat, ComesOutOfTheAirOntoTheWater) {
    Pond p;
    p.fill(5, -60, 5, 11, -58, 11, "minecraft:water");
    const float level = -58.0f + kLevel;
    // From two blocks up it falls into the water in one of the ticks that follow, and in the next it is put on top of it, with no
    // speed up or down. How high that is is looked for from the cell its top is in (getWaterLevelAbove), which is the one over
    // the water here: that has none in it, so its floor is what counts, a ninth of a block above the water.
    p.put_boat(8.5, -55.0, 8.5);
    p.m.vel[0] = 0.01;
    u32 ticks = 0;
    double lowest = 0.0;
    while (p.way.status != BoatStatus::kInWater && ticks < 40) {
        lowest = p.m.pos[1];
        ASSERT_EQ(p.tick(), phys::Fate::kStays);
        ++ticks;
    }
    ASSERT_LT(ticks, 40u) << "it never came to the water";
    EXPECT_LT(lowest, static_cast<double>(level)) << "it had not come down into the water before it was put on top of it";
    EXPECT_EQ(p.m.pos[1], static_cast<double>(-57.0f - phys::kBoat.height) + 0.101);
    EXPECT_EQ(p.m.vel[1], 0.0);
    EXPECT_EQ(p.way.last_yd, 0.0);
    EXPECT_GT(p.m.vel[0], 0.0) << "what takes it sideways is left alone in that tick";
    EXPECT_EQ(p.b.fall_distance, 0.0);
    // Then it finds its depth, 0.65 of its height, and a tick changes nothing of it any more - to the bit.
    u32 to_rest = 0;
    p.m.vel[0] = 0.0;
    for (; to_rest < 600; ++to_rest) {
        const phys::Motion before = p.m;
        ASSERT_EQ(p.tick(), phys::Fate::kStays);
        if (before.pos[1] == p.m.pos[1] && before.vel[1] == p.m.vel[1]) break;
    }
    EXPECT_LT(to_rest, 300u);
    EXPECT_NEAR(p.m.pos[1], static_cast<double>(level) - 0.65 * static_cast<double>(phys::kBoat.height), 1.0e-3);
    EXPECT_EQ(p.way.status, BoatStatus::kInWater);
}

TEST(Boat, StaysInTheWaterWhereThereIsNoRoomOnTopOfIt) {
    // "level().noCollision(this, getBoundingBox().move(0.0, targetY - getY(), 0.0))": a slab is where it would come to lie. It is
    // in the water all the same - and this tick does nothing else to its speed, not even its weight.
    for (const bool lid : {false, true}) {
        Pond p;
        p.fill(5, -60, 5, 11, -58, 11, "minecraft:water");
        if (lid) p.fill(8, -58, 8, 8, -58, 8, "minecraft:stone_slab[type=top,waterlogged=true]");
        p.put_boat(8.5, -58.2, 8.5);
        p.way.before = BoatStatus::kInAir, p.way.status = BoatStatus::kUnderWater;
        p.way.last_yd = p.m.vel[1] = -0.5;
        phys::World w = p.world();
        phys::boat_float(w, p.m, p.b, p.way);
        EXPECT_EQ(p.way.status, BoatStatus::kInWater);
        EXPECT_EQ(p.m.pos[1], lid ? -58.2 : static_cast<double>(-58.0f + kLevel - phys::kBoat.height) + 0.101);
        EXPECT_EQ(p.m.vel[1], lid ? -0.5 : 0.0);
        EXPECT_EQ(p.way.last_yd, lid ? -0.5 : 0.0);
    }
}

TEST(Boat, FindsTheWatersTopAsFarUpAsItFell) {
    // getWaterLevelAbove: from its top up by what it last fell - the first layer of cells that is not full is the top; and where
    // each is, a block above the last that was looked at.
    Pond p;
    p.fill(5, -60, 5, 11, -56, 11, "minecraft:water");
    p.put_boat(8.5, -58.0, 8.5);
    phys::World w = p.world();
    EXPECT_EQ(phys::boat_water_above(w, p.m.pos, 0.0), -56.0f);   // the cell of its top alone, y = -58: full
    EXPECT_EQ(phys::boat_water_above(w, p.m.pos, -0.6), -55.0f);  // ...and the next
    EXPECT_EQ(phys::boat_water_above(w, p.m.pos, -2.0), -56.0f + kLevel);
    EXPECT_EQ(phys::boat_water_above(w, p.m.pos, -100.0), -56.0f + kLevel);
    p.put_boat(8.5, -50.0, 8.5);
    EXPECT_EQ(phys::boat_water_above(w, p.m.pos, -3.0), -50.0f);  // no water at all: the floor of the first cell
}

TEST(Boat, AFallIsOverOnTheGroundAndInWaterAndHurtsNobody) {
    Pond p;
    p.fill(8, -60, 8, 8, -60, 8, "minecraft:water");
    phys::World w = p.world();
    p.put_boat(8.5, -58.5, 8.5);  // (over water as over anything else)
    phys::fell(w, phys::kBoat, p.m, p.b, -0.4);
    EXPECT_EQ(p.b.fall_distance, 0.4);
    phys::fell(w, phys::kBoat, p.m, p.b, 0.3);  // up is no fall
    EXPECT_EQ(p.b.fall_distance, 0.4);
    p.b.lava_height = 0.1;  // half of it, with what it falls in there
    phys::fell(w, phys::kBoat, p.m, p.b, -0.2);
    EXPECT_EQ(p.b.fall_distance, (0.4 + 0.2) * 0.5);
    p.b.lava_height = 0.0, p.b.touched_water = true;
    phys::fell(w, phys::kBoat, p.m, p.b, -0.4);
    EXPECT_EQ(p.b.fall_distance, 0.0);
    p.b.touched_water = false, p.b.fall_distance = 7.0, p.b.on_ground = true;
    phys::fell(w, phys::kBoat, p.m, p.b, 0.0);
    EXPECT_EQ(p.b.fall_distance, 0.0);
    EXPECT_FALSE(p.b.landed) << "it falls on no block: nothing is trampled, and nothing asks how far it fell";
}

TEST(Boat, ACobwebTakesItsSpeedAndItsFall) {
    // lastYd is what its speed is at the end of its way, and a cobweb has taken all of it.
    Pond p;
    for (const bool web : {false, true}) {
        p.put_boat(8.5, -50.0, 8.5);
        p.m.vel[1] = -0.3;
        p.way.status = p.way.before = BoatStatus::kInAir;
        if (web) p.b.stuck[0] = 0.25, p.b.stuck[1] = static_cast<double>(0.05f), p.b.stuck[2] = 0.25;
        ASSERT_EQ(p.tick(), phys::Fate::kStays);
        EXPECT_EQ(p.way.last_yd, web ? 0.0 : -0.3 + -0.04);
        EXPECT_EQ(p.m.vel[1], web ? 0.0 : -0.3 + -0.04);
    }
}

TEST(Boat, OverBubblesItIsToldAndInsideThemPushed) {
    for (const bool down : {false, true}) {
        Pond p;
        p.fill(5, -60, 5, 11, -58, 11, down ? "minecraft:bubble_column[drag=true]" : "minecraft:bubble_column[drag=false]");
        // Its floor in the topmost cell, air above that: nothing pushes it.
        p.put_boat(8.5, -57.5, 8.5);
        p.way.status = BoatStatus::kInWater;
        const double still = p.m.pos[1];
        ASSERT_EQ(p.tick(), phys::Fate::kStays);
        EXPECT_EQ(p.b.over_bubbles, down ? 2 : 1);
        Pond calm;
        calm.fill(5, -60, 5, 11, -58, 11, "minecraft:water");
        calm.put_boat(8.5, still, 8.5);
        calm.way.status = BoatStatus::kInWater;
        ASSERT_EQ(calm.tick(), phys::Fate::kStays);
        EXPECT_EQ(calm.b.over_bubbles, 0);
        EXPECT_EQ(p.m.vel[1], calm.m.vel[1]) << "it goes as on water that lies still";
        // A cell deeper it is inside the column, and that pushes it as it pushes anybody.
        p.put_boat(8.5, -59.9, 8.5);
        calm.put_boat(8.5, -59.9, 8.5);
        ASSERT_EQ(p.tick(), phys::Fate::kStays);
        ASSERT_EQ(calm.tick(), phys::Fate::kStays);
        EXPECT_EQ(p.b.over_bubbles, 0);
        if (down)
            EXPECT_LT(p.m.vel[1], calm.m.vel[1] - 0.05);
        else
            EXPECT_GT(p.m.vel[1], calm.m.vel[1] + 0.1);
    }
}

TEST(Boat, WhoSitsInItIsInNoWaterBelowItsRim) {
    // Entity.getFluidInteractionBox through AbstractBoat.modifyPassengerFluidInteractionBox: "boatBox.maxY < passengerBox.maxY ?
    // passengerBox.setMinY(max(boatBox.maxY, passengerBox.minY)) : null".
    Pond p;
    p.fill(5, -60, 5, 11, -58, 11, "minecraft:water");
    const auto wet = [&](double y, double from) {
        phys::World w = p.world();
        w.fluid_from = from;
        phys::Motion m{{8.5, y, 8.5}, {0, 0, 0}};
        phys::Body b;
        EXPECT_EQ(phys::shot_base_tick(w, phys::kTnt, m, b), phys::Fate::kStays);  // (0.98 high)
        return b.in_water;
    };
    const double anywhere = -std::numeric_limits<double>::infinity();
    EXPECT_TRUE(wet(-57.5, anywhere));
    EXPECT_FALSE(wet(-57.5, -57.0)) << "what of it is above -57 is in the air";
    EXPECT_TRUE(wet(-57.5, -57.4)) << "...and above -57.4 there is water still";
    EXPECT_FALSE(wet(-59.5, -58.0)) << "all of it is below the rim: null, and no water is looked for";
    EXPECT_TRUE(wet(-59.5, -59.0));
}

TEST(Boat, AShapeIsMetWhereItIs) {
    Pond p;
    const auto meets = [&](std::string_view block, double x0, double y0, double z0, double x1, double y1, double z1) {
        return block_meets(p.dim, state_of(block), 8, -60, 8, {{8 + x0, -60 + y0, 8 + z0}, {8 + x1, -60 + y1, 8 + z1}});
    };
    EXPECT_TRUE(meets("minecraft:stone", 0.2, 0.999, 0.2, 1.4, 1.0, 1.4));
    EXPECT_FALSE(meets("minecraft:stone", 0.2, 1.0, 0.2, 1.4, 1.001, 1.4)) << "it only touches";
    EXPECT_FALSE(meets("minecraft:stone", 1.0, 0.2, 0.2, 1.4, 0.4, 1.4));
    EXPECT_TRUE(meets("minecraft:stone_slab[type=bottom]", 0.2, 0.4, 0.2, 0.4, 0.6, 0.4));
    EXPECT_FALSE(meets("minecraft:stone_slab[type=bottom]", 0.2, 0.5, 0.2, 0.4, 0.6, 0.4));
    // A stair: its lower half everywhere, its upper half to the east.
    EXPECT_FALSE(meets("minecraft:oak_stairs[facing=east]", 0.1, 0.6, 0.1, 0.4, 0.9, 0.9));
    EXPECT_TRUE(meets("minecraft:oak_stairs[facing=east]", 0.1, 0.6, 0.1, 0.6, 0.9, 0.9));
    // A fence reaches half a block over its cell; water and air have no shape.
    EXPECT_TRUE(meets("minecraft:oak_fence", 0.0, 1.4, 0.0, 1.0, 1.6, 1.0));
    EXPECT_FALSE(meets("minecraft:oak_fence", 0.0, 1.4, 0.0, 0.3, 1.6, 0.3));
    EXPECT_FALSE(meets("minecraft:water", 0.0, 0.0, 0.0, 1.0, 1.0, 1.0));
    EXPECT_FALSE(meets("minecraft:air", 0.0, 0.0, 0.0, 1.0, 1.0, 1.0));
}

TEST(Boat, APaddleIsHeardAsItGoesUnder) {
    // tick: "paddlePositions[i] % (Math.PI * 2) <= PADDLE_SOUND_TIME && (paddlePositions[i] + PADDLE_SPEED) % (Math.PI * 2) >=
    // PADDLE_SOUND_TIME": once a turn, of sixteen ticks - but that the second tick of the first turn begins at that very place,
    // to the bit, and is heard as well.
    std::vector<u32> heard;
    float position = 0.0f;
    for (u32 t = 0; t < 80; ++t) {
        if (phys::paddle_is_heard(position)) heard.push_back(t);
        position = position + phys::kPaddleSpeed;
    }
    EXPECT_EQ(heard, (std::vector<u32>{1, 2, 17, 33, 50, 66}));
}

TEST(Boat, ARiderLooksNoFurtherAsideThanItCan) {
    EXPECT_EQ(phys::boat_clamp_rider(90.0f, 0.0f), 90.0f);
    EXPECT_EQ(phys::boat_clamp_rider(130.0f, 0.0f), 105.0f);
    EXPECT_EQ(phys::boat_clamp_rider(-130.0f, 0.0f), -105.0f);
    EXPECT_EQ(phys::boat_clamp_rider(200.0f, 0.0f), 255.0f);  // (-105, a turn further: nobody spins about)
    EXPECT_EQ(phys::boat_clamp_rider(350.0f, 10.0f), 350.0f);
    EXPECT_EQ(phys::clamp_head_to_body(50.0f, 0.0f, 75.0f), 50.0f);
    EXPECT_EQ(phys::clamp_head_to_body(100.0f, 0.0f, 75.0f), 75.0f);
    EXPECT_EQ(phys::clamp_head_to_body(-100.0f, 0.0f, 75.0f), -75.0f);
    EXPECT_EQ(phys::clamp_head_to_body(100.0f, 90.0f, 0.0f), 90.0f);
}

TEST(Boat, EveryBoatItemHasABoatOfItsName) {
    // What BoatItem.entityType is told by here (server/entities/boats.cpp, boat_of; gamedata/items.json has it, item by item).
    std::set<std::string_view> boats;
    for (u32 type = 0; type < entity_type::kCount; ++type)
        if (entity::is_boat(type)) boats.insert(entity_type::kNames[type]);
    EXPECT_EQ(boats.size(), 22u);
    std::set<std::string_view> items;
    for (u32 item = 0; item < item_count(); ++item)
        if (item_info(item).kind == proto::gen::item_kind::kBoat) items.insert(item_name(item));
    EXPECT_EQ(items, boats);
}
