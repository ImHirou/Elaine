// SPDX-License-Identifier: GPL-3.0-or-later
// Chunk generators. A generator only fills blocks and biomes; everything derived from blocks
// (heightmaps, sky sources, light) is computed by the Dimension, so a generator cannot get it wrong.
#pragma once

#include <memory>
#include <span>
#include <vector>

#include "base/buf.hpp"
#include "world/chunk.hpp"
#include "world/gen_starts.hpp"

namespace worldgen {
struct BiomeGrid;
}

namespace world {

struct LoadedChunk;
struct GenChunk;

// The ring of cells one beyond a chunk's edge, as far as the chunks they are in are kept: what their files say (cells_from).
// Whoever asked 26.3 for the biome of a block at the edge was told of these.
struct CellsAround {
    static constexpr u32 kWidth = 6;  // columns of cells, -1 .. 4 of the chunk's own, in x and in z
    static constexpr u64 kRing = 0xFC0000000 | 0x3F | 0x21 << 6 | 0x21 << 12 | 0x21 << 18 | 0x21 << 24;
    u64 known = 0;                 // by column, x * kWidth + z. (Never one of the chunk itself.)
    std::unique_ptr<u16[]> cells;  // that column * four a section + y, from the bottom of the world up
};

// The biomes of a chunk's blocks out of those of its cells of four, by section and in one by y << 4 | z << 2 | x: what 26.3 kept
// of a chunk, and an older world of vanilla's has (worldgen/climate.cpp: ZoomedBiomes). `kept`: the cells about it that are
// known, or null. `around`: what the others are, those of the chunk itself still to be written; null: they are of `beyond`, or
// where that is less than 0 nobody knows them, and beyond its edge the chunk goes on as it ends. `c` has its place and its number
// of sections.
void blocks_of_cells(const u16* cells, i32 min_y, i64 zoom_seed, const CellsAround* kept, worldgen::BiomeGrid* around, i32 beyond,
                     Chunk& c, ChunkArena& arena);
// ...and back: a block of the sixty-four in the cell at (qx, qy, qz) that went by that cell, by y << 4 | z << 2 | x in it - the
// one nearest to where the cell is counted from. (Of a cell that no block goes by - there are next to none -, that nearest one.)
u32 block_of_cell(i64 zoom_seed, i32 qx, i32 qy, i32 qz);

class ChunkGenerator {
  public:
    // Fill c.sections[0 .. c.sections_count) and their biomes (fill_biome, Chunk::biome_of). Called once per chunk; one virtual
    // call per chunk is noise next to the work behind it. With workers it is called on their threads, for several chunks at once:
    // a generator keeps nothing that two calls would share.
    virtual void generate(Chunk&, SectionAllocator&) {}
    // For a generator that has more to say of a chunk than its blocks and one biome a section -
    // a biome a cell, which lives in the chunk's arena: the whole of what a worker makes. True:
    // it made the chunk, and the above is not asked. (Every virtual here is inline: the tests
    // derive from this class with RTTI on, the server is built without.)
    virtual bool generate_whole(LoadedChunk&) { return false; }
    // A generator whose chunks are decorated makes a chunk in stages (world/gen_chunk.hpp): what
    // a chunk is of itself, read from no other chunk - then, area by area, what the features of the
    // chunks put into each other.
    virtual bool staged() const { return false; }
    // Whether anything starts anywhere (world/gen_starts.hpp): a generator of structures makes what
    // starts in a square of chunks before the terrain of any chunk within reach of it.
    virtual bool has_starts() const { return false; }
    // What starts in the square (sx, sz): a function of the square, read from no chunk. The
    // caller's, to delete.
    virtual GenStarts* make_starts(i32 /*sx*/, i32 /*sz*/) { return nullptr; }
    // The chunk at (cx, cz) as it is before any feature: version 0. `around`: what starts within
    // reach of it (all null for a generator without starts).
    virtual void make_base(i32 /*cx*/, i32 /*cz*/, const GenAround& /*around*/, GenChunk& /*out*/) {}
    // ...and those of an area of 4 x 4, by x + z * 4, the first at (x0, z0): what the pipeline asks for. Each is what make_base
    // makes of it; a generator that finds things out once for all sixteen does so here. `around`: the area's.
    virtual void make_bases(i32 x0, i32 z0, const GenAround& around, GenChunk* const* area) {
        for (i32 i = 0; i < 16; ++i) make_base(x0 + (i & 3), z0 + (i >> 2), around, *area[i]);
    }
    // One step of the features (world/gen_pipeline.hpp): `area` is 4 x 4 chunks, by x + z * 4, the
    // first at (x0, z0), all at version `pass` - 1. The four in the middle are decorated - (1, 1),
    // (2, 1), (1, 2), (2, 2), in that order, each reading and writing the nine around it - and all
    // sixteen leave at version `pass`. One virtual call a task.
    virtual void decorate(GenChunk* const* /*area*/, i32 /*x0*/, i32 /*z0*/, u32 /*pass*/, const GenAround& /*around*/) {}
    // The entities a chunk was made with by a server that did not know yet what vanilla makes of a mob as it spawns
    // (world/chunk_io.hpp, a version before 5): `records` as GenChunk::entities has them, and to `out` the same, each as it
    // would be made now. `c`: the chunk they are in, with its blocks and its structures' boxes. A generator that makes none
    // leaves them as they are.
    virtual void finalize_entities(const Chunk& /*c*/, std::span<const u8> records, base::ByteBuf& out) {
        out.append(records.data(), records.size());
    }
    // The boxes a chunk keeps of the structures that somebody asks about later (Chunk::structure_boxes), of a chunk this
    // generator made before chunks kept them, or as many, which is read. (Those it has are in it - Chunk::boxes_known -, and
    // are of what is answered.) False: it does not know.
    virtual bool find_structure_boxes(const Chunk& /*c*/, std::vector<StructureBox>& /*out*/) { return false; }
    // A chunk is read whose file has the biomes of its cells (blocks_of_cells). One that knows a climate says what lies about it.
    virtual void upscale_cells(const u16* cells, i32 min_y, const CellsAround* kept, Chunk& c, ChunkArena& arena) {
        blocks_of_cells(cells, min_y, seed_of_zoom, kept, nullptr, one_biome(), c, arena);
    }
    // The biome of a generator that has one, or less than 0.
    virtual i32 one_biome() const { return -1; }
    i64 seed_of_zoom = 0;  // BiomeManager.biomeZoomSeed, for that: whose world this is says so before a chunk is asked for
    // Where a world of this generator begins: the block its players are to appear around, if the
    // generator has a say in that (a world of terrain: where the climate is right). False: it has none.
    virtual bool spawn_origin(i32& /*x*/, i32& /*z*/) { return false; }
    virtual i32 sea_level() const = 0;     // ChunkGenerator.getSeaLevel(): sent in the login packet
    virtual i32 spawn_height() const = 0;  // ChunkGenerator.getSpawnHeight(): first free y at spawn
    virtual bool is_flat() const = 0;      // "isFlat" in the login packet (changes the client's horizon)

