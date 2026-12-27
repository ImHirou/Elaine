// SPDX-License-Identifier: GPL-3.0-or-later
// PortalShape (net.minecraft.world.level.portal, 26.3: findEmptyPortalShape, findPortalShape, findAnyShape, calculateBottomLeft,
// calculateWidth, getDistanceUntilEdgeAboveFrame, calculateHeight, hasTopFrame, getDistanceUntilTop): the frame of a nether
// portal, for whoever has one lit (server/blocks/portal_blocks.cpp) and for both who ask a block of one whether it stays - the
// game, and world generation where a data pack's template has a portal in it (worldgen/shape_rules.hpp).
//
// A template over whoever can say what is where: block(x, y, z), min_y(), and is(state, tag) - a tag as it is there.
#pragma once

#include <algorithm>

#include "world/block.hpp"

namespace world {

// A frame of obsidian about air, fire or portal - 2 to 21 wide, 3 to 21 high - in one of the two axes, from its lowest corner on
// the side `right` comes from (WEST of a frame along X, SOUTH of one along Z), with how many of its blocks are portal already.
struct PortalShape {
    static constexpr i32 kMinWidth = 2, kMaxWidth = 21, kMinHeight = 3, kMaxHeight = 21;
    enum : u32 { kAxisX, kAxisZ };  // Direction.Axis of the two a portal stands in: X (its blocks go from east to west) or Z
    struct At {
        i32 x, y, z;
        At step(u32 dir, i32 n = 1) const { return {x + kStepX[dir] * n, y + kStepY[dir] * n, z + kStepZ[dir] * n}; }
    };
    u32 axis = kAxisX;
    u32 right = kWest;      // rightDir
    i32 portal_blocks = 0;  // numPortalBlocks
    At bottom_left{0, 0, 0};
    i32 height = 0, width = 0;

    bool valid() const { return width >= kMinWidth && width <= kMaxWidth && height >= kMinHeight && height <= kMaxHeight; }
    bool complete() const { return valid() && portal_blocks == width * height; }

    static bool nether_portal(BlockState s) { return block_info_of(s).kind == proto::gen::block_kind::kNetherPortal; }
    // PortalShape.FRAME: "state.is(BlockTags.NETHER_PORTAL_FRAME)" - obsidian.
    template <class Level>
    static bool frame(Level& level, At at) {
        return level.is(level.block(at.x, at.y, at.z), tag::block::kNetherPortalFrame);
    }
    // PortalShape.isEmpty: "state.isAir() || state.is(BlockTags.FIRE) || state.is(Blocks.NETHER_PORTAL)".
    template <class Level>
    static bool empty(Level& level, BlockState s) {
        return is_air(s) || level.is(s, tag::block::kFire) || nether_portal(s);
    }

    // getDistanceUntilEdgeAboveFrame: how far, from `pos` in `dir`, the row runs over obsidian until obsidian stands in
    // it - 0 where it runs into anything else, or over anything else, or 22 blocks.
    template <class Level>
    static i32 edge_above_frame(Level& level, At pos, u32 dir) {
        for (i32 width = 0; width <= 21; ++width) {
            const At at = pos.step(dir, width);
            if (!empty(level, level.block(at.x, at.y, at.z))) return frame(level, at) ? width : 0;
            if (!frame(level, {at.x, at.y - 1, at.z})) return 0;
        }
        return 0;
    }
    // calculateBottomLeft: down through what is empty - 21 blocks at the most, not below the world - then to the edge
    // on the left. False: there is none.
    template <class Level>
    static bool bottom_left_of(Level& level, u32 right, At pos, At& out) {
        const i32 min_y = std::max(level.min_y(), pos.y - 21);
        while (pos.y > min_y && empty(level, level.block(pos.x, pos.y - 1, pos.z))) --pos.y;
        const u32 left = opposite(right);
        const i32 edge = edge_above_frame(level, pos, left) - 1;
        if (edge < 0) return false;
        out = pos.step(left, edge);
        return true;
    }
    // getDistanceUntilTop: up the rows, each with obsidian at both ends and nothing but what is empty between - the
    // portal blocks of them counted.
    template <class Level>
    static i32 distance_until_top(Level& level, At bottom_left, u32 right, i32 width, i32& portal_blocks) {
        for (i32 height = 0; height < 21; ++height) {
            const At row{bottom_left.x, bottom_left.y + height, bottom_left.z};
            if (!frame(level, row.step(right, -1))) return height;
            if (!frame(level, row.step(right, width))) return height;
            for (i32 i = 0; i < width; ++i) {
                const At at = row.step(right, i);
                const BlockState s = level.block(at.x, at.y, at.z);
                if (!empty(level, s)) return height;
                if (nether_portal(s)) ++portal_blocks;
            }
        }
        return 21;
    }
    // hasTopFrame
    template <class Level>
    static bool top_frame(Level& level, At bottom_left, u32 right, i32 width, i32 height) {
        const At row{bottom_left.x, bottom_left.y + height, bottom_left.z};
        for (i32 i = 0; i < width; ++i)
            if (!frame(level, row.step(right, i))) return false;
        return true;
    }
    // findAnyShape
    template <class Level>
    static PortalShape any(Level& level, At pos, u32 axis) {
        PortalShape shape;
        shape.axis = axis;
        shape.right = axis == kAxisX ? kWest : kSouth;
        if (!bottom_left_of(level, shape.right, pos, shape.bottom_left)) {
            shape.bottom_left = pos;
            return shape;
        }
        // calculateWidth
        const i32 width = edge_above_frame(level, shape.bottom_left, shape.right);
        if (width < kMinWidth || width > kMaxWidth) return shape;
        shape.width = width;
        // calculateHeight
        const i32 height = distance_until_top(level, shape.bottom_left, shape.right, width, shape.portal_blocks);
        shape.height =
            height < kMinHeight || height > kMaxHeight || !top_frame(level, shape.bottom_left, shape.right, width, height)
                ? 0
                : height;
        return shape;
    }
    // findEmptyPortalShape: findPortalShape with "shape.isValid() && shape.numPortalBlocks == 0" - in the axis asked
    // for, else in the other.
    template <class Level>
    static bool find_empty(Level& level, At pos, u32 preferred, PortalShape& out) {
        const auto empty_frame = [](const PortalShape& s) { return s.valid() && s.portal_blocks == 0; };
        out = any(level, pos, preferred);
        if (empty_frame(out)) return true;
        out = any(level, pos, preferred == kAxisX ? kAxisZ : kAxisX);
        return empty_frame(out);
    }

    // NetherPortalBlock.updateShape: "boolean wrongAxis = axis != updateAxis && updateAxis.isHorizontal(); return !wrongAxis &&
    // !neighbourState.is(this) && !PortalShape.findAnyShape(level, pos, axis).isComplete() ? Blocks.AIR.defaultBlockState() :
    // super.updateShape(...)" - a block of a portal whose frame is no longer whole is air, as soon as a neighbour above, below or
    // in its own plane changes.
    template <class Level>
    static BlockState block_beside(Level& level, BlockState state, At pos, u32 dir, BlockState neighbour) {
        const u32 axis = axis_of(state), update_axis = dir == kWest || dir == kEast ? kAxisX : kAxisZ;
        const bool wrong_axis = dir >= kNorth && axis != update_axis;
        if (wrong_axis || nether_portal(neighbour) || any(level, pos, axis).complete()) return state;
        return kAir;
    }
    static u32 axis_of(BlockState s) {
        return (s - block_info_of(s).first_state) / proto::gen::props::nether_portal::kAxisStride;
    }
};

}  // namespace world
