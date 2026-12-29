// SPDX-License-Identifier: GPL-3.0-or-later
// The generator of a dimension made of noise - the overworld, the nether, the end, each by its
// preset (proto::gen::worldgen::kPresets): a chunk as vanilla's NoiseBasedChunkGenerator makes it
// from the world's seed and the chunk's position alone - its biomes (the `biomes` status) and its
// terrain (the `terrain` status). Called by workers, several chunks at once; what a call works
// with is its thread's own.
//
// And of one that is of layers, or of every state there is (a data pack's: FlatLevelSource, DebugLevelSource): what grows and
// stands in it comes by the same stages, on a ground that is the same everywhere (NoiseGenerator::Plain).
#pragma once

#include <memory>
#include <vector>

#include "world/block.hpp"
#include "world/chunk.hpp"
#include "world/generator.hpp"
#include "worldgen/feature.hpp"
#include "worldgen/locate.hpp"
#include "worldgen/pieces.hpp"
#include "worldgen/structure.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen {

class NoiseGenerator final : public world::ChunkGenerator {
  public:
    // `structures`: the structures the world has (worldgen/structure.hpp) - of which
    // it gets the ones src/worldgen makes. None: a world without structures.
    explicit NoiseGenerator(i64 seed, base::Bits structures = {}, u32 preset = settings::preset::kOverworld)
        : world_(seed, preset), placements_(world_, made_here(std::move(structures))) {}
    // A world that no noise makes, of a preset that has what one says beside its noise - its heights, its sea, its one biome -:
    // of layers (FlatLevelSource) with what grows and stands on them, or, where these are null, of every state of every block,
    // one beside the other (DebugLevelSource).
    NoiseGenerator(i64 seed, base::Bits structures, u32 preset, const world::FlatSettings* layers);
    // A world that can be made the quick ways (NoiseWorld::quick) is not always the quicker for it: what of a data pack's
    // functions there is no way for by cells is sampled for each of them that is looked at closely (CellPlans::sampled), where
    // vanilla samples it once. So a few chunks of such a world are made either way, ahead of any other, and it goes the way that
    // took less. (They come to the same.) For who makes a world, before anybody else has it.
    void take_the_quicker_way();
    std::span<const Decorator::Fill> fills() const {
        return plain_ ? std::span<const Decorator::Fill>(plain_->fills) : std::span<const Decorator::Fill>();
    }
    // What such a one stands on, for whoever asks it for a column; null: the noise's terrain.
    const Ground* ground() const { return plain_ ? &plain_->ground : nullptr; }
    // Whether there is nothing in it but its layers: world::FlatGenerator makes the same, and in one go.
    bool only_layers() const;

    // The chunk as the `biomes` and `terrain` statuses leave it, with the heightmaps a chunk keeps
    // from then on (Heightmap.primeHeightmaps, at the end of buildTerrain).
    bool staged() const override { return true; }
    bool has_starts() const override { return placements_.any(); }
    // The `structure_starts` status of the square's 256 chunks (ChunkGenerator.createStructures).
    world::GenStarts* make_starts(i32 sx, i32 sz) override;
    void make_base(i32 cx, i32 cz, const world::GenAround& around, world::GenChunk& out) override;
    void make_bases(i32 x0, i32 z0, const world::GenAround& around, world::GenChunk* const* area) override;
    // ChunkGenerator.applyBiomeDecoration for the four chunks in the middle of the area.
    void decorate(world::GenChunk* const* area, i32 x0, i32 z0, u32 pass, const world::GenAround& around) override;
    // (Drawn from the source a chunk's decoration has, begun anew: the same whenever the chunk is read.)
    void finalize_entities(const world::Chunk& c, std::span<const u8> records, base::ByteBuf& out) override;
    // (Of the starts about it, which are a function of the seed - only those of the structures that have boxes to keep are
    // looked for -, and a hut's by where its floor is.)
    bool find_structure_boxes(const world::Chunk& c, std::vector<world::StructureBox>& out) override;
    void upscale_cells(const u16* cells, i32 min_y, const world::CellsAround* kept, world::Chunk& c,
                       world::ChunkArena& arena) override;
    // ChunkGenerator.findNearestMapStructure, a step of it (worldgen/locate.hpp): until `search.done`.
    // A function of the seed and the search, like everything here: any worker may take any step.
    void locate(Search& search);
    // BiomeSource.findClosestBiome3d, likewise: until `search.done`.
    void locate_biome(BiomeSearch& search);
    // BiomeSource's, of one cell of four blocks, wherever it is (LevelReader.getUncachedNoiseBiome): some microseconds, on the
    // thread of whoever asks.
    u16 biome(i32 qx, i32 qy, i32 qz) const;
    // ...and of those that stand in rings, once for whoever asks again and again (worldgen/locate.hpp): the next of their
    // places, until `rings.done` - which it is with the first step where this world has none.
    void find_ring(RingStarts& rings);
    // A chunk of terrain alone, in one go: make_base, handed on as it is (tests and tools; a world's
    // chunks come by the stages above).
    bool generate_whole(world::LoadedChunk& out) override;
    i32 sea_level() const override { return world_.sea_level(); }
    i32 spawn_height() const override { return plain_ ? plain_->spawn_height : 64; }  // ChunkGenerator.getSpawnHeight
    // NoiseSpawnFinder: the block the climate picks for the world to begin around (the overworld's:
    // the settings of the others name no climate to begin in, and no world begins in them).
    bool spawn_origin(i32& x, i32& z) override;
    bool is_flat() const override { return plain_ && !plain_->every_state; }
    const NoiseWorld& world() const { return world_; }
    const StructurePlacements& placements() const { return placements_; }

