// SPDX-License-Identifier: GPL-3.0-or-later
// Chunk: one 16x16 column of sections plus everything derived from its blocks that the client is
// sent (heightmaps, light) and the cached wire frame.
//
// A chunk is one block of memory: every vanilla dimension is at most 24 sections tall, so arrays are
// sized for that instead of chasing a per-dimension layout through pointers. A dimension of a data
// pack's may be taller: what its chunks have by section is behind this block, under the same names
// (world/chunk_ways.hpp) - all but the sections themselves, which are the last thing in here and go
// on from there, so that a block is read in one way whatever the height.
#pragma once

#include <span>
#include <vector>

#include "world/bits.hpp"
#include "world/pool.hpp"
#include "world/section.hpp"
#include "world/stay_tables.hpp"

namespace world {

inline constexpr u32 kMaxSections = 24;                     // of an ordinary chunk; a taller one: chunk_ways.hpp
inline constexpr u32 kMaxLightSections = kMaxSections + 2;  // light also exists one section below and above the world
// ceillog2(height + 1) for every height from 256 to 510: the width vanilla's Heightmap packs with.
inline constexpr u32 kHeightmapBits = 9;
inline constexpr u32 kHeightmapWords = words_for(256, kHeightmapBits);  // 37

// 256 column values in vanilla's SimpleBitStorage layout - the layout heightmaps have on the wire,
// which is also the densest one, so the chunk encoder only byte-swaps. Index = x + z*16.
struct ColumnMap {
    u64 w[kHeightmapWords];
    // (words_get and words_set, of an index under 256: that divided by the seven of a word is one multiplication and a shift,
    // where any u32 takes four steps more.)
    static constexpr u32 word_of(u32 i) { return i * 9363u >> 16; }
    static constexpr u32 shift_of(u32 i) { return (i - word_of(i) * (64 / kHeightmapBits)) * kHeightmapBits; }
    static constexpr u32 kMask = (1u << kHeightmapBits) - 1;
    ALWAYS_INLINE u32 get(u32 i) const { return static_cast<u32>(w[word_of(i)] >> shift_of(i)) & kMask; }
    ALWAYS_INLINE void set(u32 i, u32 v) {
        const u32 sh = shift_of(i);
        u64& x = w[word_of(i)];
        x = (x & ~(u64{kMask} << sh)) | (static_cast<u64>(v) << sh);
    }
    void fill(u32 v) {
        u64 word = 0;
        for (u32 k = 0; k < 64 / kHeightmapBits; ++k) word |= static_cast<u64>(v) << (k * kHeightmapBits);
        for (u64& x : w) x = word;
        // The last word holds only 256 - 36*7 = 4 entries; vanilla leaves the rest zero.
        w[kHeightmapWords - 1] &= (1ull << ((256 % (64 / kHeightmapBits)) * kHeightmapBits)) - 1;
    }
};
static_assert([] {
    for (u32 i = 0; i < 256; ++i)
        if (ColumnMap::word_of(i) != i / 7 || ColumnMap::shift_of(i) != i % 7 * 9) return false;
    return true;
}());

// Heightmap types the client is sent (Heightmap.Types with Usage.CLIENT), by wire id.
enum : u32 { kWorldSurface = 1, kMotionBlocking = 4, kMotionBlockingNoLeaves = 5 };

// One light layer of one section: vanilla's DataLayer, or its absence.
//   0        the section does not store light (none of the 27 sections around it has a block)
//   1..16    no array, every nibble is v-1                       (DataLayer with data == null)
//   17..32   every nibble is v-17, but vanilla would hold an array here; it was folded away
//            to save 2 KiB. Differs from the form above only when the value is 0: an allocated
//            all-zero layer goes on the wire as 2048 zero bytes, a never-written one as a mask bit.
//   else     pointer to 2048 bytes, nibble index = y<<8 | z<<4 | x, low nibble first
struct LightLayer {
    static constexpr u32 kBytes = 2048;
    uintptr_t v = 0;

    bool present() const { return v != 0; }
    bool has_array() const { return v > 32; }
    u8* array() const { return reinterpret_cast<u8*>(v); }
    bool vanilla_empty() const { return v == 1; }                       // DataLayer.isEmpty()
    u32 uniform_value() const { return static_cast<u32>(v - 1) & 15; }  // valid when present() && !has_array()

