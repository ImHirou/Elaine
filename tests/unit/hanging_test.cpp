// SPDX-License-Identifier: GPL-3.0-or-later
// Where what hangs on a block is (server/entities/hanging.hpp), and how large each painting is. The numbers are worked out by
// hand from ItemFrame.createBoundingBox and Painting.calculateBoundingBox (26.3).
#include "server/entities/hanging.hpp"

#include <gtest/gtest.h>

#include "proto/gen/current.hpp"

#include PROTO_GEN_ENTITIES_HPP

using namespace server;
namespace painting = proto::gen::painting;

namespace {

constexpr u32 kDown = 0, kUp = 1, kNorth = 2, kSouth = 3, kWest = 4, kEast = 5;

void expect_box(const world::Aabb& box, double x0, double y0, double z0, double x1, double y1, double z1) {
    const double want[6] = {x0, y0, z0, x1, y1, z1};
    for (u32 a = 0; a < 3; ++a) {
        EXPECT_EQ(box.min[a], want[a]) << "axis " << a;
        EXPECT_EQ(box.max[a], want[3 + a]) << "axis " << a;
    }
}

u32 variant(std::string_view name) {
    for (u32 i = 0; i < painting::kCount; ++i)
        if (proto::reg::painting_variant::kNames[i] == name) return i;
    ADD_FAILURE() << name;
    return 0;
}

}  // namespace

// A sixteenth thick, three quarters of a block wide and high, its back to the block it hangs on.
TEST(Hanging, AFramesBoxIsAgainstTheBlockBehindIt) {
    expect_box(hanging::frame_box({0, 0, 0}, kNorth, false), 0.125, 0.125, 0.9375, 0.875, 0.875, 1.0);
    expect_box(hanging::frame_box({0, 0, 0}, kSouth, false), 0.125, 0.125, 0.0, 0.875, 0.875, 0.0625);
    expect_box(hanging::frame_box({-3, 70, 5}, kEast, false), -3.0, 70.125, 5.125, -2.9375, 70.875, 5.875);
    expect_box(hanging::frame_box({-3, 70, 5}, kWest, false), -2.0625, 70.125, 5.125, -2.0, 70.875, 5.875);
    expect_box(hanging::frame_box({0, 0, 0}, kUp, false), 0.125, 0.0, 0.125, 0.875, 0.0625, 0.875);
    expect_box(hanging::frame_box({0, 0, 0}, kDown, false), 0.125, 0.9375, 0.125, 0.875, 1.0, 0.875);
    // ...and with a map in it all of the block's face
    expect_box(hanging::frame_box({0, 0, 0}, kNorth, true), 0.0, 0.0, 0.9375, 1.0, 1.0, 1.0);
    expect_box(hanging::frame_box({0, 0, 0}, kUp, true), 0.0, 0.0, 0.0, 1.0, 0.0625, 1.0);
}

// The block it is in is its middle, or - of an even number of blocks - the one to the right of the middle as one looks at
// it, below the middle.
TEST(Hanging, APaintingsBoxGoesToItsLeftAndUp) {
    expect_box(hanging::painting_box({0, 0, 0}, kSouth, 1, 1), 0.0, 0.0, 0.0, 1.0, 1.0, 0.0625);
    expect_box(hanging::painting_box({0, 0, 0}, kSouth, 2, 2), 0.0, 0.0, 0.0, 2.0, 2.0, 0.0625);
    expect_box(hanging::painting_box({0, 0, 0}, kNorth, 2, 2), -1.0, 0.0, 0.9375, 1.0, 2.0, 1.0);
    expect_box(hanging::painting_box({0, 0, 0}, kWest, 2, 1), 0.9375, 0.0, 0.0, 1.0, 1.0, 2.0);
    expect_box(hanging::painting_box({0, 0, 0}, kEast, 2, 1), 0.0, 0.0, -1.0, 0.0625, 1.0, 1.0);
    expect_box(hanging::painting_box({0, 0, 0}, kSouth, 3, 3), -1.0, -1.0, 0.0, 2.0, 2.0, 0.0625);
    expect_box(hanging::painting_box({10, 64, -10}, kNorth, 4, 3), 8.0, 63.0, -9.0625, 12.0, 66.0, -9.0);
    double at[3];
    hanging::centre_of(hanging::painting_box({0, 0, 0}, kNorth, 2, 2), at);
    EXPECT_EQ(at[0], 0.0);
    EXPECT_EQ(at[1], 1.0);
    EXPECT_EQ(at[2], 0.96875);
}

// Direction.get2DDataValue, from2DDataValue and from3DDataValue, of any number a tag may have.
TEST(Hanging, AFacingIsReadFromAnyNumber) {
    for (const u32 dir : {kNorth, kSouth, kWest, kEast})
        EXPECT_EQ(hanging::of_quarter(static_cast<i32>(hanging::quarter(dir))), dir);
    EXPECT_EQ(hanging::of_quarter(0), kSouth);
    EXPECT_EQ(hanging::of_quarter(7), kEast);
    EXPECT_EQ(hanging::of_quarter(-1), kWest);  // "Mth.abs(data % 4)"
    EXPECT_EQ(hanging::of_quarter(-128), kSouth);
    EXPECT_EQ(hanging::of_number(9), kSouth);
    EXPECT_EQ(hanging::of_number(-2), kNorth);
    EXPECT_EQ(hanging::of_number(-128), kNorth);
}

// The generated table is in the order of the registry, and says which of them an item alone never makes (#placeable).
TEST(Hanging, ThePaintingsAreAsLargeAsTheirFilesSay) {
    ASSERT_EQ(std::size(proto::reg::painting_variant::kNames), painting::kCount);
    const auto is = [](std::string_view name, u32 width, u32 height, bool placeable) {
        const painting::Variant& v = painting::kVariants[variant(name)];
        EXPECT_EQ(v.width, width) << name;
        EXPECT_EQ(v.height, height) << name;
        EXPECT_EQ(v.placeable, placeable) << name;
    };
    is("minecraft:kebab", 1, 1, true);
    is("minecraft:wanderer", 1, 2, true);
    is("minecraft:sea", 2, 1, true);
    is("minecraft:wither", 2, 2, true);
    is("minecraft:skeleton", 4, 3, true);
    is("minecraft:pointer", 4, 4, true);
    is("minecraft:earth", 2, 2, false);
    for (const painting::Variant& v : painting::kVariants) EXPECT_LE(std::max(v.width, v.height), painting::kWidest);
}
