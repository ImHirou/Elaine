// SPDX-License-Identifier: GPL-3.0-or-later
// Chunk generators. A generator only fills blocks and biomes; everything derived from blocks
// (heightmaps, sky sources, light) is computed by the Dimension, so a generator cannot get it wrong.
#pragma once

#include <span>
#include <vector>

#include "base/buf.hpp"
#include "world/chunk.hpp"
#include "world/gen_starts.hpp"

namespace world {

struct LoadedChunk;
struct GenChunk;

class ChunkGenerator {
  public:
    // Fill c.sections[0 .. c.sections_count) and c.biome[]. Called once per chunk; one virtual call
    // per chunk is noise next to the work behind it. With workers it is called on their threads,
    // for several chunks at once: a generator keeps nothing that two calls would share.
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
    // Where a world of this generator begins: the block its players are to appear around, if the
    // generator has a say in that (a world of terrain: where the climate is right). False: it has none.
    virtual bool spawn_origin(i32& /*x*/, i32& /*z*/) { return false; }
    virtual i32 sea_level() const = 0;     // ChunkGenerator.getSeaLevel(): sent in the login packet
    virtual i32 spawn_height() const = 0;  // ChunkGenerator.getSpawnHeight(): first free y at spawn
    virtual bool is_flat() const = 0;      // "isFlat" in the login packet (changes the client's horizon)

  protected:
    ~ChunkGenerator() = default;
};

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
    // `min_y`/`sections` describe the dimension it generates for.
    FlatGenerator(i32 min_y, u32 sections, std::vector<Layer> layers, u16 biome);
    static std::vector<Layer> default_layers();

    void generate(Chunk& c, SectionAllocator& a) override;
    i32 sea_level() const override { return -63; }  // FlatLevelSource.getSeaLevel()
    i32 spawn_height() const override { return min_y_ + static_cast<i32>(std::min<usize>(column_.size(), sections_ * 16)); }
    const std::vector<BlockState>& column() const { return column_; }
    bool is_flat() const override { return true; }

  private:
    i32 min_y_;
    u32 sections_;
    u16 biome_;
    std::vector<BlockState> column_;  // one state per y, from the bottom up (FlatLevelGeneratorSettings.getLayers)
};

// A flat dimension of a data pack's (FlatLevelGeneratorSettings, out of its `generator`).
struct FlatSettings {
    std::vector<FlatGenerator::Layer> layers;
    u16 biome = 0;
    bool lakes = false, features = false;  // whether there are lakes of lava, and whether what grows in its biome grows
    // structure_overrides: the sets of structures it has, in their order; and whether it names any - else it has all there are.
    std::vector<u16> sets;
    bool own_sets = false;
};

// DebugLevelSource: every state of every block, one beside the other, seventy blocks up over a floor of barriers at sixty - from
// (1, 1) on, every other block, to the south and then to the east. (Vanilla puts them there as features are placed, and whatever
// a neighbour makes of one is not asked: a chunk is this and nothing else.)
class DebugGenerator final : public ChunkGenerator {
  public:
    static constexpr i32 kHeight = 70, kBarriers = 60;
    DebugGenerator(i32 min_y, u16 biome) : min_y_(min_y), biome_(biome) {}
    void generate(Chunk& c, SectionAllocator& a) override;
    static BlockState state_at(i32 x, i32 z);         // getBlockStateFor
    i32 sea_level() const override { return 63; }     // DebugLevelSource.getSeaLevel
    i32 spawn_height() const override { return 64; }  // ChunkGenerator.getSpawnHeight
    bool is_flat() const override { return false; }

  private:
    i32 min_y_;
    u16 biome_;
};

// Nothing: air from the bottom to the top. What stands in for the terrain of a world that was
// imported from vanilla and whose generator this server does not have - beyond what was explored
// there, the world ends.
class EmptyGenerator final : public ChunkGenerator {
  public:
    EmptyGenerator(i32 sea_level, u16 biome) : sea_level_(sea_level), biome_(biome) {}
    void generate(Chunk& c, SectionAllocator&) override {
        for (u32 si = 0; si < c.sections_count; ++si) c.biome[si] = biome_;
    }
    i32 sea_level() const override { return sea_level_; }
    i32 spawn_height() const override { return sea_level_ + 1; }
    bool is_flat() const override { return false; }

  private:
    i32 sea_level_;
    u16 biome_;
};

}  // namespace world
