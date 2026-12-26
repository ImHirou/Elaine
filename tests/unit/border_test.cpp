// SPDX-License-Identifier: GPL-3.0-or-later
// world::Border against WorldBorder's arithmetic, worked out by hand from the jar; the wall it is to what moves, and where a
// look ends at it (world/collide.hpp).
#include <gtest/gtest.h>

#include <bit>
#include <cmath>
#include <limits>
#include <random>

#include "proto/frame.hpp"
#include "world/block.hpp"
#include "world/border.hpp"
#include "world/collide.hpp"
#include "world/dimension.hpp"
#include "world/generator.hpp"

using namespace world;

namespace {

constexpr double kInf = std::numeric_limits<double>::infinity();
u64 bits(double v) { return std::bit_cast<u64>(v); }

struct Flat {
    FlatGenerator gen{-64, 24, FlatGenerator::default_layers(), 39};
    Dimension dim{proto::reg::dimension_type::kOverworld, "minecraft:overworld", gen, proto::kNoCompression};
    Flat() { dim.ticking(0, 0); }
};

}  // namespace

TEST(Border, ANewLevelsReachesAsFarAsThereIsWorld) {
    const Border b;
    EXPECT_EQ(b.min_x(), -29999984.0);
    EXPECT_EQ(b.max_z(), 29999984.0);
    EXPECT_EQ(b.size(), 5.9999968E7);
    EXPECT_EQ(b.lerp_time(), 0);
    EXPECT_EQ(b.warning_time, 300);
    // The near sides are within it, the far ones are not (x >= getMinX() && x < getMaxX()).
    EXPECT_TRUE(b.within_block(-29999984, 0));
    EXPECT_FALSE(b.within_block(-29999985, 0));
    EXPECT_TRUE(b.within_block(29999983, 0));
    EXPECT_FALSE(b.within_block(29999984, 0));
}

TEST(Border, ItsSidesAreHalfItsSizeFromTheMiddleAndNoFurtherThanTheWorld) {
    Border b;
    b.set_center(10.5, -20.0);
    b.set_size(7.0);
    EXPECT_EQ(b.min_x(), 7.0);
    EXPECT_EQ(b.max_x(), 14.0);
    EXPECT_EQ(b.min_z(), -23.5);
    EXPECT_EQ(b.max_z(), -16.5);
    // The wall is on the lines between blocks, outside of that.
    EXPECT_EQ(b.hole().x0, 7.0);
    EXPECT_EQ(b.hole().x1, 14.0);
    EXPECT_EQ(b.hole().z0, -24.0);
    EXPECT_EQ(b.hole().z1, -16.0);
    // A box is within by its corners, the far ones a hundred thousandth of a block less.
    EXPECT_TRUE(b.within_box(7.0, -23.5, 14.0, -16.5));
    EXPECT_FALSE(b.within_box(7.0, -23.5, 14.001, -16.5));
    EXPECT_FALSE(b.within_box(6.999, -23.5, 14.0, -16.5));
    // A chunk by its first block and its last.
    b.set_center(8.0, 8.0);
    b.set_size(16.0);
    EXPECT_TRUE(b.within_chunk(0, 0));
    EXPECT_FALSE(b.within_chunk(1, 0));
    b.set_size(15.0);
    EXPECT_FALSE(b.within_chunk(0, 0));
    // Moved to the end of the world, it is cut off there.
    b.set_size(100.0);
    b.set_center(29999984.0, 0.0);
    EXPECT_EQ(b.max_x(), 29999984.0);
    EXPECT_EQ(b.min_x(), 29999934.0);
}

TEST(Border, HowFarItIsAndWhereSomethingIsHeldWithinIt) {
    Border b;
    b.set_size(20.0);
    EXPECT_EQ(b.distance(0.0, 0.0), 10.0);
    EXPECT_EQ(b.distance(7.0, -9.0), 1.0);
    EXPECT_EQ(b.distance(12.0, 0.0), -2.0);
    EXPECT_EQ(b.distance(12.0, 15.0), -5.0);
    EXPECT_EQ(b.clamp_x(-50.0), -10.0);
    EXPECT_EQ(b.clamp_x(50.0), 10.0 - 9.999999747378752E-6);
    EXPECT_EQ(b.clamp_z(3.25), 3.25);
    // isInsideCloseToBorder: nearer than twice the box is wide, and than two blocks; and no further outside than once.
    EXPECT_FALSE(b.close_to(8.0, 0.0, 0.6, 0.6));
    EXPECT_TRUE(b.close_to(8.001, 0.0, 0.6, 0.6));
    EXPECT_TRUE(b.close_to(10.999, 0.0, 0.6, 0.6));
    EXPECT_FALSE(b.close_to(11.0, 0.0, 0.6, 0.6));
    EXPECT_TRUE(b.close_to(4.001, 0.0, 0.6, 3.0));
    EXPECT_FALSE(b.close_to(4.0, 0.0, 0.6, 3.0));
}

