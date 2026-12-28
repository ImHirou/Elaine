// SPDX-License-Identifier: GPL-3.0-or-later
// The chunks a decoration works in: what vanilla's WorldGenRegion is to a feature
// (net.minecraft.server.level.WorldGenRegion, and the ProtoChunk behind it, of the 26.3 jar).
//
// A chunk is decorated with the eight around it at hand: its features read all nine and write
// into all nine. A Region is those nine - or a rectangle of chunks that holds the nine of several
// chunks, decorated one after the other (begin) - and every question a feature has of the world:
//
//   block, set_block   ProtoChunk.getBlockState / WorldGenRegion.setBlock: a write moves the four
//                      heightmaps a chunk keeps, leaves a block entity's placeholder, marks what the
//                      block says is to be looked at when the chunk first ticks
//   put_raw            LevelChunkSection.setBlockState, which an ore goes to directly: the block,
//                      and nothing that follows from it
//   height             Heightmap.getFirstAvailable of one of vanilla's six
//   biome              BiomeManager.getBiome: the cell a block's biome is that of
//   raw_brightness     how light it is to whatever must stand in the dark
//
// The rules of the edge are vanilla's where vanilla has one, and they are about the nine, not
// about what else a Region happens to hold - so a chunk comes out the same whichever rectangle it
// was decorated in. A write beyond the nine is refused (WorldGenRegion.ensureCanWrite). A read
// beyond them finds a chunk with nothing in it yet: a server's region holds whatever the chunk
// there happens to be, and nothing in it is one of the things that can be. Neither happens with
// vanilla's features (mcgen.py worldgen census); both are counted.
//
// Light: a chunk that is decorated is not lit, and what a vanilla server tells a feature of the
// light there is a matter of which chunks around its light thread has been given
// (docs/architecture.md, "Features"). Here it is dark, as it is to a chunk made beside older
// ones; a stand that replays a server's run sets what the server said (set_brightness).
//
// Blocks are worked on unpacked. A section a feature touches is spread out into 4096 states of
// the thread's own (RegionWork) the first time, and packed again when the work is done (commit) -
// only if it was written to. A section's bytes follow from its 4096 states alone: the same
// chunk is the same bytes, however it came about.
#pragma once

#include <immintrin.h>

#include <algorithm>
#include <bit>
#include <memory>
#include <optional>
#include <vector>

#include "base/buf.hpp"
#include "world/block.hpp"
#include "world/gen_chunk.hpp"
#include "worldgen/climate.hpp"
#include "worldgen/terrain.hpp"

namespace worldgen {

struct References;  // worldgen/starts.hpp

// What a thread decorates with, kept from one Region to the next: nothing is allocated for the
// second area a thread works on.
struct RegionWork {
    static constexpr u32 kChunks = 16;                                // an area of 4 x 4
    static constexpr u32 kSections = kChunks * world::kMostSections;  // of chunks as tall as there are

    // The blocks of so many sections, spread out: of an area of ordinary chunks to begin with (3 MB), of a taller world's once
    // one is worked on. What a region does not spread is not touched.
    std::unique_ptr<u16[]> flat;
    u32 room = 0;
    RegionWork() { have_room(kChunks * world::kMaxSections); }
    void have_room(u32 sections) {
        if (LIKELY(sections <= room)) return;
        flat.reset(new u16[usize{sections} * 4096]);
        room = sections;
    }
    std::vector<u64> ticks;  // the (chunk, list, type, block) that have a tick: an open-addressing set
    u32 tick_count = 0;
    base::ByteBuf tag;  // a block entity's tag while the region writes one
    // The biomes of the chunk that is decorated, once its features ask for them (Region::biome).
    BiomeGrid biomes;
    std::optional<ZoomedBiomes> zoomed;
};

class Region {
  public:
    struct Pos {
        i32 x, y, z;
        bool operator==(const Pos&) const = default;
    };
    // What happened that vanilla's features do not do (and what a stand reports).
    struct Counts {
        u64 far_reads = 0, refused_writes = 0, far_marks = 0, far_ticks = 0, outside_height = 0, far_entities = 0;
        u64 unported_shapes = 0;  // what a template of the jar's has that nothing here is written for (trace_unported)
        u64 stopped = 0;          // features that came to no end of their own: Share
        i64 dearest = 0;          // ...and the most work that one has taken
    };

