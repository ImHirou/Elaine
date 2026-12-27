// SPDX-License-Identifier: GPL-3.0-or-later
// What a client says of its place, held against the way the server goes there for itself (phys::player_moved, steered_goes:
// ServerGamePacketListenerImpl.handleMovePlayer, handleMoveVehicle), with no game.
//
// Two sides of it. Nobody honest is ever put back: a client that goes by the same physics as the server's - the walk of a player,
// phys::living_move with its keys, which recordings of a vanilla server hold (walk_test.cpp) - is led over, under, into and past
// a block of every shape there is, and what it says of its place is told the server as LocalPlayer.sendPosition tells it, a tick
// at a time or five at once. And who says what cannot be is: each condition of the check, from both its sides, by numbers
// worked out from the jar's expressions.
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"
#include "world/generator.hpp"

#include "states.hpp"

#include PROTO_GEN_PHYSICS_HPP
#include PROTO_GEN_STATIC_IDS_HPP

using namespace world;
namespace gp = proto::gen::physics;

namespace {

constexpr double kGround = -60.0;  // the top of a flat world's grass

struct Place {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    std::vector<Aabb> walls;  // the boxes of who stands about and is a wall himself (World::walls_in)

    Place() {
        for (i32 x = -1; x <= 1; ++x)
            for (i32 z = -1; z <= 1; ++z) dim.ticking(x, z);
    }
    void put(i32 x, i32 y, i32 z, BlockState s) { dim.set_block(x, static_cast<i32>(kGround) + y, z, s); }
    void put(i32 x, i32 y, i32 z, const char* s) { put(x, y, z, state_of(s)); }
    phys::World around() {
        phys::World w{dim, scratch};
        if (walls.empty()) return w;
        w.level = this;
        w.walls_in = [](void* of, const Aabb& area, u32, std::vector<Aabb>& out) {
            for (const Aabb& wall : static_cast<const Place*>(of)->walls)
                if (intersects(inflated(area, 1.0e-7, 1.0e-7, 1.0e-7), wall)) out.push_back(wall);
        };
        return w;
    }
};

// The player as the server has it: what its packets do to it, and the tick of its own behind them.
struct Told {
    phys::Kind kind = [] {
        phys::Kind k = phys::living_kind(0.6f, 1.8f, 0.6f, 0.08);
        phys::resize(k, 0.6f, 1.8f, 1.62f);
        k.player = k.steps = true;
        return k;
    }();
    phys::Motion m{};
    phys::Body b;
    phys::OwnWay own;
    phys::Movement legs[phys::kPlayerLegs];
    u32 count = 0;
    double known[3] = {0, 0, 0};
    float yaw = 0;
    bool excused = false;

    void put(double x, double y, double z) {
        m = {{x, y, z}, {0, 0, 0}};
        b = {}, own = {};
        count = 0;
    }
    // Its client says that it is there: whether that is wrong, and whether it is put back.
    phys::Checked says(Place& p, double x, double y, double z, bool on_ground) {
        const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};
        m.pos[0] = x, m.pos[1] = y, m.pos[2] = z;
        phys::Movement leg{};
        phys::Checked check;
        check.excused = excused;
        phys::World w = p.around();
        phys::player_moved(w, kind, m, b, own, from, on_ground, yaw, leg, check);
        b.heard = 0, b.landed = false, b.splashed = 0, b.fall_over = 0, b.happened = 0, b.needs_sync = b.sync_position = false;
        if (check.put_back) {
            for (u32 a = 0; a < 3; ++a) m.pos[a] = from[a];
            count = 0;
            return check;
        }
        for (u32 a = 0; a < 3; ++a) known[a] = m.pos[a] - from[a];
        if (count < phys::kPlayerLegs) legs[count++] = leg;
        return check;
    }
    phys::Checked goes(Place& p, double dx, double dy, double dz, bool on_ground) {
        return says(p, m.pos[0] + dx, m.pos[1] + dy, m.pos[2] + dz, on_ground);
    }
    void tick(Place& p) {
        phys::World w = p.around();
        phys::player_tick(w, kind, m, b, own, legs, count, known, yaw, 0.0f);
        b.heard = 0, b.splashed = 0, b.fall_over = 0, b.happened = 0, b.needs_sync = b.sync_position = false;
        count = 0;
    }
    // Where it has stood for a while.
    void stands(Place& p, double x, double y, double z) {
        put(x, y, z);
        for (int i = 0; i < 3; ++i) says(p, x, y, z, true), tick(p);
    }
};

// ...and as its client has it: moved by its keys (LivingEntity.aiStep, travel), and saying where that took it.
struct Client {
    phys::Kind kind = [] {
        phys::Kind k = phys::living_kind(0.6f, 1.8f, 0.6f, 0.08);
        phys::resize(k, 0.6f, 1.8f, 1.62f);
        return k;
    }();
    phys::Motion m{};
    phys::Body b;
    phys::Steer keys;
    float yaw = 0;
    double said[3] = {0, 0, 0};
    bool said_ground = false;
    u32 reminder = 0;  // positionReminder