    ALWAYS_INLINE u32 get(u32 i) const {
        if (has_array()) return (array()[i >> 1] >> ((i & 1) * 4)) & 15;
        return uniform_value();
    }
    // DataLayer.set(): materialises the array on first write.
    ALWAYS_INLINE void set(BlockPool& pool, u32 i, u32 level) {
        if (UNLIKELY(!has_array())) materialise(pool);
        u8& b = array()[i >> 1];
        const u32 sh = (i & 1) * 4;
        b = static_cast<u8>((b & ~(15u << sh)) | (level << sh));
    }
    void materialise(BlockPool& pool) {
        const u32 val = present() ? uniform_value() : 0;
        u8* a = static_cast<u8*>(pool.alloc());
        std::memset(a, static_cast<int>(val | val << 4), kBytes);
        v = reinterpret_cast<uintptr_t>(a);
    }
    void set_uniform(BlockPool& pool, u32 level) {  // DataLayer.fill() / new DataLayer(level)
        drop(pool);
        v = 1 + level;
    }
    void drop(BlockPool& pool) {
        if (has_array()) pool.free(array());
        v = 0;
    }
    // Fold an array whose nibbles are all equal back into a tag. Purely a memory optimisation.
    void fold(BlockPool& pool);
};

// How a dimension is laid out vertically: what everything that works on a chunk outside the world
// (a generator, a loader, the light engine) has to know of it.
struct Layout {
    i32 min_y = 0;
    i32 min_section = 0;  // min_y >> 4
    u32 sections = 0;
    bool has_skylight = true;
};

// The biomes of one section when they are not all one: of every block, index = y<<8 | z<<4 | x, as places in a palette - packed
// as a Section's are, for a chunk at the edge of two biomes has a dozen of these: half a KiB for two biomes. Put together by
// world/biomes.hpp, and never changed: `/fillbiome` makes another. `data` is whose the chunk is: the heap's in the world, an
// arena's outside of it.
struct BiomeSection {
    static constexpr u8 kDirectBits = 16;
    static constexpr u32 kMostPalette = 256;

    // 1..8: of a place in the palette; kDirectBits: each block has its biome's own number, for there are more than kMostPalette
    // of them; 0: the section has the one biome Chunk::biome names.
    u8 bits = 0;
    u16 count = 0;       // palette entries; none of kDirectBits
    u8* data = nullptr;  // the 4096 (world/bits.hpp, "dense"), and behind them the palette: network ids (worldgen/biome)