    // **What a feature may cost.** Somebody else has written a data pack's: a feature of features of features, a radius of two
    // thousand million, a count of as many again. Vanilla goes on for as long as that says - or ends in an exception, and the
    // server with it. Here each placed feature of a chunk has so much work to give, and all that is placed in the chunk so much
    // together, in units of a block that is looked at: some six nanoseconds (measured, 2026-12-27: each type of the jar's comes
    // to four to twelve a unit of what it pays; how, and what a new one has to pay: docs/conventions/world-generation.md,
    // "Features of data packs"). Whoever goes through what a file says the size of pays for it ahead, and makes nothing more
    // where it is refused: what stands by then stays. It is counted and not timed, so a chunk comes out the same whoever makes
    // it.
    //
    // `kFeatureWork`: a tenth of a second. The dearest of the jar's is a thirtieth of it (expect_cheap,
    // tests/unit/feature_test.cpp); the dearest that a pack people have is known to place, Terralith's sand beaches where the
    // noise is at its most, a quarter. `kChunkWork`: four tenths; a chunk of the jar's takes one thousandth. `kLiveWork`: what
    // grows in a level that ticks, and `/place feature`: forty milliseconds, in which everybody waits.
    static constexpr i64 kFeatureWork = i64{1} << 24, kChunkWork = i64{1} << 26, kLiveWork = 6'000'000;
    bool pay(i64 n) {
        left_ -= n;
        return LIKELY(left_ >= 0);
    }
    // ...and what is known to have been done, or cannot be left half done: whoever pays next is told.
    void charge(i64 n) { left_ -= n; }
    i64 left() const { return left_; }  // (stands and tests)
    bool spent() const { return left_ < 0; }
    // (Whoever lends a Region chunks of a level that ticks: begin has given it a chunk's.)
    void allow(i64 n) { left_ = n, unspent_ = 0; }
    // What a block that is set costs: here, and in a level that ticks, where it is set once more, lit and told (kLiveSet: one by
    // itself in the air is three microseconds, measured on a server with builds beside it).
    static constexpr i64 kSet = 8, kLiveSet = 512;
    // What the game does once for each when the chunk is a chunk of the world: a block that looks at its neighbours, an entity -
    // or a block entity, which is less work and as much to keep.
    static constexpr i64 kMark = 64, kEntity = 1024;
    void set_costs(i64 n) { set_costs_ = n; }
    // Vanilla ends in an exception here (a number is drawn below nought, of a list of none): nothing more comes of this feature.
    void stop() {
        if (left_ >= 0) unspent_ = left_, left_ = -1;
    }
    // A part of what is left, for as long as this is there. (Of one that was stopped only what it has cost is gone: a feature
    // that vanilla would have ended in an exception for takes nothing from those behind it.)
    class Share {
      public:
        Share(Region& of, i64 most) : of_(of), whole_(of.left_), part_(std::min(whole_, most)) { of.left_ = part_; }
        ~Share() {
            of_.counts_.stopped += of_.left_ < 0;
            const i64 left = of_.left_ < 0 ? of_.unspent_ : of_.left_;
            of_.counts_.dearest = std::max(of_.counts_.dearest, part_ - left);
            of_.left_ = whole_ - (part_ - left), of_.unspent_ = 0;
        }
        Share(const Share&) = delete;
        Share& operator=(const Share&) = delete;

      private:
        Region& of_;
        i64 whole_, part_;
    };