    void put(double x, double y, double z) {
        m = {{x, y, z}, {0, 0, 0}};
        b = {};
        said[0] = x, said[1] = y, said[2] = z;
    }
    void walks(bool sprints, bool sneaks, bool jumps) {
        kind.sprints = sprints;
        kind.carefully = kind.backs_off = sneaks;
        if (sneaks) phys::resize(kind, 0.6f, 1.5f, 1.27f);
        keys.jumping = jumps;
        keys.zza = 0.98f * (sneaks ? 0.3f : 1.0f);
        keys.speed = sprints ? 0.13f : 0.1f;
    }
    void tick(Place& p) {
        {
            phys::World w = p.around();
            phys::living_begin(w, kind, m, b);
        }
        phys::World w = p.around();
        phys::living_move(w, kind, m, b, keys, yaw);
        b.heard = 0, b.splashed = 0, b.fall_over = 0, b.happened = 0, b.needs_sync = b.sync_position = b.landed = false;
    }
    // LocalPlayer.sendPosition: false, nothing to say.
    bool tells(Told& t, Place& p, phys::Checked& check) {
        const double d[3] = {m.pos[0] - said[0], m.pos[1] - said[1], m.pos[2] - said[2]};
        ++reminder;
        const bool move = d[0] * d[0] + d[1] * d[1] + d[2] * d[2] > 2.0e-4 * 2.0e-4 || reminder >= 20;
        if (!move && said_ground == b.on_ground) return false;
        t.yaw = yaw;
        check = move ? t.says(p, m.pos[0], m.pos[1], m.pos[2], b.on_ground)
                     : t.says(p, t.m.pos[0], t.m.pos[1], t.m.pos[2], b.on_ground);
        if (move) {
            reminder = 0;
            for (u32 a = 0; a < 3; ++a) said[a] = m.pos[a];
        }
        said_ground = b.on_ground;
        return true;
    }
};

// A state of every shape that stops a body, and of each way there is for one to be slowed, thrown up or held by it.
std::vector<BlockState> every_shape() {
    std::map<std::pair<u32, u32>, BlockState> seen;
    for (u32 s = 1; s < std::size(gp::kState); ++s) {
        const u32 p = gp::kState[s];
        const gp::Material& of = gp::kMaterials[p >> gp::kMaterialShift];
        if (of.flags & gp::kMovingShape) continue;  // (a piston's, a shulker box's: whoever keeps the block entity says)
        if ((p & gp::kShapeMask) == gp::kShapeNone && of.inside == 0) continue;
        // (One that is dry, where there is one: who swims is not stopped by a step.)
        BlockState& of_these = seen[{static_cast<u32>(state::collision_of(static_cast<BlockState>(s))), p}];
        if (of_these == kAir || (fluid_of(of_these) && !fluid_of(static_cast<BlockState>(s))))
            of_these = static_cast<BlockState>(s);
    }
    std::vector<BlockState> all;
    for (const auto& [key, s] : seen) all.push_back(s);
    return all;
}

std::string name_of(BlockState s) {
    const u32 block = block_of(s);
    std::string out{block_name(block)};
    const u32 at = s - block_info(block).first_state;
    for (u32 i = 0; i < block_property_count(block); ++i) {
        const BlockProperty p = block_property(block, i);
        out += (i ? "," : "[") + std::string(p.name) + "=" + std::string(p.values[at / p.stride % p.values.size()]);
    }
    return block_property_count(block) ? out + "]" : out;
}

struct Way {
    const char* name;
    double x, y, z;
    float yaw;
    bool sprints, sneaks, jumps;
};
// By what stands at (0..1, 0..1) and its like beside it: head on, askew, along its side, off its corner, from above.
constexpr Way kWays[] = {
    {"walks at it", 0.5, 0.0, -2.0, 0.0f, false, false, false},
    {"runs at it askew", -1.6, 0.0, -1.9, -37.0f, true, false, false},
    {"runs and jumps", 0.31, 0.0, -3.1, 3.0f, true, false, true},
    {"jumps along its side", -0.29, 0.0, -2.2, -11.0f, true, false, true},
    {"walks past its corner", 2.3, 0.0, -1.2, 61.0f, false, false, false},
    {"sneaks over it", 0.62, 1.6, 0.4, 24.0f, false, true, false},
    {"falls on it, running", 0.2, 5.3, -1.0, -8.0f, true, false, false},
    {"stands in it and gets out", 0.55, 0.0, 0.52, 100.0f, false, false, true},
};

struct Shapes : testing::TestWithParam<u32> {};

}  // namespace

// (Cut in eight, for the shards: docs/testing.md.)
TEST_P(Shapes, NobodyWhoGoesByTheRulesIsPutBack) {
    const std::vector<BlockState> all = every_shape();
    ASSERT_GT(all.size(), 300u);
    u32 packets = 0;
    for (usize i = GetParam(); i < all.size(); i += 8) {
        Place p;
        // One, one beside it a step further, one on top of a block: a way over it leads down, up and along.
        p.put(0, 0, 0, all[i]);
        p.put(1, 0, 1, all[i]);
        p.put(-1, 0, 2, "minecraft:stone");
        p.put(-1, 1, 2, all[i]);
        p.put(2, 1, 0, all[i]);
        for (const Way& way : kWays) {
            for (const u32 at_once : {1u, 5u}) {  // (packets that the server reads in one tick)
                Client c;
                Told t;
                c.walks(way.sprints, way.sneaks, way.jumps);
                t.kind.sprints = way.sprints, t.kind.carefully = way.sneaks;
                if (way.sneaks) phys::resize(t.kind, 0.6f, 1.5f, 1.27f);
                c.yaw = way.yaw;
                c.put(way.x, kGround + way.y, way.z);
                t.put(way.x, kGround + way.y, way.z);
                for (u32 tick = 1; tick <= 40; ++tick) {
                    c.tick(p);
                    phys::Checked check;
                    if (c.tells(t, p, check)) ++packets;
                    ASSERT_FALSE(check.put_back)
                        << name_of(all[i]) << ": who " << way.name << " is put back in tick " << tick << ", " << at_once
                        << " at once, at " << c.m.pos[0] << " " << c.m.pos[1] << " " << c.m.pos[2];
                    EXPECT_FALSE(check.wrong)
                        << name_of(all[i]) << ": who " << way.name << ", tick " << tick << ", " << at_once << " at once";
                    if (tick % at_once == 0) t.tick(p);
                }
            }
        }
    }
    EXPECT_GT(packets, 10000u);  // (they did go somewhere)
}
namespace {

// Player.updatePlayerPose, of one on foot, by what fits: how high it is from now on.
template <class Fits>
float height_of(float now, bool sneaks, Fits&& fits) {
    if (!fits(0.6f)) return now;  // nowhere to be: the pose stays
    const float wants = sneaks ? 1.5f : 1.8f;
    return fits(wants) ? wants : fits(1.5f) ? 1.5f : 0.6f;
}
void take_height(phys::Kind& k, float height) {
    phys::resize(k, 0.6f, height, height == 1.8f ? 1.62f : height == 1.5f ? 1.27f : 0.4f);  // (Avatar.POSES)
}
// The server's (Game::update_pose: phys::fits), at the end of its tick. (Of the blocks alone the client's is the same question.)
float room(Place& p, const phys::Kind& k, const phys::Motion& m, const phys::Body& b, float now, bool sneaks) {
    phys::World w = p.around();
    return height_of(now, sneaks, [&](float height) { return phys::fits(w, k, m, b, height); });
}

const char* const kTip = "minecraft:pointed_dripstone[vertical_direction=down,thickness=tip]";

}  // namespace

