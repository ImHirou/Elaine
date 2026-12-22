// SPDX-License-Identifier: GPL-3.0-or-later
// The end's fight as tables and arithmetic (server/end/, worldgen/end_feature.cpp): the way home block for block, where the
// gateways come, what an end crystal shows. (The generator's own spikes and gateways are feature_test.cpp's, against the jar.)
#include <gtest/gtest.h>

#include <memory>
#include <vector>

#include "entity/store.hpp"
#include "server/end/end.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/region.hpp"
#include "worldgen/terrain.hpp"

using namespace worldgen;
namespace blk = proto::gen::block;

namespace {

// The way home, a layer a table from under its rim up: north at the top, west on the left. '#' bedrock, 's' end stone, 'P' the
// portal (or nothing, where it is not lit), '.' whatever was there before - and a space is air. (BlockPos.closerThan: within 2.5
// and 3.5 of its middle, in three dimensions: what is cleared over it is a dome.) Written out from EndPodiumFeature.place.
constexpr const char* kLayers[6][7] = {
    {"..sss..", ".s###s.", "s#####s", "s#####s", "s#####s", ".s###s.", "..sss.."},
    {"..###..", ".#PPP#.", "#PPPPP#", "#PP#PP#", "#PPPPP#", ".#PPP#.", "..###.."},
    {"..   ..", ".     .", "       ", "   #   ", "       ", ".     .", "..   .."},
    {".......", ".     .", ".  n  .", ". w#e .", ".  s  .", ".     .", "......."},
    {".......", ".......", "..   ..", "..   ..", "..   ..", ".......", "......."},
    {".......", ".......", ".......", ".......", ".......", ".......", "......."},
};

// Nine chunks of the end that hold nothing, around the middle.
struct Nothing {
    std::unique_ptr<RegionWork> work = std::make_unique<RegionWork>();
    NoiseWorld world{20261123, 2};
    std::vector<std::unique_ptr<world::GenChunk>> owned;
    world::GenChunk* nine[9];
    Nothing() {
        for (i32 i = 0; i < 9; ++i) {
            owned.push_back(std::make_unique<world::GenChunk>());
            owned.back()->x = i % 3 - 1, owned.back()->z = i / 3 - 1;
            owned.back()->sections_count = 16;
            nine[i] = owned.back().get();
        }
    }
};

void expect_way_home(Region& region, i32 y, bool lit, u16 before) {
    for (i32 layer = 0; layer < 6; ++layer)
        for (i32 row = 0; row < 7; ++row)
            for (i32 column = 0; column < 7; ++column) {
                u16 want = before;
                switch (kLayers[layer][row][column]) {
                    case '#': want = blk::kBedrock; break;
                    case 's': want = layer == 0 ? static_cast<u16>(blk::kEndStone) : static_cast<u16>(blk::kWallTorch + 1); break;
                    case 'P': want = lit ? static_cast<u16>(blk::kEndPortal) : world::kAir; break;
                    case ' ': want = world::kAir; break;
                    case 'n': want = blk::kWallTorch; break;  // (facing: north, south, west, east)
                    case 'w': want = blk::kWallTorch + 2; break;
                    case 'e': want = blk::kWallTorch + 3; break;
                    default: break;
                }
                // (The pillar is four high, through what is cleared about it.)
                if (row == 3 && column == 3 && layer == 4) want = blk::kBedrock;
                EXPECT_EQ(region.block(column - 3, y - 1 + layer, row - 3), want) << layer << " " << row << " " << column;
            }
}

TEST(EndFight, TheWayHomeIsBuiltAndLit) {
    Nothing end;
    Region region(*end.work, end.world, end.nine, -1, -1, 3, 3);
    region.begin(0, 0);
    // In a block of end stone, so that what is left alone is told from what is cleared.
    for (i32 x = -5; x <= 5; ++x)
        for (i32 z = -5; z <= 5; ++z)
            for (i32 y = 55; y < 75; ++y) region.set_block(x, y, z, blk::kStone);
    FeatureWork work;
    Decorator decorator(region, work);
    decorator.place_end_podium(false, {0, 62, 0});
    expect_way_home(region, 62, false, blk::kStone);
    decorator.place_end_podium(true, {0, 62, 0});
    expect_way_home(region, 62, true, blk::kStone);
    decorator.place_end_podium(false, {0, 62, 0});
    expect_way_home(region, 62, false, blk::kStone);
    region.discard();
}

TEST(EndFight, AnUnlitWayHomeBreaksNothingAndALitOneDoes) {
    // dropPreviousAndSetBlock is of the lit one alone: what stood in the bowl breaks (and drops), where the other sets over it.
    for (const bool lit : {false, true}) {
        Nothing end;
        Region region(*end.work, end.world, end.nine, -1, -1, 3, 3);
        region.begin(0, 0);
        u64 folded = 0;
        std::vector<i32> trace;
        std::vector<u32> flags;
        region.set_block(1, 62, 1, blk::kStone);  // in the bowl
        region.set_block(2, 61, 2, blk::kStone);  // under the rim
        region.set_log(&folded);
        region.set_trace(&trace);
        region.set_trace_flags(&flags);
        FeatureWork work;
        Decorator(region, work).place_end_podium(lit, {0, 62, 0});
        u32 broken = 0;
        for (const u32 f : flags) broken += (f & Region::kDestroyed) != 0;
        EXPECT_EQ(broken, lit ? 2u : 0u);
        region.discard();
    }
}

TEST(EndFight, TheGatewaysStandOnACircle) {
    // "Mth.floor(96 * Math.cos(2 * (-PI + 0.15707963267948966 * gateway)))" and the sine, for each of the twenty.
    static constexpr i32 kPlaces[20][2] = {{96, 0},    {91, 29},  {77, 56},  {56, 77},  {29, 91},   {-1, 96},   {-30, 91},
                                           {-57, 77},  {-78, 56}, {-92, 29}, {-96, -1}, {-92, -30}, {-78, -57}, {-57, -78},
                                           {-30, -92}, {0, -96},  {29, -92}, {56, -78}, {77, -57},  {91, -30}};
    for (u32 i = 0; i < 20; ++i) EXPECT_EQ(server::gateway_place(i), (proto::BlockPos{kPlaces[i][0], 75, kPlaces[i][1]})) << i;
}

TEST(EndFight, ACrystalSaysWhatChanged) {
    namespace ed = proto::gen::entity_data::end_crystal;
    entity::Store store(1);
    entity::Store::Moves moved;
    const u32 row = store.create(proto::gen::entity_type::kEndCrystal, false, {1, 2}, 0, 64, 0, 0, 0, moved);
    u64 at = 7;
    EXPECT_FALSE(store.crystal_beam(row, at));
    EXPECT_EQ(at, 0u);
    EXPECT_TRUE(store.crystal_bottom(row));
    store.set_crystal_beam(row, false);
    store.set_crystal_bottom(row, true);
    EXPECT_EQ(store.dirty[row], 0u);       // (as it was)
    store.set_crystal_beam(row, true, 0);  // the block at nought is a target like any other
    EXPECT_EQ(store.dirty[row], 1u << ed::kBeamTarget);
    EXPECT_TRUE(store.crystal_beam(row, at));
    store.dirty[row] = 0;
    store.set_crystal_beam(row, true, proto::pack_block_pos(0, 128, 0));
    EXPECT_EQ(store.dirty[row], 1u << ed::kBeamTarget);
    store.dirty[row] = 0;
    store.set_crystal_bottom(row, false);
    EXPECT_EQ(store.dirty[row], 1u << ed::kShowBottom);
    EXPECT_FALSE(store.crystal_bottom(row));
    EXPECT_TRUE(store.crystal_beam(row, at));
    EXPECT_EQ(at, proto::pack_block_pos(0, 128, 0));
    store.set_crystal_beam(row, false);
    EXPECT_FALSE(store.crystal_beam(row, at));
}

}  // namespace
