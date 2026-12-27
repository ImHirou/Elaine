// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/generator.hpp"

#include <cmath>

namespace world {

std::vector<FlatGenerator::Layer> FlatGenerator::default_layers() {
    namespace b = proto::gen::block;
    return {{static_cast<BlockState>(b::kBedrock), 1},
            {static_cast<BlockState>(b::kDirt), 2},
            {static_cast<BlockState>(b::kGrassBlock), 1}};
}

FlatGenerator::FlatGenerator(i32 min_y, u32 sections, std::vector<Layer> layers, u16 biome)
    : min_y_(min_y), sections_(sections), biome_(biome) {
    for (const Layer& l : layers) column_.insert(column_.end(), l.height, l.state);
}

void FlatGenerator::generate(Chunk& c, SectionAllocator& a) {
    for (u32 si = 0; si < c.sections_count; ++si) {
        c.biome[si] = biome_;
        Section& s = c.sections[si];
        const auto at = [&](u32 ly) {
            const usize y = static_cast<usize>(si) * 16 + ly;
            return y < column_.size() ? column_[y] : kAir;
        };
        bool same = true;
        for (u32 ly = 1; ly < 16; ++ly) same &= at(ly) == at(0);
        if (same) {
            s.fill(a, at(0));
            continue;
        }
        BlockState states[Section::kVolume];
        for (u32 ly = 0; ly < 16; ++ly) std::fill_n(states + ly * 256, 256, at(ly));
        s.assign(a, states);
    }
}

// "GRID_WIDTH = Mth.ceil(Mth.sqrt((float)ALL_BLOCKS.size())); GRID_HEIGHT = Mth.ceil((float)ALL_BLOCKS.size() /
// (float)GRID_WIDTH)"
// - and ALL_BLOCKS are the states of each block in the order of the registry, which is the order of their numbers.
BlockState DebugGenerator::state_at(i32 x, i32 z) {
    static const i32 kAll = static_cast<i32>(state::kCount);
    static const i32 kWide = static_cast<i32>(std::ceil(std::sqrt(static_cast<float>(kAll))));
    static const i32 kLong = static_cast<i32>(std::ceil(static_cast<float>(kAll) / static_cast<float>(kWide)));
    if (x <= 0 || z <= 0 || x % 2 == 0 || z % 2 == 0) return kAir;
    x /= 2, z /= 2;
    if (x > kWide || z > kLong) return kAir;
    const i32 index = x * kWide + z;
    return index < kAll ? static_cast<BlockState>(index) : kAir;
}

void DebugGenerator::generate(Chunk& c, SectionAllocator& a) {
    for (u32 si = 0; si < c.sections_count; ++si) c.biome[si] = biome_;
    // (Of a dimension that does not reach so far there is nothing: "level.setBlock" outside of it does nothing.)
    for (const i32 y : {kBarriers, kHeight}) {
        const i32 at = y - min_y_;
        if (at < 0 || at >= static_cast<i32>(c.sections_count) * 16) continue;
        for (u32 lz = 0; lz < 16; ++lz)
            for (u32 lx = 0; lx < 16; ++lx) {
                const BlockState s = y == kBarriers ? static_cast<BlockState>(proto::gen::block::kBarrier)
                                                    : state_at(c.x * 16 + static_cast<i32>(lx), c.z * 16 + static_cast<i32>(lz));
                if (s != kAir) c.sections[at >> 4].set(a, Section::index(lx, static_cast<u32>(at) & 15, lz), s);
            }
    }
}

}  // namespace world
