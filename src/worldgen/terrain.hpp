// SPDX-License-Identifier: GPL-3.0-or-later
// A chunk's terrain: what vanilla's `terrain` chunk status makes of a chunk
// (net.minecraft.world.level.levelgen.NoiseBasedChunkGenerator.buildTerrain of the 26.3 jar) - the
// shape of the ground out of the density and the aquifers (doFill), then the surface and the caves.
//
// Three things take part, as in vanilla:
//   NoiseWorld  what a dimension has one of: the preset it is made by (the overworld's noise
//               settings, the nether's, the end's) and what follows from its rows (Generation), its
//               noises and the random sources its parts draw from (RandomState)
//   NoiseChunk  what one chunk's making has: a context for the density functions, with its
//               caches, and the chunk's aquifer (NoiseChunk)
//   Terrain     the chunk as it is while it is made: blocks, the two heightmaps generation goes
//               by, the places whose fluid is to be let flow (a ProtoChunk)
// All of it is a function of the seed and the chunk's position; nothing of another chunk is read.
#pragma once

#include <vector>

#include "worldgen/aquifer.hpp"
#include "worldgen/cells.hpp"
#include "worldgen/generation.hpp"

namespace worldgen {

namespace settings = proto::gen::worldgen;  // (the presets, the blocks and biomes vanilla's code names)

// The preset of one of the game's three dimensions, by the name of its settings ("nether": noise_settings/nether.json) - whatever
// a data pack has put in that place. ~0u: there is none.
inline u32 preset_named(std::string_view name) {
    for (u32 i = 0; i < std::size(settings::jar::kPresets); ++i)
        if (settings::jar::kPresets[i].name == name) return i;
    return ~0u;
}

class NoiseWorld {
  public:
    // `plain`: its chunks are made the plain way, whatever its functions are: what the quick ways are held to (quick(), below).
    // `features`: Generation's `own`.
    explicit NoiseWorld(i64 seed, u32 preset = settings::preset::kOverworld, bool plain = false,
                        std::shared_ptr<const FeatureOrder> features = nullptr);

    i64 seed() const { return seed_; }
    // The seed as clients are told it, and as the biome of a block is zoomed by (BiomeManager).
    i64 zoom_seed() const { return zoom_seed_; }
    const settings::Preset& preset() const { return *preset_; }
    u32 preset_id() const { return static_cast<u32>(preset_ - settings::kPresets.data()); }
    // What has been worked out of the preset's rows.
    const Generation& generation() const { return *generation_; }
    // No other world has it, nor will: what a thread keeps of a world it keeps by this. (Its address the next one may have.)
    u64 number() const { return number_; }
    // NoiseSettings, as far as they lie in the dimension (clampToHeightAccessor): where the noise is - what the terrain is made
    // in. A data pack's may have none there: then a chunk is air and nothing else.
    i32 min_y() const { return preset_->min_y; }
    i32 height() const { return preset_->height; }
    // WorldGenerationContext.getGenDepth, from min_y() up: what the carvers go by. (More than height() where the noise of a
    // pack's settings begins under its dimension.)
    i32 gen_depth() const { return preset_->gen_depth; }
    // ChunkGenerator.getGenDepth: how high its settings say it is, whatever of that lies in the dimension.
    i32 generator_depth() const { return preset_->height + preset_->noise_under + preset_->noise_over; }
    // The dimension's own (LevelHeightAccessor): what a chunk has sections for, and features and
    // structures go by. The nether and the end are twice as tall as their noise.
    i32 level_min_y() const { return preset_->level_min_y; }
    i32 level_height() const { return preset_->level_height; }
    u32 level_sections() const { return static_cast<u32>(preset_->level_height) / 16; }
    i32 sea_level() const { return preset_->sea_level; }
    u16 default_block() const { return preset_->default_block; }
    u16 default_fluid() const { return preset_->default_fluid; }
    const Noises& noises() const { return noises_; }
    // RandomState.getOrCreateRandomFactory(name): proto::gen::worldgen::random_name::k* - an
    // aquifer's points, an ore vein's blocks, the gradients of bedrock and deepslate, a region's source.
    const WorldPositional& random(u32 name) const { return randoms_[name]; }
    // MaterialSystem.clayBands: the bands of the badlands, 192 blocks of them one over the other.
    const u16* clay_bands() const { return clay_bands_; }
    // How its final density and its ore veins are sampled by cells.
    const CellPlans& cells() const { return cells_; }
    // Whether the climate of a place is the same numbers, sampled there or over a volume.
    bool one_climate() const { return one_climate_; }
    // Whether its chunks are made the quick ways: by cells, by lists of the surface's rules, with the aquifers of a square found
    // out together. They ask what they need in an order of their own and leave out what cannot matter, which is right of
    // functions that say the same whoever asks them, of terrain that is stone, sea and air, and of numbers that are not beyond
    // all measure. The jar's three worlds are of that kind, and most that a data pack makes. All others are made the plain way,
    // as vanilla makes them: fill_from_every_density, build_surface_by_blocks, and an aquifer a chunk.
    bool quick() const { return quick_; }
    // ...or not, of a world that may (NoiseGenerator::take_the_quicker_way).
    void go(bool quick) { quick_ = quick, not_quick_ = quick ? "" : "it is quicker as vanilla makes it"; }
    // ...and of one that is not: what it is that they are not right for.
    std::string_view not_quick() const { return not_quick_; }

