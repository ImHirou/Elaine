// SPDX-License-Identifier: GPL-3.0-or-later
// Blocks of two halves, one on the other: the plants of DoublePlantBlock - tall grass, the large
// fern, the tall flowers, the pitcher plant, tall seagrass, the small dripleaf - and what they
// share with a door (server/blocks/openables.cpp): how the upper half comes to be, and how a creative
// player's breaking of it takes the lower one without a drop.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   DoubleHighBlockItem.placeBlock
//   DoublePlantBlock (getStateForPlacement, setPlacedBy, canSurvive, updateShape, copyWaterloggedFrom,
//   playerWillDestroy, preventDropFromBottomPart)
//   TallSeagrassBlock (canSurvive), SmallDripleafBlock (getStateForPlacement, setPlacedBy, canSurvive, mayPlaceOn)
//
// What the lower half stands on is a bit of the state under it (state::kSupport), as for every
// plant; the upper half stands on the lower.
//
// What is NOT here:
//   * bone meal (TallFlowerBlock, SmallDripleafBlock; seagrass growing into tall seagrass): nothing grows;
//   * the pitcher crop, which grows into a plant of two blocks: a crop (server/blocks/crops.cpp).
#include "server/game.hpp"
#include "world/shapes.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace block_flag = world::block_flag;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

// `half` is (upper, lower) in all of them; what it adds to a state is its family's.
u32 half_stride(const BlockInfo& info) {
    switch (info.kind) {
        case block_kind::kDoor: return props::door::kHalfStride;
        case block_kind::kSmallDripleaf: return props::small_dripleaf::kHalfStride;
        default: return props::double_plant::kHalfStride;
    }
}

}  // namespace

bool Game::two_halves(u32 kind) {
    return kind == block_kind::kDoor || kind == block_kind::kDoublePlant || kind == block_kind::kTallSeagrass ||
           kind == block_kind::kSmallDripleaf;
}

// A DoublePlantBlock, whichever: what a player's breaking does to one (playerWillDestroy, playerDestroy). The
// pitcher crop is one that is not placed as two halves.
bool Game::double_plant(u32 kind) { return (two_halves(kind) && kind != block_kind::kDoor) || kind == block_kind::kPitcherCrop; }

bool Game::upper_half(BlockState state, const BlockInfo& info) { return (state - info.first_state) / half_stride(info) % 2 == 0; }

// DoubleHighBlockItem.placeBlock: before its block is set, the block above is cleared - to water
// where water is (Level.isWaterAt: still or flowing, as a block or in one), else to air.
void Game::clear_for_upper_half(BlockPos at) {
    const BlockPos above{at.x, at.y + 1, at.z};
    set_block(above, world::holds_water(state_for_client(above)) ? static_cast<BlockState>(gen::block::kWater) : world::kAir,
              kUpdateAll | kUpdateKnownShape);  // (27: with UPDATE_IMMEDIATE, which is a client's)
}

// DoublePlantBlock.getStateForPlacement and SmallDripleafBlock's: the lower half. (That the block
// above gives way was asked before: Game::place_block.)
BlockState Game::double_plant_for_placement(u32 pi, const BlockInfo& block, u32 kind, BlockPos at) const {
    if (kind != block_flag::kPlaceDripleaf) return block.default_state;
    // Turned to who places it; wet where water is (copyWaterloggedFrom: Level.isWaterAt).
    const u32 facing = world::opposite(horizontal_direction(ents_.yaw[pi]));
    return static_cast<BlockState>(block.first_state + (facing - world::kNorth) * props::small_dripleaf::kFacingStride +
                                   props::small_dripleaf::kHalfStride +
                                   (world::holds_water(state_for_client(at)) ? 0 : props::small_dripleaf::kWaterloggedStride));
}

// DoublePlantBlock.setPlacedBy and SmallDripleafBlock's: the upper half - the default state's, a
// dripleaf's turned as the lower one is and wet by what is there.
void Game::double_plant_placed(BlockPos at, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    const BlockPos above{at.x, at.y + 1, at.z};
    if (info.kind != block_kind::kSmallDripleaf) {
        set_block(above, static_cast<BlockState>(info.default_state - props::double_plant::kHalfStride));
        return;
    }
    const u32 facing = (state - info.first_state) / props::small_dripleaf::kFacingStride;
    set_block(above, static_cast<BlockState>(
                         info.first_state + facing * props::small_dripleaf::kFacingStride +
                         (world::holds_water(state_for_client(above)) ? 0 : props::small_dripleaf::kWaterloggedStride)));
}

// DoublePlantBlock.canSurvive, with what its subclasses add.
bool Game::double_plant_can_survive(BlockState state, const BlockInfo& info, BlockPos pos) const {
    const BlockState below = state_for_client({pos.x, pos.y - 1, pos.z});
    if (upper_half(state, info)) {  // on the lower half of its own block
        const BlockInfo& under = world::block_info_of(below);
        return world::block_of(below) == world::block_of(state) && !upper_half(below, under);
    }
    switch (info.kind) {
        case block_kind::kTallSeagrass: {  // TallSeagrassBlock: on what holds it, in water that fills its place
            const world::FluidState fluid = world::fluid_of(state_for_client(pos));
            return (st::kSupport[below] & info.alt[0]) && world::holds_water(state_for_client(pos)) &&
                   world::fluid_amount(fluid) == 8;
        }
        case block_kind::kSmallDripleaf:  // SmallDripleafBlock.mayPlaceOn: on clay or moss - or, in a source of water, on soil
            return (st::kSupport[below] & info.alt[0]) ||
                   (world::holds_water_source(state_for_client(pos)) && (st::kSupport[below] & info.alt[1]));
        default: return (st::kSupport[below] & info.alt[0]) != 0;  // VegetationBlock.mayPlaceOn
    }
}

// DoublePlantBlock.updateShape: gone with its other half, and - VegetationBlock's - with what it stands on.
BlockState Game::double_plant_update(BlockState state, const BlockInfo& info, BlockPos pos, u32 dir, BlockState neighbour) const {
    const bool upper = upper_half(state, info);
    if (dir <= world::kUp && upper == (dir == world::kDown)) {
        if (world::block_of(neighbour) != world::block_of(state) ||
            upper_half(neighbour, world::block_info_of(neighbour)) == upper)
            return world::kAir;
    }
    return can_survive(state, pos) ? state : world::kAir;
}

// DoublePlantBlock.preventDropFromBottomPart: the upper half of a plant or a door is broken by
// who gets no drop of it - the lower half goes first and drops nothing (what is left is its
// water, if it held any), and the others see and hear it break.
void Game::prevent_drop_from_bottom_part(u32 pi, BlockPos pos, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    if (!upper_half(state, info)) return;
    const BlockPos bottom{pos.x, pos.y - 1, pos.z};
    const BlockState below = state_for_client(bottom);
    if (world::block_of(below) != world::block_of(state) || upper_half(below, info)) return;
    set_block(bottom, world::holds_water_source(below) ? static_cast<BlockState>(gen::block::kWater) : world::kAir,
              kUpdateAll | kUpdateSuppressDrops);
    level_event(kLevelEventDestroyBlock, bottom, static_cast<i32>(below), pi);
}

}  // namespace server