    static constexpr usize palette_at(u32 bits) { return packed_bytes(bits) + kPackedSlack; }
    static constexpr usize bytes_of(u32 bits, u32 count) {
        return bits == 0 ? 0 : bits == kDirectBits ? usize{kSectionVolume} * 2 : palette_at(bits) + usize{count} * 2;
    }
    usize bytes() const { return bytes_of(bits, count); }
    const u16* palette() const { return reinterpret_cast<const u16*>(data + palette_at(bits)); }
    // The biome of a block, where there are several.
    ALWAYS_INLINE u16 at(u32 i) const {
        DCHECK(bits != 0 && i < kSectionVolume);
        if (UNLIKELY(bits == kDirectBits)) return load_le<u16>(data + 2 * i);
        return palette()[packed_get(data, bits, i)];
    }
    // Every biome there is in it: each once - or, without a palette, once a block.
    template <class F>
    void each(F&& f) const {
        if (UNLIKELY(bits == kDirectBits))
            for (u32 i = 0; i < kSectionVolume; ++i) f(load_le<u16>(data + 2 * i));
        else
            for (u32 i = 0; i < count; ++i) f(palette()[i]);
    }
};

// Light layers that were loaded for a chunk and are waiting for their section to store light:
// LayerLightSectionStorage.queuedSections. A section stores light while a section around it holds
// a block; the one around it may be in a chunk that has not been loaded yet.
template <u32 N>
struct LightQueueOf;
using LightQueue = LightQueueOf<kMaxLightSections>;

// A block entity as its chunk knows it: where it is, of which type, and - for whoever keeps what
// it holds (the server's chests and furnaces) - a handle to that. The chunk packet lists them:
// a client only makes the block entity of a chest (which is what draws it) when told to.
struct BlockEntityRef {
    u8 xz;    // x << 4 | z inside the chunk: ClientboundLevelChunkPacketData.BlockEntityInfo.packedXZ
    u8 type;  // block_entity_type id
    i16 y;
    u32 data;  // the owner's index
};
static_assert(sizeof(BlockEntityRef) == 8);

// BlockEntity.getUpdateTag of a block entity that has one to show (a sign's text): what the chunk
// packet and block_entity_data carry of it - a tag in the network form (type, payload), owned by
// the chunk. Most block entities have none, most chunks no array of these.
struct BlockEntityTag {
    u8* bytes = nullptr;
    u32 len = 0;
    u32 debt = 0;          // what the game owes of it to those who see it: the number that has there, and one; 0: nothing yet
    u64 by = 0;            // whose doing it is, as a handle of the game's; 0: nobody's
    bool changed = false;  // it was set anew; whoever keeps a copy takes this back
};

// Which of a chunk's tags a packet of it carries, where not all of them fit one (write_chunk_body): those shorter than `len`,
// and of those of just that length the first `as_long` in the chunk's list. As it is made: all.
struct TagCut {
    u32 len = ~0u, as_long = 0;
    bool any() const { return len != ~0u; }  // some were left out
    // Is this one of them? Asked of each, in the order of the list (of a copy: it counts).
    bool takes(u32 tag) { return tag < len || (tag == len && as_long != 0 && as_long-- != 0); }
};

// The scheduled ticks of a chunk (world/ticks.hpp).
struct ChunkTicks;

// What the random ticks of one section have to do (see Dimension, "random ticks"): of its cells
// that tick at random, how many may act whatever is around them, how many are about to die of
// what stands on them - and how many of its cells are soil something could spread to.
struct RandomCounts {
    u16 always = 0, dying = 0, targets = 0;
};

// A box of a structure that says itself what spawns in it - in a trial chamber nothing, in a fortress its own monsters -, as
// far as it lies in the chunk. Which list that is, is the tables' to say (proto::gen::spawning::kOverrides); which boxes a
// chunk has, whoever made it (worldgen/spawn_boxes.hpp). They are in the order of their structures.
struct StructureBox {
    // Which structure's, and which box: a chunk's file has these eight bytes as they are, and those written before there were
    // more structures than a byte counts have the number's low bits first, then this one: 0: a piece's box; 1: the one around all
    // the pieces of a start (StructureStart.getBoundingBox). The rest of the number is behind it.
    u16 of;
    u8 x, z;     // the first block within the chunk | the last << 4
    i16 y0, y1;  // the lowest block and the highest

    static constexpr u32 kMostStructures = 1u << 15;

    StructureBox() = default;
    constexpr StructureBox(u32 structure, bool whole, u8 across_x, u8 across_z, i16 low, i16 high)
        : of(bits_of(structure, whole)), x(across_x), z(across_z), y0(low), y1(high) {}

    // Its place in the registry (worldgen::structure_name).
    constexpr u32 structure() const { return (of & 0xFFu) | (of >> 9u) << 8; }
    constexpr bool whole() const { return (of >> 8 & 1) != 0; }
    void set_structure(u32 structure) { of = bits_of(structure, whole()); }

    bool contains(u32 bx, i32 y, u32 bz) const {  // (a block of the chunk, by its place in it)
        return bx >= (x & 15u) && bx <= x >> 4 && bz >= (z & 15u) && bz <= z >> 4 && y >= y0 && y <= y1;
    }
    bool operator==(const StructureBox&) const = default;