  private:
    static base::Bits made_here(base::Bits structures) {
        structures.keep(ported_structures());
        return structures;
    }

    // What is there where no noise is: the ground of every chunk is the same.
    struct Plain {
        std::vector<u16> column;  // FlatLevelGeneratorSettings.getLayers, by height: air where a feature lays the layer...
        std::vector<Decorator::Fill> fills;  // ...which is one of these
        Ground ground{};                     // (the column)
        i16 height[world::heightmap::kCount] = {};
        i32 spawn_height = 0;
        u16 biome = 0;
        bool every_state = false;
    };
    static std::unique_ptr<const Plain> make_plain(const NoiseWorld& world, const world::FlatSettings* layers);
    void plain_base(i32 cx, i32 cz, world::GenChunk& out) const;

    NoiseWorld world_;
    StructurePlacements placements_;
    std::unique_ptr<const Plain> plain_;  // null: noise makes it
};

// DebugLevelSource.getBlockStateFor: from (1, 1) on, every other block, to the south and then to the east.
u16 every_state_at(i32 x, i32 z);
// DebugLevelSource.getEntityTypeFor: the other way, from (-8, -8) on. kNoId: nobody.
u32 every_entity_at(i32 x, i32 z);

// PlayerSpawnFinder.getLevelRespawnPos: where one could stand in a column - on top of the first block, from the ground
// down, whose upper face is whole, if that ground is no water's bed. `block(x, y, z)`: the blocks, by the same x and z;
// `min_y`, `height`: the dimension's; `under_ceiling`: where the look begins in one that has a ceiling (its generator's
// spawn height), and not at its highest block - kNoCeiling, of any other. False: nowhere.
// `tops`: the highest block of the column that counts for each of two heightmaps, where a chunk has them - in a world that runs
// it does, and a search over hundreds of columns of an ocean does not walk down from the top of the world three times in each
// (hundreds of blocks: now some more than the water is deep).
inline constexpr i32 kNoCeiling = INT32_MIN;
struct ColumnTops {
    static constexpr i32 kUnknown = INT32_MIN;
    i32 motion_blocking = kUnknown, world_surface = kUnknown;
};
template <class BlockAt>
bool spawn_in_column(i32 x, i32 z, i32 min_y, i32 height, i32 under_ceiling, BlockAt&& block, i32& stands, ColumnTops tops = {}) {
    namespace wg = proto::gen::worldgen;
    const i32 top_of_world = min_y + height - 1;
    // ChunkAccess.getHeight of three heightmaps: the highest block that counts for each.
    const auto highest = [&](u8 bit, i32 y) {
        while (y >= min_y && !(wg::kHeightmaps[block(x, y, z)] & bit)) --y;
        return y;
    };
    const i32 top = under_ceiling != kNoCeiling                    ? under_ceiling
                    : tops.motion_blocking != ColumnTops::kUnknown ? tops.motion_blocking
                                                                   : highest(wg::kMotionBlocking, top_of_world);
    if (top < min_y) return false;
    const i32 surface =
        tops.world_surface != ColumnTops::kUnknown ? tops.world_surface : highest(wg::kWorldSurface, top_of_world);
    // (Nothing over the surface counts for the ocean's floor: that is air.)
    if (surface <= top && surface > highest(wg::kOceanFloor, surface)) return false;
    for (i32 y = top + 1; y >= min_y; --y) {
        const u16 state = y > top_of_world ? world::kAir : block(x, y, z);
        if (world::flags_of(state) & world::state::kHasFluid) return false;
        if (!world::collision_face_full(state, 1)) continue;  // (Direction.UP)
        stands = y + 1;
        return true;
    }
    return false;
}

// PlayerSpawnFinder.getSpawnPosInChunk: the first column of a chunk - x, then z - where one could stand. `block(x, y, z)`: the
// chunk's blocks, by x and z within it. True: `spawn` is that place.
template <class BlockAt>
bool spawn_in_chunk(i32 chunk_x, i32 chunk_z, i32 min_y, i32 height, BlockAt&& block, i32 spawn[3]) {
    for (i32 x = 0; x < 16; ++x) {
        for (i32 z = 0; z < 16; ++z) {
            if (!spawn_in_column(x, z, min_y, height, kNoCeiling, block, spawn[1])) continue;
            spawn[0] = chunk_x * 16 + x;
            spawn[2] = chunk_z * 16 + z;
            return true;
        }
    }
    return false;
}

}  // namespace worldgen
