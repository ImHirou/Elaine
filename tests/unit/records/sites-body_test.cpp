// SPDX-License-Identifier: GPL-3.0-or-later
// What a player is in the middle of (server/records/deeds.hpp): how a hit is counted, what of it a death ends, what of it its
// file keeps, and how the physics says that a fall is over (phys::Body::fall_over). Who is told what of it, the scenarios ask.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <utility>
#include <vector>

#include "phys/physics.hpp"
#include "proto/frame.hpp"
#include "server/records/deeds.hpp"
#include "server/save/player_data.hpp"
#include "world/block.hpp"
#include "world/dimension.hpp"

#include "../states.hpp"

using namespace world;
using server::Deeds;
using server::PlayerData;

// Math.round(float): the whole number nearest, of two that are as near the greater - and what no int holds is the last one.
TEST(Deeds, AHitCountsInTenthsAsJavaRounds) {
    EXPECT_EQ(server::tenths(1.0f), 10);
    EXPECT_EQ(server::tenths(0.25f), 3);
    EXPECT_EQ(server::tenths(-0.25f), -2);
    EXPECT_EQ(server::tenths(0.04f), 0);
    EXPECT_EQ(server::tenths(0.05f), 1);  // 0.05f * 10.0f is a half
    EXPECT_EQ(server::tenths(6.65f), 67);
    EXPECT_EQ(server::tenths(0.0f), 0);
    EXPECT_EQ(server::tenths(3.4e37f), std::numeric_limits<i32>::max());
    EXPECT_EQ(server::tenths(std::numeric_limits<float>::infinity()), std::numeric_limits<i32>::max());
}

// ServerPlayer.restoreFrom: enteredNetherPosition, currentExplosionImpactPos and its cause, and nothing else of it.
TEST(Deeds, ADeathEndsWhatItWasDoing) {
    Deeds d;
    for (Deeds::Place* p : {&d.falls_from, &d.levitates_from, &d.rides_from, &d.left_for_nether, &d.thrown_at}) p->put(1, 2, 3);
    d.thrown_by = 7;
    d.next_life();
    EXPECT_FALSE(d.falls_from.set || d.levitates_from.set || d.rides_from.set);
    EXPECT_TRUE(d.left_for_nether.set && d.thrown_at.set);
    EXPECT_EQ(d.thrown_by, 7u);
}

namespace {

std::vector<u8> written(const PlayerData& d) {
    base::ByteBuf out;
    write_player(out, d);
    return {out.data, out.data + out.len};
}

}  // namespace

// Near the end of a player's file: a byte of which places there are, each as three doubles, and the ticks of grace. (Behind them
// stand four bytes more: that it has no tags, no post effects, no icon of its own on a locator bar and has died nowhere.)
TEST(Deeds, ItsFileKeepsThreePlaces) {
    constexpr usize kBehind = 4;
    PlayerData d, back;
    const std::vector<u8> none = written(d);
    ASSERT_GE(none.size(), kBehind + 2);
    EXPECT_EQ(none[none.size() - kBehind - 2], 0);
    EXPECT_EQ(none[none.size() - kBehind - 1], 0);

    d.thrown_at.put(1.0, 64.0, -2.0), d.impulse_grace = 40;
    std::vector<u8> file = written(d);
    ASSERT_EQ(file.size(), none.size() + 24);
    const usize bits = file.size() - kBehind - 26;
    EXPECT_EQ(file[bits], 2);
    const u8 one[8] = {0x3F, 0xF0, 0, 0, 0, 0, 0, 0};
    for (usize i = 0; i < 8; ++i) EXPECT_EQ(file[bits + 1 + i], one[i]) << i;
    EXPECT_EQ(file[file.size() - kBehind - 1], 40);
    ASSERT_TRUE(read_player(file, back));
    EXPECT_TRUE(back.thrown_at.set && !back.left_for_nether.set && !back.impulse.set);
    EXPECT_EQ(back.thrown_at.at[2], -2.0);
    EXPECT_EQ(back.impulse_grace, 40);

    const auto refused = [&](usize at, std::vector<u8> bytes) {
        std::vector<u8> wrong = file;
        for (usize i = 0; i < bytes.size(); ++i) wrong[at + i] = bytes[i];
        return !read_player(wrong, back);
    };
    EXPECT_TRUE(refused(bits, {2 | 8})) << "a place nobody knows";
    EXPECT_TRUE(refused(bits, {2 | 1})) << "one more than there is";
    EXPECT_TRUE(refused(bits, {0})) << "one fewer";
    EXPECT_TRUE(refused(bits + 1, {0x7F, 0xF8})) << "a place that is no number";
    EXPECT_TRUE(refused(bits + 1, {0x7F, 0xF0})) << "an endless one";
    EXPECT_TRUE(refused(bits + 9, {0x43})) << "higher than anybody comes";
    EXPECT_FALSE(refused(bits + 25, {0xFF}));
    file.pop_back();
    EXPECT_FALSE(read_player(file, back)) << "cut short";
}

