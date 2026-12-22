// SPDX-License-Identifier: GPL-3.0-or-later
// Block entities with tags of a size, for the tests of what a chunk's packet does with too many of them.
#pragma once

#include <random>
#include <vector>

#include "world/dimension.hpp"

namespace world {

// {t:[B; ...]} in the network form, `n` bytes long, ten of which are not the array: of one value all over, or noise.
inline std::vector<u8> tag_of(u32 n, std::mt19937* noise = nullptr) {
    const u32 values = n - 10;
    std::vector<u8> tag{0x0A, 0x07, 0x00, 0x01, 't'};
    for (u32 shift = 32; shift;) tag.push_back(static_cast<u8>(values >> (shift -= 8)));
    for (u32 i = 0; i < values; ++i) tag.push_back(noise ? static_cast<u8>((*noise)()) : u8{7});
    tag.push_back(0);
    return tag;
}

// Where the `i`th block entity of chunk 0, 0 stands: row by row, from y = -60 up.
struct Spot {
    i32 x, y, z;
};
inline Spot spot_of(u32 i) { return {static_cast<i32>(i & 15), -60 + static_cast<i32>(i >> 8), static_cast<i32>(i >> 4 & 15)}; }

// `count` block entities in chunk 0, 0 with a tag of `n` bytes each, the first of them at place `from`.
inline void add_tagged(Dimension& dim, u32 from, u32 count, u32 n, std::mt19937* noise = nullptr) {
    for (u32 i = from; i < from + count; ++i) {
        const Spot at = spot_of(i);
        dim.add_block_entity(at.x, at.y, at.z, 7, i);
        dim.set_block_entity_tag(at.x, at.y, at.z, tag_of(n, noise));
    }
}

}  // namespace world
