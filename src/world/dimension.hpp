// SPDX-License-Identifier: GPL-3.0-or-later
// Dimension: one level - its chunks, the light engine over them, the cache of wire frames, and
// the coming and going of chunks.
//
// A chunk's life (the same staging as vanilla's chunk statuses, for the same reason: a chunk's
// light depends on its neighbours' blocks):
//
//   request(c)  a worker reads it from its region file, or runs the generator, and derives
//               heightmaps and sky sources (world/store.hpp, world/chunk_io.hpp)
//   adopt       pump() copies it into the world's pools and registers its sections - and the
//               light it was saved with - with the light engine                 (-> LightReady)
//   lit         all 8 neighbours loaded: its own light sources propagate, unless it came lit
//               from disk                                                        (-> Lit)
//   ticking     all 8 neighbours lit: light is final, the chunk may be sent, edited and
//               broadcast. Its frame - the packet, compressed - is built when first asked for:
//               the tick thread writes the body, a worker deflates it; it is cached until a
//               block or a light value in the chunk changes.
//   save(c)     its bytes go to the store, which writes them with others of its region
//   unload(c)   out of the world: its neighbours stop ticking, the light engine forgets it
//
// A chunk that entered through request() is promoted as soon as its neighbours allow it, so a
// loaded square of radius r + 2 has its inner r + 1 lit and its inner r ticking. Who wants which
// chunks, and when one has been idle long enough to go, is the game's to say (server/chunks.cpp).
//
// load() / lit() / ticking() / frame() do the same steps at once, on the calling thread and in
// the order the caller names them: tests, benchmarks and start-up.
//
// Tick thread only. Nothing here locks: a worker is handed a chunk outside the world, or bytes,
// never the world.
#pragma once

#include <bit>
#include <span>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/workers.hpp"
#include "world/biomes.hpp"
#include "world/border.hpp"
#include "world/chunk.hpp"
#include "world/chunk_map.hpp"
#include "world/chunk_ways.hpp"
#include "world/generator.hpp"
#include "world/light.hpp"
#include "world/store.hpp"
#include "world/ticks.hpp"

namespace world {

// In a build with DCHECKs the random ticks of sections that are known to have nothing to do are
// run all the same, to be caught doing something (Game::run_random_ticks).
#ifdef NDEBUG
inline constexpr bool kCheckDormantSections = false;
#else
inline constexpr bool kCheckDormantSections = true;
#endif

// Whether a dimension of that many blocks from its bottom to its top has chunks here. Chunk is a block of one size: kMaxSections
// sections and column maps of kHeightmapBits bits, which is what a client reads them by, too (Heightmap: "Mth.ceillog2(
// level.getHeight() + 1)" bits; ChunkSkyLightSources: "Mth.ceillog2(height + 2)"). Where it begins makes no difference. (Any
// other waits for docs/data-packs-design.md, W7.)
inline constexpr i32 kLeastHeight = 256, kMostHeight = static_cast<i32>(kMaxSections) * 16;
constexpr bool has_chunks_of(i32 height) {
    return height >= kLeastHeight && height <= kMostHeight && height % 16 == 0 &&
           std::bit_width(static_cast<u32>(height)) == static_cast<int>(kHeightmapBits) &&
           std::bit_width(static_cast<u32>(height) + 1) == static_cast<int>(kHeightmapBits);
}

class Dimension {
  public:
    // One changed block, in the form the broadcast needs: sorted, these group by chunk and section.
    struct BlockChange {
        Chunk* chunk;
        u16 section;  // section index
        u16 pos;      // SectionPos.sectionRelativePos: x<<8 | z<<4 | y
        bool operator==(const BlockChange&) const = default;
    };
    // A chunk that entered the world in pump(), with what it was made of: the game reads the
    // parts it keeps there (block entities, entities).
    struct Adopted {
        Chunk* chunk;
        LoadedChunk* from;
    };

    // `type_id` is the network id in the dimension_type registry (reg::dimension_type). Without
    // workers everything runs on the calling thread; without a directory nothing is kept, and without `writes` it is read alone.
    Dimension(u32 type_id, std::string name, ChunkGenerator& gen, i32 compression_threshold, base::Workers* workers = nullptr,
              std::string dir = {}, bool sync = true, bool writes = true);
    ~Dimension();
    Dimension(const Dimension&) = delete;
    Dimension& operator=(const Dimension&) = delete;

