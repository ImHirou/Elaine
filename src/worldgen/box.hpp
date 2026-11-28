// SPDX-License-Identifier: GPL-3.0-or-later
// A box of blocks: vanilla's BoundingBox.
#pragma once

#include <algorithm>

#include "base/types.hpp"

namespace worldgen {

// BoundingBox: blocks, both corners in it.
struct Box {
    i32 x0, y0, z0, x1, y1, z1;

    // BoundingBox.intersects(minX, minZ, maxX, maxZ): whatever the heights.
    bool intersects(i32 min_x, i32 min_z, i32 max_x, i32 max_z) const {
        return x1 >= min_x && x0 <= max_x && z1 >= min_z && z0 <= max_z;
    }
    bool intersects(const Box& o) const {
        return x1 >= o.x0 && x0 <= o.x1 && z1 >= o.z0 && z0 <= o.z1 && y1 >= o.y0 && y0 <= o.y1;
    }
    Box inflated(i32 by) const { return {x0 - by, y0 - by, z0 - by, x1 + by, y1 + by, z1 + by}; }
    // BoundingBox.encapsulate
    void take_in(const Box& o) {
        x0 = std::min(x0, o.x0), y0 = std::min(y0, o.y0), z0 = std::min(z0, o.z0);
        x1 = std::max(x1, o.x1), y1 = std::max(y1, o.y1), z1 = std::max(z1, o.z1);
    }
    // BoundingBox.isInside
    bool contains(i32 x, i32 y, i32 z) const { return x >= x0 && x <= x1 && z >= z0 && z <= z1 && y >= y0 && y <= y1; }
    bool operator==(const Box&) const = default;
};

}  // namespace worldgen