    // `chunks`: width * depth of them, by x + z * width, the first at (x0, z0); at most
    // RegionWork::kChunks. They are the Region's until commit().
    Region(RegionWork& work, const NoiseWorld& world, world::GenChunk* const* chunks, i32 x0, i32 z0, u32 width, u32 depth);
    ~Region() { DCHECK(used_ == 0); }
    Region(const Region&) = delete;
    Region& operator=(const Region&) = delete;

    // The chunk that is decorated from here on: it and the eight around it must be in the Region.
    void begin(i32 chunk_x, i32 chunk_z);
    // Pack what was written; the chunks are their owner's again.
    void commit();
    // ...or leave them as they came: what was written is forgotten, no section of theirs is touched. (For
    // chunks that are copies of the live world's, whose sections are not theirs to pack: server/blocks/trees.cpp.)
    void discard() {
        for (u32 slot = 0; slot < width_ * depth_; ++slot) dirty_[slot] = 0;
        used_ = 0;
    }

    // The chunk that is decorated.
    world::GenChunk& center() { return *chunks_[nine_ + 1 + width_]; }
    i32 center_x() const { return center_x_; }
    i32 center_z() const { return center_z_; }
    const NoiseWorld& world() const { return world_; }
    // LevelReader.getSeaLevel: the generator's - which in a world that no noise makes is not this NoiseWorld's.
    i32 sea_level() const { return sea_; }
    void set_sea_level(i32 y) { sea_ = y; }
    // WorldGenerationContext: what a height is counted from (VerticalAnchor) - the noise's bottom, its depth, its sea. Of a level
    // that is not made of noise they are its generator's own (FlatLevelSource: 0, 384, -63).
    const settings::Preset& anchors() const { return UNLIKELY(anchors_.has_value()) ? *anchors_ : world_.preset(); }
    void set_anchors(i32 min_y, i32 depth, i32 sea) {
        anchors_ = world_.preset();
        anchors_->min_y = min_y, anchors_->height = anchors_->gen_depth = depth, anchors_->sea_level = sea;
    }
    const Counts& counts() const { return counts_; }
    void note_unported_shapes(u64 count) { counts_.unported_shapes += count; }

    // The dimension's own height (WorldGenRegion.getMinY, getHeight: the level's) - which in the nether
    // and the end is twice what the generator's noise fills (NoiseWorld::min_y, height: getMinY and
    // getGenDepth of the ChunkGenerator). Code asks the one vanilla's asks.
    i32 min_y() const { return min_y_; }
    i32 world_height() const { return static_cast<i32>(height_); }
    bool outside_height(i32 y) const { return static_cast<u32>(y - min_y_) >= height_; }

