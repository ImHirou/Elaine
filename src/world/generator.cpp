// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/generator.hpp"

#include <algorithm>

namespace world {

std::vector<FlatGenerator::Layer> FlatGenerator::default_layers() {
    namespace b = proto::gen::block;
    return {{static_cast<BlockState>(b::kBedrock), 1},
            {static_cast<BlockState>(b::kDirt), 2},
            {static_cast<BlockState>(b::kGrassBlock), 1}};
}

FlatGenerator::FlatGenerator(i32 min_y, u32 sections, std::vector<Layer> layers, u16 biome, bool begins)
    : min_y_(min_y), sections_(sections), biome_(biome), begins_(begins) {
    for (const Layer& l : layers) column_.insert(column_.end(), l.height, l.state);
}

void fill_layers(std::span<Section> sections, SectionAllocator& a, std::span<const BlockState> column) {
    for (usize si = 0; si < sections.size(); ++si) {
        Section& s = sections[si];
        const auto at = [&](u32 ly) {
            const usize y = si * 16 + ly;
            return y < column.size() ? column[y] : kAir;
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

void FlatGenerator::generate(Chunk& c, SectionAllocator& a) {
    std::fill_n(c.biome, c.sections_count, biome_);
    fill_layers({c.sections, c.sections_count}, a, column_);
}

}  // namespace world