// Player.canPlayerFitWithinBlocksAndEntitiesWhen asks Level.noCollision, for itself: every shape as it is where it is, to who
// asks.
TEST(Moves, WhatThereIsRoomForIsTheLevelsToSay) {
    const auto at = [](Place& p, double y, bool sneaks = false, double z = 0.5) {
        Told t;
        t.kind.carefully = sneaks;
        return room(p, t.kind, {{0.5, kGround + y, z}, {0, 0, 0}}, t.b, 1.8f, sneaks);
    };
    {
        Place p;  // scaffolds are nothing to who is in them, with the feet on the ground as on a rung
        for (i32 y = 0; y < 4; ++y) p.put(0, y, 0, "minecraft:scaffolding[distance=0,bottom=false]");
        for (const double y : {0.0, 0.3, 1.0, 1.9}) EXPECT_EQ(at(p, y), 1.8f) << y;
        EXPECT_EQ(at(p, 1.0, true), 1.5f);
    }
    {
        Place p;  // a stalactite's tip: as far down as it reaches, and only where it hangs
        p.put(0, 1, 0, kTip);
        EXPECT_EQ(at(p, 0.0), 0.6f);
        EXPECT_EQ(at(p, 0.0, false, 1.5), 1.8f);
        p.put(0, 1, 0, "minecraft:stone_slab[type=top]");  // half a block over the first: who crouches has room
        EXPECT_EQ(at(p, 0.0), 1.5f);
    }
    {
        Place p;  // what a piston moves, and the lid of a shulker box: where the block entity has it
        p.put(0, 1, 0, "minecraft:moving_piston");
        static double down;
        down = 0.0;
        p.dim.set_moving_shapes(
            [](const void*, i32 x, i32 y, i32 z, BlockState, double out[][6]) {
                const double lo[3] = {static_cast<double>(x), static_cast<double>(y) + 0.9 - down, static_cast<double>(z)};
                for (u32 a = 0; a < 3; ++a) out[0][a] = lo[a], out[0][3 + a] = lo[a] + 1.0;
                return 1;
            },
            nullptr);
        EXPECT_EQ(at(p, 0.0), 1.8f);
        down = 0.3;
        EXPECT_EQ(at(p, 0.0), 1.5f);
        down = 0.6;
        EXPECT_EQ(at(p, 0.0), 0.6f);
        p.put(0, 1, 0, "minecraft:shulker_box");
        EXPECT_EQ(at(p, 0.0), 0.6f);
    }
    Place p;  // ...and who is a wall himself, and the border
    p.walls.push_back({{0.0, kGround + 1.0, 0.0}, {1.0, kGround + 2.0, 1.0}});
    EXPECT_EQ(at(p, 0.0), 0.6f);
    p.walls.clear();
    p.dim.border().set_size(2.0);
    EXPECT_EQ(at(p, 0.0), 1.8f);  // (it is within: the wall stands at 1)
}

// A client changes its pose with its tick, the server with the one behind it (Player.updatePlayerPose), and both by what fits:
// who goes where it is low - under a roof of every shape there is, crawling, crouching where it may, upright again between - is
// believed.
TEST_P(Shapes, NobodyWhoStoopsIsPutBack) {
    std::vector<BlockState> all = every_shape();
    all.push_back(state_of(kTip));  // (one of the many that have the same number for "moved in its block")
    u32 low = 0;
    for (usize i = GetParam(); i < all.size(); i += 8) {
        Place p;
        for (i32 z = -3; z <= 9; ++z) {
            p.put(-1, 0, z, "minecraft:stone"), p.put(1, 0, z, "minecraft:stone");
            p.put(-1, 1, z, "minecraft:stone"), p.put(1, 1, z, "minecraft:stone");
            if (z % 5 != 2 && z % 5 != -3) p.put(0, 1, z, z % 3 ? all[i] : state_of("minecraft:stone"));
            if (z % 4 == 0) p.put(0, 0, z, all[i]);
        }
        for (const bool sneaks : {false, true}) {
            for (const bool jumps : {false, true}) {
                Client c;
                Told t;
                c.walks(false, sneaks, jumps);
                t.kind.carefully = sneaks;
                c.put(0.5, kGround, -3.0 + (i % 7) * 0.31), t.put(c.m.pos[0], c.m.pos[1], c.m.pos[2]);
                float height = room(p, c.kind, c.m, c.b, 0.6f, sneaks), told = height;
                take_height(c.kind, height), take_height(t.kind, told);
                c.yaw = sneaks ? 4.0f : -3.0f;
                for (u32 tick = 1; tick <= 120; ++tick) {
                    c.tick(p);
                    height = room(p, c.kind, c.m, c.b, height, sneaks);
                    take_height(c.kind, height);
                    low += height < 1.5f;
                    phys::Checked check;
                    c.tells(t, p, check);
                    ASSERT_FALSE(check.put_back)
                        << name_of(all[i]) << ": put back in tick " << tick << (sneaks ? ", sneaking" : "")
                        << (jumps ? ", jumping" : "") << ", " << height << " high (" << told << " to the server) at "
                        << c.m.pos[0] << " " << c.m.pos[1] << " " << c.m.pos[2];
                    t.tick(p);
                    told = room(p, t.kind, t.m, t.b, told, sneaks);
                    take_height(t.kind, told);
                    EXPECT_EQ(told, height) << name_of(all[i]) << ", tick " << tick;
                }
            }
        }
    }
    EXPECT_GT(low, 500u);
}
namespace {

// What comes up under somebody: a shulker box's lid, a piston's head - as the server has it, or a client some ticks behind.
struct Rises {
    const bool lid;
    Place p;
    float progress = 0;

