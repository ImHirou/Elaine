// SPDX-License-Identifier: GPL-3.0-or-later
// The blocks that came with 26.4 - brittle ice, the ice crystal, the icicle - and those whose rule of staying changed with it, by
// what the tables and world/stay.hpp say of them. (How they behave in a game: tests/integration/scenarios/blocks264.py.)
#include <gtest/gtest.h>

#include "world/block.hpp"
#include "world/block_sounds.hpp"
#include "world/stay.hpp"

#include PROTO_GEN_STATIC_IDS_HPP

namespace {

namespace blk = proto::gen::block;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace snd = proto::gen::sound;
using world::BlockState;

// The place at the origin, with one block of its own on one side of it and air on the others.
struct Around : world::StayByState<Around> {
    BlockState neighbour = world::kAir;
    u32 side = world::kDown;
    i32 light = 15;
    world::StayTables of;

    BlockState block(i32 x, i32 y, i32 z) const {
        return x == world::kStepX[side] && y == world::kStepY[side] && z == world::kStepZ[side] ? neighbour : world::kAir;
    }
    i32 raw_brightness(i32, i32, i32) const { return light; }
    const world::StayTables& tables() const { return of; }
};
bool stays(BlockState state, BlockState neighbour, u32 side, i32 light = 15) {
    Around level;
    level.neighbour = neighbour, level.side = side, level.light = light;
    return world::can_stay(level, state, 0, 0, 0);
}

// AbstractCrystalClusterBlock.canSurvive: the block behind it has a whole face towards it.
TEST(NewBlocks, AnIceCrystalNeedsAWholeFaceBehindIt) {
    const world::BlockInfo& crystal = world::block_info(world::block_of(blk::kIceCrystal));
    ASSERT_EQ(crystal.kind, block_kind::kIceCrystal);
    ASSERT_EQ(crystal.state_count, 12);
    // north, east, south, west, up, down
    constexpr u32 kBehind[6] = {world::kSouth, world::kWest, world::kNorth, world::kEast, world::kDown, world::kUp};
    for (u32 facing = 0; facing < 6; ++facing) {
        const auto state = static_cast<BlockState>(crystal.first_state + facing * props::amethyst_cluster::kFacingStride);
        EXPECT_TRUE(stays(state, blk::kStone, kBehind[facing])) << facing;
        EXPECT_FALSE(stays(state, blk::kTorch, kBehind[facing])) << facing;
        EXPECT_FALSE(stays(state, blk::kStone, world::opposite(kBehind[facing]))) << facing;
    }
    EXPECT_FALSE(stays(blk::kIceCrystal, world::kAir, world::kDown));
}

// MushroomBlock.canSurvive: "canSupportCenter(level, pos.below(), Direction.UP)", in any light.
TEST(NewBlocks, AMushroomStaysInTheLight) {
    for (const i32 light : {0, 12, 13, 15}) {
        EXPECT_TRUE(stays(blk::kRedMushroom, blk::kStone, world::kDown, light)) << light;
        EXPECT_TRUE(stays(blk::kBrownMushroom, blk::kStoneBrickWall, world::kDown, light)) << light;
        EXPECT_FALSE(stays(blk::kRedMushroom, world::kAir, world::kDown, light)) << light;
        EXPECT_FALSE(stays(blk::kRedMushroom, blk::kTorch, world::kDown, light)) << light;
    }
}

TEST(NewBlocks, BrittleIceHasFourAges) {
    const world::BlockInfo& ice = world::block_info(world::block_of(blk::kBrittleIce));
    EXPECT_EQ(ice.kind, block_kind::kBrittleIce);
    EXPECT_EQ(ice.state_count, 4);
    EXPECT_EQ(ice.default_state, ice.first_state);                                      // age 0
    EXPECT_EQ(world::state::kRandom[blk::kBrittleIce] & world::state::kRandomTick, 0);  // BrittleIceBlock.isRandomlyTicking
    EXPECT_EQ(world::sounds_of(blk::kBrittleIce).broken, snd::kBlockBrittleIceBreak);
}

// JukeboxBlock: has_record, then playlist_mode, each true before false.
TEST(NewBlocks, AJukeboxSaysThatItPlaysAList) {
    const world::BlockInfo& box = world::block_info(world::block_of(blk::kJukebox));
    EXPECT_EQ(box.state_count, 4);
    EXPECT_EQ(box.default_state, box.first_state + 3);
    EXPECT_EQ(props::jukebox::kHasRecordStride, 2u);
    EXPECT_EQ(props::jukebox::kPlaylistModeStride, 1u);
}

}  // namespace
