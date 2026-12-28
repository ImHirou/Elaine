// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/dimension.hpp"

#include <cstring>

#include <algorithm>
#include <new>
#include <thread>
#include <utility>

#include "base/clock.hpp"
#include "nbt/nbt.hpp"
#include "proto/frame.hpp"
#include "world/chunk_codec.hpp"

#include PROTO_GEN_DIMENSION_TYPES_HPP

namespace world {

namespace {

namespace dim = proto::gen::dimension;

// The jar's own dimensions are to go the ordinary way (world/chunk_ways.hpp): no more than 24 sections, and column maps of nine
// bits, which go to a client as they are. Checked as this is compiled, so that a version with a taller world is noticed by who
// builds it, and not by who measures it. (A data pack's may be any: server/packs/read/dimensions.cpp.)
consteval bool jar_goes_the_ordinary_way() {
    for (const dim::Type& t : dim::jar::kTypes)
        if (t.height < 256 || t.height > static_cast<i32>(kMaxSections) * 16 || t.height % 16 || t.min_y % 16) return false;
    return true;
}
static_assert(jar_goes_the_ordinary_way(), "a dimension of the jar's does not fit world::Chunk");

// Heightmap.update() for one map. `mask`/`want` select the map's predicate over state flags.
template <class Columns>
bool update_column(Columns& map, const Chunk& c, i32 min_y, u32 lx, i32 y, u32 lz, BlockState s, u32 mask, u32 want) {
    const u32 i = lx + lz * 16;
    const i32 first = static_cast<i32>(map.get(i)) + min_y;  // getFirstAvailable
    if (y <= first - 2) return false;
    if ((flags_of(s) & mask) == want) {
        if (y >= first) {
            map.set(i, static_cast<u32>(y + 1 - min_y));
            return true;
        }
    } else if (first - 1 == y) {  // the column's top block went away: find the next one down
        for (i32 yy = y - 1; yy >= min_y; --yy) {
            const BlockState b = c.sections[(yy - min_y) >> 4].get(lx, static_cast<u32>(yy & 15), lz);
            if ((flags_of(b) & mask) == want) {
                map.set(i, static_cast<u32>(yy + 1 - min_y));
                return true;
            }
        }
        map.set(i, 0);
        return true;
    }
    return false;
}

}  // namespace

// A frame on its way through a worker: the packet's body as the tick thread wrote it, and what
// the worker makes of it.
struct Dimension::FrameJob {
    Dimension* dim;
    i32 cx, cz;
    u64 version;
    i32 threshold;
    base::ByteBuf body;
    base::ByteBuf sure;  // empty; or a body that is sure to fit, for when no frame holds the one above (write_chunk_body)
    base::ByteBuf out;
    TagCut cut, sure_cut;  // which tags the first has - in the end, the one that was framed - and the second
};

Dimension::Dimension(u32 type_id, std::string name, ChunkGenerator& gen, i32 compression_threshold, base::Workers* workers,
                     std::string dir, bool sync, bool writes)
    : type_id_(type_id),
      name_(std::move(name)),
      gen_(gen),
      threshold_(compression_threshold),
      min_y_(dim::kTypes[type_id].min_y),
      max_y_(dim::kTypes[type_id].min_y + dim::kTypes[type_id].height - 1),
      sections_(static_cast<u32>(dim::kTypes[type_id].height) / 16),
      quick_last_(tall() ? -1 : static_cast<i32>(sections_) - 1),
      quick_max_y_(tall() ? INT32_MIN : max_y_),
      has_sky_(dim::kTypes[type_id].has_skylight),
      layout_{min_y_, min_y_ >> 4, sections_, has_sky_},
      chunk_pool_(static_cast<u32>(chunk_bytes(sections_))),
      light_(map_, layout_),
      workers_(workers ? *workers : own_workers_),
      store_(workers_, layout_, gen_, std::move(dir), sync, writes),
      ticks_(state::kBlockCount, min_y_, sections_ * 16),
      fluid_ticks_(kFluidTickTypes, min_y_, sections_ * 16, &Chunk::fluid_ticks) {}

namespace {

// What a chunk of the world has of its own is the heap's.
void* own_room(usize bytes) {
    void* p = std::malloc(bytes);
    if (UNLIKELY(!p)) std::abort();
    return p;
}

BiomeSection* own_biome_row(u32 sections) { return new (own_room(sizeof(BiomeSection) * sections)) BiomeSection[sections]; }

void free_biomes(Chunk& c) {
    if (LIKELY(!c.biomes)) return;
    for (u32 si = 0; si < c.sections_count; ++si) std::free(c.biomes[si].data);
    std::free(c.biomes);
    c.biomes = nullptr;
}

}  // namespace

Dimension::~Dimension() {
    store_.stop_generation();
    store_.finish();  // what waits to be written is written; nothing of ours is out with a worker after this
    release_adopted();
    map_.for_each([this](Chunk& c) {
        ticks_.release(c);
        fluid_ticks_.release(c);
        base::aligned_delete(c.frame);
        free_block_entities(c);
        free_biomes(c);
        std::free(c.keep.bytes);
        std::free(c.post_process.bytes);
        std::free(c.made_entities.bytes);
        std::free(c.structure_boxes.bytes);
        light_.release_chunk(c);
    });
}

void Dimension::copy_ticks(const i32 lo[3], const i32 hi[3], std::vector<LevelTicks::Copied>& out) const {
    ticks_.running_in(lo, hi, out);
    for (i32 cx = lo[0] >> 4; cx <= hi[0] >> 4; ++cx)
        for (i32 cz = lo[2] >> 4; cz <= hi[2] >> 4; ++cz)
            if (const Chunk* c = map_.find(cx, cz)) ticks_.waiting_in(*c, lo, hi, static_cast<i64>(time_), out);
}

void Dimension::paste_ticks(std::span<const LevelTicks::Copied> ticks, i32 dx, i32 dy, i32 dz) {
    if (ticks.empty()) return;
    i64 least = ticks[0].sub, most = ticks[0].sub;
    for (const LevelTicks::Copied& t : ticks) least = std::min(least, t.sub), most = std::max(most, t.sub);
    for (const LevelTicks::Copied& t : ticks) {
        const i32 x = t.x + dx, y = t.y + dy, z = t.z + dz;
        if (Chunk* c = map_.find(x >> 4, z >> 4)) ticks_.add_copied(*c, x, y, z, t, static_cast<i64>(time_), least, most);
    }
}

void Dimension::clear_ticks(const i32 lo[3], const i32 hi[3]) {
    ticks_.clear_running(lo, hi);
    for (i32 cx = lo[0] >> 4; cx <= hi[0] >> 4; ++cx)
        for (i32 cz = lo[2] >> 4; cz <= hi[2] >> 4; ++cz)
            if (Chunk* c = map_.find(cx, cz)) ticks_.clear_waiting(*c, lo, hi);
}

void Dimension::put_biomes(Chunk& c, u32 section, const u16* ids) {
    const BiomeSection made = pack_biomes(ids, c.biome_of(section), own_room);
    if (made.bits && !c.biomes) c.biomes = own_biome_row(sections_);
    if (c.biomes) {
        std::free(c.biomes[section].data);
        c.biomes[section] = made;
    }
    c.dirty = c.modified = true;
    invalidate(c);
}

// ---------------------------------------------------------------------------- coming

namespace {

// Bytes of a worker's arena, for the chunk to have for its own.
KeptData kept_copy(const KeptData& from) {
    if (!from.len) return {};
    u8* bytes = static_cast<u8*>(std::malloc(from.len));
    if (UNLIKELY(!bytes)) std::abort();
    std::memcpy(bytes, from.bytes, from.len);
    return {from.len, bytes};
}

}  // namespace

// A chunk a worker made becomes a chunk of the world: its sections and light layers are copied out
// of the worker's arena into the pools here, and the light engine is told of it - with the layers
// it was saved with, or that a worker made for it, queued, to be taken up section by section (LightEngine::init_chunk).
template <class S>
Chunk* Dimension::taken_in(const LoadedChunk& lc) {
    const typename S::Chunk& from = S::of(lc.chunk);
    auto* c = new (chunk_pool_.alloc()) typename S::Chunk(from);
    for (u32 si = 0; si < sections_; ++si) {
        c->sections[si] = Section{};
        c->sections[si].copy_from(alloc_, from.sections[si]);
    }
    for (u32 li = 0; li < S::light_sections(sections_); ++li) c->sky[li].v = c->block[li].v = 0;
    for (u32 li = 0; li < sections_ + 2; ++li) {
        if (has_sky_) light_.queue_layer<S>(*c, LightEngine::kSky, li, from.sky[li]);
        light_.queue_layer<S>(*c, LightEngine::kBlock, li, from.block[li]);
    }
    c->active_sections = {};
    S::sum_up_ticking(*c);
    return c;
}
Chunk& Dimension::adopt(LoadedChunk& lc) {
    const Chunk& from = lc.chunk;
    Chunk* c = with_way(sections_, [&]<class S>(S) { return taken_in<S>(lc); });
    if (from.biomes) {
        c->biomes = own_biome_row(sections_);
        for (u32 si = 0; si < sections_; ++si) {
            BiomeSection& b = c->biomes[si];
            b = from.biomes[si];
            if (b.bits == 0) continue;
            b.data = static_cast<u8*>(own_room(b.bytes()));
            std::memcpy(b.data, from.biomes[si].data, b.bytes());
        }
    }
    c->keep = kept_copy(from.keep);
    c->post_process = kept_copy(from.post_process);
    c->made_entities = kept_copy(from.made_entities);
    c->structure_boxes = kept_copy(from.structure_boxes);
    c->post_listed = false;
    c->spawn_listed = false;
    c->status = ChunkStatus::Generated;
    c->frame_version = ++versions_;
    c->saved_tick = tick_;
    renew_facts(*c);  // (a worker read it, and a /reload came before it did)
    large_shapes_ |= (lc.traits & 1) != 0;
    entity_blocks_ |= (lc.traits & 2) != 0;
    c->sim_refs = c->block_refs = c->random_refs = 0;  // whoever simulates says so again (Dimension::simulate)
    c->still = false;
    c->random_slot = Chunk::kUnlisted;
    c->block_ticks = c->fluid_ticks = nullptr;
    ticks_.read(*c, lc.parts.ticks);
    fluid_ticks_.read(*c, lc.parts.fluid_ticks);
    if (UNLIKELY(lc.other_height != nullptr)) other_height_[key_of(*c)] = std::move(lc.other_height);
    map_.set_loading(c->x, c->z, false);
    map_.insert(c);
    light_.init_chunk(*c);
    return *c;
}

// ---------------------------------------------------------------------------- ticking

// Which of a chunk's sections have a random tick that could do something: those with a cell
// that may always act, or one that is dying - or one that may spread, with soil to take within
// its reach. A spreader reaches one cell sideways and from three below to one above
// (SpreadingSnowyBlock.randomTick): not beyond the sections around its own.
template <class S>
typename S::Mask Dimension::active_mask(const typename S::Chunk& c) const {
    typename S::Mask targets = {};
    for (i32 dz = -1; dz <= 1; ++dz) {
        for (i32 dx = -1; dx <= 1; ++dx) {
            const Chunk* n = dx || dz ? map_.find(c.x + dx, c.z + dz) : &c;
            if (n) targets |= S::of(*n).target_sections;
        }
    }
    const typename S::Mask near = targets | S::up(targets) | S::down(targets);
    return c.ticking_sections & (c.always_sections | c.dying_sections | near);
}

void Dimension::follow_state_tables() {
    std::vector<Chunk*> anew;
    map_.for_each([&](Chunk& c) {
        if (renew_facts(c)) anew.push_back(&c);
    });
    // (A chunk's grass spreads to what is in the ones around it: active_mask.)
    with_way(sections_, [&]<class S>(S) {
        for (Chunk* const c : anew)
            for (i32 dz = -1; dz <= 1; ++dz)
                for (i32 dx = -1; dx <= 1; ++dx)
                    if (Chunk* const n = map_.find(c->x + dx, c->z + dz)) refresh_active<S>(S::of(*n));
    });
}

template <class S>
void Dimension::refresh_active(typename S::Chunk& c) {
    const typename S::Mask active = active_mask<S>(c);
    if (active == c.active_sections) return;
    c.active_sections = active;
    S::sum_up_ticking(c);
    status_changed(c);
}

// ChunkMap.prepareTickingChunk: what generation left to do in the chunk is done as it begins to run its ticks - by the game,
// which is handed the chunk (to_post_process) - once the four beside it take what flows out of it. Vanilla's do from the moment
// they are full; here a chunk takes a block when it ticks (set_block), and the last of the four may be a player's step away from
// that: what flowed towards it would be lost, for this is done once.
void Dimension::finish_if_ready(Chunk& c) {
    if (LIKELY(!c.post_process.len) || c.post_listed || !c.block_ticking()) return;
    for (u32 side = 0; side < 4; ++side) {
        const Chunk* n = map_.find(c.x + (side == 0) - (side == 1), c.z + (side == 2) - (side == 3));
        if (!n || !n->ticking) return;
    }
    c.post_listed = true;
    post_process_.push_back(&c);
}

// Something that decides what ticks in the chunk changed: whether it ticks at all, who simulates
// it, which of its sections have random ticks to run. (Of a tall chunk its Chunk says whether any have.)
void Dimension::status_changed(Chunk& c) {
    finish_if_ready(c);
    // ServerLevel.startTickingChunk: the ticks it was loaded with count from now (LevelChunk.unpackTicks: the blocks', then the
    // fluids').
    if (c.block_ticking()) {
        if (c.block_ticks && c.block_ticks->saved_n) ticks_.unpack(c, static_cast<i64>(time_));
        if (c.fluid_ticks && c.fluid_ticks->saved_n) fluid_ticks_.unpack(c, static_cast<i64>(time_));
    }
    const u32 sections = kCheckDormantSections ? c.ticking_sections : c.active_sections;
    const bool want = ticks_at_random(c) && sections != 0;
    if (want == (c.random_slot != Chunk::kUnlisted)) return;
    if (want) {
        c.random_slot = static_cast<u32>(random_.size());
        random_.push_back(&c);
    } else {
        random_[c.random_slot] = random_.back();
        random_[c.random_slot]->random_slot = c.random_slot;
        random_.pop_back();
        c.random_slot = Chunk::kUnlisted;
    }
}

void Dimension::spawned(Chunk& c, std::span<const u8> left) {
    DCHECK(left.size() <= c.made_entities.len);
    const bool made = left.size() != c.made_entities.len;
    if (made || c.spawn_pending) c.dirty = true;
    c.spawn_pending = c.spawn_listed = false;
    if (!made) return;
    if (left.empty()) {
        std::free(c.made_entities.bytes);
        c.made_entities = {};
        return;
    }
    std::memcpy(c.made_entities.bytes, left.data(), left.size());
    c.made_entities.len = static_cast<u32>(left.size());
}

void Dimension::simulate(Chunk& c, i32 sim_delta, i32 block_delta, bool ticket) {
    c.sim_refs = static_cast<u16>(c.sim_refs + sim_delta);
    c.block_refs = static_cast<u16>(c.block_refs + block_delta);
    c.random_refs = static_cast<u16>(c.random_refs + (random_further_ && !ticket ? block_delta : sim_delta));
    status_changed(c);
}

void Dimension::start_ticking(Chunk& c) {
    c.ticking = true;
    // What lives in a chunk that was generated is made when the chunk is lit, whoever simulates it. (Here, and not where
    // anything of its status changes: what nothing could be made of stays, and is not to be read again for every player who
    // walks by.)
    if ((c.spawn_pending || c.made_entities.len) && !c.spawn_listed) {
        c.spawn_listed = true;
        spawn_.push_back(&c);
    }
    with_way(sections_, [&]<class S>(S) {
        typename S::Chunk& its = S::of(c);
        its.active_sections = active_mask<S>(its);
        S::sum_up_ticking(its);
    });
    status_changed(c);
    for (u32 side = 0; side < 4; ++side)  // (...and one beside it may have waited for this)
        if (Chunk* n = map_.find(c.x + (side == 0) - (side == 1), c.z + (side == 2) - (side == 3))) finish_if_ready(*n);
}

void Dimension::stop_ticking(Chunk& c) {
    c.ticking = false;
    status_changed(c);
    // Neither it nor one beside it is finished in the meantime: what is on the list waits again.
    const auto wait = [&](Chunk* n) {
        if (LIKELY(!n || !n->post_listed)) return;
        n->post_listed = false;
        std::erase(post_process_, n);
    };
    wait(&c);
    for (u32 side = 0; side < 4; ++side) wait(map_.find(c.x + (side == 0) - (side == 1), c.z + (side == 2) - (side == 3)));
}

// Around a chunk that has just come: what can be lit now is lit, what can tick now ticks.
void Dimension::promote_around(i32 cx, i32 cz) {
    const auto all_around = [&](i32 x, i32 z, ChunkStatus at_least) {
        for (i32 dz = -1; dz <= 1; ++dz) {
            for (i32 dx = -1; dx <= 1; ++dx) {
                const Chunk* n = map_.find(x + dx, z + dz);
                if (!n || n->status < at_least) return false;
            }
        }
        return true;
    };
    for (i32 dz = -1; dz <= 1; ++dz) {
        for (i32 dx = -1; dx <= 1; ++dx) {
            Chunk* c = map_.find(cx + dx, cz + dz);
            if (c && c->status == ChunkStatus::LightReady && all_around(c->x, c->z, ChunkStatus::LightReady))
                light_.light_chunk(*c);
        }
    }
    for (i32 dz = -2; dz <= 2; ++dz) {
        for (i32 dx = -2; dx <= 2; ++dx) {
            Chunk* c = map_.find(cx + dx, cz + dz);
            if (!c || c->ticking || c->status != ChunkStatus::Lit || !all_around(c->x, c->z, ChunkStatus::Lit)) continue;
            start_ticking(*c);
            ready_.push_back(c);
        }
    }
}

void Dimension::pump(u64 tick, u64 deadline_ns) {
    tick_ = tick;
    framed_here_ = 0;
    workers_.poll();
    std::vector<LoadedChunk*>& loaded = store_.loaded();
    usize taken = 0;
    while (taken < loaded.size()) {
        LoadedChunk* lc = loaded[taken++];
        Chunk& c = adopt(*lc);
        keep_or_drop(c, lc);
        promote_around(c.x, c.z);
        if (deadline_ns && base::now_ns() >= deadline_ns) break;
    }
    loaded.erase(loaded.begin(), loaded.begin() + static_cast<std::ptrdiff_t>(taken));
    store_.tick(tick);
    workers_.kick();
}

void Dimension::keep_or_drop(Chunk& c, LoadedChunk* from) {
    if (!keep_adopted_) return delete from;
    c.unread = !from->parts.block_entities.empty() || !from->parts.made_block_entities.empty();
    adopted_.push_back({&c, from});
}

void Dimension::release_adopted() {
    for (const Adopted& a : adopted_) delete a.from;
    adopted_.clear();
}

Chunk& Dimension::load(i32 cx, i32 cz) {
    if (Chunk* have = map_.find(cx, cz)) return *have;
    DCHECK(!store_.stopped());  // (it would never come)
    request(cx, cz);
    for (;;) {
        workers_.kick();
        workers_.poll();
        std::vector<LoadedChunk*>& loaded = store_.loaded();
        for (LoadedChunk* lc : loaded) {
            Chunk& c = adopt(*lc);
            keep_or_drop(c, lc);
            // Whoever asked for it, it goes its usual way: what is around it may have been there all along and wait for it
            // alone, as when a chunk is wanted again that has just left. Nobody would come later to light it for.
            promote_around(c.x, c.z);
        }
        loaded.clear();
        store_.begin_loads();  // (as many as there was no room for)
        if (Chunk* c = map_.find(cx, cz)) return *c;
        std::this_thread::yield();
    }
}

Chunk& Dimension::lit(i32 cx, i32 cz) {
    Chunk* c = map_.find(cx, cz);
    if (c && c->status == ChunkStatus::Lit) return *c;
    for (i32 dz = -1; dz <= 1; ++dz)
        for (i32 dx = -1; dx <= 1; ++dx) load(cx + dx, cz + dz);
    c = map_.find(cx, cz);
    if (c->status != ChunkStatus::Lit) light_.light_chunk(*c);
    return *c;
}

Chunk& Dimension::ticking(i32 cx, i32 cz) {
    Chunk* c = map_.find(cx, cz);
    if (LIKELY(c && c->ticking)) return *c;
    for (i32 dz = -1; dz <= 1; ++dz)
        for (i32 dx = -1; dx <= 1; ++dx) lit(cx + dx, cz + dz);
    c = map_.find(cx, cz);
    if (!c->ticking) start_ticking(*c);  // (else the last of those that came has seen to it)
    return *c;
}

// ---------------------------------------------------------------------------- going

void Dimension::save(Chunk& c, const ChunkParts& parts) {
    if (UNLIKELY(!other_height_.empty())) {
        // (A chunk that nothing has changed is written for who is in it. What of it lies outside of the world stays with it.)
        if (const auto it = other_height_.find(key_of(c)); it != other_height_.end()) {
            if (!c.dirty) {
                scratch_.clear();
                encode_other_height(*it->second, parts.entities, scratch_);
                store_.save(c.x, c.z, {scratch_.data, scratch_.len});
                c.saved_tick = tick_;
                return;
            }
            other_height_.erase(it);
        }
    }
    light_.fold_layers(c);
    scratch_.clear();
    tick_scratch_.clear();
    const bool high = ticks_need_height(sections_);
    LevelTicks::write(c.block_ticks, static_cast<i64>(time_), tick_scratch_, high);
    const usize block_bytes = tick_scratch_.len;  // (the fluids' follow in the same buffer, which may move)
    LevelTicks::write(c.fluid_ticks, static_cast<i64>(time_), tick_scratch_, high);
    encode_chunk(c,
                 {parts.block_entities,
                  parts.entities,
                  {tick_scratch_.data, block_bytes},
                  {tick_scratch_.data + block_bytes, tick_scratch_.len - block_bytes}},
                 scratch_, layout_.min_section);
    store_.save(c.x, c.z, {scratch_.data, scratch_.len});
    c.dirty = false;
    c.saved_tick = tick_;
}

void Dimension::unload(Chunk& c) {
    // Light can no longer cross into this chunk, so what is around it is no longer final: it does
    // not tick until the chunk is back.
    for (i32 dz = -1; dz <= 1; ++dz) {
        for (i32 dx = -1; dx <= 1; ++dx) {
            Chunk* n = map_.find(c.x + dx, c.z + dz);
            if (!n || !n->ticking) continue;
            stop_ticking(*n);
            invalidate(*n);
            if (n != &c) stopped_.push_back(n);
        }
    }
    status_changed(c);  // (out of the list of chunks with random ticks, whether or not it ticked)
    DCHECK(c.random_slot == Chunk::kUnlisted);
    ticks_.release(c);
    fluid_ticks_.release(c);
    std::erase(ready_, &c);
    std::erase(stopped_, &c);
    if (c.post_listed) std::erase(post_process_, &c);
    if (c.spawn_listed) std::erase(spawn_, &c);
    DCHECK(std::none_of(changes_.begin(), changes_.end(), [&](const BlockChange& b) { return b.chunk == &c; }));
    DCHECK(!c.light_listed);
    light_.unload_chunk(c);
    for (u32 si = 0; si < sections_; ++si) c.sections[si].release(alloc_);
    frame_bytes_ -= c.frame_len;
    base::aligned_delete(c.frame);
    free_block_entities(c);
    free_biomes(c);
    std::free(c.keep.bytes);
    std::free(c.post_process.bytes);
    std::free(c.made_entities.bytes);
    std::free(c.structure_boxes.bytes);
    if (UNLIKELY(!other_height_.empty())) other_height_.erase(key_of(c));
    map_.remove(c.x, c.z);
    c.~Chunk();
    chunk_pool_.free(&c);
}

// ---------------------------------------------------------------------------- frames

std::span<const u8> Dimension::frame(i32 cx, i32 cz) {
    // A block changed earlier this tick may still be waiting for its light: a frame built now would
    // carry the new block with the old light, and nothing would ever correct it for a viewer who
    // is not on the chunk's border. (Vanilla holds the chunk back on the light engine's future.)
    if (UNLIKELY(light_.has_work())) update_light();
    Chunk& c = ticking(cx, cz);
    if (UNLIKELY(!c.frame_valid)) encode(c);
    return {c.frame, c.frame_len};
}

// The frame is rebuilt rarely and read by many: the moment to squeeze the chunk.
void Dimension::squeeze(Chunk& c) {
    for (u32 si = 0; si < sections_; ++si) c.sections[si].compact(alloc_);
    light_.fold_layers(c);
}

void Dimension::encode(Chunk& c, bool sure) {
    squeeze(c);
    scratch_.clear();
    c.frame_cut = write_chunk_packet(scratch_, threshold_, c, sure);
    frame_bytes_ += scratch_.len;
    frame_bytes_ -= c.frame_len;
    // (aligned_*: the frame may be a ByteBuf's storage, which frame_done hands over.)
    u8* f = static_cast<u8*>(base::aligned_realloc(c.frame, 64, scratch_.len));
    if (UNLIKELY(!f)) std::abort();
    std::memcpy(f, scratch_.data, scratch_.len);
    c.frame = f;
    c.frame_len = scratch_.len;
    c.frame_valid = true;
}

std::span<const u8> Dimension::frame_if_ready(Chunk& c, bool due) {
    if (LIKELY(c.frame_valid)) {
        c.frame_tries = 0;
        return {c.frame, c.frame_len};
    }
    if (c.frame_job == c.frame_version) return {};  // a worker is at it
    if (UNLIKELY(c.frame_tries >= kFrameTries)) {
        if (!due) return {};
        const usize bytes = std::min<usize>(chunk_body_bound(c), proto::kMaxFrame);
        if (framed_here_ != 0 && framed_here_ + bytes > kFramedHerePerTick) return {};
        framed_here_ += bytes;
        if (UNLIKELY(light_.has_work())) update_light();  // (as in frame())
        encode(c, true);
        c.frame_tries = 0;
        return {c.frame, c.frame_len};
    }
    if (UNLIKELY(light_.has_work())) update_light();  // as in frame(); may make the version a newer one
    auto* job = new FrameJob{this, c.x, c.z, c.frame_version, threshold_, {}, {}, {}, {}, {}};
    squeeze(c);
    // The packet's body for a worker to frame and deflate. One that is more than a frame holds as it is may deflate to one -
    // which the worker finds out: it is given what is sure to fit beside it.
    job->cut = write_chunk_body(job->body, c, threshold_ >= 0 ? proto::kMaxBody : proto::kMaxFrame - 1);
    if (UNLIKELY(job->body.len >= proto::kMaxFrame)) job->sure_cut = write_chunk_body(job->sure, c, proto::kMaxFrame - 1);
    c.frame_job = c.frame_version;
    ++c.frame_tries;
    workers_.submit({&frame_work, &frame_done, this, job, 0, 0, 0, 0}, 1);
    return {};
}

void Dimension::frame_work(base::Task& t) {
    auto* job = static_cast<FrameJob*>(t.data);
    if (LIKELY(proto::frame_raw(job->out, job->threshold, {job->body.data, job->body.len}))) return;
    [[maybe_unused]] const bool fits = proto::frame_raw(job->out, job->threshold, {job->sure.data, job->sure.len});
    DCHECK(fits && job->sure.len != 0);
    job->cut = job->sure_cut;
}

void Dimension::frame_done(base::Task& t) {
    auto* job = static_cast<FrameJob*>(t.data);
    Dimension& d = *job->dim;
    // The chunk may have changed since, or gone, or gone and come back: the frame is of the
    // version it was made of, and versions are never used twice.
    Chunk* c = d.map_.find(job->cx, job->cz);
    if (c && c->frame_job == job->version) c->frame_job = 0;
    if (c && c->frame_version == job->version && !c->frame_valid) {
        d.frame_bytes_ += job->out.len;
        d.frame_bytes_ -= c->frame_len;
        base::aligned_delete(c->frame);
        c->frame = job->out.data;  // the buffer's memory is the frame's from here on
        c->frame_len = job->out.len;
        c->frame_cut = job->cut;
        c->frame_valid = true;
        job->out.data = nullptr;
        job->out.len = job->out.cap = 0;
    }
    delete job;
}

template <class S>
void Dimension::update_heightmaps(typename S::Chunk& c, u32 lx, i32 y, u32 lz, BlockState s) {
    // Same order as LevelChunk.setBlockState (minus OCEAN_FLOOR, which only the server would read).
    update_column(c.motion_blocking, c, min_y_, lx, y, lz, s, state::kMotionBlocking, state::kMotionBlocking);
    update_column(c.motion_blocking_no_leaves, c, min_y_, lx, y, lz, s, state::kMotionBlockingNoLeaves,
                  state::kMotionBlockingNoLeaves);
    update_column(c.world_surface, c, min_y_, lx, y, lz, s, state::kIsAir, 0);
}

// ---------------------------------------------------------------------------- blocks

// LevelChunk.setBlockState + the sendBlockUpdated half of Level.setBlock
template <class S>
bool Dimension::set_block_raw(typename S::Chunk& c, i32 x, i32 y, i32 z, BlockState s, bool tell) {
    const u32 si = static_cast<u32>((y - min_y_) >> 4);
    const u32 lx = static_cast<u32>(x & 15), ly = static_cast<u32>(y & 15), lz = static_cast<u32>(z & 15);
    Section& sec = c.sections[si];
    const bool was_empty = sec.only_air();
    if (was_empty && is_air(s)) return false;
    const BlockState old = sec.set(alloc_, Section::index(lx, ly, lz), s);
    if (old == s) return false;
    if (UNLIKELY(state::kRandom[old] != state::kRandom[s])) recount_random<S>(c, si, lx, y, lz, old, s);
    if (const u32 traits = section_traits(s); UNLIKELY(traits)) {
        large_shapes_ |= (traits & 1) != 0;
        entity_blocks_ |= (traits & 2) != 0;
        if (traits & 1) S::add(c.large_sections, si);
        if (traits & 2) S::add(c.entity_sections, si);
        if (traits & 4) S::add(c.fall_sections, si);
        if (traits & 8) S::add(c.danger_sections, si), S::danger_at(c, si);
        if (traits & 16) S::add(c.poi_sections, si);
    }
    if (UNLIKELY((state::kFlags[old] ^ state::kFlags[s]) & state::kHasFluid)) {
        S::put(c.fluid_sections, si, sec.fluids);
        S::danger_at(c, si);
    }
    update_heightmaps<S>(c, lx, y, lz, s);
    const bool empty = sec.only_air();
    if (was_empty != empty) {
        light_.update_section_status<S>(c, si, empty);
        S::put(c.filled_sections, si, !empty);
    }
    if (light_differs(old, s)) {
        if (has_sky_) light_.update_sky_sources<S>(c, lx, y, lz);
        light_.check_block(x, y, z);
    }
    c.modified = true;
    c.dirty = true;
    invalidate(c);
    if (LIKELY(tell)) {
        changes_.push_back({&c, static_cast<u16>(si), static_cast<u16>((lx << 8) | (lz << 4) | ly)});
        changes_sorted_ = false;
    }
    return true;
}

// What one changed cell does to the counts behind the random ticks (Chunk::random): its own
// part in them, under whatever stands on it, and the part of the cell below, on which it stands.
template <class S>
void Dimension::recount_random(typename S::Chunk& c, u32 si, u32 lx, i32 y, u32 lz, BlockState old, BlockState s) {
    constexpr u32 kUnder = state::kSpreader | state::kNylium | state::kSoil;
    constexpr u32 kOver = state::kSmothers | state::kNoSpread | state::kSmothersNylium;
    const u32 ro = state::kRandom[old], rs = state::kRandom[s];
    u32 changed = 0;  // 1: a mask of this chunk's own business; 2: where its soil is, which the chunks around read too
    const auto sync = [&](typename S::Mask& mask, bool on, u32 section, u32 kind) {
        if (S::has(mask, section) == on) return;
        S::flip(mask, section);
        changed |= kind;
    };
    const auto add = [](u16& count, bool now, bool before) { count = static_cast<u16>(count + now - before); };
    RandomCounts& here = c.random[si];
    sync(c.ticking_sections, c.sections[si].ticking != 0, si, 1);
    if ((ro ^ rs) & state::kRandomAlways) {
        add(here.always, (rs & state::kRandomAlways) != 0, (ro & state::kRandomAlways) != 0);
        sync(c.always_sections, here.always != 0, si, 1);
    }
    if ((ro | rs) & kUnder) {
        const u32 above =
            y < max_y_
                ? state::kRandom[c.sections[static_cast<u32>((y + 1 - min_y_) >> 4)].get(lx, static_cast<u32>((y + 1) & 15), lz)]
                : 0u;
        add(here.dying, random_dies(rs, above), random_dies(ro, above));
        add(here.targets, random_target(rs, above), random_target(ro, above));
        sync(c.dying_sections, here.dying != 0, si, 1);
        sync(c.target_sections, here.targets != 0, si, 2);
    }
    if (((ro ^ rs) & kOver) && y > min_y_) {
        const u32 sb = static_cast<u32>((y - 1 - min_y_) >> 4);
        const u32 below = state::kRandom[c.sections[sb].get(lx, static_cast<u32>((y - 1) & 15), lz)];
        if (below & kUnder) {
            RandomCounts& under = c.random[sb];
            add(under.dying, random_dies(below, rs), random_dies(below, ro));
            add(under.targets, random_target(below, rs), random_target(below, ro));
            sync(c.dying_sections, under.dying != 0, sb, 1);
            sync(c.target_sections, under.targets != 0, sb, 2);
        }
    }
    if (changed & 2) {
        for (i32 dz = -1; dz <= 1; ++dz)
            for (i32 dx = -1; dx <= 1; ++dx)
                if (Chunk* n = map_.find(c.x + dx, c.z + dz)) refresh_active<S>(S::of(*n));
    } else if (changed) {
        refresh_active<S>(c);
    }
}

bool Dimension::set_block(i32 x, i32 y, i32 z, BlockState s, bool tell) {
    if (UNLIKELY(y < min_y_ || y > quick_max_y_)) return set_block_beyond(x, y, z, s, tell);
    Chunk* c = map_.find(x >> 4, z >> 4);
    if (!c || !c->ticking) return false;
    return set_block_raw<Ordinary>(*c, x, y, z, s, tell);
}

// ...where that is outside of the world, or in one that is taller than an ordinary one.
bool Dimension::set_block_beyond(i32 x, i32 y, i32 z, BlockState s, bool tell) {
    if (!tall() || y < min_y_ || y > max_y_) return false;
    Chunk* c = map_.find(x >> 4, z >> 4);
    if (!c || !c->ticking) return false;
    return with_way(sections_, [&]<class S>(S) { return set_block_raw<S>(S::of(*c), x, y, z, s, tell); });
}

u32 Dimension::holds_tall(i32 x0, i32 y0, i32 z0, i32 x1, i32 y1, i32 z1) const {
    const i32 s0 = std::max((y0 - min_y_) >> 4, 0), s1 = std::min((y1 - min_y_) >> 4, static_cast<i32>(sections_) - 1);
    if (s0 > s1) return 0;
    return with_way(sections_, [&]<class S>(S) {
        const typename S::Mask mask = S::run(static_cast<u32>(s0), static_cast<u32>(s1));
        u32 out = 0;
        const auto ask = [&](const typename S::Mask& of, u32 what) { out |= S::any(of & mask) ? what : 0; };
        for (i32 cz = z0 >> 4; cz <= z1 >> 4; ++cz) {
            for (i32 cx = x0 >> 4; cx <= x1 >> 4; ++cx) {
                const Chunk* found = map_.find(cx, cz);
                if (UNLIKELY(!found)) continue;
                const typename S::Chunk& c = S::of(*found);
                ask(c.filled_sections, kBlocks), ask(c.large_sections, kLarge), ask(c.entity_sections, kEntityBlocks);
                ask(c.fall_sections, kFallBlocks), ask(c.fluid_sections, kFluids | kDanger), ask(c.danger_sections, kDanger);
            }
        }
        return out;
    });
}

// ---------------------------------------------------------------------------- block entities

namespace {

// A chunk's list of block entities is searched from end to end while it is short; from this many on, by a table.
// (Measured with tools/vanilla/redstone_perf.py, case "idle": 4096 hoppers in one chunk, each asking for the one
// over it and for itself every tick, cost 2.4 us a hopper by the scan.)
constexpr u32 kIndexFrom = 24;
constexpr u32 kNoIndex = ~0u;

ALWAYS_INLINE u32 index_hash(u8 xz, i32 y) {
    return (static_cast<u32>(xz) | static_cast<u32>(y & 0xFFFF) << 8) * 0x9E3779B1u >> 12;
}
// Where an entry's search begins.
ALWAYS_INLINE u32 index_home(const Chunk& c, u32 at) {
    return index_hash(c.block_entities[at].xz, c.block_entities[at].y) & c.block_entity_index_mask;
}

void index_insert(Chunk& c, u32 at) {
    u32 slot = index_home(c, at);
    while (c.block_entity_index[slot] != kNoIndex) slot = (slot + 1) & c.block_entity_index_mask;
    c.block_entity_index[slot] = at;
}

// The slot that has entry `at`, which is in the table.
u32 index_slot(const Chunk& c, u32 at) {
    u32 slot = index_home(c, at);
    while (c.block_entity_index[slot] != at) slot = (slot + 1) & c.block_entity_index_mask;
    return slot;
}

// Entry `at` leaves the table, and the last of the list - which is to take its place there - is found by its new number.
// What stands behind it in the same run moves up where its own search still passes, so that none ends at the gap. (To throw the
// table away, and have the next search make it anew, had every block entity that went cost as much as the chunk has.)
void index_remove(Chunk& c, u32 at, u32 last) {
    const u32 mask = c.block_entity_index_mask;
    u32 gap = index_slot(c, at);
    for (u32 slot = (gap + 1) & mask; c.block_entity_index[slot] != kNoIndex; slot = (slot + 1) & mask) {
        if (((slot - index_home(c, c.block_entity_index[slot])) & mask) < ((slot - gap) & mask)) continue;
        c.block_entity_index[gap] = c.block_entity_index[slot];
        gap = slot;
    }
    c.block_entity_index[gap] = kNoIndex;
    if (at != last) c.block_entity_index[index_slot(c, last)] = at;
}

void index_drop(Chunk& c) {
    std::free(c.block_entity_index);
    c.block_entity_index = nullptr;
    c.block_entity_index_mask = 0;
}

void index_build(Chunk& c) {
    u32 cap = 64;
    while (cap < c.block_entity_count * 2u) cap *= 2;
    auto* table = static_cast<u32*>(std::malloc(cap * sizeof(u32)));
    if (UNLIKELY(!table)) std::abort();
    std::fill_n(table, cap, kNoIndex);
    c.block_entity_index = table;
    c.block_entity_index_mask = cap - 1;
    for (u32 i = 0; i < c.block_entity_count; ++i) index_insert(c, i);
}

}  // namespace

const BlockEntityRef* Dimension::block_entity(i32 x, i32 y, i32 z) const {
    const Chunk* c = map_.find(x >> 4, z >> 4);
    if (!c) return nullptr;
    const u8 xz = static_cast<u8>((x & 15) << 4 | (z & 15));
    if (LIKELY(c->block_entity_count < kIndexFrom)) {
        for (u32 i = 0; i < c->block_entity_count; ++i)
            if (c->block_entities[i].xz == xz && c->block_entities[i].y == y) return &c->block_entities[i];
        return nullptr;
    }
    if (UNLIKELY(!c->block_entity_index)) index_build(const_cast<Chunk&>(*c));  // (a cache: the chunk is no other for it)
    for (u32 slot = index_hash(xz, y) & c->block_entity_index_mask;; slot = (slot + 1) & c->block_entity_index_mask) {
        const u32 at = c->block_entity_index[slot];
        if (at == kNoIndex) return nullptr;
        if (c->block_entities[at].xz == xz && c->block_entities[at].y == y) return &c->block_entities[at];
    }
}

void Dimension::add_block_entity(i32 x, i32 y, i32 z, u32 type, u32 data) {
    Chunk* c = map_.find(x >> 4, z >> 4);
    DCHECK(c && !block_entity(x, y, z));
    if (c->block_entity_count == c->block_entity_cap) {  // amortized: a chunk's list only grows by placing blocks
        const u32 cap = c->block_entity_cap ? c->block_entity_cap * 2u : 4u;
        auto* grown = static_cast<BlockEntityRef*>(std::realloc(c->block_entities, cap * sizeof(BlockEntityRef)));
        if (UNLIKELY(!grown)) std::abort();
        c->block_entities = grown;
        if (c->block_entity_tags) {
            auto* tags = static_cast<BlockEntityTag*>(std::realloc(c->block_entity_tags, cap * sizeof(BlockEntityTag)));
            if (UNLIKELY(!tags)) std::abort();
            for (u32 i = c->block_entity_cap; i < cap; ++i) tags[i] = {};
            c->block_entity_tags = tags;
        }
        c->block_entity_cap = cap;
    }
    if (c->block_entity_tags) c->block_entity_tags[c->block_entity_count] = {};
    c->block_entities[c->block_entity_count++] = {static_cast<u8>((x & 15) << 4 | (z & 15)), static_cast<u8>(type),
                                                  static_cast<i16>(y), data};
    if (c->block_entity_index) {  // (its place in the table, while the table is at most half full)
        if (c->block_entity_count * 2u > c->block_entity_index_mask + 1)
            index_drop(*c);
        else
            index_insert(*c, c->block_entity_count - 1);
    }
    c->dirty = true;
    invalidate(*c);
}

bool Dimension::remove_block_entity(i32 x, i32 y, i32 z, u32& data) {
    Chunk* c = map_.find(x >> 4, z >> 4);
    const BlockEntityRef* found = block_entity(x, y, z);
    if (!found) return false;
    data = found->data;
    const u32 at = static_cast<u32>(found - c->block_entities), last = c->block_entity_count - 1;
    if (c->block_entity_index) index_remove(*c, at, last);
    c->block_entities[at] = c->block_entities[last];  // the last entry takes the place of the one that goes
    c->block_entity_count = last;
    if (c->block_entity_tags) {
        std::free(c->block_entity_tags[at].bytes);
        c->block_entity_tags[at] = c->block_entity_tags[last];
        c->block_entity_tags[last] = {};
    }
    c->dirty = true;
    invalidate(*c);
    return true;
}

void Dimension::free_block_entities(Chunk& c) {
    // (Every slot there is room for: the game has counted a chunk that leaves down to none by now
    // (drop_block_entities), and a slot that holds nothing is null.)
    if (c.block_entity_tags)
        for (u32 i = 0; i < c.block_entity_cap; ++i) std::free(c.block_entity_tags[i].bytes);
    std::free(c.block_entity_tags);
    std::free(c.block_entities);
    index_drop(c);
    c.block_entity_tags = nullptr;
    c.block_entities = nullptr;
}

// A client reads what it is told of a block entity as one tag: in a chunk's packet under NbtAccounter.defaultQuota - two
// mebibytes, of what the tag weighs as Java's objects (OPTIONAL_COMPOUND_TAG) -, in block_entity_data without that
// (TRUSTED_COMPOUND_TAG), and either way no more than 512 compounds and lists deep. Beyond that it throws, and its connection is
// closed - of everyone who comes near, for as long as the block stands. So of a block entity whose tag is like that (a banner of
// ten thousand patterns, a shelf with a stack whose own data are nested as deep as they may be) a client is told nothing but that
// it is there: a compound with nothing in it, which it draws as a new one. (Vanilla sends it all the same.)
void Dimension::set_block_entity_tag(i32 x, i32 y, i32 z, std::span<const u8> tag) {
    Chunk* c = map_.find(x >> 4, z >> 4);
    const BlockEntityRef* found = block_entity(x, y, z);
    if (!found) return;
    static constexpr u8 kNothing[] = {nbt::kCompound, nbt::kEnd};
    thread_local nbt::Doc read;
    if (!tag.empty() && UNLIKELY(read.parse(tag, nbt::Form::kNameless, nbt::kUntrusted) != nbt::Error::kNone)) tag = kNothing;
    if (!c->block_entity_tags) {
        if (tag.empty()) return;
        c->block_entity_tags = static_cast<BlockEntityTag*>(std::calloc(c->block_entity_cap, sizeof(BlockEntityTag)));
        if (UNLIKELY(!c->block_entity_tags)) std::abort();
    }
    BlockEntityTag& t = c->block_entity_tags[found - c->block_entities];
    std::free(t.bytes);
    t = {nullptr, 0, t.debt, acting_, true};
    if (!tag.empty()) {
        t.bytes = static_cast<u8*>(std::malloc(tag.size()));
        if (UNLIKELY(!t.bytes)) std::abort();
        std::memcpy(t.bytes, tag.data(), tag.size());
        t.len = static_cast<u32>(tag.size());
    }
    invalidate(*c);
}

std::span<const u8> Dimension::block_entity_tag(i32 x, i32 y, i32 z) const {
    const Chunk* c = map_.find(x >> 4, z >> 4);
    const BlockEntityRef* found = block_entity(x, y, z);
    if (!found || !c->block_entity_tags) return {};
    const BlockEntityTag& t = c->block_entity_tags[found - c->block_entities];
    return {t.bytes, t.len};
}

BlockEntityTag* Dimension::shown_tag(i32 x, i32 y, i32 z) {
    const Chunk* c = map_.find(x >> 4, z >> 4);
    if (!c || !c->block_entity_tags) return nullptr;
    const BlockEntityRef* found = block_entity(x, y, z);
    if (!found) return nullptr;
    BlockEntityTag& t = c->block_entity_tags[found - c->block_entities];
    return t.len != 0 ? &t : nullptr;
}

// ---------------------------------------------------------------------------- per tick

void Dimension::update_light() {
    if (light_.has_work()) light_.run_updates();
    for (Chunk* c : light_.changed()) invalidate(*c);
}

void Dimension::block_changed(i32 x, i32 y, i32 z) {
    Chunk* c = map_.find(x >> 4, z >> 4);
    if (!c || y < min_y() || y > max_y()) return;
    const u32 si = static_cast<u32>((y - min_y()) >> 4), lx = static_cast<u32>(x & 15), ly = static_cast<u32>(y & 15),
              lz = static_cast<u32>(z & 15);
    changes_.push_back({c, static_cast<u16>(si), static_cast<u16>((lx << 8) | (lz << 4) | ly)});
    changes_sorted_ = false;
}

std::vector<Dimension::BlockChange>& Dimension::block_changes() {
    if (!changes_sorted_) {
        std::sort(changes_.begin(), changes_.end(), [](const BlockChange& a, const BlockChange& b) {
            if (a.chunk != b.chunk) return a.chunk->x != b.chunk->x ? a.chunk->x < b.chunk->x : a.chunk->z < b.chunk->z;
            return a.section != b.section ? a.section < b.section : a.pos < b.pos;
        });
        changes_.erase(std::unique(changes_.begin(), changes_.end()), changes_.end());
        changes_sorted_ = true;
    }
    return changes_;
}

void Dimension::end_tick() {
    changes_.clear();
    changes_sorted_ = true;
    for (Chunk* c : light_.changed()) {
        c->sky_changed = c->block_changed = 0;
        c->light_listed = false;
    }
    light_.changed().clear();
}

void Dimension::shrink() {
    if (GenPipeline* generation = store_.generation()) generation->drop_kept();
    alloc_.shrink();
    chunk_pool_.shrink();
    light_.layer_pool().shrink();
}

usize Dimension::memory_bytes() const {
    return alloc_.reserved_bytes() + chunk_pool_.reserved_bytes() +
           const_cast<LightEngine&>(light_).layer_pool().reserved_bytes() + frame_bytes_;
}

}  // namespace world