    // ProtoChunk.getBlockState: void air beyond the world's height, and plain air wherever a section
    // holds nothing but air of some kind.
    ALWAYS_INLINE u16 block(i32 x, i32 y, i32 z) {
        const u32 up = static_cast<u32>(y - min_y_);
        if (UNLIKELY(up >= height_)) return proto::gen::block::kVoidAir;
        const u32 slot = slot_of(x >> 4, z >> 4);
        if (UNLIKELY(slot == kNoSlot)) return far_read();
        const u32 section = slot * sections_ + (up >> 4);
        if (non_air_[section] == 0) return world::kAir;
        const u16* states = flat_[section];
        if (UNLIKELY(!states)) states = spread(section);
        return states[(up & 15) << 8 | (static_cast<u32>(z) & 15) << 4 | (static_cast<u32>(x) & 15)];
    }
    // What a section itself holds, as BulkSectionAccess reads it (an ore): no air where air of another
    // kind is, and air beyond the world's height.
    ALWAYS_INLINE u16 raw(i32 x, i32 y, i32 z) {
        const u32 up = static_cast<u32>(y - min_y_);
        if (UNLIKELY(up >= height_)) return world::kAir;
        const u32 slot = slot_of(x >> 4, z >> 4);
        if (UNLIKELY(slot == kNoSlot)) return far_read();
        const u32 section = slot * sections_ + (up >> 4);
        const u16* states = flat_[section];
        if (UNLIKELY(!states)) {
            const world::Section& packed = chunks_[slot]->sections[up >> 4];
            if (packed.uniform()) return packed.single;
            states = spread(section);
        }
        return states[(up & 15) << 8 | (static_cast<u32>(z) & 15) << 4 | (static_cast<u32>(x) & 15)];
    }
    // WorldGenRegion.setBlock. False: the block is in none of the nine chunks.
    bool set_block(i32 x, i32 y, i32 z, u16 state, u32 flags = 3);
    // The block alone (BulkSectionAccess: ensureCanWrite, then the section itself). False as above.
    bool put_raw(i32 x, i32 y, i32 z, u16 state);
    // Of the blocks along x from (x, y, z) on those `run` has a bit of, as raw and put_raw would take them one by one: what
    // `becomes` makes of a block's state, or kStays. How many it made something of. (A row holds a state or two: that is how
    // often `becomes` is asked. Whoever keeps a log of what is set has them set one by one: logged().)
    static constexpr u32 kStays = ~0u;
    template <class F>
    u32 replace_row(i32 x, i32 y, i32 z, u32 run, F&& becomes) {
        const u32 up = static_cast<u32>(y - min_y_);
        u32 count = 0;
        while (run != 0) {
            // Those of one chunk.
            const i32 chunk_x = (x + std::countr_zero(run)) >> 4, begin = chunk_x * 16 - x, end = begin + 16;
            u32 left = (begin >= 0 ? run >> begin : run << -begin) & 0xFFFF;
            run = end >= 32 ? 0 : run & (~0u << end);
            const u32 slot = slot_of(chunk_x, z >> 4), section = slot * sections_ + (up >> 4);
            if (slot == kNoSlot || up >= height_) continue;
            u16* states = flat_[section];
            if (!states) {
                const world::Section& packed = chunks_[slot]->sections[up >> 4];
                if (packed.uniform() && becomes(packed.single) == kStays) continue;
                states = spread(section);
            }
            __m256i* const row = reinterpret_cast<__m256i*>(states + ((up & 15) << 8 | (static_cast<u32>(z) & 15) << 4));
            const __m256i have = _mm256_loadu_si256(row);
            __m256i made = have;
            while (left != 0) {
                const u16 state =
                    states[((up & 15) << 8 | (static_cast<u32>(z) & 15) << 4) + static_cast<u32>(std::countr_zero(left))];
                const __m256i same = _mm256_cmpeq_epi16(have, _mm256_set1_epi16(static_cast<i16>(state)));
                const u32 mine = _pext_u32(static_cast<u32>(_mm256_movemask_epi8(same)), 0x55555555u) & left;
                left &= ~mine;
                const u32 to = becomes(state);
                if (to == kStays) continue;
                const __m256i bit =
                    _mm256_setr_epi16(1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096, 8192, 16384, -32768);
                const __m256i here = _mm256_cmpeq_epi16(_mm256_and_si256(_mm256_set1_epi16(static_cast<i16>(mine)), bit), bit);
                made = _mm256_blendv_epi8(made, _mm256_set1_epi16(static_cast<i16>(to)), here);
                const i32 blocks = std::popcount(mine);
                non_air_[section] =
                    static_cast<u16>(non_air_[section] + blocks * (i32{!world::is_air(to)} - i32{!world::is_air(state)}));
                count += static_cast<u32>(blocks);
                dirty_[slot] |= dirty_bit(up);
            }
            _mm256_storeu_si256(row, made);
        }
        return count;
    }
    bool logged() const { return log_ != nullptr || trace_ != nullptr; }
    // WorldGenRegion.ensureCanWrite, for what asks before it does anything.
    bool can_write(i32 x, i32 z) const { return slot_of(x >> 4, z >> 4) != kNoSlot; }

