// SPDX-License-Identifier: GPL-3.0-or-later
// Which biome is where: net.minecraft.world.level.biome.Climate and MultiNoiseBiomeSource of the
// 26.3 jar, and the part of ChunkGenerator that fills a chunk's biomes with them.
//
// A place has a climate - six of the density functions: temperature, humidity, continentalness,
// erosion, depth, weirdness - and the overworld's biomes are some seven and a half thousand boxes
// in that space. The biome of a place is the box nearest to its climate, found in an R-tree
// (Climate.RTree; the generated table is vanilla's own tree).
//
// Where two boxes are equally near - they share their faces, so a climate that lies exactly on
// one is in both - vanilla keeps whichever it found last time: the search begins with the leaf
// the search before it ended at, and only a strictly nearer one replaces it. So the biome of such
// a place depends on which place was asked before, and a chunk's biomes are asked in a fixed
// order: sections from the bottom up, and in a section x, then y, then z. That order is kept here
// (fill_biomes). What vanilla has before a chunk's first place is whatever its thread asked last -
// here, nothing.
#pragma once

#include "base/bits.hpp"
#include "world/chunk.hpp"
#include "worldgen/density.hpp"
#include "worldgen/generation.hpp"

namespace worldgen {

// Climate.TargetPoint.toParameterArray: the six parameters in ten-thousandths, and a zero where a
// box has its offset.
struct ClimateTarget {
    i64 v[7];
};

// Climate.quantizeCoord: (long)(coord * 10000.0f), as Java casts.
ALWAYS_INLINE i64 quantize_coord(float coord) {
    const float scaled = coord * 10000.0f;
    if (scaled != scaled) return 0;
    if (scaled >= 9223372036854775807.0f) return INT64_MAX;
    if (scaled <= -9223372036854775808.0f) return INT64_MIN;
    return static_cast<i64>(scaled);
}

// Climate.target
ALWAYS_INLINE ClimateTarget climate_target(float temperature, float humidity, float continentalness, float erosion, float depth,
                                           float weirdness) {
    return {{quantize_coord(temperature), quantize_coord(humidity), quantize_coord(continentalness), quantize_coord(erosion),
             quantize_coord(depth), quantize_coord(weirdness), 0}};
}

inline constexpr i32 kNoLeaf = -1;

// Climate.RTree.search: the leaf nearest to `target`. `last` is the leaf the search before
// found (kNoLeaf: there was none): it stays unless another is strictly nearer. `of`: a multi-noise preset's, whose tree
// it is (Preset::climate_root). Found without the tree (ClimateIndex, climate.cpp).
i32 climate_search(const Generation& of, const ClimateTarget& target, i32 last);
// The same by the tree, node by node as vanilla goes through it: what the other is held to.
i32 climate_search_tree(const ClimateTarget& target, i32 last, u32 root);
// Whether climate_search has an index to go by: the boxes of the preset's tree are of the kind it is made for (climate.cpp), as
// those of every preset of the jar's are. Where they are not it goes by the tree.
bool climate_is_indexed(const Generation& of);
// ...and how many cells were laid out to make one: none, where they would be more than an index is worth.
usize climate_index_cells(const Generation& of);
// The biome a leaf gives: its network id in worldgen/biome.
u16 climate_biome(i32 leaf);

// Whether the climate of a place - of a preset that has one - is the same numbers whoever asks: the cell by itself, a chunk, or a
// square of them. So it is of every preset of the jar's; a data pack's functions may say something else to who asks for one cell
// (Bounds::same_either_way): then the biomes that the carvers ask for are not those the chunk is filled with.
bool one_climate(const Noises& noises, const proto::gen::worldgen::Preset& preset);
// ...and whether it is the same for a chunk and for a square of them (Bounds::steady). Where it is not every chunk asks for its
// own.
bool one_climate_of_chunks(const Noises& noises, const proto::gen::worldgen::Preset& preset);

// ChunkGenerator.doCreateNoiseBiomes and NoiseBiomeChunk.fillSections: the biomes of a chunk's
// 4x4x4 cells. `sampler` is a context of its own (vanilla makes one for a chunk's biomes, with
// caches). `out` takes `sections` x 64 biomes, each section's by y << 4 | z << 2 | x. (Vanilla
// sets a section's cells x, then y, then z: the order its palette is in.)
// `tied`, if it is asked for: of each cell, whether a second biome is exactly as near its climate
// as the one it got - where the answer is the search's before it, and in vanilla, for a chunk's
// first such cell, whatever its thread searched last.
// A preset whose source is the end's (TheEndBiomeSource) has no tree: a cell's biome is a function
// of the cell, and nothing is ever tied.
void fill_biomes(Sampler& sampler, const Generation& of, i32 chunk_x, i32 chunk_z, i32 min_y, u32 sections, u16* out,
                 u8* tied = nullptr);

// BiomeSource.createResolver(Climate.Sampler).getNoiseBiome, a cell by value: a multi-noise source's - the
// six functions at the cell's block, each by itself, and the tree searched from `last`, which
// becomes the leaf found - or the end's.
u16 biome_by_value(Sampler& sampler, const Generation& of, i32 qx, i32 qy, i32 qz, i32& last);

// The biomes a chunk's terrain is made by: the chunk's own cells and one ring of the cells of the
// chunks around it - what vanilla reads of its neighbours through a WorldGenRegion. The biome of
// a *block* is not its cell's (BiomeManager.getBiome): it is the biome of the nearest of the
// eight cell corners around, each moved a little by the seed, and for a block near the edge that
// is a neighbour's cell.
//
// (There is room for a world as tall as there are; one of 24 sections fills the first 96 cells of 1016 a column, one column
// right behind the other, and the rest is not touched. So it is with all that has cells here.)
struct BiomeGrid {
    static constexpr i32 kWidth = 6;  // quart columns -1 .. 4 of the chunk, in x and in z
    static constexpr i32 kMostCells = static_cast<i32>(world::kMostSections) * 4;  // of a column
    i32 qx0 = 0, qy0 = 0, qz0 = 0;                                                 // the quart coordinates of the first cell
    i32 height = 0;                                                                // cells in y: four a section
    u16 cells[kWidth * kWidth * kMostCells];                                       // by (x * kWidth + z) * height + y
    base::Bits present;                                                            // the biomes that are in it
    bool sure[kWidth * kWidth];  // by column: nowhere in it is another biome exactly as near - whoever asks is told the same

