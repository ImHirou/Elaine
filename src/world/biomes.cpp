// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/biomes.hpp"

#include <bit>

namespace world {

u32 index_biomes(const u16* ids, u8* index, u16* palette) {
    // (Blocks beside each other have the same nearly always: only where it changes is it looked up, in a table that is never more
    // than half full. No biome has the number 0xFFFF: a registry ends before it.)
    constexpr u32 kSlots = 2 * BiomeSection::kMostPalette;
    constexpr u16 kFree = 0xFFFF;
    u16 known[kSlots];
    u8 place[kSlots];
    std::fill_n(known, kSlots, kFree);
    u32 count = 0;
    u16 last = kFree;
    u8 at = 0;
    for (u32 i = 0; i < kSectionVolume; ++i) {
        const u16 id = ids[i];
        if (UNLIKELY(id != last)) {
            u32 slot = (id * 0x9E3779B1u) >> 23;  // (nine bits: kSlots)
            static_assert(kSlots == 1u << 9);
            while (known[slot] != id && known[slot] != kFree) slot = (slot + 1) & (kSlots - 1);
            if (known[slot] == kFree) {
                if (count == BiomeSection::kMostPalette) return 0;
                known[slot] = id;
                place[slot] = static_cast<u8>(count);
                palette[count++] = id;
            }
            last = id;
            at = place[slot];
        }
        index[i] = at;
    }
    return count;
}

void unpack_biomes(const BiomeSection& b, u16 single, u16* ids) {
    if (b.bits == 0) {
        std::fill_n(ids, kSectionVolume, single);
    } else if (b.bits == BiomeSection::kDirectBits) {
        std::memcpy(ids, b.data, kSectionVolume * 2);
    } else {
        alignas(64) u8 index[kSectionVolume];
        unpack_indices(b.data, b.bits, index);
        const u16* const palette = b.palette();
        for (u32 i = 0; i < kSectionVolume; ++i) ids[i] = palette[index[i]];
    }
}

}  // namespace world
