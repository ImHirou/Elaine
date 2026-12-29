// SPDX-License-Identifier: GPL-3.0-or-later
// A chunk's terrain looked at before it is done, for the tests that hold it to the jar's or one way of making it to the other:
// the noise alone, and the surface with nothing carved out of it. Each is made by a NoiseChunk of its own.
#pragma once

#include <algorithm>
#include <vector>

#include "world/bits.hpp"
#include "world/block.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/material.hpp"
#include "worldgen/noise.hpp"
#include "worldgen/terrain.hpp"

namespace terrain_steps {

using namespace worldgen;

// `f(index)` for each place of a volume in the order the jar's scripts have them in (DensityVolume.indexUnchecked: up, then along
// z, then along x), with where it lies in ours.
template <class F>
void in_vanillas_order(const Volume& v, F&& f) {
    for (i32 x = 0; x < v.size_x; ++x)
        for (i32 z = 0; z < v.size_z; ++z)
            for (i32 y = 0; y < v.size_y; ++y) f(v.index(x, y, z));
}

// The columns of the noise (NoiseChunk.prepareColumn), of a chunk that has been begun: `solid` where there is ground, of which
// nothing has been made yet.
inline void noise_alone(const NoiseWorld& world, NoiseChunk& chunk, Terrain& terrain, u16 solid) {
    if (world.quick()) {
        fill_from_noise(chunk, terrain);
        std::replace(terrain.blocks, terrain.blocks + usize{terrain.sections} * 4096, world.default_block(), solid);
    } else {
        fill_from_every_density(chunk, terrain, solid);
    }
    terrain.finish();
}

// The biome of every block, y << 8 | z << 4 | x from the lowest up, by the cells of the chunk and around it
// (ChunkAccess.fillBiomes).
inline std::vector<u16> biomes_of_blocks(const NoiseWorld& world, const BiomeGrid& grid, i32 cx, i32 cz) {
    const ZoomedBiomes biomes(grid, world.zoom_seed());
    std::vector<u16> out;
    out.reserve(static_cast<usize>(world.level_height()) * 256);
    for (i32 y = world.level_min_y(); y < world.level_min_y() + world.level_height(); ++y)
        for (i32 z = 0; z < 16; ++z)
            for (i32 x = 0; x < 16; ++x) out.push_back(biomes.at(cx * 16 + x, y, cz * 16 + z));
    return out;
}

}  // namespace terrain_steps
