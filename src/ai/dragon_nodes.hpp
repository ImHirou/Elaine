// SPDX-License-Identifier: GPL-3.0-or-later
// The way the dragon of the end flies by: EnderDragon's twenty-four nodes in three rings about the middle of the end - twelve
// at sixty blocks, eight at forty, four at twenty -, which of them are next to which, and its search from one to another
// (findClosestNode, findPath, reconstructPath). It is no PathFinder: a graph of its own over vanilla's BinaryHeap and Node.
#pragma once

#include <vector>

#include "ai/path.hpp"
#include "proto/wire.hpp"

namespace ai {

inline constexpr u32 kDragonNodes = 24;

struct DragonNodes {
    proto::BlockPos at[kDragonNodes];

    // How high the ground is about where a node goes ("getHeightmapPos(MOTION_BLOCKING_NO_LEAVES, ...).getY()"), of the
    // twenty-four in their order: a node is five blocks over that - one of the ring at forty fifteen -, and no lower than 73.
    template <class GroundAt>
    void make(GroundAt&& ground_at) {
        for (u32 i = 0; i < kDragonNodes; ++i) {
            const proto::BlockPos p = column(i);
            const i32 y = ground_at(p.x, p.z) + (i >= 12 && i < 20 ? 15 : 5);
            at[i] = {p.x, y > 73 ? y : 73, p.z};
        }
    }
    static proto::BlockPos column(u32 i);  // the x and z of a node

    // findClosestNode(x, y, z): the nearest to a block. `towers`: there are crystals yet, and it may go by the outer ring;
    // else it keeps to the inner two. (Nearer than a hundred blocks: what is further from all of them is by the first of all.)
    u32 closest(i32 x, i32 y, i32 z, bool towers) const;
    // findPath(from, to, finalNode): the nodes from the one to the other, both among them, `last` behind them where there is
    // one. False: null - it is nowhere nearer than it was.
    bool find_path(PathScratch& s, u32 from, u32 to, const proto::BlockPos* last, bool towers,
                   std::vector<proto::BlockPos>& path) const;
};

}  // namespace ai