namespace {

// A player over the flat world (grass at y = -61), whose client says where it is.
struct Falls {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    phys::Scratch scratch;
    phys::Kind kind = phys::living_kind(0.6f, 1.8f, 0.6f, 0.08);
    phys::Motion m{{0.5, -50.0, 0.5}, {0, 0, 0}};
    phys::Body b;
    phys::OwnWay own;

    Falls() {
        dim.ticking(0, 0);
        kind.player = kind.steps = true;
    }
    // Its packet: so much up or down. Whether it says that a fall is over, and that is taken.
    bool goes(double dy, bool on_ground = false) {
        const double from[3] = {m.pos[0], m.pos[1], m.pos[2]};
        m.pos[1] += dy;
        phys::World world{dim, scratch};
        phys::Movement leg{};
        phys::Checked check;
        phys::player_moved(world, kind, m, b, own, from, on_ground, 0.0f, leg, check);
        return std::exchange(b.fall_over, false);
    }
};

}  // namespace

TEST(Deeds, ThePhysicsSaysWhenAFallIsOver) {
    Falls p;
    EXPECT_FALSE(p.goes(-0.5));
    EXPECT_FALSE(p.goes(-0.75));
    EXPECT_EQ(p.b.fall_distance, 1.25);
    // "if (movedUpwards) player.resetFallDistance()"
    EXPECT_TRUE(p.goes(0.25));
    EXPECT_EQ(p.b.fall_distance, 0.0);
    // A cobweb that its way leads through (ServerPlayer.fallDamageResettingHack) ends what it fell before - and all of that way
    // counts behind it.
    EXPECT_FALSE(p.goes(-1.0));
    ASSERT_EQ(p.m.pos[1], -52.0);
    p.dim.set_block(0, -54, 0, state_of("minecraft:cobweb"));
    EXPECT_TRUE(p.goes(-3.0));
    EXPECT_EQ(p.b.fall_distance, 3.0);
    // ...and one that only its side brushes, its middle in the cell beside, does not.
    p.m.pos[0] = 1.2, p.b.fall_distance = 0.0, p.m.pos[1] = -52.0;
    EXPECT_FALSE(p.goes(-3.0));
    EXPECT_EQ(p.b.fall_distance, 3.0);
}

TEST(Deeds, ALandingIsOverBehindTheBlock) {
    Falls p;
    p.m.pos[1] = -58.0;
    EXPECT_FALSE(p.goes(-1.0));
    // What the ground makes of the fall comes first (Block.fallOn), and whoever has died of it has no fall to tell of: the
    // physics leaves that to who asks the block.
    EXPECT_FALSE(p.goes(-1.0, true));
    EXPECT_TRUE(p.b.landed);
    EXPECT_EQ(p.b.landed_distance, 2.0);
    p.b.landed = false;
    // Who stands has no fall that anything could end - which is said all the same: nobody asks who has not begun one.
    EXPECT_TRUE(p.goes(0.0, true));
}

TEST(Deeds, WaterTakesWhatWasFallenAndDoesNotEndTheFall) {
    // EntityFluidInteraction.getFallDistanceMultiplier: nought, for as long as it is in water or came through some since its last
    // look at the fluids - and resetFallDistance, which tells how deep the fall was, is not asked for by that.
    Falls p;
    p.dim.set_block(0, -54, 0, state_of("minecraft:water"));
    EXPECT_FALSE(p.goes(-1.0));
    EXPECT_EQ(p.b.fall_distance, 1.0);
    EXPECT_FALSE(p.goes(-6.0));  // through it, and out below
    EXPECT_TRUE(p.b.touched_water);
    EXPECT_EQ(p.b.fall_distance, 0.0);
    EXPECT_FALSE(p.goes(-1.0));  // (it has not looked again)
    EXPECT_EQ(p.b.fall_distance, 0.0);
    p.b.touched_water = false;  // (its tick)
    EXPECT_FALSE(p.goes(-0.5));
    EXPECT_EQ(p.b.fall_distance, 0.5);
    EXPECT_TRUE(p.goes(0.5));  // it goes up: that ends the fall
}
