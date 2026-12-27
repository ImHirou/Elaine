// SPDX-License-Identifier: GPL-3.0-or-later
// Which of its variants an animal comes as where it spawns (VariantUtils.selectVariantToSpawn), where a data pack has a say in
// it: each variant's `spawn_conditions`, as they stand in its file.
//
// Of the jar's own the answer is a table by the biome, one a kind (gen::mobs, gen::worldgen::structure), and that is what is
// asked as long as no pack touches the kind: then variant_choice is null for it. Else the choice is made of all there are, the
// jar's and the packs', as vanilla makes it. (tests/unit/packs/variants_test.cpp holds the two to one another, for every biome.)
#pragma once

#include <vector>

#include "base/types.hpp"

namespace entity {

// Whose. Each is a registry of its own.
enum VariantsOf : u8 {
    kCowVariants,
    kPigVariants,
    kChickenVariants,
    kFrogVariants,
    kCatVariants,
    kWolfVariants,
    kNautilusVariants
};
inline constexpr u32 kVariantRegistries = 7;

// What of a place the conditions ask (SpawnContext).
struct SpawnPlace {
    u32 biome;
    double moon;  // DimensionType.MOON_BRIGHTNESS_PER_PHASE[MOON_PHASE]
};

struct VariantChoice {
    static constexpr u32 kNothing = ~0u;
    // PriorityProvider.Selector: what makes a variant eligible, and what that counts. A variant has any number of them, and is
    // there once for each that holds.
    struct Selector {
        enum When : u8 {
            kAlways,
            kBiome,      // BiomeCheck: one of the set of biomes `set`
            kStructure,  // StructureCheck: in a piece of one of the set of structures `set`
            kMoon,       // MoonBrightnessCheck: from `least` to `most`
        };
        i32 priority;
        u16 variant;
        When when;
        u32 set;
        double least, most;
    };
    std::vector<Selector>
        selectors;  // the highest priority first, and of one priority in the registry's order, as vanilla has it
    // The sets, a bit a number: each `biome_words` or `structure_words` long.
    std::vector<u64> biomes, structures;
    u32 biome_words = 0, structure_words = 0;

    bool has_biome(u32 set, u32 biome) const {
        return biome < biome_words * 64 && (biomes[usize{set} * biome_words + (biome >> 6)] >> (biome & 63) & 1) != 0;
    }
    bool has_structure(u32 set, u32 structure) const {
        return structure < structure_words * 64 &&
               (structures[usize{set} * structure_words + (structure >> 6)] >> (structure & 63) & 1) != 0;
    }

    // PriorityProvider.pick: of those that hold where it stands one of the highest priority, by a draw - "Util.getRandomSafe":
    // where none does there is no draw, and it stays what its kind is made as: kNothing. `in_piece(has)`: whether the place is in
    // a piece of a structure that has(structure) says yes of. `next_int(bound)`: the level's.
    template <class InPiece, class NextInt>
    u32 pick(const SpawnPlace& at, InPiece&& in_piece, NextInt&& next_int) const {
        const auto holds = [&](const Selector& s) {
            switch (s.when) {
                case Selector::kAlways: return true;
                case Selector::kBiome: return has_biome(s.set, at.biome);
                case Selector::kStructure:
                    return static_cast<bool>(in_piece([&](u32 which) { return has_structure(s.set, which); }));
                case Selector::kMoon: return at.moon >= s.least && at.moon <= s.most;
            }
            return false;
        };
        // Those that hold are looked for twice, for none is kept: first how many there are, then the one that is drawn.
        u32 first = 0, end = 0, count = 0;
        for (u32 i = 0; i < selectors.size(); ++i) {
            if (count != 0 && selectors[i].priority != selectors[first].priority) break;
            if (!holds(selectors[i])) continue;
            if (count++ == 0) first = i;
            end = i + 1;
        }
        if (count == 0) return kNothing;
        u32 left = static_cast<u32>(next_int(count));
        for (u32 i = first; i < end; ++i)
            if (holds(selectors[i]) && left-- == 0) return selectors[i].variant;
        return kNothing;
    }
};

// Null: the jar's hold, and are asked of the tables. Read once, before the world is opened (server/packs/read/variants.cpp).
extern constinit const VariantChoice* variant_choice[kVariantRegistries];

}  // namespace entity
