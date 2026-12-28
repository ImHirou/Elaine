// SPDX-License-Identifier: GPL-3.0-or-later
// The biomes of a section that are not all one, put together: out of 4096 numbers, and out of the cells they are made of.
//
// Since 26.4 a section holds the biome of every block (LevelChunkSection.getBiome; Strategy.createForBiomes: 16 x 16 x 16), and
// not of every cell of four blocks each way: what BiomeManager.getBiome made of the cells whenever it was asked - the nearest of
// the eight corners around a block, each moved a little by the seed - is made once, as the chunk is
// (CachedChunkBiomeResolver, the status `biomes`), and the cells are gone.
//
// A palette here has each biome once, in the order the blocks have them, and none that no block has. (Vanilla's has what its
// resolver came upon in an order of its own, and more bits an entry where more biomes were near than came to be in it: to who
// reads either it is the same.)
#pragma once

#include "world/chunk.hpp"

namespace world {

// Which biomes there are among 4096 and which of them each is: `index`, the place in `palette` of each. How many there are; 0:
// more than a palette has room for.
u32 index_biomes(const u16* ids, u8* index, u16* palette);

// A section's biomes out of 4096 network ids, by y << 8 | z << 4 | x. `alloc(bytes)` is where they are to lie. One that comes
// back with no bits has the one biome that `single` is then.
template <class Alloc>
BiomeSection pack_biomes(const u16* ids, u16& single, Alloc&& alloc) {
    alignas(64) u8 index[kSectionVolume];
    u16 palette[BiomeSection::kMostPalette];
    BiomeSection out;
    const u32 count = index_biomes(ids, index, palette);
    single = ids[0];
    if (count == 1) return out;
    out.bits = static_cast<u8>(count == 0 ? u32{BiomeSection::kDirectBits} : static_cast<u32>(std::bit_width(count - 1)));
    out.count = static_cast<u16>(count);
    out.data = static_cast<u8*>(alloc(out.bytes()));
    if (count == 0) {
        std::memcpy(out.data, ids, kSectionVolume * 2);
        return out;
    }
    std::memset(out.data + packed_bytes(out.bits), 0, kPackedSlack);
    pack_indices(index, out.bits, out.data);
    std::memcpy(out.data + BiomeSection::palette_at(out.bits), palette, count * 2);
    return out;
}

// The biome of each block of a section, of whatever it has.
void unpack_biomes(const BiomeSection& b, u16 single, u16* ids);

// Those of a chunk that is made out of an arena: its row of sections, once one of them has several.
inline BiomeSection* biome_row_in(ChunkArena& arena, u32 sections) {
    return new (arena.alloc(sizeof(BiomeSection) * sections)) BiomeSection[sections];
}

}  // namespace world