    explicit Rises(bool is_lid) : lid(is_lid) {
        p.put(0, 0, 0, lid ? "minecraft:shulker_box" : "minecraft:piston[extended=false,facing=up]");
        p.dim.set_moving_shapes(
            [](const void* self, i32, i32, i32, BlockState, double out[][6]) {
                const Rises& r = *static_cast<const Rises*>(self);
                const double up = static_cast<double>(r.progress);
                const double box[6] = {0.0, kGround + (r.lid ? 0.0 : up), 0.0, 1.0, kGround + 1.0 + (r.lid ? 0.5 * up : up), 1.0};
                for (u32 a = 0; a < 6; ++a) out[0][a] = box[a];
                return 1;
            },
            this);
    }
    void begins() {
        if (!lid) p.put(0, 0, 0, "minecraft:piston[extended=true,facing=up]"), p.put(0, 1, 0, "minecraft:moving_piston");
    }
    // ShulkerBoxBlockEntity.moveCollidedEntities, PistonMovingBlockEntity's: how far it takes who stands at `y`.
    double tick(double y) {
        if (progress >= 1.0f) return 0;
        const float was = progress;
        progress = std::min(progress + (lid ? 0.1f : 0.5f), 1.0f);
        const double by = static_cast<double>(progress - was), top = kGround + 1.0 + static_cast<double>(progress);
        progress = was;  // (it goes on when it has pushed)
        return lid ? by + 0.01 : top > y ? std::min(top - y, by) + 0.01 : 0.0;
    }
    void goes_on() { progress = std::min(progress + (lid ? 0.1f : 0.5f), 1.0f); }
};

// Who is told, and where, that it is not where it says: in which tick of the server's.
std::string put_back_on(bool lid, int behind) {
    Rises server(lid), client(lid);
    Told t;
    Client c;
    t.stands(server.p, 0.5, kGround + 1.0, 0.5);
    c.walks(false, false, false);
    c.keys.zza = 0;
    c.put(0.5, kGround + 1.0, 0.5);
    for (int i = 0; i < 3; ++i) c.tick(client.p);
    server.begins();
    std::string out;
    std::optional<std::array<double, 3>> said;  // (what is on its way: LocalPlayer.sendPosition)
    bool stands = true;
    for (int tick = 0; tick < 14; ++tick) {
        bool back = false;
        if (said) {  // what came since the tick before
            back = t.says(server.p, (*said)[0], (*said)[1], (*said)[2], stands).put_back;
            if (back) t.own.on_ground = t.own.stands = false;  // (...and it has answered)
        }
        t.tick(server.p);
        const double at[3] = {t.m.pos[0], t.m.pos[1], t.m.pos[2]};
        if (const double up = server.tick(at[1]); up > 0) {  // Game::move_entity
            phys::Body b = t.b;
            b.on_ground = t.own.on_ground;
            phys::World w = server.p.around();
            phys::move(w, t.kind, t.m, b, 0, up, 0);
            t.own.on_ground = b.on_ground, t.own.stands = false, t.b.vertical_collision_below = b.vertical_collision_below;
        }
        server.goes_on();
        if (back) {
            char line[32];
            std::snprintf(line, sizeof line, "%d:%.4f ", tick, at[1] - kGround);
            out += line;
            c.put(at[0], at[1], at[2]);
        }
        if (tick < behind) continue;
        if (tick == behind) client.begins();
        c.tick(client.p);
        said.reset();
        if (std::fabs(c.m.pos[1] - c.said[1]) > 2.0e-4)
            said = {c.m.pos[0], c.m.pos[1], c.m.pos[2]}, c.said[1] = c.m.pos[1];
        else if (stands != c.b.on_ground)
            said = {t.m.pos[0], t.m.pos[1], t.m.pos[2]};
        stands = c.b.on_ground;
        if (const double up = client.tick(c.m.pos[1]); up > 0) {
            phys::World w = client.p.around();
            phys::move(w, c.kind, c.m, c.b, 0, up, 0);
        }
        client.goes_on();
    }
    return out;
}

}  // namespace

