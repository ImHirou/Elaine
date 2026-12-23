// SPDX-License-Identifier: GPL-3.0-or-later
// Redstone signals: what arrives at a block. A port of SignalGetter (26.3), method for method -
// the sides are asked in the order it asks them, and it stops where it stops (a 15 is the most
// there is): which side answers first is behaviour where the answer is "is there any".
//
// What a block gives is a table (state::kSignalRow -> kSignalRows: BlockState.getSignal and
// getDirectSignal by direction, made by the generator from the classes' own rules,
// gen_game.SIGNALS). Three blocks ask the level as well, and are answered here: dust (whether it
// points that way), a comparator (what its block entity holds), a trapped chest (how many
// have it open) and a jukebox (whether its song plays).
//
//   SignalGetter: getSignal, getDirectSignal, getDirectSignalTo, hasNeighborSignal,
//                 getBestNeighborSignal, getBestOwnOrNeighbourSignal, getControlInputSignal
//   Level.updateNeighbourForOutputSignal (comparators hear of a container that changed)
#include "server/game.hpp"

namespace server {

using namespace proto;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

}  // namespace

// BlockState.getSignal / getDirectSignal of a state whose answer is no row of the table.
i32 Game::dynamic_signal(BlockState s, BlockPos pos, u32 dir, bool direct) const {
    const world::BlockInfo& info = world::block_info_of(s);
    switch (info.kind) {
        case block_kind::kWire:  // RedstoneWireBlock.getDirectSignal is its getSignal (both nothing while dust asks around)
            return static_cast<i32>(wire_signal(s, pos, dir));
        case block_kind::kComparator:  // DiodeBlock: out of its front - what its block entity holds, while it is on
            if (dir != world::kNorth + static_cast<u32>(s - info.first_state) / 4 % 4 || (s - info.first_state) % 2 != 0)
                return 0;
            return comparator_output(pos);  // (any int: see signal_of)
        case block_kind::kChest: {          // TrappedChestBlock: how many have it open, fifteen at most; strongly upwards alone
            if (direct && dir != world::kUp) return 0;
            const world::BlockEntityRef* ref = world_.block_entity(pos.x, pos.y, pos.z);
            return ref && !(ref->data & kOpaqueBlockEntity) ? static_cast<i32>(std::min<u32>(chests_[ref->data].open, 15)) : 0;
        }
        case block_kind::kJukebox:  // JukeboxBlock.ownSignal: fifteen every way while its song plays, straight into nothing
            return !direct && jukebox_plays(pos) ? 15 : 0;
        case block_kind::kTestBlock:  // TestBlock.ownSignal (server/blocks/game_master.cpp)
            return direct ? 0 : static_cast<i32>(test_block_signal(s, pos));
        default: return 0;
    }
}

// SignalGetter.getSignal(pos, direction): what the block gives that way - and, of one that
// conducts, what is given straight into it from any side.
i32 Game::get_signal(BlockPos pos, u32 dir) const {
    const BlockState s = world_.block(pos.x, pos.y, pos.z);
    const i32 signal = signal_of(s, pos, dir);
    if (!(st::kFlags[s] & st::kRedstoneConductor)) return signal;
    return std::max(signal, direct_signal_to(pos));
}

// SignalGetter.getDirectSignalTo: below, above, north, south, west, east - Direction's order.
i32 Game::direct_signal_to(BlockPos pos) const {
    i32 result = 0;
    for (u32 dir = 0; dir < 6; ++dir) {
        const BlockPos at = step(pos, dir);
        result = std::max(result, direct_signal_of(world_.block(at.x, at.y, at.z), at, dir));
        if (result >= 15) return result;
    }
    return result;
}

// SignalGetter.hasNeighborSignal: does a signal arrive from one of the six sides? (The same order.)
bool Game::has_neighbour_signal(BlockPos pos) const {
    for (u32 dir = 0; dir < 6; ++dir)
        if (get_signal(step(pos, dir), dir) > 0) return true;
    return false;
}

// SignalGetter.getBestNeighborSignal: the strongest of the six.
u32 Game::best_neighbour_signal(BlockPos pos) const {
    i32 best = 0;
    for (u32 dir = 0; dir < 6; ++dir) {
        const i32 signal = get_signal(step(pos, dir), dir);
        if (signal >= 15) return 15;
        best = std::max(best, signal);
    }
    return static_cast<u32>(best);
}

// SignalGetter.getBestOwnOrNeighbourSignal: the strongest of the six, or what the block that is there gives itself, whichever way
// it gives that (BlockState.getOwnSignal, of a source): dust all it has, wherever it points.
i32 Game::own_or_neighbour_signal(BlockPos pos) const {
    const BlockState s = world_.block(pos.x, pos.y, pos.z);
    i32 own = 0;
    if (UNLIKELY(st::kRedstone[s] & st::kSignalSource)) {
        if (world::block_info_of(s).kind == block_kind::kWire)
            own = static_cast<i32>((s - props::redstone_wire::kFirst) / props::redstone_wire::kPowerStride % 16);
        else
            for (u32 dir = 0; dir < 6; ++dir) own = std::max(own, signal_of(s, pos, dir));
    }
    return own >= 15 ? own : std::max(own, static_cast<i32>(best_neighbour_signal(pos)));
}

// SignalGetter.getControlInputSignal: what a diode takes at its side - of diodes alone (a repeater's
// lock), or of a block of redstone, dust and whatever else is a source (a comparator's side).
i32 Game::control_input_signal(BlockPos pos, u32 dir, bool only_diodes) const {
    const BlockState s = world_.block(pos.x, pos.y, pos.z);
    if (only_diodes) return (st::kRedstone[s] & st::kDiode) ? direct_signal_of(s, pos, dir) : 0;
    const world::BlockInfo& info = world::block_info_of(s);
    if (info.kind == block_kind::kPowered) return 15;  // (Blocks.REDSTONE_BLOCK: the one PoweredBlock)
    if (info.kind == block_kind::kWire)
        return static_cast<i32>((s - props::redstone_wire::kFirst) / props::redstone_wire::kPowerStride % 16);
    return (st::kRedstone[s] & st::kSignalSource) ? direct_signal_of(s, pos, dir) : 0;
}

// Level.updateNeighbourForOutputSignal: a block a comparator reads has changed - the comparators
// beside it hear of it, and those behind a block that conducts.
void Game::update_neighbour_for_output_signal(BlockPos pos, u32 source_block) {
    static constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth,
                                          world::kWest};  // Direction.Plane.HORIZONTAL
    for (const u32 dir : kHorizontal) {
        BlockPos at = step(pos, dir);
        BlockState s = world_.block(at.x, at.y, at.z);
        if (world::block_info_of(s).kind != block_kind::kComparator) {
            if (!(st::kFlags[s] & st::kRedstoneConductor)) continue;
            at = step(at, dir);
            s = world_.block(at.x, at.y, at.z);
            if (world::block_info_of(s).kind != block_kind::kComparator) continue;
        }
        add_update({NeighborUpdate::kFull, kNoSide, 0, false, s, static_cast<u16>(source_block), at, {}, 0, 0});
    }
}

}  // namespace server