TEST(Border, OneThatMovesIsATickBehindItself) {
    // MovingBorderExtent: getSize() is of this tick, getMinX() with a partial tick of nought of the one before.
    Border b;
    b.lerp_size(100.0, 60.0, 4);
    EXPECT_TRUE(b.moves());
    EXPECT_EQ(b.size(), 100.0);
    EXPECT_EQ(b.lerp_target(), 60.0);
    const double sizes[] = {90.0, 80.0, 70.0};
    double before = 100.0;
    for (int i = 0; i < 3; ++i) {
        EXPECT_TRUE(b.tick());
        EXPECT_EQ(b.lerp_time(), 3 - i);
        EXPECT_EQ(b.size(), sizes[i]);
        EXPECT_EQ(b.max_x(), before / 2.0);
        before = sizes[i];
    }
    EXPECT_TRUE(b.tick());  // the last: it stands, and is where it is
    EXPECT_FALSE(b.moves());
    EXPECT_EQ(b.size(), 60.0);
    EXPECT_EQ(b.max_x(), 30.0);
    EXPECT_FALSE(b.tick());
    // The middle of one that moves is another at once.
    b.lerp_size(60.0, 80.0, 2);
    b.tick();
    b.set_center(100.0, 0.0);
    EXPECT_EQ(b.max_x(), 130.0);
    b.tick();
    EXPECT_EQ(b.max_x(), 140.0);
}

TEST(Border, WhatIsKeptOfItIsWhatItGoesOnFrom) {
    Border b;
    b.set_center(-3.5, 12.25);
    b.damage_per_block = 1.5, b.safe_zone = 0.0, b.warning_blocks = 9, b.warning_time = 40;
    b.lerp_size(200.0, 100.0, 10);
    for (int i = 0; i < 4; ++i) b.tick();
    Border again(b.settings());
    EXPECT_EQ(again.settings(), b.settings());
    EXPECT_EQ(again.size(), 160.0);
    for (int i = 0; i < 6; ++i) b.tick(), again.tick();
    EXPECT_EQ(again.size(), 100.0);
    EXPECT_EQ(again.min_x(), b.min_x());
    // Of a file that says what no border is, that is as in a new level: nothing in it is taken for a size.
    BorderSettings bad;
    bad.center_x = 1e300, bad.center_z = std::nan("");
    bad.damage_per_block = kInf, bad.safe_zone = std::nan("");
    bad.size = -5.0, bad.lerp_time = 7, bad.lerp_target = std::nan("");
    const Border mended(bad);
    EXPECT_EQ(mended.settings(), Border().settings());
}

TEST(Border, ItsWallStopsWhatMovesAsAnyWallAndOnlyWhoAsksForHimself) {
    Flat w;
    w.dim.border().set_center(8.0, 8.0);
    w.dim.border().set_size(7.0);  // 4.5 .. 11.5: the wall at 4 and at 12
    CollideScratch scratch;
    const double at[3] = {11.0, -40.0, 8.0};
    const Aabb box = entity_box(at[0], at[1], at[2], 0.6f, 1.8f);
    const double east[3] = {2.0, 0.0, 0.25};
    double out[3];
    collide(w.dim, box, east, 0.6f, false, out, scratch, kAskSections, {}, {}, at);
    EXPECT_EQ(out[0], 12.0 - box.max[0]);
    EXPECT_EQ(out[2], 0.25);
    collide(w.dim, box, east, 0.6f, false, out, scratch);  // (nobody in particular)
    EXPECT_EQ(out[0], 2.0);
    // From outside it stops nobody on the way back in, nor further out - but by the corner there is a wall between.
    const double outside[3] = {12.4, -40.0, 8.0}, west[3] = {-1.0, 0.0, 0.0};
    collide(w.dim, entity_box(outside[0], outside[1], outside[2], 0.6f, 1.8f), west, 0.6f, false, out, scratch, kAskSections, {},
            {}, outside);
    EXPECT_EQ(out[0], -1.0);
    const double corner[3] = {12.4, -40.0, 12.4};
    const Aabb there = entity_box(corner[0], corner[1], corner[2], 0.6f, 1.8f);
    collide(w.dim, there, west, 0.6f, false, out, scratch, kAskSections, {}, {}, corner);
    EXPECT_EQ(out[0], 12.0 - there.min[0]);
    // It is no step to go up, whoever stands before it.
    const double ground[3] = {11.0, -60.0, 8.0};
    collide(w.dim, entity_box(ground[0], ground[1], ground[2], 0.6f, 1.8f), east, 1.0f, true, out, scratch, kAskSections, {}, {},
            ground);
    EXPECT_EQ(out[1], 0.0);
    EXPECT_LT(out[0], 1.0);
    // noBorderCollision: of who is near enough, and in the wall.
    EXPECT_FALSE(border_meets(w.dim.border(), 11.0, 8.0, box));
    EXPECT_TRUE(border_meets(w.dim.border(), 11.8, 8.0, entity_box(11.8, -40.0, 8.0, 0.6f, 1.8f)));
    EXPECT_FALSE(border_meets(w.dim.border(), 11.7, 8.0, entity_box(11.7, -40.0, 8.0, 0.6f, 1.8f)));  // (it touches it)
    EXPECT_FALSE(border_meets(w.dim.border(), 12.5, 8.0, entity_box(12.5, -40.0, 8.0, 0.6f, 1.8f)));  // (a whole block outside)
}

