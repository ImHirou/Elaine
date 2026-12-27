// SPDX-License-Identifier: GPL-3.0-or-later
// Ice, which melts beside a light - and frosted ice, the ice a frost walker leaves on water, which is water again
// in a few seconds.
//
// From the 26.3 jar: IceBlock (randomTick, melt) and FrostedIceBlock (onPlace, tick, slightlyMelt, neighborChanged,
// fewerNeigboursThan). Frosted ice has four ages. Placed, it asks for a tick three to six seconds on; a tick makes it an age
// older if it is light enough where it is - the lighter the older it is - and, two times in three, only where
// fewer than four of its kind are around it; at its last age it melts instead, and each of its kind beside it
// is an age older with it. One that hears that the ice beside it went, and has fewer than two of its kind left
// around it, melts at once: a sheet of it goes from the edge in. Whatever a tick did not melt asks for the next
// one, one to two seconds on.
//
// Who makes frosted ice: a frost walker (server/entities/boots.cpp), and a command.
#include "server/game.hpp"

namespace server {

using namespace proto;
using world::BlockState;
namespace blk = proto::gen::block;
namespace block_kind = proto::gen::block_kind;

// IceBlock.melt: water where it was - which hears of it at once, as of a neighbour's change ("level.
// neighborChanged(pos, water, null)") - or nothing, where water does not stay.
void Game::melt_ice(BlockPos pos) {
    const BlockState ice = world_.block(pos.x, pos.y, pos.z);
    if (water_evaporates(pos)) {
        remove_block(pos);
        return;
    }
    const BlockState water = static_cast<BlockState>(blk::kWater);
    set_block(pos, water);
    add_update({NeighborUpdate::kSimple, kNoSide, 0, false, 0, static_cast<u16>(world::block_of(water)), pos, {}, 0, 0});
    game_event(events::kBlockDestroy, pos, kNone, ice);
}

// IceBlock.randomTick: "if (level.getBrightness(LightLayer.BLOCK, pos) > 11 - state.getLightDampening()) melt(state, level,
// pos)" - the light of blocks alone: no sun melts it. (Frosted ice, whose class inherits it, has no random ticks.)
void Game::tick_ice(BlockState state, BlockPos pos) {
    if (static_cast<i32>(world_.light().light(world::LightEngine::kBlock, pos.x, pos.y, pos.z)) >
        11 - static_cast<i32>(world::dampening(state)))
        melt_ice(pos);
}

// FrostedIceBlock.slightlyMelt: an age older (a change no neighbour is told of: flags 2) - or, at the last,
// melted: true.
bool Game::slightly_melt(BlockState state, BlockPos pos) {
    const u32 age = state - world::block_info_of(state).first_state;
    if (age < 3) {
        set_block(pos, static_cast<BlockState>(state + 1), kUpdateClients);
        return false;
    }
    melt_ice(pos);
    return true;
}

// FrostedIceBlock.fewerNeigboursThan: fewer than `limit` of the six blocks around it are frosted ice.
bool Game::fewer_frosted_than(BlockPos pos, u32 limit) const {
    u32 found = 0;
    for (u32 dir = 0; dir < 6; ++dir) {
        const BlockState s =
            state_for_client({pos.x + world::kStepX[dir], pos.y + world::kStepY[dir], pos.z + world::kStepZ[dir]});
        if (world::block_info_of(s).kind == block_kind::kFrostedIce && ++found >= limit) return false;
    }
    return true;
}

// FrostedIceBlock.tick: "level.dimension() == Level.END ? level.getBrightness(LightLayer.BLOCK, pos) :
// level.getMaxLocalRawBrightness(pos)" - a block's light or the sky's, less what the time of day takes; in the end, whose sky is
// as bright at any hour, a block's alone. (By its name: a data pack's dimension of the end's type is not the end.)
void Game::tick_frosted_ice(BlockState state, BlockPos pos) {
    const auto again = [&](BlockPos at, BlockState s) {
        schedule_tick(at, s, 20 + static_cast<i32>(random_int(21)));
    };  // Mth.nextInt(20, 40)
    const i32 age = static_cast<i32>(state - world::block_info_of(state).first_state);
    if ((random_int(3) == 0 || fewer_frosted_than(pos, 4)) &&
        static_cast<i32>(dimension_ == kEndDimension
                             ? u32{world_.light().light(world::LightEngine::kBlock, pos.x, pos.y, pos.z)}
                             : raw_brightness(pos)) > 11 - age - static_cast<i32>(world::dampening(state)) &&
        slightly_melt(state, pos)) {
        for (u32 dir = 0; dir < 6; ++dir) {  // Direction.values()
            const BlockPos at{pos.x + world::kStepX[dir], pos.y + world::kStepY[dir], pos.z + world::kStepZ[dir]};
            const BlockState beside = state_for_client(at);
            if (world::block_info_of(beside).kind == block_kind::kFrostedIce && !slightly_melt(beside, at)) again(at, beside);
        }
        return;
    }
    again(pos, state);
}

}  // namespace server
