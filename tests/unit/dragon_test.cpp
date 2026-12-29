// SPDX-License-Identifier: GPL-3.0-or-later
// The dragon of the end, what of it is arithmetic: how it flies (src/phys/dragon.*) and the nodes it finds its way by
// (src/ai/dragon_nodes.*).
//
// tests/unit/data/dragon_flights.bin is what tools/vanilla/dragon_probe.py recorded on a vanilla 26.4 server (`compare.py
// dragon_probe -k flight --keep <dir>`, then `dragon_probe.py emit`): dragons that fly to a place nothing draws - one that dies,
// one that lands, one that hovers -, their state after every tick. Little-endian: u32 flights, then per flight
//   u8 length and that many bytes: its name; u8 its phase; u8 whether there is a wall of obsidian in its way, 6 x i32 where
//   u32 n, n x (f64 pos[3], f64 vel[3], f32 yRot)       the dragon as it was summoned, then after every tick
#include <gtest/gtest.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "ai/dragon_nodes.hpp"
#include "phys/dragon.hpp"
#include "proto/entity_codec.hpp"
#include "server/end/end.hpp"

namespace {

namespace phase = server::dragon_phase;

constexpr unsigned char kFlights[] = {
#embed "data/dragon_flights.bin"
};

struct State {
    double pos[3], vel[3];
    float yaw;
};
struct FlightRecord {
    std::string name;
    u8 phase;
    bool wall;
    i32 at[6];
    std::vector<State> states;
};

std::vector<FlightRecord> flights() {
    const unsigned char *p = kFlights, *const end = kFlights + sizeof kFlights;
    const auto get = [&]<class T>(T& v) {
        if (p + sizeof v > end) std::abort();
        std::memcpy(&v, p, sizeof v);
        p += sizeof v;
    };
    u32 count = 0;
    get(count);
    std::vector<FlightRecord> out(count);
    for (FlightRecord& f : out) {
        u8 length = 0, wall = 0;
        get(length);
        f.name.assign(reinterpret_cast<const char*>(p), length);
        p += length;
        get(f.phase), get(wall);
        f.wall = wall != 0;
        for (i32& v : f.at) get(v);
        u32 n = 0;
        get(n);
        f.states.resize(n);
        for (State& s : f.states) {
            for (double& v : s.pos) get(v);
            for (double& v : s.vel) get(v);
            get(s.yaw);
        }
    }
    return out;
}

// checkWalls, of what there is that a dragon does not take away (#dragon_immune): does the box of a part reach into a block of
// the wall in its way - or into the bedrock under the flat world, which one that lands from high up dives down to?
bool in_wall(const FlightRecord& f, const world::Aabb& box) {
    constexpr i32 kBedrock = -64;
    if (proto::floor_int(box.min[1]) <= kBedrock && proto::floor_int(box.max[1]) >= kBedrock) return true;
    bool in = f.wall;
    for (u32 a = 0; a < 3; ++a) in &= proto::floor_int(box.min[a]) <= f.at[a + 3] && proto::floor_int(box.max[a]) >= f.at[a];
    return in;
}

TEST(Dragon, FliesAsAVanillaServersDid) {
    const std::vector<FlightRecord> all = flights();
    ASSERT_GE(all.size(), 8u);
    usize ticks = 0;
    for (const FlightRecord& f : all) {
        SCOPED_TRACE(f.name);
        ASSERT_GE(f.states.size(), 10u);
        phys::Motion m;
        std::copy_n(f.states[0].pos, 3, m.pos);
        std::copy_n(f.states[0].vel, 3, m.vel);
        float yaw = f.states[0].yaw;
        phys::DragonBody d;
        // The middle of the flat world it was recorded in: the grass at (0, 0), whose top is -60. One that hovers has its own
        // place.
        double target[3] = {0.5, -60.0, 0.5};
        if (f.phase == phase::kHovering) std::copy_n(m.pos, 3, target);
        const bool sits = f.phase == phase::kHovering;
        for (usize i = 1; i < f.states.size(); ++i, ++ticks) {
            yaw = std::fmod(yaw, 360.0f), yaw = yaw >= 180.0f ? yaw - 360.0f : yaw < -180.0f ? yaw + 360.0f : yaw;
            d.history.record(m.pos[1], yaw);
            phys::dragon_fly(m, yaw, d, target,
                             f.phase == phase::kLanding ? 1.5f
                             : f.phase == phase::kDying ? 3.0f
                                                        : 1.0f,
                             f.phase == phase::kLanding ? phys::DragonTurn::kLanding : phys::DragonTurn::kFlying);
            phys::dragon_place_wings(m.pos, yaw, d);
            phys::dragon_place_rest(m.pos, yaw, d, sits);
            d.in_wall = in_wall(f, phys::dragon_part_box(d, 0)) || in_wall(f, phys::dragon_part_box(d, 1)) ||
                        in_wall(f, phys::dragon_part_box(d, 2));
            const State& s = f.states[i];
            for (u32 a = 0; a < 3; ++a) {
                ASSERT_EQ(m.pos[a], s.pos[a]) << "tick " << i << ", axis " << a;
                ASSERT_EQ(m.vel[a], s.vel[a]) << "tick " << i << ", axis " << a;
            }
            ASSERT_EQ(yaw, s.yaw) << "tick " << i;
        }
    }
    EXPECT_GT(ticks, 400u);
}

TEST(Dragon, RemembersSixtyFourTicksOfItsWay) {
    phys::FlightHistory h;
    EXPECT_EQ(h.get(5).y, 0.0);
    h.record(70.0, 10.0f);  // the first is written into all of them
    for (i32 i = 0; i < 64; ++i) EXPECT_EQ(h.get(i).y, 70.0);
    for (i32 i = 1; i <= 100; ++i) h.record(70.0 + i, 10.0f + static_cast<float>(i));
    for (i32 i = 0; i < 64; ++i) {
        EXPECT_EQ(h.get(i).y, 170.0 - i);
        EXPECT_EQ(h.get(i).yaw, 110.0f - static_cast<float>(i));
    }
    EXPECT_EQ(h.get(64).y, 170.0);
}

// Where its parts are of one that has flown level and straight, its nose to the north (yaw 0: the way it goes is -z).
TEST(Dragon, HasItsPartsAboutIt) {
    phys::DragonBody d;
    for (const double (&p)[3] : d.part) EXPECT_EQ(p[0] + p[1] + p[2], 0.0);
    d.history.record(64.0, 0.0f);
    const double pos[3] = {100.0, 64.0, -20.0};
    phys::dragon_place_wings(pos, 0.0f, d);
    phys::dragon_place_rest(pos, 0.0f, d, false);
    const double at[8][3] = {{100.0, 64.0, -26.5}, {100.0, 64.0, -25.5}, {100.0, 64.0, -20.5}, {100.0, 65.5, -16.5},
                             {100.0, 65.5, -14.5}, {100.0, 65.5, -12.5}, {104.5, 66.0, -20.0}, {95.5, 66.0, -20.0}};
    for (u32 part = 0; part < phys::kDragonParts; ++part)
        for (u32 a = 0; a < 3; ++a) EXPECT_DOUBLE_EQ(d.part[part][a], at[part][a]) << part << ", " << a;
    phys::dragon_place_rest(pos, 0.0f, d, true);  // one that sits has its head and its neck a block lower
    EXPECT_DOUBLE_EQ(d.part[0][1], 63.0);
    EXPECT_DOUBLE_EQ(d.part[1][1], 63.0);
    EXPECT_DOUBLE_EQ(d.part[3][1], 65.5);
    const world::Aabb body = phys::dragon_part_box(d, 2);
    EXPECT_DOUBLE_EQ(body.max[0] - body.min[0], 5.0);
    EXPECT_DOUBLE_EQ(body.max[1] - body.min[1], 3.0);
}

// ---- the nodes

ai::DragonNodes nodes_over(i32 ground) {
    ai::DragonNodes n;
    n.make([&](i32, i32) { return ground; });
    return n;
}

TEST(Dragon, HasTwentyFourNodesInThreeRings) {
    const ai::DragonNodes n = nodes_over(70);
    for (u32 i = 0; i < ai::kDragonNodes; ++i) {
        const double from_middle = std::hypot(n.at[i].x, n.at[i].z);
        EXPECT_NEAR(from_middle, i < 12 ? 60.0 : i < 20 ? 40.0 : 20.0, 1.5) << i;
        EXPECT_EQ(n.at[i].y, i >= 12 && i < 20 ? 85 : 75) << i;
    }
    for (const proto::BlockPos& p : nodes_over(0).at) EXPECT_EQ(p.y, 73);  // no lower than that, over the void
}

TEST(Dragon, FindsTheNearestNode) {
    const ai::DragonNodes n = nodes_over(70);
    for (u32 i = 0; i < ai::kDragonNodes; ++i) {
        EXPECT_EQ(n.closest(n.at[i].x + 1, n.at[i].y, n.at[i].z, true), i);
        // With no crystal left the outer twelve are nothing to it.
        if (const u32 inner = n.closest(n.at[i].x, n.at[i].y, n.at[i].z, false); i < 12)
            EXPECT_GE(inner, 12u) << i;
        else
            EXPECT_EQ(inner, i);
    }
    // What is a hundred blocks from all of them, or further, is by the first - of twenty-four, whichever it may go by.
    EXPECT_EQ(n.closest(5000, 80, 0, true), 0u);
    EXPECT_EQ(n.closest(INT32_MAX, INT32_MIN, 0, false), 0u);
}

TEST(Dragon, FindsItsWayFromNodeToNode) {
    const ai::DragonNodes n = nodes_over(70);
    ai::PathScratch scratch;
    std::vector<proto::BlockPos> path;
    const auto index = [&](const proto::BlockPos& p) {
        for (u32 i = 0; i < ai::kDragonNodes; ++i)
            if (n.at[i].x == p.x && n.at[i].y == p.y && n.at[i].z == p.z) return i;
        return ~0u;
    };
    const auto length = [&] {
        double sum = 0;
        for (usize i = 1; i < path.size(); ++i)
            sum += std::hypot(path[i].x - path[i - 1].x, path[i].y - path[i - 1].y, path[i].z - path[i - 1].z);
        return sum;
    };
    for (const bool towers : {true, false}) {
        for (u32 from = towers ? 0 : 12; from < ai::kDragonNodes; ++from) {
            for (u32 to = towers ? 0 : 12; to < ai::kDragonNodes; ++to) {
                ASSERT_TRUE(n.find_path(scratch, from, to, nullptr, towers, path));
                ASSERT_EQ(index(path.front()), from);
                ASSERT_EQ(index(path.back()), to);
                ASSERT_LE(path.size(), 9u);
                for (const proto::BlockPos& p : path) ASSERT_TRUE(towers || index(p) >= 12);
                // There and back is as far: the nodes that are next to each other are so both ways.
                const double there = length();
                ASSERT_TRUE(n.find_path(scratch, to, from, nullptr, towers, path));
                ASSERT_NEAR(length(), there, 1e-3);
            }
        }
    }
    // A last node behind the others: who it is after, or the middle.
    const proto::BlockPos egg{0, 64, 0};
    ASSERT_TRUE(n.find_path(scratch, 14, 14, &egg, false, path));
    ASSERT_EQ(path.size(), 2u);
    EXPECT_EQ(path[1].y, 64);
    // From the outer ring, where the towers are gone: in by one of the inner two, and no further along it.
    ASSERT_TRUE(n.find_path(scratch, 0, 20, nullptr, false, path));
    EXPECT_EQ(index(path.front()), 0u);
    for (usize i = 1; i < path.size(); ++i) EXPECT_GE(index(path[i]), 12u);
}

}  // namespace