    u32 type_id() const { return type_id_; }
    const std::string& name() const { return name_; }
    i32 min_y() const { return min_y_; }
    i32 max_y() const { return max_y_; }  // inclusive
    u32 sections() const { return sections_; }
    bool has_skylight() const { return has_sky_; }
    const Layout& layout() const { return layout_; }
    // Whether its chunks have more sections than an ordinary one (world/chunk_ways.hpp).
    bool tall() const { return sections_ > kMaxSections; }
    // Level.getWorldBorder: here, because whoever asks about blocks asks it too. The game moves it, and says so to whom it
    // concerns (server/world_border.cpp).
    const Border& border() const { return border_; }
    Border& border() { return border_; }
    // Whether a block whose collision shape reaches out of its own cell (a fence, a wall: 1.5
    // blocks tall) may be anywhere in this dimension. Only then does a collision query have to
    // read the cells beside its box; never cleared.
    bool has_large_shapes() const { return large_shapes_; }
    // ...and whether a block that does something to an entity inside it or on it (a cobweb,
    // honey, slime) may be anywhere: only then are the blocks an entity passes through looked at.
    bool has_entity_blocks() const { return entity_blocks_; }
    // A block whose collision shape is its block entity's and changes while it stands (physics::kMovingShape: what
    // a piston is moving, a shulker box whose lid is not down): the shape it has just now, as boxes in the world's
    // coordinates - each a shape of one cell - into `out`, and how many; kTableShape: the one the tables have for
    // its state. Whoever keeps the block entities answers (the game: one indirect call a block of these that a
    // query meets, and there are few); nobody: the table's, always.
    static constexpr u32 kMovingBoxes = 24;
    static constexpr i32 kTableShape = -1;
    using MovingShape = i32 (*)(const void* user, i32 x, i32 y, i32 z, BlockState s, double out[][6]);  // x0 y0 z0 x1 y1 z1
    // What an answer that was worked out from blocks is remembered by (ai::nav_move_to_again): a count that every change of a
    // chunk moves on, and that the chunk then has (Chunk::frame_version: not above what it was, and none of it has changed) -
    // and how often a shape was asked for that changes without one.
    u64 changes() const { return versions_; }
    u64 shapes_asked() const { return shapes_asked_; }
    void set_moving_shapes(MovingShape fn, const void* user) { moving_shape_ = fn, moving_user_ = user; }
    i32 moving_shape(i32 x, i32 y, i32 z, BlockState s, double out[][6]) const {
        ++shapes_asked_;
        return moving_shape_ ? moving_shape_(moving_user_, x, y, z, s, out) : kTableShape;
    }
    // The same, asked of the sections that the cells [x0, x1] x [y0, y1] x [z0, z1] lie in: do
    // they hold anything but air (kBlocks), a shape that reaches out of its cell (kLarge), a
    // block that acts on an entity (kEntityBlocks), one that breaks a fall (kFallBlocks), a
    // fluid (kFluids), what a path keeps away from - a fluid among it (kDanger)? A query's cells lie in one
    // section, rarely in eight; this is a mask per chunk.
    static constexpr u32 kBlocks = 1, kLarge = 2, kEntityBlocks = 4, kFallBlocks = 8, kFluids = 16, kDanger = 32;
    ALWAYS_INLINE u32 holds(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) const {
        const i32 s0 = std::max((y0 - min_y_) >> 4, 0), s1 = std::min((y1 - min_y_) >> 4, quick_last_);
        if (UNLIKELY(s0 > s1)) return UNLIKELY(tall()) ? holds_tall(x0, y0, z0, x1, y1, z1) : 0;
        const u32 mask = (2u << s1) - (1u << s0);
        u32 out = 0;
        for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz) {
            for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx) {
                const Chunk* c = map_.find(cx, cz);
                if (UNLIKELY(!c)) continue;
                out |= ((c->filled_sections & mask) ? kBlocks : 0) | ((c->large_sections & mask) ? kLarge : 0) |
                       ((c->entity_sections & mask) ? kEntityBlocks : 0) | ((c->fall_sections & mask) ? kFallBlocks : 0) |
                       ((c->fluid_sections & mask) ? kFluids | kDanger : 0) | ((c->danger_sections & mask) ? kDanger : 0);
            }
        }
        return out;
    }
    ChunkGenerator& generator() { return gen_; }

    // ---- chunks: coming and going
    Chunk* find(i32 cx, i32 cz) const { return map_.find(cx, cz); }
    // Have the chunk loaded: nothing if it is in the world or on its way.
    void request(i32 cx, i32 cz) {
        if (map_.find(cx, cz) || map_.loading(cx, cz)) return;
        map_.set_loading(cx, cz, true);
        store_.load(cx, cz);
    }
    bool loading(i32 cx, i32 cz) const { return map_.loading(cx, cz); }
    // Nobody needs the chunk that was asked for any more: it does not come, and can be asked for
    // again. (Unless it is here already and only waits for pump() to take it in.)
    void forget(i32 cx, i32 cz) {
        if (map_.loading(cx, cz) && store_.forget(cx, cz)) map_.set_loading(cx, cz, false);
    }
    // Somebody does, but not where the chunk's turn is: if it waits to be made, it is as if it had not
    // been asked for, and the caller asks for it anew. One that is only read is left where it is.
    void give_up_turn(i32 cx, i32 cz) {
        if (map_.loading(cx, cz) && store_.forget(cx, cz, true)) map_.set_loading(cx, cz, false);
    }
    // Once a tick: take what the workers have finished. Chunks are adopted - until `deadline_ns`
    // has passed (0: all of them), the rest wait for the next call - then lit and made ticking as
    // far as their neighbours allow.
    void pump(u64 tick, u64 deadline_ns = 0);
    // With keep_adopted(true), what pump() adopted stays listed until release_adopted().
    void keep_adopted(bool on) { keep_adopted_ = on; }
    std::vector<Adopted>& adopted() { return adopted_; }
    void release_adopted();
    // Behind a change of the tables of block states (StateTables): what the chunks that are here keep of them.
    void follow_state_tables();
    // Chunks that began to tick, and chunks that stopped (a neighbour left), since the caller
    // last emptied the lists.
    std::vector<Chunk*>& ready() { return ready_; }
    std::vector<Chunk*>& stopped() { return stopped_; }
    // Chunks that have begun to run their ticks with something of their generation still to do
    // (Chunk::post_process), and whose neighbours take what flows into them (finish_if_ready): the game does it and says so. A
    // chunk that leaves is taken off the list.
    std::vector<Chunk*>& to_post_process() { return post_process_; }
    void post_processed(Chunk& c) {
        std::free(c.post_process.bytes);
        c.post_process = {};
        c.post_listed = false;
        c.dirty = true;
    }

    // Chunks that are lit and whose generation's mobs are still to be made - what its structures came with
    // (Chunk::made_entities), its herds (spawn_pending): the game makes them and says so, with those records of
    // made_entities it made nothing of, which stay (they are other bytes than the chunk's own, and no more of
    // them). A chunk that leaves is taken off the list, and keeps what is said of it.
    std::vector<Chunk*>& to_spawn() { return spawn_; }
    void spawned(Chunk& c, std::span<const u8> left);

    bool persistent() const { return store_.persistent(); }
    ChunkStore& store() { return store_; }
    // Hand the chunk's bytes to the store, with the parts the game keeps in it.
    void save(Chunk& c, const ChunkParts& parts);
    // Take the chunk out of the world (the caller has saved what is to be kept of it). The
    // chunks around it stop ticking and are listed in stopped().
    void unload(Chunk& c);
    // Visit some chunks: see ChunkMap::scan.
    template <class F>
    void scan(u32 budget, F&& f) {
        map_.scan(budget, f);
    }
    template <class F>
    void for_each(F&& f) const {
        map_.for_each(f);
    }
    usize chunk_count() const { return map_.size(); }
    usize loading_count() const { return map_.loading_count(); }

    // ---- chunks: at once, on this thread
    // (For one that is not here it stands still until a worker has read or made it - which on a machine that is busy with
    // other things as well takes the longer, for the workers give way to those: base/workers.hpp.)
    Chunk& load(i32 cx, i32 cz);
    Chunk& lit(i32 cx, i32 cz);
    Chunk& ticking(i32 cx, i32 cz);
    // The level_chunk_with_light packet for (cx, cz), framed for this server's compression
    // threshold. Valid until the next call that changes the world.
    std::span<const u8> frame(i32 cx, i32 cz);
    // The same for a chunk that ticks, if its frame is there; if not, empty - and a worker is
    // put to it, so that a later call has it. A chunk that changes with every tick - a redstone clock runs in it, somebody
    // places blocks - makes each such frame stale before the next tick could send it: after kFrameTries of them the one that
    // is asked for to go out now (`due`) is framed on this thread, or nobody new would ever be sent the chunk.
    static constexpr u32 kFrameTries = 3;
    static constexpr usize kFramedHerePerTick = 512u
                                                << 10;  // bytes of packets that a tick deflates by itself; the first always goes
    std::span<const u8> frame_if_ready(Chunk& c, bool due = false);

    // ---- blocks
    // Air outside the build height and in chunks that are not loaded.
    ALWAYS_INLINE BlockState block(i32 x, i32 y, i32 z) const {
        const Chunk* c = map_.find(x >> 4, z >> 4);
        const u32 si = static_cast<u32>(java_sub(y, min_y_) >> 4);  // (a place out of a tag may be of any height)
        if (UNLIKELY(!c || si >= sections_)) return kAir;
        return c->sections[si].get(Section::index(static_cast<u32>(x & 15), static_cast<u32>(y & 15), static_cast<u32>(z & 15)));
    }
    // LevelChunk.setBlockState, the part that is about the block itself: store the state, keep
    // heightmaps, light and the random-tick counts in step, and record the change for this tick's
    // broadcast. False when nothing changed (same state, outside the world, chunk not ticking).
    // What the change means to the blocks around it is the game's (Game::set_block).
    // `tell`: false for a change vanilla keeps from its clients (a setBlock without UPDATE_CLIENTS: the age
    // of sugar cane) - they see it when the chunk is sent again.
    bool set_block(i32 x, i32 y, i32 z, BlockState s, bool tell = true);
    // ChunkHolder.blockChanged: the block is told to its viewers with this tick's changes,
    // though it is the block it was (what its block entity holds is not).
    void block_changed(i32 x, i32 y, i32 z);

    // ---- scheduled ticks (world/ticks.hpp)
    // The game time, as the level knows it (Level.getGameTime): told once a tick, before
    // anything of that tick is scheduled or saved.
    void set_time(u64 game_time) { time_ = game_time; }
    u64 time() const { return time_; }
    // LevelAccessor.scheduleTick(pos, block, delay, priority): nothing where no chunk is loaded.
    void schedule_tick(i32 x, i32 y, i32 z, u32 block, i32 delay, i32 priority = kTickPriorityNormal) {
        if (Chunk* c = map_.find(x >> 4, z >> 4)) {
            ticks_.schedule(*c, x, y, z, block, static_cast<i64>(time_) + delay, priority);
            c->dirty = true;
        }
    }
    bool has_scheduled_tick(i32 x, i32 y, i32 z, u32 block) const {
        const Chunk* c = map_.find(x >> 4, z >> 4);
        return c && ticks_.has(*c, x, y, z, block);
    }
    // LevelTicks.copyAreaFrom, of the blocks' ticks in a box - `lo` to `hi`, both in it -: what is copied, and there it is put.
    // (A box as large as a command may name: its chunks are there, which is asked before.)
    void copy_ticks(const i32 lo[3], const i32 hi[3], std::vector<LevelTicks::Copied>& out) const;
    void paste_ticks(std::span<const LevelTicks::Copied> ticks, i32 dx, i32 dy, i32 dz);
    void clear_ticks(const i32 lo[3], const i32 hi[3]);  // LevelTicks.clearArea, likewise
    LevelTicks& block_ticks() { return ticks_; }
    // LevelAccessor.scheduleTick(pos, fluid, delay): the fluids' list, which runs after the
    // blocks' (ServerLevel.fluidTicks). `fluid`: its id in the fluid registry.
    void schedule_fluid_tick(i32 x, i32 y, i32 z, u32 fluid, i32 delay) {
        if (Chunk* c = map_.find(x >> 4, z >> 4)) {
            fluid_ticks_.schedule(*c, x, y, z, fluid, static_cast<i64>(time_) + delay);
            c->dirty = true;
        }
    }
    bool has_scheduled_fluid_tick(i32 x, i32 y, i32 z, u32 fluid) const {
        const Chunk* c = map_.find(x >> 4, z >> 4);
        return c && fluid_ticks_.has(*c, x, y, z, fluid);
    }
    LevelTicks& fluid_ticks() { return fluid_ticks_; }

    // ---- random ticks
    // A random tick is three cells picked in each section of each simulated chunk, every game
    // tick (ServerLevel.tickChunk) - and nearly all of them find nothing to do: the cell is not
    // one that ticks, or it is grass that is neither dying nor has anywhere to spread to. So the
    // sections are counted instead of asked: how many of a section's cells tick at random
    // (Section::ticking), how many of those may act whatever is around them, how many are dying
    // under what stands on them, how many cells are soil a spreader could take (RandomCounts,
    // kept by set_block cell by cell, counted in full when a chunk is loaded). A section whose
    // counts say that none of its random ticks can do anything - it is "dormant" - is not
    // ticked, and costs nothing until a block changes within its reach. What remains is this
    // list: the chunks that tick, are simulated, and hold a section with something to do.
    const std::vector<Chunk*>& random_chunks() const { return random_; }
    // ServerChunkCache.tickChunks: a chunk has its random ticks where a player simulates it and it ticks at all. A view that is
    // narrower than the simulation distance ends the second before the first, a chunk further than entities tick - where the
    // scheduled ticks end, too: `further`, for as long as the server runs (Game::simulated_radius).
    void random_ticks_go_further(bool further) { random_further_ = further; }
    bool ticks_at_random(const Chunk& c) const { return c.ticking && c.random_refs != 0; }
    // A player's simulation distance came to cover the chunk, or ceased to (see Chunk::sim_refs) - or a ticket's (`ticket`),
    // whose random ticks go as far as its entities tick, whatever the views are.
    void simulate(Chunk& c, i32 sim_delta, i32 block_delta, bool ticket = false);

    // ---- block entities (LevelChunk.blockEntities). The dimension keeps where they are and of
    // which type - what a chunk packet says; `data` belongs to the caller.
    // The block entity at a position, null if there is none.
    const BlockEntityRef* block_entity(i32 x, i32 y, i32 z) const;
    // LevelChunk.addAndRegisterBlockEntity. The position must be free and in a loaded chunk.
    void add_block_entity(i32 x, i32 y, i32 z, u32 type, u32 data);
    // LevelChunk.removeBlockEntity: false if there was none; `data` receives its handle.
    bool remove_block_entity(i32 x, i32 y, i32 z, u32& data);
    // What the block entity at a block shows a client (BlockEntity.getUpdateTag): a tag in the
    // network form, copied; empty for none. The chunk's packet carries it from now on. (One no client would read is kept
    // as a compound of nothing.)
    void set_block_entity_tag(i32 x, i32 y, i32 z, std::span<const u8> tag);
    std::span<const u8> block_entity_tag(i32 x, i32 y, i32 z) const;
    // ...with what is kept beside it for whoever tells those who see it (Game::tell_block_entity); null where there is none.
    BlockEntityTag* shown_tag(i32 x, i32 y, i32 z);
    // Whose packet is being handled, as a handle of the game's; 0: nobody's. What a block entity is made to show meanwhile is
    // that player's doing (BlockEntityTag::by).
    void set_acting(u64 who) { acting_ = who; }
    // ChunkAccess.fillBiomesFromNoise: every cell of the chunk set anew - `becomes(x, y, z, now)`, of a cell by its own
    // coordinates (QuartPos: a fourth of a block's), the biome it has and is to have -, section by section from the bottom, each
    // x by y by z. Whoever has been sent the chunk is the caller's to tell.
    template <class F>
    void refill_biomes(Chunk& c, F&& becomes) {
        for (u32 si = 0; si < c.sections_count; ++si) {
            const BiomeSection* const had = c.biomes && c.biomes[si].count ? &c.biomes[si] : nullptr;
            const u16 one = c.biome_of(si);
            BiomeFill fill(had ? had->palette[0] : one);
            for (u32 x = 0; x < 4; ++x)
                for (u32 y = 0; y < 4; ++y)
                    for (u32 z = 0; z < 4; ++z) {
                        const u32 cell = y << 4 | z << 2 | x;
                        const u16 now = had ? had->palette[had->index[cell]] : one;
                        fill.set(cell, static_cast<u16>(becomes(c.x * 4 + static_cast<i32>(x),
                                                                (min_y_ >> 2) + static_cast<i32>(si * 4 + y),
                                                                c.z * 4 + static_cast<i32>(z), now)));
                    }
            put_biomes(c, si, fill);
        }
    }
    // What the chunk at a block holds changed in a way only its owner knows (a container's
    // contents): it is to be saved again.
    void mark_dirty(i32 x, i32 z) {
        if (Chunk* c = map_.find(x >> 4, z >> 4)) c->dirty = true;
    }

    // ---- per tick
    // Bring light up to date with this tick's block changes. Call once, after all set_block calls
    // and before reading the change lists.
    void update_light();
    // This tick's block changes, sorted by chunk, section, position, without duplicates.
    std::vector<BlockChange>& block_changes();
    // Chunks with Chunk::sky_changed / block_changed bits to broadcast.
    std::vector<Chunk*>& light_changes() { return light_.changed(); }
    // Forget both lists (clears the per-chunk masks).
    void end_tick();

    LightEngine& light() { return light_; }
    const LightEngine& light() const { return light_; }
    usize memory_bytes() const;  // pools + cached frames, for diagnostics
    // Nobody is in this world, and nobody comes for a while: what it keeps to be quick with the next chunk is given back.
    void shrink();

  private:
    struct FrameJob;
    COLD u32 holds_tall(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) const;
    COLD bool set_block_beyond(i32 x, i32 y, i32 z, BlockState s, bool tell);
    template <class S>
    void update_heightmaps(typename S::Chunk& c, u32 lx, i32 y, u32 lz, BlockState s);
    void squeeze(Chunk& c);
    void encode(Chunk& c, bool sure = false);
    template <class S>
    bool set_block_raw(typename S::Chunk& c, i32 x, i32 y, i32 z, BlockState s, bool tell = true);
    static void free_block_entities(Chunk& c);
    template <class S>
    void recount_random(typename S::Chunk& c, u32 si, u32 lx, i32 y, u32 lz, BlockState old, BlockState s);
    template <class S>
    typename S::Mask active_mask(const typename S::Chunk& c) const;
    template <class S>
    void refresh_active(typename S::Chunk& c);
    void status_changed(Chunk& c);
    void finish_if_ready(Chunk& c);
    void start_ticking(Chunk& c);
    void stop_ticking(Chunk& c);
    Chunk& adopt(LoadedChunk& lc);
    template <class S>
    Chunk* taken_in(const LoadedChunk& lc);
    void promote_around(i32 cx, i32 cz);
    void put_biomes(Chunk& c, u32 section, const BiomeFill& fill);
    void invalidate(Chunk& c) {
        c.frame_valid = false;
        c.frame_version = ++versions_;
    }
    static void frame_work(base::Task& t);
    static void frame_done(base::Task& t);

    u32 type_id_;
    std::string name_;
    ChunkGenerator& gen_;
    i32 threshold_;
    i32 min_y_, max_y_;
    u32 sections_;
    // What the questions ask that are asked of every block and every entity: of an ordinary dimension its end, of a tall one
    // that there is nothing within them - so it leaves by the door of what is outside of a world, and behind that it is asked
    // (holds_tall, set_block_beyond).
    i32 quick_last_, quick_max_y_;  // the highest section; the highest block
    bool has_sky_;
    Layout layout_;
    Border border_;
    bool large_shapes_ = false, entity_blocks_ = false;
    MovingShape moving_shape_ = nullptr;
    mutable u64 shapes_asked_ = 0;
    const void* moving_user_ = nullptr;
    bool keep_adopted_ = false;

    ChunkMap map_;
    SectionAllocator alloc_;
    BlockPool chunk_pool_;
    LightEngine light_;
    base::Workers own_workers_{0};  // when none are given: everything on the calling thread
    base::Workers& workers_;
    ChunkStore store_;
    LevelTicks ticks_, fluid_ticks_;
    u64 time_ = 0;
    std::vector<Chunk*> random_;
    bool random_further_ = false;
    base::ByteBuf tick_scratch_;
    std::vector<BlockChange> changes_;
    bool changes_sorted_ = true;
    base::ByteBuf scratch_;
    usize frame_bytes_ = 0;
    usize framed_here_ = 0;  // bytes of packets this tick has framed itself (frame_if_ready)
    u64 acting_ = 0;         // set_acting
    u64 versions_ = 0;
    u64 tick_ = 0;
    std::vector<Adopted> adopted_;
    std::vector<Chunk*> ready_, stopped_, post_process_, spawn_;
};

}  // namespace world