TEST(Border, ItsWallIsTheOneThatStoneWouldBe) {
    // Eight walls that live, a cell of WorldBorder.getCollisionShape each, stop what the one shape stops - to the bit, whichever
    // way anybody goes about the border's lines and corners.
    Flat bordered, walled;
    bordered.dim.border().set_center(8.0, 8.0);
    bordered.dim.border().set_size(7.0);
    const double lines[4] = {-1e9, 4.0, 12.0, 1e9};
    std::vector<Aabb> cells;
    for (int x = 0; x < 3; ++x)
        for (int z = 0; z < 3; ++z)
            if (x != 1 || z != 1) cells.push_back({{lines[x], -1e9, lines[z]}, {lines[x + 1], 1e9, lines[z + 1]}});
    std::mt19937_64 rng{26};
    const auto uniform = [&](double lo, double hi) { return lo + (hi - lo) * (static_cast<double>(rng() >> 11) * 0x1.0p-53); };
    CollideScratch scratch;
    u32 stopped = 0;
    for (u32 i = 0; i < 40000; ++i) {
        const double at[3] = {uniform(2.5, 13.5), rng() % 2 ? -60.0 : uniform(-60.0, -58.0), uniform(2.5, 13.5)};
        if (!bordered.dim.border().within(at[0], at[2], 1.0)) continue;  // (further out the border is no wall at all)
        const Aabb box = entity_box(at[0], at[1], at[2], 0.6f, 1.95f);
        const double move[3] = {rng() % 4 ? uniform(-0.9, 0.9) : 0.0, rng() % 2 ? -0.0784000015258789 : uniform(-0.5, 0.5),
                                rng() % 4 ? uniform(-0.9, 0.9) : 0.0};
        const bool on_ground = rng() % 2;
        double by_border[3], by_walls[3], slowly[3];
        collide(bordered.dim, box, move, 0.6f, on_ground, by_border, scratch, kAskSections, {}, {}, at);
        slow::collide(bordered.dim, box, move, 0.6f, on_ground, slowly, {}, at);
        collide(walled.dim, box, move, 0.6f, on_ground, by_walls, scratch, kAskSections, {}, cells);
        for (u32 k = 0; k < 3; ++k) {
            ASSERT_EQ(bits(by_border[k]), bits(by_walls[k])) << "round " << i << " axis " << k;
            ASSERT_EQ(bits(by_border[k]), bits(slowly[k])) << "round " << i << " axis " << k;
        }
        stopped += by_border[0] != move[0] || by_border[2] != move[2];
    }
    EXPECT_GT(stopped, 1000u);
}

TEST(Border, ALookEndsAtItFromWithinAndNotFromOutside) {
    Flat w;
    w.dim.border().set_center(8.0, 8.0);
    w.dim.border().set_size(7.0);
    const double from[3] = {8.0, -50.0, 8.0}, to[3] = {14.0, -51.0, 9.0};
    ClipHit hit = clip_to_border(w.dim, from, to);
    EXPECT_TRUE(hit.hit && hit.border);
    EXPECT_EQ(hit.face, 5);  // Direction.EAST: the way it went
    EXPECT_EQ(hit.at[0], 11.5 - 9.999999747378752E-6);
    EXPECT_EQ(hit.at[1], -51.0);  // (clampVec3ToBound of the end of the way: no point of it)
    EXPECT_EQ(hit.at[2], 9.0);
    EXPECT_EQ(hit.x, 11);
    EXPECT_FALSE(clip_to_border(w.dim, to, from).border);
    const double near[3] = {10.0, -51.0, 9.0};
    EXPECT_FALSE(clip_to_border(w.dim, from, near).hit);
    // A block that is met within it is what is hit; one beyond it is not.
    ASSERT_TRUE(w.dim.set_block(10, -51, 8, static_cast<BlockState>(proto::gen::block::kStone)));
    const double down[3] = {14.0, -50.9, 8.5};
    hit = clip_to_border(w.dim, from, down);
    EXPECT_TRUE(hit.hit && !hit.border);
    EXPECT_EQ(hit.x, 10);
}