// Who stands on what comes up is lifted by the server and by its own client, some ticks apart, and says what the client makes of
// it: a vanilla server puts it back all the same, wherever the way it says ends in what has come up further here by then. As
// often as here, and to the same places: recorded there (record_steps/moves.py, "moves_lifted").
TEST(Moves, WhoIsLiftedIsPutBackAsOftenAsByVanilla) {
    const char* const lid[] = {"2:1.2200 5:1.3616 8:1.5032 ", "3:1.3300 7:1.4264 10:1.5680 ", "4:1.4400 8:1.5364 12:1.5227 ",
                               "5:1.5500 9:1.6464 ", "6:1.6600 11:1.5258 "};
    for (int behind = 0; behind < 5; ++behind) {
        EXPECT_EQ(put_back_on(true, behind), lid[behind]) << behind;
        EXPECT_EQ(put_back_on(false, behind), std::to_string(behind + 2) + ":2.0100 ") << behind;
    }
}

INSTANTIATE_TEST_SUITE_P(Moves, Shapes, testing::Range(0u, 8u));

namespace {

// Two blocks of stone, one on the other, in the way of who goes east from (1.5, 0.5): a player is stopped with its middle at
// 2 - 0.3f.
constexpr double kStopped = 2.0 - 0.30000001192092896;
struct Wall : Place {
    Told t;
    Wall() {
        put(2, 0, 0, "minecraft:stone");
        put(2, 1, 0, "minecraft:stone");
        t.stands(*this, 1.5, kGround, 0.5);
    }
    phys::Checked to(double x, bool on_ground = true) { return t.says(*this, x, kGround, 0.5, on_ground); }
};
// What comes of it: is it said to have moved wrongly, is it put back?
const char* verdict(const phys::Checked& c) {
    return c.wrong ? c.put_back ? "wrong, and back" : "wrong" : c.put_back ? "back" : "taken";
}
#define TAKEN(says) EXPECT_STREQ(verdict(says), "taken")
#define ONLY_BACK(says) EXPECT_STREQ(verdict(says), "back")
#define WRONG_AND_BACK(says) EXPECT_STREQ(verdict(says), "wrong, and back")
#define WRONG_AND_TAKEN(says) EXPECT_STREQ(verdict(says), "wrong")

}  // namespace

TEST(Moves, WhoGoesThroughAWallIsPutBack) {
    Wall w;
    TAKEN(w.to(kStopped));
    WRONG_AND_BACK(w.to(3.5));  // out on the other side
    EXPECT_EQ(w.t.m.pos[0], kStopped);
    EXPECT_TRUE(w.t.m.vel[0] == 0 && w.t.m.vel[1] == 0 && w.t.m.vel[2] == 0);
    WRONG_AND_BACK(w.to(2.5));
    // "movedDist > 0.0625": a quarter of a block beside where it was stopped is not wrong yet - and it is in the wall all the
    // same.
    ONLY_BACK(w.to(kStopped + 0.25));
    WRONG_AND_BACK(w.to(kStopped + 0.2500001));
    ONLY_BACK(w.to(kStopped + 0.001));
    TAKEN(w.to(kStopped + 0.000009));  // "newAABB.deflate(1.0E-5F)"
    TAKEN(w.to(1.0));
}

TEST(Moves, NobodySaysOfACreativePlayerThatItMovedWrongly) {
    Wall w;
    w.t.excused = true;  // (isCreative, and isInPostImpulseGraceTime)
    TAKEN(w.to(3.5));
    TAKEN(w.to(1.5));
    ONLY_BACK(w.to(2.5));  // ...but in a wall it is not either
}

TEST(Moves, HowHighItGotIsNotAsked) {
    Place p;
    p.put(0, 2, 0, "minecraft:stone");  // two tenths over its head
    Told t;
    t.stands(p, 0.5, kGround, 0.5);
    ONLY_BACK(t.goes(p, 0, 0.5, 0, false));  // its head is in it
    // "if (yDist > -0.5 || yDist < 0.5) yDist = 0.0": through the ceiling, and out above it.
    TAKEN(t.goes(p, 0, 3.0, 0, false));
    EXPECT_EQ(t.m.pos[1], kGround + 3.0);
    TAKEN(t.goes(p, 0, -3.0, 0, false));
    ONLY_BACK(t.goes(p, 0, -0.4, 0, true));  // into the ground
    EXPECT_TRUE(t.own.on_ground);            // ("setOnGroundWithMovement(verticalCollisionBelow)": what stopped it is under it)
}

TEST(Moves, WhoIsInSomethingAlreadyGetsOutAsItLikes) {
    Wall w;
    w.put(1, 0, 0, "minecraft:stone");  // set where it stands, or a door that was shut
    w.put(1, 1, 0, "minecraft:stone");
    TAKEN(w.to(1.4));           // within it
    TAKEN(w.to(0.5));           // out of it: what one is in stops nobody
    WRONG_AND_BACK(w.to(1.5));  // ...and not in again
    w.t.put(1.5, kGround, 0.5);
    WRONG_AND_BACK(w.to(2.5));  // the next one it was not in
    w.t.put(1.5, kGround, 0.5);
    // Through that, and out: "fail && level.noCollision(player, oldAABB)", and it was in something.
    WRONG_AND_TAKEN(w.to(3.5));
}