  protected:
    ~ChunkGenerator() = default;
};

// The same column of blocks everywhere, from the bottom of the lowest section up; over it air.
void fill_layers(std::span<Section> sections, SectionAllocator& a, std::span<const BlockState> column);

// Vanilla's flat world (FlatLevelSource): the same stack of layers in every column, starting at the
// bottom of the world. The default is FlatLevelGeneratorSettings.getDefault() from the 26.3 jar -
// bedrock, 2 dirt, grass block, biome plains - without its villages and strongholds, i.e. the
// world a vanilla server makes with level-type=flat and generate-structures=false.
class FlatGenerator final : public ChunkGenerator {
  public:
    struct Layer {
        BlockState state;
        u32 height;
    };
    // `min_y`/`sections` describe the dimension it generates for. `begins`: a world of it begins where vanilla lets one begin
    // that is of layers: on the first of the ground about the middle (ChunkGenerator.getOrigin). (The world that this server
    // makes of `level-type=flat` begins in the middle of that chunk.)
    FlatGenerator(i32 min_y, u32 sections, std::vector<Layer> layers, u16 biome, bool begins = false);
    static std::vector<Layer> default_layers();

    void generate(Chunk& c, SectionAllocator& a) override;
    i32 sea_level() const override { return -63; }  // FlatLevelSource.getSeaLevel()
    i32 spawn_height() const override { return min_y_ + static_cast<i32>(std::min<usize>(column_.size(), sections_ * 16)); }
    const std::vector<BlockState>& column() const { return column_; }
    bool spawn_origin(i32& x, i32& z) override {
        if (begins_) x = z = 0;
        return begins_;
    }
    bool is_flat() const override { return true; }
    i32 one_biome() const override { return biome_; }

  private:
    i32 min_y_;
    u32 sections_;
    u16 biome_;
    bool begins_;
    std::vector<BlockState> column_;  // one state per y, from the bottom up (FlatLevelGeneratorSettings.getLayers)
};

// A flat dimension of a data pack's (FlatLevelGeneratorSettings, out of its `generator`).
struct FlatSettings {
    std::vector<FlatGenerator::Layer> layers;
    u16 biome = 0;
    // `lakes`: where it is to have any, the two placed features they are, as rows of worldgen's; whether what its biome brings
    // grows there.
    std::vector<u16> lakes;
    bool features = false;
    // structure_overrides: the sets of structures it has, in their order; and whether it names any - else it has all there are.
    std::vector<u16> sets;
    bool own_sets = false;
};

// Nothing: air from the bottom to the top. What stands in for the terrain of a world that was
// imported from vanilla and whose generator this server does not have - beyond what was explored
// there, the world ends.
class EmptyGenerator final : public ChunkGenerator {
  public:
    EmptyGenerator(i32 sea_level, u16 biome) : sea_level_(sea_level), biome_(biome) {}
    void generate(Chunk& c, SectionAllocator&) override { fill_biome(c, biome_); }
    i32 sea_level() const override { return sea_level_; }
    i32 spawn_height() const override { return sea_level_ + 1; }
    bool is_flat() const override { return false; }
    i32 one_biome() const override { return biome_; }

  private:
    i32 sea_level_;
    u16 biome_;
};

}  // namespace world