  private:
    i64 seed_, zoom_seed_;
    u64 number_;
    std::shared_ptr<const Generation> generation_;
    const settings::Preset* preset_;  // (the generation's)
    Noises noises_;
    std::vector<WorldPositional> randoms_;  // by proto::gen::worldgen::kRandomNames
    u16 clay_bands_[192];
    CellPlans cells_;
    bool one_climate_ = false, quick_ = false;
    std::string_view not_quick_;
};

struct Terrain {
    i32 chunk_x = 0, chunk_z = 0;
    // The dimension's: the chunk's lowest block and how many sections it has.
    i32 min_y = 0;
    u32 sections = 0;
    // Block states by section, and in one by y << 8 | z << 4 | x (what world::Section::assign takes): `sections` of them, and
    // room for as many as the highest chunk had that was begun here.
    u16* blocks = nullptr;
    // Heightmap.Types.WORLD_SURFACE_WG and OCEAN_FLOOR_WG: the first free y of a column, by
    // x + z * 16 - kept as blocks are set, the way Heightmap.update keeps them.
    i32 world_surface_wg[256], ocean_floor_wg[256];
    // ProtoChunk.markPosForPostProcessing: the marks of each section in the order of marking,
    // x | y << 4 | z << 8 within the section. (The game goes through them section by section.)
    std::vector<std::vector<u16>> post_process;

    Terrain() = default;
    Terrain(const Terrain&) = delete;
    Terrain& operator=(const Terrain& other);  // (a chunk as it was at a moment)
    void begin(const NoiseWorld& world, i32 cx, i32 cz);
    i32 max_y() const { return min_y + static_cast<i32>(sections) * 16 - 1; }
    u16 block(i32 x, i32 y, i32 z) const { return blocks[index(x, y, z)]; }
    // ProtoChunk.getBlockState: above and below the world there is air.
    u16 block_or_air(i32 x, i32 y, i32 z) const { return y < min_y || y > max_y() ? u16{0} : blocks[index(x, y, z)]; }
    // ChunkAccess.getHighestFilledSectionIndex: the highest section that is not all air; -1: none.
    i32 highest_filled_section() const;
    // LevelChunkSection.setBlockState and the heightmaps' update (x and z within the chunk).
    void set_block(i32 x, i32 y, i32 z, u16 state);
    void mark_post_process(i32 x, i32 y, i32 z);

  private:
    void have_room();
    u32 index(i32 x, i32 y, i32 z) const { return static_cast<u32>(((y - min_y) << 8) | (z << 4) | x); }
    void update_heightmap(i32* map, u8 bit, i32 x, i32 y, i32 z, u16 state);