    // WorldGenRegion.getHeight: the first free y of a column, by world::heightmap.
    ALWAYS_INLINE i32 height(u32 type, i32 x, i32 z) {
        const u32 slot = slot_of(x >> 4, z >> 4);
        if (UNLIKELY(slot == kNoSlot)) {
            ++counts_.far_reads;
            return min_y_;
        }
        return chunks_[slot]->height[type][(static_cast<u32>(x) & 15) | (static_cast<u32>(z) & 15) << 4] + min_y_;
    }

    // The highest there is of what OCEAN_FLOOR_WG says of the nine chunks' columns - which no decoration changes. Over it
    // there is no ground: an ore of the heights, as most are, is seen to be none at once.
    i32 highest_floor() {
        if (highest_floor_ == INT32_MIN) find_highest_floor();
        return highest_floor_;
    }

    // LevelReader.getBiome: the biome of the cell BiomeManager picks for the block. (Nearly all that is asked is asked of
    // the chunk that is decorated: some hundred placements and each of its columns.)
    u16 biome(i32 x, i32 y, i32 z) const {
        if (LIKELY((x >> 4) == center_x_ && (z >> 4) == center_z_ && static_cast<u32>(y - min_y_) <= height_)) {
            if (UNLIKELY(!work_.zoomed)) gather_biomes();
            return work_.zoomed->at(x, y, z);
        }
        return biome_around(x, y, z);
    }
    // The biomes there are in the nine chunks, a bit each (what applyBiomeDecoration collects).
    void possible_biomes(base::Bits& out) const;

    // LevelLightEngine.getRawBrightness.
    i32 raw_brightness(i32 x, i32 y, i32 z) {
        if (UNLIKELY(asked_ != nullptr)) asked_->push_back({x, y, z});
        if (UNLIKELY(light_ != nullptr)) return light_(lit_, x, y, z, false);
        return brightness_;
    }
    // BlockAndTintGetter.getBrightness(LightLayer.BLOCK, pos): none while a chunk is decorated, into which no light has been let
    // yet (docs/architecture.md, "Features").
    i32 block_light(i32 x, i32 y, i32 z) const { return UNLIKELY(light_ != nullptr) ? light_(lit_, x, y, z, true) : 0; }
    // EntityGetter.isUnobstructed(null, a whole block): nobody is in the way of one. In a chunk in the making there is nobody
    // (WorldGenRegion.getEntities: "Collections.emptyList()").
    bool unobstructed(i32 x, i32 y, i32 z) const { return free_ == nullptr || free_(lit_, x, y, z); }
    using Free = bool (*)(const void* of, i32 x, i32 y, i32 z);  // (`of`: set_light's)
    void set_free(Free free) { free_ = free; }
    // For chunks that are copies of the live world's, which is lit: whoever has that is asked (server/blocks/trees.cpp).
    // `block`: the light of blocks alone; else the brighter of that and the sky's.
    using Light = i32 (*)(const void* of, i32 x, i32 y, i32 z, bool block);
    void set_light(Light light, const void* of) { light_ = light, lit_ = of; }
    // For a stand that replays a server's run: what it is told, and where every block it asked about goes.
    void set_brightness(i32 value, std::vector<Pos>* asked) {
        brightness_ = value;
        asked_ = asked;
    }

    // ProtoChunk.markPosForPostProcessing.
    void mark_post_process(i32 x, i32 y, i32 z);
    // LevelAccessor.scheduleTick, of a block (`fluid` false) or a fluid: kept once a block and type,
    // due at once (ProtoChunkTicks).
    void schedule_tick(i32 x, i32 y, i32 z, u32 type, bool fluid, i32 priority = 0);

