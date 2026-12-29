// SPDX-License-Identifier: GPL-3.0-or-later
// Where a world's structures start: what vanilla's `structure_starts` chunk status goes by
// (ChunkGenerator.createStructures, ChunkGeneratorStructureState, the placements of the structure
// sets and Structure.GenerationContext of the 26.3 jar).
//
// A structure set says in which chunks one of its structures may start - one chunk in every
// square of so many, drawn from the seed and the square (RandomSpreadStructurePlacement), or the
// 128 places of the strongholds in rings around the origin (ConcentricRingsStructurePlacement) -
// and a chunk goes through the sets of its world in a fixed order, trying in each the structure
// a draw picks until one starts. Whether one starts is the structure's own question; what it may
// ask before a single chunk around it exists is here: the biome at a point and along a column
// (StartClimate), and - in terrain.hpp - a column of terrain.
//
// All of it is a function of the seed and the chunk; nothing of another chunk is read.
#pragma once

#include <span>
#include <string_view>
#include <vector>

#include "base/bits.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/terrain.hpp"

namespace world {
struct FlatSettings;  // world/generator.hpp
}

namespace worldgen {

// Structure.GenerationContext.makeRandom, and every source a placement draws from.
using StartRandom = WorldgenRandom<LegacyRandom>;

struct ChunkAt {
    i32 x, z;
    bool operator==(const ChunkAt&) const = default;
};

// The structures there are, by their place in the registry (the generated tables): vanilla's 52, those
// of the other dimensions among them. A set of them is a bit each. (Of names: worldgen/names.hpp.)
u32 structure_count();
std::string_view structure_name(u32 structure);  // "minecraft:buried_treasure"
u32 find_structure(std::string_view name);       // ~0u: there is none of that name
// The tags of the structures (data/minecraft/tags/worldgen/structure), by their place among them in
// the order of their names: "minecraft:village".
u32 structure_tag_count();
std::string_view structure_tag_name(u32 tag);
// The structures of the tag of that name, in the tag's order. False: there is no such tag.
bool structure_tag(std::string_view name, std::vector<u16>& out);
// The ones src/worldgen makes. A world has these, or fewer: of the program's the ones it was made with.
base::Bits ported_structures();
// ...and of the jar's those that this program makes, whatever packs are on: what a world keeps of the structures it was made
// with.
base::Bits own_structures();
u32 own_structure_count();  // the jar's are the numbers under it
// `own`: which of the program's a world has (WorldInfo::structures) - with those that data packs have brought, which a world has
// for as long as the pack is there. None of either in one that was made without structures.
base::Bits with_those_of_packs(base::Bits own);

// The climate a chunk's starts are asked of. ChunkGenerator.createStructures makes one sampler,
// with caches, for everything that may start in the chunk, and every question goes through it in
// the order it is asked: a cache answers by what it was asked before, and a search for a biome
// begins at the leaf the search before found (in vanilla, at whatever its thread searched last:
// a chunk here begins with none).
struct StartClimate {
    Sampler& sampler;      // begun anew for the chunk
    const Generation& of;  // the world's: whose functions, and which source of biomes
    i32 last = kNoLeaf;
    // FixedBiomeSource: the one biome of a world that no climate makes (`/place structure` in a flat one).
    i32 only = -1;

    // NoiseBiomeResolver.getNoiseBiome (BiomeSource.createResolver): the biome of a quart cell, its
    // climate asked at the one point.
    u16 biome(i32 qx, i32 qy, i32 qz);
    // Structure.GenerationContext.couldStructureExistInColumn: whether a cell of the column at
    // (x, z), from min_y up to max_y (blocks), has one of `biomes` - the column's climate asked as
    // one volume (createResolverForChunk), its cells searched from the bottom up to the first that has.
    bool could_exist_in_column(base::BitView biomes, i32 x, i32 z, i32 min_y, i32 max_y);
};

// What a thread knows of where the strongholds are: the context its searches ask the climate
// through, and the places it has found. (A world's placements are read by every worker at once and
// never change; what is found out late is each thread's own, and two threads find the same.)
struct RingSearch {
    Sampler sampler;
    std::vector<ChunkAt> found;  // by the stronghold's place in the rings
    std::vector<u8> known;