TEST(Moves, WhoSneaksGoesOverNoEdge) {
    Place p;
    for (i32 y = 0; y < 3; ++y) p.put(0, y, 0, "minecraft:stone");
    Told t;
    t.kind.carefully = true;
    t.stands(p, 0.5, kGround + 3.0, 0.5);
    TAKEN(t.goes(p, 0.75, 0, 0, true));  // as far as it still stands on it
    WRONG_AND_BACK(t.goes(p, 0.5, 0, 0, true));
    TAKEN(t.goes(p, 0.1, 0, 0, true));  // ...a tenth over it is none of the server's business
    // As far as a packet goes at all: what is taken off is looked for no longer than until it is wrongly, along either axis or
    // both.
    for (const auto& [x, z] : {std::pair{9.0, 0.0}, {0.0, -9.0}, {6.0, 6.0}, {-40.0, 13.0}, {3.0e6, 0.5}}) {
        t.stands(p, 0.5, kGround + 3.0, 0.5);
        WRONG_AND_BACK(t.goes(p, x, 0, z, true));
        t.excused = true;
        TAKEN(t.goes(p, x, 0, z, false));
        t.excused = false;
    }
    t.stands(p, 0.5, kGround + 3.0, 0.5);
    TAKEN(t.goes(p, 0.98, 0, 0, true));  // four twentieths are taken off: 0.2 beside
    t.stands(p, 0.5, kGround + 3.0, 0.5);
    WRONG_AND_BACK(t.goes(p, 1.09, 0, 0, true));  // six
    t.kind.carefully = false;
    t.stands(p, 0.5, kGround + 3.0, 0.5);
    TAKEN(t.goes(p, 1.25, 0, 0, false));
}

TEST(Moves, WhatHeldItHoldsTheWayItSays) {
    Place p;
    Told t;
    t.stands(p, 0.5, kGround, 0.5);
    const auto held = [&] { t.b.stuck[0] = t.b.stuck[2] = 0.25, t.b.stuck[1] = static_cast<double>(0.05f); };  // a cobweb
    held();
    TAKEN(t.goes(p, 0.33, 0, 0, true));  // three quarters of it are 0.2475
    EXPECT_EQ(t.b.stuck[0], 0.0);        // ...and it lets go
    held();
    WRONG_AND_BACK(t.goes(p, 0.34, 0, 0, true));
    TAKEN(t.goes(p, 0.34, 0, 0, true));
}

TEST(Moves, AFallIsOverWhereItIsPutBack) {
    for (const bool stands : {true, false}) {
        Wall w;
        w.t.put(1.5, kGround, 0.5);
        w.t.b.fall_distance = 7.5;
        const double from[3] = {1.5, kGround, 0.5};
        w.t.m.pos[0] = 3.5;
        phys::Movement leg{};
        phys::Checked check;
        phys::World world = w.around();
        phys::player_moved(world, w.t.kind, w.t.m, w.t.b, w.t.own, from, stands, 0.0f, leg, check);
        WRONG_AND_BACK(check);
        // "doCheckFallDamage(getX() - startX, getY() - startY, getZ() - startZ, isOnGround)": if its client says that it is down.
        EXPECT_EQ(w.t.b.landed, stands);
        EXPECT_EQ(w.t.b.landed_distance, stands ? 7.5 : 0.0);
        EXPECT_EQ(w.t.b.fall_distance, stands ? 0.0 : 7.5);
    }
}

TEST(Moves, AJumpIsOneThoughItIsPutBack) {
    Wall w;
    ASSERT_TRUE(w.t.own.on_ground);
    const double from[3] = {1.5, kGround, 0.5};
    w.t.m.pos[0] = 3.5, w.t.m.pos[1] += 0.4;
    phys::Movement leg{};
    phys::Checked check;
    phys::World world = w.around();
    EXPECT_TRUE(phys::player_moved(world, w.t.kind, w.t.m, w.t.b, w.t.own, from, false, 0.0f, leg, check));
    WRONG_AND_BACK(check);
    EXPECT_EQ(w.t.m.vel[1], 0.0);     // "teleport(...)": Vec3.ZERO
    EXPECT_FALSE(w.t.own.on_ground);  // ("movedVertically", and nothing stopped it on its way up)
    EXPECT_EQ(leg.to[0], kStopped);   // as far as it got
    EXPECT_EQ(leg.to[1], w.t.m.pos[1]);
}

TEST(Moves, WhoIsAWallIsInTheWay) {
    Place p;
    p.walls.push_back({{2.0, kGround, 0.0}, {3.0, kGround + 1.0, 1.0}});  // a shulker
    Told t;
    t.stands(p, 1.5, kGround, 0.5);
    WRONG_AND_BACK(t.says(p, 4.5, kGround, 0.5, true));
    ONLY_BACK(t.says(p, kStopped + 0.1, kGround, 0.5, true));
    TAKEN(t.says(p, 2.1, kGround + 1.0, 0.5, true));  // onto it
    p.walls[0].max[1] += 0.3;                         // it opens
    TAKEN(t.says(p, 2.2, kGround + 1.0, 0.5, true));
    p.walls[0] = {{2.0, kGround, -0.5}, {3.375, kGround + 0.5625, 0.875}};  // a boat is no higher than a step
    t.stands(p, 1.5, kGround, 0.5);
    TAKEN(t.says(p, 4.5, kGround, 0.5, true));
}

TEST(Moves, TheWorldBorderIsInTheWayAndNoMore) {
    Place p;
    p.dim.border().set_size(4.0);  // to 2 either way
    Told t;
    t.stands(p, 1.5, kGround, 0.5);
    WRONG_AND_BACK(t.says(p, 2.5, kGround, 0.5, true));
    // A little is not wrong, and Level.getPreMoveCollisions knows no border.
    TAKEN(t.says(p, kStopped + 0.2, kGround, 0.5, true));
    t.stands(p, 1.5, kGround, 0.5);
    t.excused = true;
    TAKEN(t.says(p, 2.5, kGround, 0.5, true));
}