    std::unique_ptr<u16[]> own_;
    u32 room_ = 0;  // in sections
};

// What the chunks of a square are made from together, each thing found out by the first of them that needs it: the corners of
// the cells of their terrain, the aquifers around them. A chunk comes out the same in any square, and by itself.
struct TerrainArea {
    static constexpr i32 kMostChunks = 4;  // a side

    i32 chunk_x = 0, chunk_z = 0, chunks = 0;
    AquiferCells aquifers;
    // A column of cells in pieces from the bottom up (CellPlans::slabs): the corners of each, and the cells of the chunk that is
    // being made.
    struct Slab {
        CornerGrid corners;
        ChunkCells cells;
        CellBeard beard;
        std::vector<float> added;  // what it points to
    };
    std::vector<Slab> slabs;

    // `sampler`: any context of the world, begun anew.
    void begin(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, i32 side);
    // The cells of one of its chunks: from here on `slabs` has those. `sampler`: the chunk's own context.
    void begin_chunk(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, const Beard* beard);
};

// How deep a chunk's surface goes, by column (x + z * 16): found as it is built, and asked for again where a carver opens it. (By
// a chunk that is made the plain way it is asked for anew.)
struct SurfaceLevels {
    bool known = false;
    i32 depth[256];   // MaterialSystem.getSurfaceDepth
    i32 lowest[256];  // MaterialRuleContext.getMinSurfaceLevel: how far down it is built
    // Between these heights alone can there be anything of an ore vein, of those that the noise goes over.
    i32 veins_from = INT32_MIN, veins_to = INT32_MAX;
};

class NoiseChunk {
  public:
    // `sampler` is begun anew: a chunk's context has no memory of another's. `beard`: what the
    // structures that reach into the chunk add to its density (Beardifier.forStructuresInChunk), if
    // any do; it is the caller's, and there as long as the chunk is made. `area`: what it is made from
    // with the chunks beside it; null: one of its own.
    NoiseChunk(const NoiseWorld& world, Sampler& sampler, i32 chunk_x, i32 chunk_z, const Beard* beard = nullptr,
               TerrainArea* area = nullptr);

    const NoiseWorld& world() const { return world_; }
    const Volume& volume() const { return volume_; }
    i32 chunk_x() const { return volume_.min_x >> 4; }
    i32 chunk_z() const { return volume_.min_z >> 4; }
    const Beard* beard() const { return beard_; }
    Sampler& sampler() { return sampler_; }
    TerrainArea& area() { return area_; }
    Aquifer& aquifer() { return aquifer_; }
    SurfaceLevels& levels() { return levels_; }

  private:
    const NoiseWorld& world_;
    Sampler& sampler_;
    Volume volume_;
    const Beard* beard_;  // null where nothing is added
    TerrainArea& area_;
    Aquifer aquifer_;
    SurfaceLevels levels_;
};

// NoiseBasedChunkGenerator.doFill: the density of every block of the chunk, and for each what
// the aquifer says of it - the default block where it says nothing. By cells (cells.hpp): most are stone throughout, or open.
void fill_from_noise(NoiseChunk& chunk, Terrain& terrain);
// The same block by block, every density sampled, as vanilla has it: what the other is held to, and what fills a chunk of
// a world that is not made the quick ways.
void fill_from_every_density(NoiseChunk& chunk, Terrain& terrain);

// A column of terrain asked without a chunk (NoiseBasedChunkGenerator.iterateNoiseColumn): what a
// structure goes by before any chunk around it exists. A context of its own for the one column,
// the density of its blocks as one volume, the aquifer from the top down - the terrain as doFill
// would leave it, no surface on it, no cave carved, and no structure bending it (the density a
// chunk's terrain adds for what stands in it is not in a column's). `sampler` is begun anew.
//
// ChunkGenerator.getBaseHeight: the first free y above the highest block of the column that
// counts for a heightmap - `heightmap` is its bit (proto::gen::worldgen::kWorldSurfaceWg ...) -
// or the bottom of the world where none does.
i32 base_height(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, u8 heightmap);
// ChunkGenerator.getBaseColumn: every block of the column, world.height() states from world.min_y() up.
void base_column(const NoiseWorld& world, Sampler& sampler, i32 x, i32 z, u16* out);

}  // namespace worldgen