    explicit RingSearch(const Noises& noises) : sampler(noises) {}
};

// ChunkGeneratorStructureState: a world's structure sets and where their starts are.
class StructurePlacements {
  public:
    // `enabled`: a set of structures (proto::gen::worldgen::structure::kStructures). A structure that
    // is not enabled is in the world as one whose biomes a data pack emptied: it never starts, and
    // a set none of whose structures can start anywhere is none of the world's.
    // `flat`: of a world of layers (createForFlat): the sets it names, in its order, and rings that go by no seed.
    StructurePlacements(const NoiseWorld& world, base::Bits enabled, const world::FlatSettings* flat = nullptr);

    const base::Bits& enabled() const { return enabled_; }
    // possibleStructureSets, in the order in which a chunk tries them.
    std::span<const u16> order() const { return order_; }
    bool any() const { return any_; }
    // ChunkGeneratorStructureState.possibleStructureSets has the set.
    bool possible(u32 set) const { return possible_.has(set); }
    // Structure.biomes(): where a structure may start - nowhere, if it is not enabled.
    base::BitView biomes(u32 structure) const;

    // RandomSpreadStructurePlacement.getPotentialStructureChunk: the chunk of the set's square that (cx, cz) lies in.
    ChunkAt potential_chunk(u32 set, i32 cx, i32 cz) const;
    // StructurePlacement.isStructureChunk.
    bool is_structure_chunk(u32 set, i32 cx, i32 cz, RingSearch& search) const;
    // AbstractSpreadingStructurePlacement.applyAdditionalChunkRestrictions: the set's frequency.
    bool passes_frequency(u32 set, i32 cx, i32 cz) const;

    // ChunkGeneratorStructureState.getRingPositionsFor: the starts of the sets in rings - the game's one has 128 of them, and
    // here they are counted through, one set's behind the other's. Vanilla finds them all when a world is loaded; here each is
    // found when a chunk within its reach is first asked about (a search is 3249 questions about the climate).
    struct RingSet {
        u32 set, first, count;
    };
    std::span<const RingSet> ring_sets() const {
        return ring_sets_;
    }  // in the order a chunk tries them; none: this world has none
    u32 ring_count() const { return static_cast<u32>(rings_.size()); }
    ChunkAt ring(u32 index, RingSearch& search) const;

  private:
    struct Ring {
        i32 x, z;  // the chunk the rings alone put it in
        i64 fork;  // the seed of the source its search for a biome draws from
        u32 set;
    };
    void lay_rings(u32 set);
    bool placement_chunk(u32 set, i32 cx, i32 cz, RingSearch& search) const;

    const NoiseWorld& world_;
    base::Bits enabled_, possible_;  // the structures; the sets
    std::vector<u16> order_;
    i64 rings_seed_;  // concentricRingsSeed
    bool any_ = false;
    std::vector<RingSet> ring_sets_;
    std::vector<Ring> rings_;
    ChunkAt origin_{0, 0};  // ChunkGenerator.getOrigin, where a set asks for it (Placed::kOrigin)
};

// ChunkGenerator.createStructures: what a chunk tries, set by set. `attempt(ctx, structure)` makes
// the start of that structure in the chunk, or says that there is none (tryGenerateStructure). A
// set of several structures draws which to try, and again among the rest when that one does not
// start; one of which a structure has started in the chunk already - two sets may have one in common - is passed over
// (`started(ctx, structure)`: getStartForStructure). (One call a start that is tried: a handful a chunk at most.)
using StartAttempt = bool (*)(void* ctx, u32 structure);
void create_structures(const StructurePlacements& placements, i64 seed, i32 cx, i32 cz, RingSearch& search, StartAttempt attempt,
                       StartAttempt started, void* ctx);

}  // namespace worldgen