  private:
    static constexpr u16 bits_of(u32 structure, bool whole) {
        return static_cast<u16>((structure & 0xFF) | (whole ? 1u << 8 : 0u) | (structure >> 8) << 9);
    }
};
static_assert(sizeof(StructureBox) == 8);

// Bytes a chunk keeps for somebody: what came with an imported chunk and nobody here reads (Chunk::keep), what
// generation left to be done when the chunk first ticks (post_process, made_entities), its StructureBoxes.
struct KeptData {
    u32 len = 0;
    u8* bytes = nullptr;
};

enum class ChunkStatus : u8 {
    Generated,   // blocks, heightmaps and sky sources are final; unknown to the light engine
    LightReady,  // sections registered with the light engine (vanilla INITIALIZE_LIGHT)
    Lit,         // its own light sources are propagated (vanilla LIGHT)
};

// The sections of a chunk, from the lowest up: as many as its dimension has. A chunk that is taller than an ordinary one has
// the rest of them right behind these (TallChunk), so an index goes on past the end of this array: by way of a pointer, for
// what a compiler is told of an array it takes at its word.
struct SectionRow {
    ALWAYS_INLINE Section& operator[](usize i) { return reinterpret_cast<Section*>(this)[i]; }
    ALWAYS_INLINE const Section& operator[](usize i) const { return reinterpret_cast<const Section*>(this)[i]; }

