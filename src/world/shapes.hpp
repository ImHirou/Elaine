// SPDX-License-Identifier: GPL-3.0-or-later
// The shape rules of a few block families as pure functions of block states - for the two that
// ask them: the game, when a block beside one of these changes (server/blocks/block_shapes.cpp), and
// world generation, when a tree or a template grows against a structure (worldgen/shape.hpp).
// Each function names the method of the 26.3 jar it follows:
//   StairBlock (getStairsShape, canTakeShape, isStairs)
//   FenceBlock (connectsTo, isSameFence), IronBarsBlock (attachsTo), WallBlock (connectsTo),
//   FenceGateBlock.connectsToDirection, Block.isExceptionForConnection
//   WallBlock (updateShape of a wall under a block: updateSides, makeWallState, shouldRaisePost)
//
// A family has one layout of properties (proto::gen::props; mcgen holds every block of it to
// that), and what a neighbour is to these blocks beyond its sturdy faces is a byte a state
// (world::state::kConnect).
#pragma once

#include <algorithm>
#include <iterator>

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
// `table`: st::kConnect, or what it was as the server started (generation's: world::start_tables).
inline bool connects(u32 kind, BlockState self, BlockState neighbour, u32 dir, const u8* table = st::kConnect) {
    const u32 c = table[neighbour];
    const bool face = !(c & st::kConnectException) && world::face_sturdy(neighbour, world::opposite(dir));
    // FenceGateBlock.connectsToDirection: a gate joins what stands in line with it.
    const bool gate = (c & (dir <= world::kSouth ? st::kConnectGateNS : st::kConnectGateWE)) != 0;
    switch (kind) {
        case block_kind::kFence:  // isSameFence: a fence, and wooden as this one is or is not
            return face || ((c & st::kConnectFence) && !((c ^ table[self]) & st::kConnectWoodenFence)) || gate;
        case block_kind::kBars: return face || (c & (st::kConnectBars | st::kConnectWall));
        default: return (c & st::kConnectWall) || face || (c & st::kConnectBars) || gate;  // a wall
    }
}

// ---- WallBlock: east, north, south (none, low, tall), up, waterlogged, west
enum : u32 { kSideNone, kSideLow, kSideTall };  // WallSide
inline constexpr u32 kWallStride[6] = {
    0, 0, props::wall::kNorthStride, props::wall::kSouthStride, props::wall::kWestStride, props::wall::kEastStride};
inline u32 wall_side(BlockState s, const BlockInfo& info, u32 dir) { return (s - info.first_state) / kWallStride[dir] % 3; }

// What a wall reads off the state on top of it, which stands at (x, ., z): which of the wall's parts
// the underside of its collision shape covers. A shape that is moved about in its block by where
// the block is (BlockBehaviour.Properties.offsetType: bamboo, pointed dripstone - two numbers of
// four bits off Mth.getSeed(x, 0, z)) covers what it covers there.
// `table`: as connects has it.
inline u32 wall_above(BlockState above, i32 x, i32 z, const u8* table = st::kWallAbove) {
    const u32 a = table[above];
    if (LIKELY(!(a & st::kWallAboveMoves))) return a;
    u64 seed = static_cast<u64>(static_cast<i64>(static_cast<i32>(static_cast<u32>(x) * 3129871u))) ^
               (static_cast<u64>(static_cast<i64>(z)) * 116129781ull);
    seed = seed * seed * 42317861ull + seed * 11ull;
    const u64 bits = static_cast<u64>(static_cast<i64>(seed) >> 16);
    const u32 at = static_cast<u32>(bits & 15) | static_cast<u32>((bits >> 8) & 15) << 4;
    const unsigned short* const row = std::lower_bound(std::begin(st::kWallMovedStates), std::end(st::kWallMovedStates), above);
    // (What a tag says of it, #wall_post_override, is in the state's own bits alone.)
    return st::kWallAboveMoved[static_cast<usize>(row - st::kWallMovedStates) * 256 + at] | (a & st::kPostOverride);
}

// WallBlock.updateShape(level, state, topPos, topNeighbour, north, east, south, west): the sides
// that are connected are tall where the block on top covers them, low where it does not
// (updateSides, makeWallState); then the post (shouldRaisePost).
// `a`: what the wall reads off the block on top of it (wall_above).
inline BlockState wall_block(const BlockInfo& info, bool waterlogged, u32 a, const bool connected[6]) {
    u32 side[6] = {};
    u32 state = info.first_state;
    for (u32 dir = world::kNorth; dir <= world::kEast; ++dir) {
        side[dir] = !connected[dir] ? kSideNone : ((a >> (dir - world::kNorth)) & 1) ? kSideTall : kSideLow;
        state += side[dir] * kWallStride[dir];
    }
    const bool n = side[world::kNorth] == kSideNone, s = side[world::kSouth] == kSideNone;
    const bool w = side[world::kWest] == kSideNone, e = side[world::kEast] == kSideNone;
    bool up;
    if (a & st::kWallPost) {  // a wall with a post stands on it
        up = true;
    } else if ((n && s && w && e) || n != s || w != e) {  // alone, an end or a corner
        up = true;
    } else if ((side[world::kNorth] == kSideTall && side[world::kSouth] == kSideTall) ||
               (side[world::kEast] == kSideTall && side[world::kWest] == kSideTall)) {
        up = false;
    } else {
        up = (a & (st::kPostOverride | st::kCoversPost)) != 0;
    }
    return static_cast<BlockState>(state + (up ? 0 : props::wall::kUpStride) +
                                   (waterlogged ? 0 : props::wall::kWaterloggedStride));
}

// ---- PistonHeadBlock.isFittingBase: a piston of the head's own kind that is out, the way the head points. Of both: facing (north,
// east, south, west, up, down) first, and what is left of two.
inline bool fits_head(BlockState head, BlockState base) {
    namespace phead = props::piston_head;
    const bool sticky = (head - phead::kFirst) % 2 != 0;  // PistonType: normal, sticky
    const BlockInfo& info = world::block_info_of(base);
    if (world::block_of(base) !=
        world::block_of(static_cast<BlockState>(sticky ? proto::gen::block::kStickyPiston : proto::gen::block::kPiston)))
        return false;
    const u32 at = base - info.first_state;
    return at / props::piston::kExtendedStride % 2 == 0 &&
           at / props::piston::kFacingStride % 6 == (head - phead::kFirst) / phead::kFacingStride;
}

}  // namespace world::shapes
