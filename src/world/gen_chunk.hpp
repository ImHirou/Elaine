// SPDX-License-Identifier: GPL-3.0-or-later
// A chunk while it is generated: what vanilla's ProtoChunk is between the `terrain` status and the
// day it becomes a chunk of the world.
//
// A generator that makes a chunk in one go fills a LoadedChunk and is done. One whose chunks are
// decorated - a tree of this chunk has leaves in the next - makes a chunk in stages: its terrain
// first, then whatever the features of the chunks around put into it, then its own. Between the
// stages the chunk is this: blocks, and beside them what the next stage reads and what a finished
// chunk hands the game - none of which a LoadedChunk has a place for.
//
// A GenChunk is owned by one thing at a time - the worker that works on it, or whatever keeps it
// until the next stage - and travels by pointer; its sections live in an arena of its own.
#pragma once

#include <algorithm>
#include <vector>

#include "base/bits.hpp"
#include "world/chunk_io.hpp"
#include "world/ticks.hpp"

namespace world {

// Heightmap.Types, in vanilla's order (the ids of the three a client is sent are these numbers):
// the two that generation goes by until a chunk's terrain is made, which stay as the terrain left
// them, and the four a chunk keeps, which follow every block that is set afterwards.
namespace heightmap {
enum : u32 { kWorldSurfaceWg, kWorldSurface, kOceanFloorWg, kOceanFloor, kMotionBlocking, kMotionBlockingNoLeaves, kCount };
}

// A block entity generation made (ProtoChunk.blockEntities, pendingBlockEntities). Most are only
// known to be there - WorldGenRegion.setBlock leaves {id: "DUMMY"} for a block that has one, and
// the game makes it when the chunk arrives; a feature that fills one in (a spawner's mob, a
// chest's loot table) leaves its tag.
struct GenBlockEntity {
    u32 at;        // (y - min_y) << 8 | z << 4 | x
    u32 tag, len;  // in GenChunk::tags: one nameless NBT compound; len 0: nothing is known of it
};

// What a piece of a structure learned while it was placed in a chunk, for the chunks it is placed in
// afterwards. In vanilla a piece is one object for all the chunks it stands in, and placing it
// changes it: the first chunk a temple is placed in finds the height it stands at, a corridor of a
// mineshaft remembers that it has its spider. Here the chunks of a piece are decorated by tasks
// that share nothing, so what one leaves in the piece for the next is left in the chunks: with the
// chunk that was decorated and with those of the eight around it that the piece stands in too. The
// next chunk the piece is placed in finds it in one of its own nine (latest_note) - always, for a
// piece that stands in no more than three chunks a side: any two chunks of such a piece have one
// of its chunks beside both. That is the state of vanilla's one object for any order chunks are
// decorated in one after the other; and in the order of world/gen_pipeline.hpp no two tasks that run
// at once decorate chunks of one such piece (the middles of two areas of a pass are two chunks apart).
struct GenNote {
    i32 start_x, start_z;  // the chunk the structure starts in
    u16 structure, piece;  // which structure, and which of its pieces (the generator's numbers)
    u32 seq;               // how often it was written: of two that are seen, the later is the one that holds
    i32 words[2];          // what the piece knows (the generator's)

    bool of(const GenNote& o) const {
        return start_x == o.start_x && start_z == o.start_z && structure == o.structure && piece == o.piece;
    }
    bool operator==(const GenNote&) const = default;
};

struct GenChunk {
    GenChunk() = default;  // (for an ordinary chunk: up to kMaxSections)
    GenChunk(const GenChunk&) = delete;
    GenChunk& operator=(const GenChunk&) = delete;
    // One for a chunk of so many sections, to `delete` (LoadedChunk::make: the same).
    static GenChunk* make(u32 sections);
    static void* operator new(usize bytes) { return room(bytes); }
    static void operator delete(void* p) { std::free(p); }
    // What one of its height takes, without what is in its arena.
    usize own_bytes() const { return sizeof(GenChunk) + more_bytes(sections_count); }