TEST(Moves, ALongWayIsLookedAtAxisByAxisAndALongerOneNotAtAll) {
    Place p;
    for (i32 c = 2; c < 9; ++c) p.dim.ticking(c, 0);
    p.put(60, 0, 0, "minecraft:stone");
    Told t;
    t.stands(p, 0.5, kGround, 0.5);
    WRONG_AND_BACK(t.goes(p, 100, 0, 0, true));
    TAKEN(t.goes(p, 100, 1.5, 0, true));  // (up first, and over it)
    t.stands(p, 0.5, kGround, 0.5);
    WRONG_AND_BACK(t.goes(p, 70, 0, 3, true));  // (x is the longer: along that first)
    TAKEN(t.goes(p, 59, 0, 60, true));          // (...and z here)
    t.stands(p, 0.5, kGround, 0.5);
    // Further than any packet is believed to go (kFarthestSquared: 231 blocks) nobody asks what lies between - but where it ends.
    TAKEN(t.goes(p, 2.0e7, 0, 0, true));
    TAKEN(t.goes(p, -2.0e7, 0, 0, true));
    TAKEN(t.goes(p, 0, 0, 3.0e6, true));
    ONLY_BACK(t.says(p, 0.5, kGround - 1.0, 0.5, true));
}

// "CollisionContext.withPosition(source, oldPos.y)" is one of a placement, to which neither has a shape: who goes down into
// powder snow in leather boots, or through a scaffold, is stopped by its own body here, and believed.
TEST(Moves, SnowAndScaffoldsPutNobodyBack) {
    for (const char* block : {"minecraft:powder_snow", "minecraft:scaffolding[distance=0,bottom=false]"}) {
        Place p;
        p.put(0, 0, 0, block);
        Told t;
        t.put(0.5, kGround + 1.0, 0.5);
        t.b.leather_boots = true;
        TAKEN(t.goes(p, 0, -0.4, 0, true));
        EXPECT_TRUE(t.b.vertical_collision_below) << block;  // (it was something to stand on)
    }
    Place p;
    p.put(0, 0, 0, "minecraft:oak_slab[type=bottom]");
    Told t;
    t.put(0.5, kGround + 0.5, 0.5);
    ONLY_BACK(t.goes(p, 0, -0.4, 0, true));
}

// A piston's head and its base, a shulker box and its lid: one shape, of which it was in a part (PistonMovingBlockEntity.
// getCollisionShape: "Shapes.or(...)").
TEST(Moves, WhoWasInAPartOfAShapeMayBeInAnother) {
    Place p;
    p.put(1, 0, 0, "minecraft:shulker_box");
    p.dim.set_moving_shapes(
        [](const void*, i32 x, i32 y, i32 z, BlockState, double out[][6]) {
            const double at[3] = {static_cast<double>(x), static_cast<double>(y), static_cast<double>(z)};
            for (u32 a = 0; a < 3; ++a) {
                out[0][a] = at[a], out[0][3 + a] = at[a] + (a == 0 ? 0.25 : 1.0);
                out[1][a] = at[a] + (a == 0 ? 0.75 : 0.0), out[1][3 + a] = at[a] + 1.0;
            }
            return 2;
        },
        nullptr);
    Told t;
    t.put(0.8, kGround, 0.5);  // in the first of the two
    TAKEN(t.says(p, 0.9, kGround, 0.5, true));
    TAKEN(t.says(p, 1.44, kGround, 0.5, true));  // in none (1.14 to 1.74 is: 0.25 of it) - in the first still
    TAKEN(t.says(p, 1.6, kGround, 0.5, true));   // in the second alone, by a way that is none of its own
    t.put(0.5, kGround, 0.5);
    ONLY_BACK(t.says(p, 0.8, kGround, 0.5, true));
}

// Whatever is claimed among rubble: that nothing is asked where nothing stands about the way, and one look does for the rest,
// says what the long way round says - vanilla's collision written out (world::slow), and every block about either box by itself.
TEST(Moves, OneLookSaysWhatTheLongWayRoundDoes) {
    std::vector<BlockState> all = every_shape();
    // (Shapes that hang on who asks, and what holds a body for its next way, are the tests' above.)
    std::erase_if(all, [](BlockState s) {
        const gp::Material& of = gp::kMaterials[gp::kState[s] >> gp::kMaterialShift];
        return (gp::kState[s] & gp::kShapeMask) == gp::kShapeNone || (of.flags & gp::kAskedShape);
    });
    u64 state = 0x9E3779B97F4A7C15ull;
    const auto draw = [&] {
        state ^= state << 13, state ^= state >> 7, state ^= state << 17;
        return static_cast<double>(state >> 11) * 0x1p-53;
    };
    const auto pick = [&](usize n) { return static_cast<usize>(draw() * static_cast<double>(n)); };
    u32 wrong = 0, back = 0, taken = 0;
    for (u32 round = 0; round < 40; ++round) {
        Place p;
        for (u32 n = 0; n < 16; ++n)
            p.put(static_cast<i32>(pick(5)) - 2, static_cast<i32>(pick(3)), static_cast<i32>(pick(5)) - 2, all[pick(all.size())]);
        if (round % 5 == 0) p.dim.border().set_size(4.0);
        for (u32 n = 0; n < 200; ++n) {
            Told t;
            const double from[3] = {draw() * 5 - 2, kGround + draw() * (n % 3), draw() * 5 - 2};
            const double reach = n % 4 ? 0.7 : 4.0;
            const double d[3] = {(draw() - 0.5) * reach, n % 2 ? 0.0 : (draw() - 0.5) * reach, (draw() - 0.5) * reach};
            t.put(from[0], from[1], from[2]);
            t.own.on_ground = n % 5 != 0;
            const Aabb old = entity_box(from[0], from[1], from[2], 0.6f, 1.8f);
            const double to[3] = {from[0] + d[0], from[1] + d[1], from[2] + d[2]};
            const double way[3] = {to[0] - from[0], to[1] - from[1], to[2] - from[2]};
            double got[3];
            slow::collide(p.dim, old, way, 0.6f, t.own.on_ground, got, {}, from);
            const double x = to[0] - (from[0] + got[0]), z = to[2] - (from[2] + got[2]);
            const bool is_wrong = x * x + z * z > 0.0625;
            const auto less = [](const Aabb& b) {
                return inflated(b, -9.999999747378752e-6, -9.999999747378752e-6, -9.999999747378752e-6);
            };
            const Aabb was = less(old), is = less(entity_box(to[0], to[1], to[2], 0.6f, 1.8f));
            bool anew = false;
            for (i32 by = -61; by <= -57; ++by) {
                const i32 r = by == -61 ? 6 : 2;  // (the ground, and what stands on it)
                for (i32 bx = -r; bx <= r; ++bx)
                    for (i32 bz = -r; bz <= r; ++bz) {
                        const BlockState s = p.dim.block(bx, by, bz);
                        anew |= s != kAir && block_meets(p.dim, s, bx, by, bz, is) && !block_meets(p.dim, s, bx, by, bz, was);
                    }
            }
            const double stood[2] = {from[0] + got[0], from[2] + got[2]};
            const bool free = slow::no_collision(p.dim, old) && !border_meets(p.dim.border(), stood[0], stood[1], old);
            const bool grounded = t.own.on_ground;
            const phys::Checked check = t.says(p, to[0], to[1], to[2], grounded);
            EXPECT_EQ(check.wrong, is_wrong) << round << " " << n;
            EXPECT_EQ(check.put_back, (is_wrong && free) || anew) << round << " " << n;
            wrong += check.wrong, back += check.put_back, taken += !check.put_back;
        }
    }
    EXPECT_TRUE(wrong > 300 && back > 600 && taken > 600) << wrong << " " << back << " " << taken;
}

