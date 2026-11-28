// SPDX-License-Identifier: GPL-3.0-or-later
// The shape rules of a few block families as pure functions of block states - for the two that
// ask them: the game, when a block beside one of these changes (server/block_shapes.cpp), and
// world generation, when a tree or a template grows against a structure (worldgen/shape.hpp).
// Each function names the method of the 26.3 jar it follows:
//   StairBlock (getStairsShape, canTakeShape, isStairs)
//   FenceBlock (connectsTo, isSameFence), IronBarsBlock (attachsTo), WallBlock (connectsTo),
//   FenceGateBlock.connectsToDirection, Block.isExceptionForConnection
//
// A family has one layout of properties (proto::gen::props; mcgen holds every block of it to
// that), and what a neighbour is to these blocks beyond its sturdy faces is a byte a state
// (world::state::kConnect).
#pragma once

#include "world/block.hpp"

namespace world::shapes {

namespace block_kind = proto::gen::block_kind;
namespace props = proto::gen::props;
namespace st = world::state;

// Direction.getCounterClockWise, for the horizontal ones.
inline constexpr u32 kCounterClockwise[6] = {0, 0, world::kWest, world::kEast, world::kSouth, world::kNorth};
inline bool same_axis(u32 a, u32 b) { return (a >> 1) == (b >> 1); }

// A boolean property is (true, false): the state with it true is the lower one.
inline bool flag(BlockState s, const BlockInfo& info, u32 stride) { return (s - info.first_state) / stride % 2 == 0; }
inline BlockState with_flag(BlockState s, const BlockInfo& info, u32 stride, bool value) {
    if (flag(s, info, stride) == value) return s;
    return static_cast<BlockState>(value ? s - stride : s + stride);
}

// ---- StairBlock: facing (north, south, west, east), half (top, bottom), shape, waterlogged
enum : u32 { kStraight, kInnerLeft, kInnerRight, kOuterLeft, kOuterRight };  // StairsShape
struct Stairs {
    u32 facing;  // a world::Direction
    bool top;
    u32 shape;
};
inline Stairs stairs_of(BlockState s, const BlockInfo& info) {
    const u32 off = s - info.first_state;
    return {world::kNorth + off / props::stairs::kFacingStride,
            off % props::stairs::kFacingStride / props::stairs::kHalfStride == 0,
            off % props::stairs::kHalfStride / props::stairs::kShapeStride};
}
inline BlockState with_stairs_shape(BlockState s, const BlockInfo& info, u32 shape) {
    const u32 now = (s - info.first_state) % props::stairs::kHalfStride / props::stairs::kShapeStride;
    return static_cast<BlockState>(s + (static_cast<i32>(shape) - static_cast<i32>(now)) *
                                           static_cast<i32>(props::stairs::kShapeStride));
}

// StairBlock.getStairsShape: stairs turn a corner where the stairs behind or in front of them
// stand across - unless the stairs on that side go on straight (canTakeShape). `beside(dir)`: the
// state of the block in that direction of the stairs.
template <class Beside>
u32 stairs_shape(u32 facing, bool top, Beside&& beside) {
    const auto stairs_at = [&](u32 dir, Stairs& out) {  // StairBlock.isStairs
        const BlockState s = beside(dir);
        const BlockInfo& info = world::block_info_of(s);
        if (info.kind != block_kind::kStairs) return false;
        out = stairs_of(s, info);
        return true;
    };
    const auto can_take_shape = [&](u32 dir) {
        Stairs n;
        return !stairs_at(dir, n) || n.facing != facing || n.top != top;
    };
    Stairs n;
    if (stairs_at(facing, n) && n.top == top && !same_axis(n.facing, facing) && can_take_shape(world::opposite(n.facing)))
        return n.facing == kCounterClockwise[facing] ? kOuterLeft : kOuterRight;
    if (stairs_at(world::opposite(facing), n) && n.top == top && !same_axis(n.facing, facing) && can_take_shape(n.facing))
        return n.facing == kCounterClockwise[facing] ? kInnerLeft : kInnerRight;
    return kStraight;
}

// ---- CrossCollisionBlock (fences, bars, panes): east, north, south, waterlogged, west
inline constexpr u32 kCrossStride[6] = {
    0, 0, props::cross::kNorthStride, props::cross::kSouthStride, props::cross::kWestStride, props::cross::kEastStride};

// FenceBlock.connectsTo, IronBarsBlock.attachsTo, WallBlock.connectsTo: does a block of `kind`
// (in state `self`) reach out to `neighbour`, the block in direction `dir` of it? To a whole
// face - unless the block is one that takes no arms -, to its own kind, and each to some of
// the others.
inline bool connects(u32 kind, BlockState self, BlockState neighbour, u32 dir) {
    const u32 c = st::kConnect[neighbour];
    const bool face = !(c & st::kConnectException) && world::face_sturdy(neighbour, world::opposite(dir));
    // FenceGateBlock.connectsToDirection: a gate joins what stands in line with it.
    const bool gate = (c & (dir <= world::kSouth ? st::kConnectGateNS : st::kConnectGateWE)) != 0;
    switch (kind) {
        case block_kind::kFence:  // isSameFence: a fence, and wooden as this one is or is not
            return face || ((c & st::kConnectFence) && !((c ^ st::kConnect[self]) & st::kConnectWoodenFence)) || gate;
        case block_kind::kBars: return face || (c & (st::kConnectBars | st::kConnectWall));
        default: return (c & st::kConnectWall) || face || (c & st::kConnectBars) || gate;  // a wall
    }
}

}  // namespace world::shapes
