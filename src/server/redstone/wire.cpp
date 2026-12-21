// SPDX-License-Identifier: GPL-3.0-or-later
// Redstone dust. A port of RedstoneWireBlock and DefaultRedstoneWireEvaluator (26.3: the evaluator
// vanilla runs unless the `redstone_experiments` feature is on, which it is not here):
//   getStateForPlacement, getConnectionState, getMissingConnections, getConnectingSide, updateShape,
//   updateIndirectNeighbourShapes, canSurvive, onPlace, affectNeighborsAfterRemoval, neighborChanged,
//   updateNeighborsOfNeighboringWires, checkCornerChangeAt, getSignal, getBlockSignal, useWithoutItem,
//   updatesOnShapeChange; DefaultRedstoneWireEvaluator.updatePowerStrength, calculateTargetStrength,
//   RedstoneWireEvaluator.getIncomingWireSignal
//
// The order is the point here more than anywhere. Dust whose power changes tells the six blocks
// around itself and around each of its six neighbours - seven positions, which vanilla keeps in a
// java.util.HashSet<BlockPos> and walks in that set's order: by the bucket a position's hash
// falls into, sixteen buckets, and within a bucket in the order they were put in. Which piston
// hears first of a line of dust that went on is that order, so it is computed, not approximated
// (redstone::wire_update_order, held to what a java.util.HashSet does by tests/unit/redstone_test.cpp).
//
// What is NOT here:
//   * ExperimentalRedstoneWireEvaluator and the Orientation that is passed along for it;
//   * the particles (animateTick: the client's).
#include "server/game.hpp"
#include "server/redstone/redstone.hpp"

