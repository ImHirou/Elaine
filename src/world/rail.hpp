// SPDX-License-Identifier: GPL-3.0-or-later
// A rail as its state says it lies: RailShape, BaseRailBlock.isRail, PoweredRailBlock.POWERED (26.3). Arithmetic on the layout
// the generator checks (gen_game.STATE_LAYOUTS). Who shapes a rail: server/redstone/rails.cpp; who runs on one:
// phys/minecart.cpp.
#pragma once

#include "world/block.hpp"

namespace world::rail {

namespace props = proto::gen::props;
namespace block_kind = proto::gen::block_kind;

// RailShape, in its own order.
enum Shape : u32 {
    kNorthSouth,
    kEastWest,
    kAscEast,
    kAscWest,
    kAscNorth,
    kAscSouth,
    kSouthEast,
    kSouthWest,
    kNorthWest,
    kNorthEast
};

// BaseRailBlock.isRail: "state.is(BlockTags.RAILS) && state.getBlock() instanceof BaseRailBlock"
inline bool is_rail(BlockState s) {
    const u32 kind = block_info_of(s).kind;
    return (kind == block_kind::kRail || kind == block_kind::kPoweredRail || kind == block_kind::kDetectorRail) &&
           is(s, tag::block::kRails);
}
inline bool is_straight(const BlockInfo& info) { return info.kind != block_kind::kRail; }  // BaseRailBlock.isStraight
inline u32 shape_of(BlockState s, const BlockInfo& info) {
    // (the stride is the same in both)
    static_assert(props::rail::kShapeStride == props::powered_rail::kShapeStride);
    return (s - info.first_state) / props::rail::kShapeStride % (is_straight(info) ? 6 : 10);
}
constexpr bool is_slope(u32 shape) { return shape >= kAscEast && shape <= kAscSouth; }  // RailShape.isSlope
// Of a rail that carries a signal - a powered one, an activator, a detector: is it on?
inline bool powered(BlockState s, const BlockInfo& info) {
    return (s - info.first_state) / props::powered_rail::kPoweredStride == 0;
}

}  // namespace world::rail