  private:
    Section own_[kMaxSections];
};

struct Chunk {
    i32 x = 0, z = 0;
    ChunkStatus status = ChunkStatus::Generated;
    bool sky_on = false;  // vanilla "light enabled" for the column, per layer
    bool block_on = false;
    bool modified = false;  // differs from what the generator produced (kept with the chunk when it is saved)
    // This chunk and its eight neighbours are lit: it may be sent, edited and broadcast. Until then
    // light changes in it are not recorded (ChunkHolder does the same for non-ticking chunks).
    bool ticking = false;
    bool frame_valid = false;
    bool light_listed = false;  // queued in the light engine's changed list
    u8 sections_count = 0;
    u16 light_count = 0;
    // Differs from what is on disk (ChunkAccess.isUnsaved): a block, a light value, a block entity
    // changed - or it has never been saved. What it holds that the game owns (containers, entities)
    // is the game's to mark.
    bool dirty = false;
    // It was lit when it was saved: its light came with it, and lighting it is not to be done again
    // (ChunkStatusTasks.isLighted).
    bool loaded_lit = false;
    // Its light sections - a bit each - whose light a worker has made, as if there was nothing around the chunk
    // (world/light_alone.hpp): all those that hold light for the sake of its own blocks. 0: none, all of it is to be made.
    u32 lit_alone = 0;
    bool unloading = false;       // picked to leave the world in this pass (Dimension::unload)
    bool saved_entities = false;  // its copy on disk holds entities of the game's: one without them has to replace it
    // The herds a chunk is generated with are still to be made (ChunkStatus.SPAWN): they are put where the
    // light lets them be, and a chunk is lit in the world - so the game makes them when it first ticks
    // (Dimension::to_spawn), and until then the chunk is kept with this said of it.
    bool spawn_pending = false;
    bool spawn_listed = false;  // it is in Dimension::to_spawn()
    u32 frame_len = 0;
    u8* frame = nullptr;  // cached level_chunk_with_light packet, framed and compressed
    // Bumped whenever the frame goes stale; a frame that a worker compressed is taken only if it
    // was made of this version. frame_job: the version a worker is at work on, 0 for none; frame_tries: how many
    // it was given since the chunk was last sent to anybody (Dimension::frame_if_ready).
    u64 frame_version = 0, frame_job = 0;
    u8 frame_tries = 0;
    TagCut frame_cut;    // which of its tags the frame has: whoever is sent it is owed the others
    u64 saved_tick = 0;  // when it was last written out, or loaded; kSaveNow: it is to be written as this loop ends
    static constexpr u64 kSaveNow = ~0ull;
    u64 idle_tick = 0;               // when it was first found in nobody's reach; 0 while someone wants it
    BiomeSection* biomes = nullptr;  // [sections_count], or null while every section has one biome (biome_of, biome_at)
    LightQueue* queued = nullptr;
    // What came with an imported chunk and nobody here reads - the rest of its NBT, its entities - kept
    // so that nothing of a world is lost on the way in (server/save/import.hpp).
    KeptData keep;
    // What generation left to be done when the chunk and those beside it first tick (ProtoChunk.postProcessing): the
    // blocks whose fluid is to be let flow, 4 bytes each - section << 12 | x | y << 4 | z << 8,
    // little-endian, in the order they were marked within a section, sections from the bottom.
    // Gone once it is done (Dimension::post_processed); kept with the chunk until then.
    KeptData post_process;
    bool post_listed = false;  // it is in Dimension::to_post_process()
    // The entities generation put into the chunk and that are still to be made (ProtoChunk.getEntities) - a
    // hut's witch, a village's people -: their tags, one after the other, each u32 length and then one
    // nameless NBT compound (GenChunk::entities). The game makes them when the chunk first ticks
    // (Dimension::to_spawn, server/mobs/structure_mobs.cpp), and then they are entities like any other; what it
    // has no entity for stays, and is asked about again when the chunk next
    // begins to tick. (An import's are in `keep`; those of them that are made come here as the chunk is read: chunk_io.cpp.)
    KeptData made_entities;
    // The boxes of the structures that say themselves what spawns in them, and the pieces' of those that an advancement is for
    // being in (boxes_of): the chunk's for good, as a structure's place is - whatever became of its blocks. Most chunks have
    // none. `boxes_known` false: whether it has any, nobody knows - it was made by a generator that has no structures, or its
    // file was written before there were any and nobody could say.
    KeptData structure_boxes;
    bool boxes_known = false;
    // ChunkAccess.inhabitedTime: the ticks that a player was near enough for mobs to spawn here, which the difficulty of a place
    // grows with (Game::count_inhabited, effective_difficulty). Never below nought; kept with the chunk when that is written.
    i64 inhabited = 0;
    // The chunk's block entities, in no order. A handful at most in nearly every chunk that has
    // any: finding one by position is a scan of this array.
    BlockEntityRef* block_entities = nullptr;
    // Where in block_entities the one at a block is, for a chunk that holds many (a field of hoppers, each asking
    // every tick what is over it): an open-addressing table of indices, a power of two long and at most half full,
    // or null - it is a cache, made by the first that asks (Dimension::block_entity) and kept in step from then on.
    u32* block_entity_index = nullptr;
    u32 block_entity_index_mask = 0;
    // It came with block entities, and who owns those has not read them yet (Dimension::adopted): that one is not among
    // `block_entities` says nothing. Whoever reads them takes this back.
    bool unread = false;
    BlockEntityTag* block_entity_tags = nullptr;       // [block_entity_cap], beside block_entities - or null: nobody has one
    u32 block_entity_count = 0, block_entity_cap = 0;  // (as many as there are blocks: 98 304)
    // Light sections whose data changed since the last broadcast (bit = light section index).
    u32 sky_changed = 0, block_changed = 0;
    // What a section holds, a bit per section: anything but air; and - these three are set when
    // such a block is put there and never cleared - a block whose collision shape reaches out of
    // its cell, one that acts on an entity in it or on it, one that breaks a fall.
    // (Dimension::holds: what collision queries and entity physics ask before reading blocks.)
    u32 filled_sections = 0, large_sections = 0, entity_sections = 0, fall_sections = 0;
    // ...and, kept exact, the sections that hold a fluid (Section::fluids is not nothing: vanilla's
    // LevelChunkSection.hasFluid, which is what an entity asks before it looks for fluid around it).
    u32 fluid_sections = 0;
    // ...and the sections that hold - or held: as the three above - what a path keeps away from and is no fluid:
    // a cactus, a fire, a wither rose (path::kDanger; water and lava are fluid_sections'). What the search asks
    // before it reads the cells around one (ai::cell_type).
    u32 danger_sections = 0;
    // ...and those that hold, or held, a point of interest (poi::kOfState): what the dimension's index of them looks at as the
    // chunk comes (poi::Index::adopt). Most chunks have none.
    u32 poi_sections = 0;
    // Which state of the program's tables (StateTables::number) the masks above and the counts of random ticks below were made
    // by.
    u32 facts_by = 0;
    // ---- block ticks. Which chunks are simulated is the game's to say, by the players' simulation
    // distance: how many of them have this chunk within it (ChunkLevel.isEntityTicking: where mobs come, and random
    // ticks - Dimension::ticks_at_random), and how many within one chunk more (scheduled ticks: isBlockTicking).
    // The third is what of the two its random ticks go by (Dimension::simulate).
    u16 sim_refs = 0, block_refs = 0, random_refs = 0;
    bool block_ticking() const { return ticking && block_refs != 0; }
    // It is in the world, and ticks, for no player's sake: held about one that is forced (`/forceload`), or kept while saving is
    // off. An entity in it ticks only if it is in somebody's reach all the same - it is one that is forced, a portal's
    // (Game::note_still).
    bool still = false;
    bool entity_ticking() const { return ticking && (LIKELY(!still) || sim_refs != 0); }
    ChunkTicks* block_ticks = nullptr;  // its scheduled ticks; null while it never had one
    ChunkTicks* fluid_ticks = nullptr;  // ...and those of its fluids: a list of its own (LevelChunk.fluidTicks)
    // A bit per section: it holds cells that tick at random (Section::ticking); cells of them that
    // may always act; cells that are dying; soil that can be spread to - and, worked out from
    // those of this chunk and the eight around it, the sections whose random ticks can do
    // anything at all. Only those are ticked (Dimension::random_chunks).
    u32 ticking_sections = 0, always_sections = 0, dying_sections = 0, target_sections = 0, active_sections = 0;
    static constexpr u32 kUnlisted = ~0u;
    u32 random_slot = kUnlisted;  // its place among the chunks with random ticks to run
    RandomCounts random[kMaxSections];
    // Vanilla SkyLightSectionStorage.topSections for this column: highest light-storing section
    // y + 1, or kNoSkyTop.
    i32 sky_top = kNoSkyTop;
    static constexpr i32 kNoSkyTop = INT32_MIN;