    // NoiseBiomeChunk.getNoiseBiome: the biome of a quart cell, y clamped into the world.
    u16 at(i32 qx, i32 qy, i32 qz) const {
        const i32 y = qy < qy0 ? 0 : qy >= qy0 + height ? height - 1 : qy - qy0;
        return cells[((qx - qx0) * kWidth + (qz - qz0)) * height + y];
    }
    bool has(u32 biome) const { return present.has(biome); }
};

// The biomes of a square of chunks and of the ring of cells around it: a column of cells once, whichever chunks read it -
// four of its nine a chunk that stands alone, a tenth more than its own in a square of four.
class BiomeColumns {
  public:
    static constexpr i32 kMostChunks = 4;  // a side

    // The chunks (chunk_x, chunk_z) .. `chunks` a side. `sampler` is a context of the climate's own, begun anew.
    void begin(Sampler& sampler, const Generation& of, i32 chunk_x, i32 chunk_z, i32 chunks, i32 min_y, u32 sections);
    // The grid of one of the chunks, and - as fill_biomes - the chunk's own cells into `own`, if there is one. A neighbour's cell
    // is what the neighbour's own filling makes of it: where two biomes are equally near there, the neighbour is filled as it
    // would be, for its answer depends on the cell before.
    void grid(Sampler& sampler, i32 chunk_x, i32 chunk_z, BiomeGrid& grid, u16* own) const;

  private:
    static constexpr i32 kWidth = kMostChunks * 4 + 2;

    const Generation* of_ = nullptr;
    i32 qx0_ = 0, qz0_ = 0, width_ = 0, min_y_ = 0, height_ = 0;  // the first column, the columns a side; the cells of one
    u16 cells_[kWidth * kWidth * BiomeGrid::kMostCells];          // by (x * width + z) * height + y
    bool unsure_[kWidth * kWidth];  // a column in which another biome is somewhere exactly as near as the one it has here
};

// The grid of a chunk that stands alone.
void fill_biome_grid(Sampler& sampler, const Generation& of, i32 chunk_x, i32 chunk_z, i32 min_y, u32 sections, BiomeGrid& grid,
                     u16* own);

// The cell whose biome a block has: the nearest of the eight around it, each moved by the seed. `zoom_seed` is the world's as
// clients are told it (obfuscate_seed). This is of a block whose chunk is not there (LevelReader.getUncachedBiome:
// BiomeManager.getBiome).
struct QuartCell {
    i32 x, y, z;
};
QuartCell zoom_cell(i64 zoom_seed, i32 x, i32 y, i32 z);
// ...and this of one that is a chunk's, which generation asks for and nothing else (CachedChunkBiomeResolver.getBiome): the same
// but for the order the three squares are summed in, and so for the last bit of a distance.
QuartCell zoom_cell_of_chunk(i64 zoom_seed, i32 x, i32 y, i32 z);
inline u16 zoomed_biome(const BiomeGrid& grid, i64 zoom_seed, i32 x, i32 y, i32 z) {
    const QuartCell cell = zoom_cell_of_chunk(zoom_seed, x, y, z);
    return grid.at(cell.x, cell.y, cell.z);
}

// zoomed_biome of the blocks of one chunk, over and over. Nearly everywhere the eight cells around a block are of one biome, and
// which of them is the nearest does not matter: that is looked up. Where it does, how far the corners of a cell are moved is
// worked out once for the 64 blocks between them.
class ZoomedBiomes {
  public:
    static constexpr u16 kSeveral = 0xFFFF;