    ChunkArena arena;
    SectionAllocator alloc{arena};
    i32 x = 0, z = 0;
    u8 sections_count = 0;
    u8 version = 0;          // how many passes of decoration it has been through
    bool decorated = false;  // its own features have run (ChunkStatus.FEATURES)
    // The biomes of its blocks, as the finished chunk has them (Chunk::biome_of, Chunk::biomes; `several` lies in the arena, or
    // is null). And those in the palettes of vanilla's sections, which is what features are looked for by: of each section what
    // its blocks are and the first of its own cells (worldgen::ZoomedBiomes::first_of).
    u16* biome = own_biome_;
    BiomeSection* several = nullptr;
    base::Bits biomes_present;
    // LevelChunkSection.getBiome, of a block by where it is: (y - min_y) << 8 | z << 4 | x.
    ALWAYS_INLINE u16 biome_at(u32 at) const {
        const u32 si = at >> 12;
        return UNLIKELY(several != nullptr) && several[si].bits ? several[si].at(at & 4095) : biome[si];
    }
    // Every section is of one biome, the same.
    void one_biome(u16 id) {
        std::fill_n(biome, sections_count, id);
        several = nullptr;
        biomes_present.set(id);
    }
    // The first free y of every column for each heightmap, counted from the bottom of the world;
    // by x + z * 16.
    i16 height[heightmap::kCount][256];
    // ProtoChunk.postProcessing: section << 12 | x | y << 4 | z << 8, in the order of marking.
    // (Vanilla has a list a section: the order *within* a section is what is kept.)
    std::vector<u32> marks;
    // ProtoChunkTicks: one a position and type, in the order they were asked for; all due at once.
    std::vector<SavedTick> block_ticks, fluid_ticks;
    std::vector<GenBlockEntity> block_entities;
    std::vector<u8> tags;
    std::vector<GenNote> notes;
    // The entities generation put into the chunk - the witch of a hut, a village's people - each as
    // the tag it is to be made of (four bytes of its length, then one nameless NBT compound: what
    // it is, where it stands, which way it looks, what its finalizeSpawn made of it). They go with the
    // chunk as tags (Chunk::made_entities), and the game makes them when it first ticks.
    std::vector<u8> entities;
    u32 entity_count = 0;
    // The boxes in the chunk of the structures that are asked about later (Chunk::structure_boxes): known once
    // the chunk is decorated.
    std::vector<StructureBox> structure_boxes;

  private:
    static void* room(usize bytes);
    static usize more_bytes(u32 sections) {
        return sections <= kMaxSections ? 0 : (sections - kMaxSections) * sizeof(Section) + usize{sections} * sizeof(u16);
    }
    u16 own_biome_[kMaxSections] = {};

  public:
    SectionRow sections;  // (the last; a tall chunk's others are behind them, and the biomes of all behind those)
};

// The note of the piece `key` names, as the chunk at (cx, cz) finds it when the piece is placed
// there: the latest among the chunks around it that the piece stands in - (cx0, cz0) .. (cx1, cz1),
// in chunks. Null: the piece has not been placed anywhere yet. `chunks(x, z)` is the chunk there
// (a GenChunk*), for the nine around (cx, cz) at least.
template <class Chunks>
const GenNote* latest_note(Chunks&& chunks, i32 cx, i32 cz, const GenNote& key, i32 cx0, i32 cz0, i32 cx1, i32 cz1) {
    DCHECK(cx1 - cx0 <= 2 && cz1 - cz0 <= 2);  // (wider, and a chunk of the piece could miss what another left)
    const GenNote* latest = nullptr;
    for (i32 z = std::max(cz - 1, cz0); z <= std::min(cz + 1, cz1); ++z)
        for (i32 x = std::max(cx - 1, cx0); x <= std::min(cx + 1, cx1); ++x)
            for (const GenNote& note : chunks(x, z)->notes)
                if (note.of(key) && (!latest || note.seq > latest->seq)) latest = &note;
    return latest;
}

// ...and what the piece is after it was placed there, left where the next chunk will look.
template <class Chunks>
void put_note(Chunks&& chunks, i32 cx, i32 cz, const GenNote& note, i32 cx0, i32 cz0, i32 cx1, i32 cz1) {
    for (i32 z = std::max(cz - 1, cz0); z <= std::min(cz + 1, cz1); ++z)
        for (i32 x = std::max(cx - 1, cx0); x <= std::min(cx + 1, cx1); ++x) {
            std::vector<GenNote>& notes = chunks(x, z)->notes;
            bool there = false;
            for (GenNote& old : notes)
                if (old.of(note)) {
                    if (old.seq < note.seq) old = note;
                    there = true;
                }
            if (!there) notes.push_back(note);
        }
}

// What `out` is made of when generation is over: the chunk's blocks (what its arena holds changes
// hands - `g` is empty afterwards), its biomes as a section's palette, what is left to be done when
// it first ticks, its scheduled ticks. `out.chunk` has its place and its height (load_chunk); what follows
// from the blocks is derive()'s, as for a chunk that was read.
void finish_chunk(GenChunk& g, LoadedChunk& out);
// Its block entities as ChunkParts::made_block_entities has them.
std::span<const u8> made_block_entities(const GenChunk& g, ChunkArena& arena);

}  // namespace world
