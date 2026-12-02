// SPDX-License-Identifier: GPL-3.0-or-later
// Beds: the sixteen coloured ones (BedBlock) and the one of straw (StrawBedBlock) - two blocks
// side by side, the foot where the bed is placed and the head beyond it, the way its player looked.
//
// The rules are vanilla's, read from the 26.3 jar; each function names the method it follows:
//   AbstractBedBlock (getStateForPlacement, setPlacedBy, updateShape, playerWillDestroy)
//
// What a bed is for is not its class's but its BedRule's - the value of an environment attribute
// where it stands, which the generator reads for the overworld (BlockInfo::alt[0], bed_rule::*):
// a coloured bed is slept in when it is dark and is where its sleeper comes back to; one of straw
// is slept in when it is dark and is gone when its sleeper rises.
//
// In 26.x a bed has no block entity: its colour is its block.
//
// What is NOT here:
//   * the bed that explodes (destroy_on_use: the rule of the nether and the end - there is one dimension);
//   * a villager in a bed (kickVillagerOutOfBed), a piston (PushReaction.POPPED).
#include "server/game.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// `part` is (head, foot), `occupied` (true, false), `facing` (north, south, west, east).
bool bed_head(BlockState state, const BlockInfo& info) { return (state - info.first_state) / props::bed::kPartStride % 2 == 0; }
bool bed_occupied(BlockState state, const BlockInfo& info) {
    return (state - info.first_state) / props::bed::kOccupiedStride % 2 == 0;
}

}  // namespace

u32 Game::bed_facing(BlockState state, const BlockInfo& info) {
    return world::kNorth + (state - info.first_state) / props::bed::kFacingStride;
}

// AbstractBedBlock.getNeighbourDirection: where the other half is - beyond the foot, behind the head.
u32 Game::bed_other_half(BlockState state, const BlockInfo& info) {
    const u32 facing = bed_facing(state, info);
    return bed_head(state, info) ? world::opposite(facing) : facing;
}

// AbstractBedBlock.getStateForPlacement: the foot, the way its player looks. (That the block beyond
// it gives way was asked before: Game::place_block.)
BlockState Game::bed_for_placement(u32 pi, const BlockInfo& block) const {
    return static_cast<BlockState>(block.default_state +
                                   (horizontal_direction(ents_.yaw[pi]) - world::kNorth) * props::bed::kFacingStride);
}

// AbstractBedBlock.setPlacedBy: the head, beyond the foot (setBlockAndUpdate).
void Game::bed_placed(BlockPos at, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    set_block(step(at, bed_facing(state, info)), static_cast<BlockState>(state - props::bed::kPartStride));
}

// AbstractBedBlock.updateShape: a half is occupied when its other half is, and gone without it.
BlockState Game::bed_update(BlockState state, const BlockInfo& info, u32 dir, BlockState neighbour) {
    if (dir != bed_other_half(state, info)) return state;
    const BlockInfo& other = world::block_info_of(neighbour);
    if (world::block_of(neighbour) != world::block_of(state) || bed_head(neighbour, other) == bed_head(state, info))
        return world::kAir;
    if (bed_occupied(neighbour, other) == bed_occupied(state, info)) return state;
    return static_cast<BlockState>(bed_occupied(state, info) ? state + props::bed::kOccupiedStride
                                                             : state - props::bed::kOccupiedStride);
}

// AbstractBedBlock.playerWillDestroy: the foot is broken by who gets no drop of it - the head goes
// first and drops nothing (it is the head that a bed drops as), and the others see and hear it break.
void Game::bed_will_be_destroyed(u32 pi, BlockPos pos, BlockState state) {
    const BlockInfo& info = world::block_info_of(state);
    if (!players_[pi].instabuild() || bed_head(state, info)) return;
    const BlockPos head_pos = step(pos, bed_other_half(state, info));
    const BlockState head = state_for_client(head_pos);
    if (world::block_of(head) != world::block_of(state) || !bed_head(head, info)) return;
    set_block(head_pos, world::kAir, kUpdateAll | kUpdateSuppressDrops);
    level_event(kLevelEventDestroyBlock, head_pos, static_cast<i32>(head), pi);
}

}  // namespace server