    // Per light section: vanilla LayerLightSectionStorage.SectionState (neighbour count in the low
    // 5 bits, kHasData when the section itself has blocks), plus our pending-removal mark.
    // kRetain goes with kPendingRemoval: the section stops storing light because a chunk beside it
    // left the world, not because a block went - its layers are kept (queued) for when that chunk is back.
    static constexpr u8 kNeighbourMask = 31, kHasData = 32, kPendingRemoval = 64, kRetain = 128;
    static constexpr u8 kMarks = kPendingRemoval | kRetain;
    u8 light_state[kMaxLightSections] = {};
    LightLayer sky[kMaxLightSections];
    LightLayer block[kMaxLightSections];

    u16 biome[kMaxSections] = {};  // one biome per section for now (network id in worldgen/biome)

    ColumnMap world_surface, motion_blocking, motion_blocking_no_leaves;
    ColumnMap sky_sources;  // lowest y that still has direct sky light, stored minus (min_y - 1)

    // Whether what is by section - the masks, the light, the biomes, the column maps - is not here but behind the sections.
    // (Its masks here are not empty for that: `active_sections`, `ticking_sections` and `poi_sections` say whether there is any
    // such section at all, `danger_sections` is folded: ai::Cells::danger_near.)
    bool tall() const { return sections_count > kMaxSections; }
    // The first free block of a column over what is no air, over what stops a motion or is a fluid, and over that without
    // leaves: counted from the world's lowest, by x + z * 16. Of any chunk, as `biome_of`: the biome of a section that has one.
    ALWAYS_INLINE u32 world_surface_at(u32 column) const {
        return LIKELY(!tall()) ? world_surface.get(column) : tall_height(kWorldSurface, column);
    }
    ALWAYS_INLINE u32 motion_blocking_at(u32 column) const {
        return LIKELY(!tall()) ? motion_blocking.get(column) : tall_height(kMotionBlocking, column);
    }
    ALWAYS_INLINE u32 motion_blocking_no_leaves_at(u32 column) const {
        return LIKELY(!tall()) ? motion_blocking_no_leaves.get(column) : tall_height(kMotionBlockingNoLeaves, column);
    }
    ALWAYS_INLINE u16& biome_of(u32 si) { return LIKELY(!tall()) ? biome[si] : *tall_biome(si); }
    ALWAYS_INLINE u16 biome_of(u32 si) const { return const_cast<Chunk*>(this)->biome_of(si); }
    // LevelChunkSection.getBiome: of a block of a section, by y << 8 | z << 4 | x.
    ALWAYS_INLINE u16 biome_at(u32 si, u32 i) const {
        return UNLIKELY(biomes != nullptr) && biomes[si].bits ? biomes[si].at(i) : biome_of(si);
    }
    const u16* biome_row() const { return &const_cast<Chunk*>(this)->biome_of(0); }  // ...of all of them, for who asks for each
    COLD u32 tall_height(u32 map, u32 column) const;
    COLD u16* tall_biome(u32 si);
    // LevelChunk.getHighestFilledSectionIndex: of the sections that hold anything but air the highest; -1: none does.
    i32 highest_filled() const;
    bool filled(u32 si) const;