    // The block entity at a block: nullptr, or the record - whose tag is empty until one is set.
    // ProtoChunkTicks.hasScheduledTick: is a tick of that block asked for there.
    bool has_block_tick(i32 x, i32 y, i32 z, u32 block) const;
    // PotentSulfurBlock.validBlockState, where a block that was no geyser becomes one: it reaches for its
    // block entity - WorldGenRegion.getBlockEntity makes the real one of the placeholder - and has it count
    // anew, which is what the block entity saves from then on.
    void reset_countdown(i32 x, i32 y, i32 z);
    const world::GenBlockEntity* block_entity(i32 x, i32 y, i32 z) const;
    std::span<const u8> block_entity_tag(i32 x, i32 y, i32 z) const;
    // What a feature filled in (one nameless NBT compound). False: there is no block entity there.
    bool set_block_entity_tag(i32 x, i32 y, i32 z, std::span<const u8> tag);

    // For whoever holds a decoration to vanilla's feature by feature: every block that is set from
    // here on - where, and to what - is folded into `*log` (FNV-1a), in the order it is set.
    void set_log(u64* log) { log_ = log; }
    // ...and written down one by one - x, y, z, state - for whoever looks for where two decorations part.
    void set_trace(std::vector<i32>* trace) { trace_ = trace; }
    // ...with, of each, the flags it was set with - and kDestroyed where it was not set but broken
    // (destroy_block). For whoever sets them again in a level (server/blocks/trees.cpp).
    // kBare: a section's own block (put_raw), of which nothing followed.
    // kTold: nothing was set: the six beside that block were told of it (told).
    static constexpr u32 kDestroyed = 1u << 31, kBare = 1u << 30, kTold = 1u << 29;
    void set_trace_flags(std::vector<u32>* flags) { trace_flags_ = flags; }
    // Level.updateNeighborsAt(pos, block): in a chunk in the making nobody is there to hear of it; whoever does this again in a
    // level tells them.
    void told(i32 x, i32 y, i32 z, u16 state) {
        if (LIKELY(trace_flags_ == nullptr)) return;
        trace_->insert(trace_->end(), {x, y, z, static_cast<i32>(state)});
        trace_flags_->push_back(kTold);
    }
    // Level.destroyBlock(pos, true): the block gives way to the fluid it held. A chunk in the making has
    // nobody to see it break and nothing to drop into: that is the caller's, by the trace.
    void destroy_block(i32 x, i32 y, i32 z);

    // WorldGenRegion.getRandom: one source for the whole decoration of a chunk, made from where the
    // chunk is ("worldgen_region_random") - of the kind the world's sources are.
    WorldRandom& random() { return random_; }

    // WorldGenRegion.addFreshEntity: an entity, as the tag it is to be made of (one nameless NBT
    // compound), into the chunk the block (x, z) is in.
    void add_entity(i32 x, i32 z, std::span<const u8> tag);
    // For chunks that are copies of the live world's: the mobs a piece makes and has finalizeSpawn go through are the level's own
    // to finalize - its night, its moon, how hard it is there, what structures its chunks know of -, and go here, each its tag as
    // the piece made it. (A chunk in the making: worldgen/mobs.hpp.)
    void set_live_mobs(std::vector<std::vector<u8>>* mobs) { live_mobs_ = mobs; }
    std::vector<std::vector<u8>>* live_mobs() const { return live_mobs_; }
    // The structures that the chunk which is decorated refers to, for a mob of one that asks in which it stands. Null: nobody has
    // said.
    void set_references(const References* of) { references_ = of; }
    const References* references() const { return references_; }
    // What a piece of a structure knows from the chunks it was placed in before (world::GenNote):
    // the latest among the nine chunks that the piece stands in - (cx0, cz0) .. (cx1, cz1), in
    // chunks - or null; and what it knows now, left in those chunks for the next (its `seq` one more
    // than that of the note it found, whenever what it knows has changed).
    const world::GenNote* latest_note(const world::GenNote& key, i32 cx0, i32 cz0, i32 cx1, i32 cz1);
    void put_note(const world::GenNote& note, i32 cx0, i32 cz0, i32 cx1, i32 cz1);