    ZoomedBiomes(const BiomeGrid& grid, i64 zoom_seed);

    u16 at(i32 x, i32 y, i32 z) const {
        const u16 one = around(x, y, z);
        return LIKELY(one != kSeveral) ? one : nearest(x, y, z);
    }
    // CachedChunkBiomeResolver.fillSection: those of the blocks of the chunk's section `si`, by y << 8 | z << 4 | x. False: all
    // of them are `one`, and `ids` is left as it is.
    bool section(u32 si, u16& one, u16* ids) const;
    // The first palette entry of the section vanilla makes of them - "getNoiseBiome(1, minQuartYInSection, 1)", the chunk's own
    // lowest cell -, whether a block has it or not: what grows in a chunk goes by the palettes (applyBiomeDecoration).
    u16 first_of(u32 si) const { return grid_.cells[(BiomeGrid::kWidth + 1) * grid_.height + static_cast<i32>(si) * 4]; }
    // The biome of all the cells around a block - or kSeveral. (y: up to a block above the world.)
    u16 around(i32 x, i32 y, i32 z) const {
        return one_[static_cast<usize>((i64{(x - 2) >> 2} * kAcross + ((z - 2) >> 2)) * heights_ + ((y - 2) >> 2) + first_)];
    }

  private:
    static constexpr i32 kAcross = BiomeGrid::kWidth - 1;
    struct Corners {
        i32 px, py, pz;
        bool known;
        alignas(32) double x[8], y[8], z[8];  // how far each is moved, by (x << 2 | y << 1 | z)
    };
    u16 nearest(i32 x, i32 y, i32 z) const;
    const Corners& corners(i32 px, i32 py, i32 pz) const;

    const BiomeGrid& grid_;
    i64 seed_;
    // By the lower corner's cell: (x * across + z) * heights + y + 1, where x, z and y are counted from the grid's first - which
    // `first_` does for all three at once.
    i64 heights_, first_;
    u16 one_[kAcross * kAcross * (BiomeGrid::kMostCells + 1)];
    mutable Corners near_[32];  // those last asked for, by where they are
};

// The status `biomes`: what the cells of a grid make of the blocks of its chunk (ChunkGenerator.createBiomes), section by section
// into `biome` - the one there is, or whichever -, and where there are several into `several`, a row in `arena`; null: nowhere.
// `palettes`: which biomes the palettes of vanilla's sections have, if that is asked.
void upscale_biomes(const BiomeGrid& grid, i64 zoom_seed, u32 sections, world::ChunkArena& arena, u16* biome,
                    world::BiomeSection*& several, base::Bits* palettes = nullptr);

// NoiseSpawnFinder.findSpawnPosition: the block a world begins at - where, within two thousand
// blocks of 0, 0, the climate is nearest to what the preset asks of a place to begin (the overworld's: land, and no river),
// nearer the middle being better. 0, 0 where it asks for nothing (ChunkGenerator.getOrigin). `sampler`: the world's, begun anew.
void spawn_origin(Sampler& sampler, const proto::gen::worldgen::Preset& preset, i32& x, i32& z);
// ...which it is looked for at so many places, about, and what is asked at each of them: the functions of these parameters, each
// once, or as often as they are named where it matters to one what was asked before.
inline constexpr u32 kPlacesToBegin = 940;
std::vector<u16> asked_to_begin(std::span<const proto::gen::worldgen::SpawnParameter> parameters, const Bounds& bounds);

// The biomes the carvers go by (BiomeSource.createUncachedResolver): not the cells a chunk was
// filled with, but the climate asked again at the cell, a function at a time and by value.
// `climate` is a context without caches. `last` is the leaf the search before ended at: vanilla's is
// whatever its thread searched last, and a chunk here begins with none.
//
// `grid`, where there is one: the chunk's cells, of a world whose climate is the same however it is asked (same_either_way) -
// so a cell is the biome that filled it, but where two are as near. There the search before has a say, and those that
// were left out until then are gone through after all.
struct CarverBiomes {
    Sampler& climate;
    const Generation& of;
    i32 last = kNoLeaf;
    const BiomeGrid* grid = nullptr;
    std::vector<QuartCell> left_out = {};

    u16 at(const QuartCell& cell);
};

}  // namespace worldgen