    // The layer a client is sent and a file is written for a light section: the stored one, or the
    // one that waits to be (LayerLightSectionStorage.getDataLayerData).
    inline const LightLayer& sky_layer(u32 li) const;
    inline const LightLayer& block_layer(u32 li) const;

    SectionRow sections;  // (the last, and nothing behind it)
};

template <u32 N>
struct LightQueueOf {
    LightLayer sky[N];
    LightLayer block[N];
};
inline std::span<const StructureBox> boxes_of(const Chunk& c) {
    return {reinterpret_cast<const StructureBox*>(c.structure_boxes.bytes), c.structure_boxes.len / sizeof(StructureBox)};
}
inline const LightLayer& Chunk::sky_layer(u32 li) const { return sky[li].present() || !queued ? sky[li] : queued->sky[li]; }
inline const LightLayer& Chunk::block_layer(u32 li) const {
    return block[li].present() || !queued ? block[li] : queued->block[li];
}

// ---- what a chunk's blocks say about it (world/chunk.cpp). Pure functions of the chunk: a worker
// runs them on a chunk it has just read or generated.
// Heightmap.primeHeightmaps for the three heightmaps a client is sent.
void prime_heightmaps(Chunk& c);
// Chunk::filled_sections and the three masks beside it. Returns bit 0 if any section holds a shape
// that reaches out of its cell, bit 1 if any holds a block that acts on entities.
u32 fill_section_masks(Chunk& c);
// ChunkSkyLightSources.fillFrom. Behind prime_heightmaps, whose world_surface it begins at.
void fill_sky_sources(Chunk& c, const Layout& l);
// Chunk::random and the four masks that say which of its counts are not zero (not
// active_sections: that takes the chunks around it, and is the dimension's to work out).
void count_random_ticks(Chunk& c);
// Of what a tag says - this breaks a fall, a path keeps away from that, grass spreads to this - the tables of block states come
// to say something else where a data pack changes the tag, at a `/reload`, while chunks are loaded that were read by what they
// said before.
struct StateTables {
    u32 number = 0;           // so many times has what a chunk keeps of a state changed; never without packs
    std::vector<u32> traits;  // by state: the number with which section_traits last did (empty: none ever has),
    std::vector<u32> random;  // ...and state::kRandom
};
extern StateTables state_tables;  // written by whoever changes the tables, while every game and worker stands
// ...and what generation reads of the tables that a tag has a part in: as the server started with them, for as long as it runs,
// for a chunk that is generated is a function of the seed and its place, and not of how often somebody has said /reload.
struct StartTables {
    const u8* connect = state::kConnect;
    const u8* wall_above = state::kWallAbove;
    proto::gen::tag::Rows biomes;  // the sets of tag::biome
    StayTables stay;               // what decides whether a block can stay (world/stay.hpp)
    bool has(proto::gen::tag::Biome set, u32 biome) const {
        return biome < biomes.entries && (biomes.rows[set.row * biomes.words + (biome >> 6)] >> (biome & 63) & 1);
    }
};
extern StartTables start_tables;
// They are a copy from here on: the tables are about to be changed for the first time since the start. (Everybody stands.)
void keep_start_tables();

// What is around such a change: it is made as the tables say what they said, and `done` when they say what they shall.
class StateTablesChange {
  public:
    StateTablesChange();
    void done();

  private:
    std::vector<u8> traits_, random_;
};
// The masks and the counts of a chunk that were made by other tables than there are now, where a state that is in it has become
// another. (Its heightmaps stay as they are until a block changes, as in vanilla, which keeps them as it keeps the blocks.)
// Whether anything was made again.
bool renew_facts(Chunk& c);
// Every section has this biome: what a generator says of a world of one.
void fill_biome(Chunk& c, u16 id);
// All of the above, and the non-air counts are the sections' own: after this a chunk whose
// sections, biomes and light are in place is ready to be adopted.
u32 derive(Chunk& c, const Layout& l);

}  // namespace world