namespace server {

using namespace proto;
using world::BlockInfo;
using world::BlockState;
namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;
namespace wire = proto::gen::props::redstone_wire;

namespace {

BlockPos step(BlockPos p, u32 dir) { return {p.x + world::kStepX[dir], p.y + world::kStepY[dir], p.z + world::kStepZ[dir]}; }

// RedstoneSide, in the order of the property's values: up, side, none.
constexpr u32 kSideUp = 0, kSideSide = 1, kSideNone = 2;
constexpr u8 kHorizontal[4] = {world::kNorth, world::kEast, world::kSouth, world::kWest};  // Direction.Plane.HORIZONTAL
constexpr u32 kStates = 3 * 3 * 16 * 3 * 3;

constexpr u32 stride_of(u32 dir) {
    return dir == world::kNorth   ? wire::kNorthStride
           : dir == world::kEast  ? wire::kEastStride
           : dir == world::kSouth ? wire::kSouthStride
                                  : wire::kWestStride;
}
constexpr bool is_wire(BlockState s) { return static_cast<u32>(s - wire::kFirst) < kStates; }
constexpr u32 power_of(BlockState s) { return (s - wire::kFirst) / wire::kPowerStride % 16; }
constexpr u32 side_of(BlockState s, u32 dir) { return (s - wire::kFirst) / stride_of(dir) % 3; }
constexpr bool connected(BlockState s, u32 dir) { return side_of(s, dir) != kSideNone; }
constexpr BlockState with_side(BlockState s, u32 dir, u32 side) {
    return static_cast<BlockState>(s + (static_cast<i32>(side) - static_cast<i32>(side_of(s, dir))) *
                                           static_cast<i32>(stride_of(dir)));
}
constexpr BlockState with_power(BlockState s, u32 power) {
    return static_cast<BlockState>(s + (static_cast<i32>(power) - static_cast<i32>(power_of(s))) *
                                           static_cast<i32>(wire::kPowerStride));
}
// defaultBlockState(): no side, no power; RedstoneWireBlock.crossState: all four to the side.
constexpr BlockState kDefault = static_cast<BlockState>(
    wire::kFirst + kSideNone * (wire::kNorthStride + wire::kEastStride + wire::kSouthStride + wire::kWestStride));
constexpr BlockState kCross = static_cast<BlockState>(
    wire::kFirst + kSideSide * (wire::kNorthStride + wire::kEastStride + wire::kSouthStride + wire::kWestStride));
constexpr bool is_cross(BlockState s) {
    return connected(s, world::kNorth) && connected(s, world::kSouth) && connected(s, world::kEast) && connected(s, world::kWest);
}
constexpr bool is_dot(BlockState s) {
    return !connected(s, world::kNorth) && !connected(s, world::kSouth) && !connected(s, world::kEast) &&
           !connected(s, world::kWest);
}
bool conducts(BlockState s) { return (st::kFlags[s] & st::kRedstoneConductor) != 0; }
// RedstoneWireBlock.shouldConnectTo(state, level, pos, direction): the state's own word (state::kWireConnect).
bool connects_to(BlockState s, u32 dir) { return (st::kWireConnect[s] >> dir) & 1; }
bool connects_to(BlockState s) { return (st::kWireConnect[s] & st::kWireConnectNone) != 0; }
// RedstoneWireBlock.canSurviveOn: a whole face to lie on - or a hopper.
bool survives_on(BlockState below) {
    return world::face_sturdy(below, world::kUp) || world::block_of(below) == world::block_of(proto::gen::block::kHopper);
}

// Where in Game::wire_memo_ a place is remembered.
u32 wire_memo_slot(BlockPos p) {
    return (static_cast<u32>(p.x) * 0x9E3779B1u ^ static_cast<u32>(p.z) * 0x85EBCA6Bu ^ static_cast<u32>(p.y) * 0xC2B2AE35u) >>
           24;
}

}  // namespace

bool Game::wire_survives(BlockPos pos) const {
    const BlockState below = world_.block(pos.x, pos.y - 1, pos.z);
    // (A shulker box whose lid is not down holds nothing on its top, unless that is its bottom.)
    if (UNLIKELY(world::block_info_of(below).kind == block_kind::kShulkerBox))
        return face_sturdy_at({pos.x, pos.y - 1, pos.z}, world::kUp);
    return survives_on(below);
}

// RedstoneWireBlock.getConnectingSide(level, pos, direction, canConnectUp): up a block's side to the dust on
// it, to the side to what takes a wire, down a step to the dust below - or nowhere.
u32 Game::wire_connecting_side(BlockPos pos, u32 dir, bool can_connect_up) const {
    const BlockPos at = step(pos, dir);
    const BlockState there = world_.block(at.x, at.y, at.z);
    if (can_connect_up) {
        const bool placeable_above = world::block_info_of(there).kind == block_kind::kTrapdoor || survives_on(there);
        if (placeable_above && connects_to(world_.block(at.x, at.y + 1, at.z)))
            return world::face_sturdy(there, world::opposite(dir)) ? kSideUp : kSideSide;
    }
    if (connects_to(there, dir) || (!conducts(there) && connects_to(world_.block(at.x, at.y - 1, at.z)))) return kSideSide;
    return kSideNone;
}

// RedstoneWireBlock.getConnectionState(level, state, pos): the sides as what stands around makes them
// (getMissingConnections, from a state with none) - and a line that ends on one side goes on to the other.
BlockState Game::wire_connection_state(BlockState state, BlockPos pos) const {
    const bool was_dot = is_dot(state);
    const bool can_connect_up = !conducts(world_.block(pos.x, pos.y + 1, pos.z));
    BlockState s = with_power(kDefault, power_of(state));
    for (const u32 dir : kHorizontal) s = with_side(s, dir, wire_connecting_side(pos, dir, can_connect_up));
    if (was_dot && is_dot(s)) return s;
    const bool north = connected(s, world::kNorth), south = connected(s, world::kSouth);
    const bool east = connected(s, world::kEast), west = connected(s, world::kWest);
    const bool north_south_empty = !north && !south, east_west_empty = !east && !west;
    if (!west && north_south_empty) s = with_side(s, world::kWest, kSideSide);
    if (!east && north_south_empty) s = with_side(s, world::kEast, kSideSide);
    if (!north && east_west_empty) s = with_side(s, world::kNorth, kSideSide);
    if (!south && east_west_empty) s = with_side(s, world::kSouth, kSideSide);
    return s;
}

// RedstoneWireBlock.updateShape
BlockState Game::wire_update_shape(BlockState state, BlockPos pos, u32 dir, BlockState neighbour) const {
    if (dir == world::kDown) return survives_on(neighbour) && wire_survives(pos) ? state : world::kAir;
    if (dir == world::kUp) return wire_connection_state(state, pos);
    const u32 side = wire_connecting_side(pos, dir, !conducts(world_.block(pos.x, pos.y + 1, pos.z)));
    if ((side != kSideNone) == connected(state, dir) && !is_cross(state)) return with_side(state, dir, side);
    return wire_connection_state(with_side(with_power(kCross, power_of(state)), dir, side), pos);
}

// RedstoneWireBlock.updateIndirectNeighbourShapes: the dust a step up or down from the end of each of its
// arms is asked for its shape too - it is no neighbour, and points here.
void Game::wire_indirect_shapes(BlockState state, BlockPos pos, u32 flags, i32 limit) {
    for (const u32 dir : kHorizontal) {
        if (!connected(state, dir)) continue;
        const BlockPos beside = step(pos, dir);
        if (is_wire(world_.block(beside.x, beside.y, beside.z))) continue;
        for (const i32 dy : {-1, 1}) {  // (down first)
            const BlockPos at{beside.x, beside.y + dy, beside.z};
            if (!is_wire(world_.block(at.x, at.y, at.z))) continue;
            const BlockPos from = step(at, world::opposite(dir));
            add_update({NeighborUpdate::kShape, static_cast<u8>(world::opposite(dir)), 0, false,
                        world_.block(from.x, from.y, from.z), 0, at, from, flags, limit});
        }
    }
}

// RedstoneWireBlock.getSignal (and getDirectSignal, which is the same): its power, upwards and the way it points.
u32 Game::wire_signal(BlockState state, BlockPos pos, u32 dir) const {
    if (!wire_signals_ || dir == world::kDown) return 0;
    const u32 power = power_of(state);
    if (power == 0) return 0;
    if (dir == world::kUp) return power;
    return connected(wire_connection_state(state, pos), world::opposite(dir)) ? power : 0;
}

// DefaultRedstoneWireEvaluator.calculateTargetStrength: what the blocks around give (dust itself gives
// nothing meanwhile: RedstoneWireBlock.getBlockSignal), or one less than the strongest dust it is joined to -
// beside it, a step up where nothing over it conducts, a step down where the block beside does not.
u32 Game::wire_target_strength(BlockPos pos) const {
    wire_signals_ = false;
    const u32 block_signal = best_neighbour_signal(pos);
    wire_signals_ = true;
    if (block_signal == 15) return 15;
    u32 wire_signal = 0;
    const auto power_at = [&](i32 x, i32 y, i32 z) {
        const BlockState s = world_.block(x, y, z);
        return is_wire(s) ? power_of(s) : 0u;
    };
    for (const u32 dir : kHorizontal) {
        const BlockPos at = step(pos, dir);
        const BlockState there = world_.block(at.x, at.y, at.z);
        wire_signal = std::max(wire_signal, is_wire(there) ? power_of(there) : 0u);
        if (conducts(there)) {
            if (!conducts(world_.block(pos.x, pos.y + 1, pos.z)))
                wire_signal = std::max(wire_signal, power_at(at.x, at.y + 1, at.z));
        } else {
            wire_signal = std::max(wire_signal, power_at(at.x, at.y - 1, at.z));
        }
    }
    return std::max(block_signal, wire_signal > 0 ? wire_signal - 1 : 0u);
}

// DefaultRedstoneWireEvaluator.updatePowerStrength: `state` (what was at `pos` when this was asked) takes the
// power that arrives, and everything around it and around its six neighbours hears of that.
// (True: its power was not what arrives.)
bool Game::wire_update_power(BlockPos pos, BlockState state) {
    const u32 target = wire_target_strength(pos);
    if (power_of(state) == target) return false;
    if (world_.block(pos.x, pos.y, pos.z) == state) {
        const u64 before = signal_serial_;
        const BlockState now = with_power(state, target);
        set_block(pos, now, kUpdateClients);
        // What it shows now is what arrives - its own power is nothing it reads: asked again before anything else
        // changed, it has nothing to do. (Not where that set ran updates of its own at once: something else changed.)
        if (signal_serial_ == before + 1) wire_memo_[wire_memo_slot(pos)] = {pos, signal_serial_, now};
    }
    BlockPos order[7];
    redstone::wire_update_order(pos, order);
    const u32 block = world::block_of(wire::kFirst);
    for (const BlockPos& at : order) update_neighbors_at(at, block);
    return true;
}

// RedstoneWireBlock.checkCornerChangeAt
void Game::wire_check_corner_change_at(BlockPos pos) {
    if (!is_wire(world_.block(pos.x, pos.y, pos.z))) return;
    const u32 block = world::block_of(wire::kFirst);
    update_neighbors_at(pos, block);
    for (u32 dir = 0; dir < 6; ++dir) update_neighbors_at(step(pos, dir), block);
}

// RedstoneWireBlock.updateNeighborsOfNeighboringWires
void Game::wire_update_neighbors_of_neighboring_wires(BlockPos pos) {
    for (const u32 dir : kHorizontal) wire_check_corner_change_at(step(pos, dir));
    for (const u32 dir : kHorizontal) {
        const BlockPos at = step(pos, dir);
        wire_check_corner_change_at({at.x, at.y + (conducts(world_.block(at.x, at.y, at.z)) ? 1 : -1), at.z});
    }
}

// RedstoneWireBlock.onPlace
void Game::wire_placed(BlockState state, BlockPos pos, BlockState old) {
    if (is_wire(old)) return;
    wire_update_power(pos, state);
    const u32 block = world::block_of(wire::kFirst);
    update_neighbors_at({pos.x, pos.y + 1, pos.z}, block);  // Direction.Plane.VERTICAL: up, down
    update_neighbors_at({pos.x, pos.y - 1, pos.z}, block);
    wire_update_neighbors_of_neighboring_wires(pos);
}

// RedstoneWireBlock.affectNeighborsAfterRemoval
void Game::wire_removed(BlockState old, BlockPos pos, bool moved) {
    if (moved) return;
    const u32 block = world::block_of(wire::kFirst);
    for (u32 dir = 0; dir < 6; ++dir) update_neighbors_at(step(pos, dir), block);
    wire_update_power(pos, old);
    wire_update_neighbors_of_neighboring_wires(pos);
}

// RedstoneWireBlock.neighborChanged
//
// Asked again. A piece of dust that changes tells forty-two places, and so do its neighbours: each piece of a line
// is asked about ten times for every change, and all but the first few times nothing around it is different. What
// it does when asked is a function of the blocks around it - whether what is under it holds it, what the blocks
// give, how strong the dust beside it is - and of what a comparator before it gives; so a piece that was asked and
// had nothing to do has nothing to do until one of those changes. Every such change moves a counter
// (signal_serial_: Game::set_block, a comparator's new output, the beginning of a run of updates); a piece is
// remembered with the count it was asked at (wire_memo_, a small table by place), and one that is asked again at
// the same count is not asked. The update itself is not left out or moved - only its answer is known. A build with
// checks asks all the same, and stops if the answer is another.
void Game::wire_neighbor_changed(BlockState state, BlockPos pos) {
    WireMemo& memo = wire_memo_[wire_memo_slot(pos)];
    if (memo.serial == signal_serial_ && memo.state == state && memo.pos.x == pos.x && memo.pos.y == pos.y &&
        memo.pos.z == pos.z) {
        DCHECK(wire_survives(pos) && wire_target_strength(pos) == power_of(state));
        return;
    }
    if (wire_survives(pos)) {
        if (!wire_update_power(pos, state)) memo = {pos, signal_serial_, state};
    } else {
        drop_resources(state, pos);
        remove_block(pos);
    }
}

// RedstoneWireBlock.useWithoutItem: a click turns a cross into a dot and a dot into a cross - where it may be
// either - and the blocks its arms reached, or reach now, hear of it (updatesOnShapeChange).
Game::Used Game::use_wire(u32 pi, BlockPos pos, BlockState state) {
    if (!players_[pi].may_build()) return Used::kPass;
    if (!is_cross(state) && !is_dot(state)) return Used::kPass;
    const BlockState now = wire_connection_state(with_power(is_cross(state) ? kDefault : kCross, power_of(state)), pos);
    if (now == state) return Used::kPass;
    set_block(pos, now);
    const u32 block = world::block_of(wire::kFirst);
    for (const u32 dir : kHorizontal) {
        const BlockPos at = step(pos, dir);
        if (connected(state, dir) != connected(now, dir) && conducts(world_.block(at.x, at.y, at.z)))
            update_neighbors_at_except(at, block, world::opposite(dir));
    }
    return Used::kSuccess;
}

}  // namespace server