  private:
    static constexpr u32 kNoSlot = ~0u;

    // The chunk's place in chunks_ if it is one of the nine, else kNoSlot.
    ALWAYS_INLINE u32 slot_of(i32 chunk_x, i32 chunk_z) const {
        const u32 dx = static_cast<u32>(chunk_x - center_x_ + 1), dz = static_cast<u32>(chunk_z - center_z_ + 1);
        if (UNLIKELY(dx > 2 || dz > 2)) return kNoSlot;
        return nine_ + dx + dz * width_;
    }
    NOINLINE u16 far_read() {
        ++counts_.far_reads;
        return world::kAir;
    }
    NOINLINE u16* spread(u32 section);
    NOINLINE void find_highest_floor();
    NOINLINE void gather_biomes() const;
    u16 biome_around(i32 x, i32 y, i32 z) const;
    NOINLINE void log_write(i32 x, i32 y, i32 z, u16 state);
    void update_height(world::GenChunk& chunk, u32 slot, u32 type, i32 x, i32 y, i32 z, u16 state);
    void put_placeholder(world::GenChunk& chunk, u32 at, bool another);
    void drop_block_entity(world::GenChunk& chunk, u32 at);
    bool tick_is_new(u64 key);

    RegionWork& work_;
    const NoiseWorld& world_;
    world::GenChunk* chunks_[RegionWork::kChunks];
    i32 x0_, z0_;
    u32 width_, depth_;
    i32 min_y_;              // the dimension's lowest block...
    u32 height_, sections_;  // ...its height, and the sections a chunk of it has
    i32 sea_;
    i32 center_x_ = 0, center_z_ = 0;
    u32 nine_ = 0;                   // the slot of the chunk at (center - 1, center - 1)
    i32 highest_floor_ = INT32_MIN;  // of the nine, once asked
    u32 used_ = 0;                   // sections spread out so far
    // (By slot * sections_ + section: of an ordinary world the first 384 of each, and the rest is not touched.)
    u16* flat_[RegionWork::kSections];
    u16 non_air_[RegionWork::kSections];  // LevelChunkSection.nonEmptyBlockCount, as it is now
    // A bit a section: written to. Of a world of more than 32 the first bit is section 32's as well, and so on: commit() takes
    // of those the ones that were spread out. (A shift takes its count modulo 32 as it is.)
    u32 dirty_[RegionWork::kChunks];
    static u32 dirty_bit(u32 up) { return 1u << (up >> 4 & 31); }
    i32 brightness_ = 0;
    std::vector<Pos>* asked_ = nullptr;
    Light light_ = nullptr;
    const void* lit_ = nullptr;
    Free free_ = nullptr;
    u64* log_ = nullptr;
    std::vector<i32>* trace_ = nullptr;
    std::vector<u32>* trace_flags_ = nullptr;
    std::vector<std::vector<u8>>* live_mobs_ = nullptr;
    const References* references_ = nullptr;
    u32 writing_ = 3;        // the flags of the set_block that is being logged
    i64 left_ = kChunkWork;  // pay
    i64 set_costs_ = kSet, unspent_ = 0;
    std::optional<settings::Preset> anchors_;
    WorldRandom random_{XoroshiroRandom{u64{0}, u64{0}}};
    Counts counts_;
};

// For whoever looks for what Region::Counts::unported_shapes counted: with WORLDGEN_UNPORTED=<file>
// in the environment, every such thing is written to the file - what it was, and of which block or
// state (their numbers).
void trace_unported(const char* what, u32 of);

// Heightmap.primeHeightmaps: each column counted from the top down to the first block that counts
// for a heightmap - for the heightmaps `types` has a bit of (world::heightmap).
void prime_heightmaps(world::GenChunk& chunk, u32 types);

}  // namespace worldgen