TEST(Moves, WhatIsSteeredIsHeldToTheSame) {
    Place p;
    p.put(2, 0, 0, "minecraft:stone");
    p.put(8, 0, 0, "minecraft:stone");
    phys::Kind boat = phys::kBoat;
    boat.steered = true;
    const double stopped = 2.0 - static_cast<double>(1.375f / 2.0f);
    const auto goes = [&](double from, double to, double up = 0.0) {
        phys::Motion now{{from, kGround, 0.5}, {0, 0, 0}};
        phys::Body b;
        b.on_ground = true;
        const double good[3] = {from, kGround, 0.5}, there[3] = {to, kGround + up, 0.5};
        phys::Checked check;
        phys::World w = p.around();
        phys::steered_goes(w, boat, now, b, good, there, check);
        return check;
    };
    TAKEN(goes(0.5, stopped));
    ONLY_BACK(goes(0.5, stopped + 0.25));
    WRONG_AND_BACK(goes(0.5, stopped + 0.26));
    WRONG_AND_BACK(goes(0.5, 4.5));
    TAKEN(goes(0.5, 0.9));
    TAKEN(goes(2.0, 2.1));             // (in it already)
    TAKEN(goes(2.0, 5.5));             // ...and out
    WRONG_AND_TAKEN(goes(2.0, 10.0));  // ...through the next
    ONLY_BACK(goes(0.5, 0.5, -0.5));
    // From where its client's word last had it, which is not where it is: the way is the difference, from here.
    phys::Motion now{{0.5, kGround, 0.5}, {0, 0, 0}};
    phys::Body b;
    const double good[3] = {0.0, kGround, 0.5}, there[3] = {0.4, kGround, 0.5};
    phys::Checked check;
    phys::World w = p.around();
    phys::steered_goes(w, boat, now, b, good, there, check);
    WRONG_AND_BACK(check);  // half a block beside it
}

TEST(Moves, WhoHasNothingAboutItHangsInTheAir) {
    Place p;
    p.put(1, 2, 0, "minecraft:short_grass");
    phys::World w = p.around();
    const phys::Kind player = phys::living_kind(0.6f, 1.8f, 0.6f, 0.08);
    const auto hangs = [&](double x, double y, double z) {
        const double at[3] = {x, kGround + y, z};
        return phys::nothing_around(w, player, at);
    };
    EXPECT_TRUE(hangs(-1.5, 3.0, 0.5));
    // "inflate(0.0625).expandTowards(0.0, -0.55, 0.0)"
    EXPECT_FALSE(hangs(-1.5, 0.6124, 0.5));
    EXPECT_TRUE(hangs(-1.5, 0.6126, 0.5));
    EXPECT_FALSE(hangs(1.0 - 0.3 - 0.06, 2.5, 0.5));  // (any block that is not air: grass holds nobody)
    EXPECT_TRUE(hangs(1.0 - 0.3 - 0.063, 2.5, 0.5));
    // Half of it is where no chunk is loaded: nobody knows, and it does not. (A chunk that ticks has two rings of others about
    // it.)
    i32 last = -1;
    while (p.dim.find(last - 1, 0)) --last;
    EXPECT_FALSE(hangs(last * 16 + 0.25, 3.0, 0.5));
    EXPECT_TRUE(hangs(last * 16 + 0.4, 3.0, 0.5));
}

TEST(Moves, HowLongOneMayHangGoesByItsWeight) {
    EXPECT_EQ(phys::most_ticks_aloft(0.08), 80);  // "Mth.ceil(80.0 * Math.max(0.08 / gravity, 1.0))"
    EXPECT_EQ(phys::most_ticks_aloft(0.16), 80);
    EXPECT_EQ(phys::most_ticks_aloft(0.04), 160);  // a boat
    EXPECT_EQ(phys::most_ticks_aloft(0.03), 214);
    EXPECT_EQ(phys::most_ticks_aloft(1.0e-5), 640000);
    for (const double none : {0.0, 9.0e-6, -1.0, std::nan("")}) EXPECT_EQ(phys::most_ticks_aloft(none), 2147483647) << none;
}
