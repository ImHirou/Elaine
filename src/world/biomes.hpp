// SPDX-License-Identifier: GPL-3.0-or-later
// The biomes of a section that are set anew, a cell after the other: what a PalettedContainer over them comes to hold, and in
// which order its palette is - which goes out as it is (ClientboundChunksBiomesPacket), and so is told as vanilla would tell it.
//
//   LevelChunkSection.fillBiomesFromNoise   "this.biomes.recreate()", then every cell, x by y by z
//   PalettedContainer.recreate              a new one of the first entry the old palette had, whether a cell has it or not
//   LinearPalette.idFor, onResize           a palette of 1, 2, 4, 8 entries; one that is full makes room for twice as many:
//                                           what the cells hold by then, in their order, and the new one behind it
//   (more than eight: the registry's own ids, and no palette)
#pragma once

#include "world/chunk.hpp"

namespace world {

class BiomeFill {
  public:
    explicit BiomeFill(u16 first) {
        made_.count = 1;
        made_.palette[0] = first;
    }
    // `cell`: y << 4 | z << 2 | x.
    void set(u32 cell, u16 biome) {
        u32 at = 0;
        while (at < made_.count && made_.palette[at] != biome) ++at;
        if (at == made_.count) {
            if (made_.count == room_) {
                // (As many as there are cells, each in one: this cell gives up its own, and there is room again.)
                if (room_ == 64) made_.index[cell] = made_.index[cell ^ 1];
                grow();
                at = made_.count;
            }
            made_.palette[made_.count++] = biome;
        }
        made_.index[cell] = static_cast<u8>(at);
    }
    // What the section has of it: its one biome - `count` 0 -, or the palette and the cells.
    BiomeSection take(u16& single) const {
        single = made_.palette[0];
        BiomeSection out = made_;
        if (out.count == 1) out.count = 0;
        return out;
    }

  private:
    void grow() {
        BiomeSection next;
        for (u32 cell = 0; cell < 64; ++cell) {
            const u16 biome = made_.palette[made_.index[cell]];
            u32 at = 0;
            while (at < next.count && next.palette[at] != biome) ++at;
            if (at == next.count) next.palette[next.count++] = biome;
            next.index[cell] = static_cast<u8>(at);
        }
        made_ = next;
        room_ = room_ < 8 ? room_ * 2 : 64;
    }

    BiomeSection made_;
    u32 room_ = 1;
};

// The same cells over a palette that has each biome once, and none that no cell has. `single`: the one of a section whose count
// comes out as nought.
inline BiomeSection biomes_repacked(const BiomeSection& b, u16& single) {
    BiomeSection out;
    for (u32 cell = 0; cell < 64; ++cell) {
        const u16 biome = b.palette[b.index[cell]];
        u32 at = 0;
        while (at < out.count && out.palette[at] != biome) ++at;
        if (at == out.count) out.palette[out.count++] = biome;
        out.index[cell] = static_cast<u8>(at);
    }
    single = out.palette[0];
    if (out.count == 1) out.count = 0;
    return out;
}

// PalettedContainer.pack: what is written of a section - no biome that none of its cells has.
inline BiomeSection biomes_to_keep(const BiomeSection& b, u16& single) {
    bool used[64] = {};
    for (const u8 i : b.index) used[i] = true;
    bool all = true;
    for (u32 i = 0; i < b.count; ++i) all &= used[i];
    return b.count == 0 || all ? b : biomes_repacked(b, single);
}

}  // namespace world
