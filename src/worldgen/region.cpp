// SPDX-License-Identifier: GPL-3.0-or-later
#include "worldgen/region.hpp"

#include <cstdio>
#include <cstdlib>

#include "nbt/nbt.hpp"

#include <algorithm>
#include <cstring>

namespace worldgen {

namespace wg = proto::gen::worldgen;
namespace hm = world::heightmap;

namespace {

constexpr u32 kKept[] = {hm::kWorldSurface, hm::kOceanFloor, hm::kMotionBlocking, hm::kMotionBlockingNoLeaves};

// Where in its chunk a block is, as a block entity and a scheduled tick are kept: (y - min_y) << 8 | z << 4 | x.
u32 place_of(i32 min_y, i32 x, i32 y, i32 z) {
    return static_cast<u32>(y - min_y) << 8 | (static_cast<u32>(z) & 15) << 4 | (static_cast<u32>(x) & 15);
}

}  // namespace

Region::Region(RegionWork& work, const NoiseWorld& world, world::GenChunk* const* chunks, i32 x0, i32 z0, u32 width, u32 depth)
    : work_(work),
      world_(world),
      x0_(x0),
      z0_(z0),
      width_(width),
      depth_(depth),
      min_y_(world.level_min_y()),
      height_(static_cast<u32>(world.level_height())),
      sections_(world.level_sections()),
      sea_(world.sea_level()) {
    DCHECK(width * depth <= RegionWork::kChunks && sections_ <= world::kMostSections);
    work.have_room(width * depth * sections_);
    for (u32 slot = 0; slot < width * depth; ++slot) {
        world::GenChunk* c = chunks[slot];
        DCHECK(c && c->x == x0 + static_cast<i32>(slot % width) && c->z == z0 + static_cast<i32>(slot / width));
        DCHECK(c->sections_count == sections_);
        chunks_[slot] = c;
        dirty_[slot] = 0;
        for (u32 si = 0; si < sections_; ++si) {
            flat_[slot * sections_ + si] = nullptr;
            non_air_[slot * sections_ + si] = c->sections[si].non_air;
        }
    }
    // The ticks the chunks came with: a second one for a block and type is not taken (ProtoChunkTicks).
    usize ticks = 0;
    for (u32 slot = 0; slot < width * depth; ++slot)
        ticks += chunks_[slot]->block_ticks.size() + chunks_[slot]->fluid_ticks.size();
    if (work_.tick_count != 0 || work_.ticks.empty()) {
        work_.ticks.assign(std::max<usize>(work_.ticks.size(), 1024), 0);
        work_.tick_count = 0;
    }
    if (ticks != 0)
        for (u32 slot = 0; slot < width * depth; ++slot) {
            for (const world::SavedTick& t : chunks_[slot]->block_ticks)
                tick_is_new(u64{slot} << 48 | u64{t.type} << 20 | u64{t.y} << 8 | u64{t.z} << 4 | t.x);
            for (const world::SavedTick& t : chunks_[slot]->fluid_ticks)
                tick_is_new(u64{1} << 63 | u64{slot} << 48 | u64{t.type} << 20 | u64{t.y} << 8 | u64{t.z} << 4 | t.x);
        }
}

void Region::begin(i32 chunk_x, i32 chunk_z) {
    DCHECK(chunk_x - 1 >= x0_ && chunk_x + 1 < x0_ + static_cast<i32>(width_));
    DCHECK(chunk_z - 1 >= z0_ && chunk_z + 1 < z0_ + static_cast<i32>(depth_));
    center_x_ = chunk_x;
    center_z_ = chunk_z;
    nine_ = static_cast<u32>(chunk_x - 1 - x0_) + static_cast<u32>(chunk_z - 1 - z0_) * width_;
    highest_floor_ = INT32_MIN;
    allow(kChunkWork);
    work_.zoomed.reset();
    // ChunkPos.getWorldPosition: the chunk's corner, at y 0.
    random_ = world_.random(wg::random_name::kWorldgenRegionRandom).at(chunk_x * 16, 0, chunk_z * 16);
}

u16* Region::spread(u32 section) {
    DCHECK(used_ < work_.room);
    u16* states = &work_.flat[usize{used_++} * 4096];
    const world::Section& packed = chunks_[section / sections_]->sections[section % sections_];
    if (packed.uniform())
        std::fill_n(states, 4096, packed.single);
    else
        packed.unpack(states);
    flat_[section] = states;
    return states;
}

void Region::commit() {
    for (u32 slot = 0; slot < width_ * depth_; ++slot) {
        world::GenChunk& c = *chunks_[slot];
        for (u32 bits = dirty_[slot]; bits; bits &= bits - 1) {
            for (u32 si = static_cast<u32>(std::countr_zero(bits)); si < sections_; si += 32)
                if (const u16* const states = flat_[slot * sections_ + si]) c.sections[si].assign(c.alloc, states);
        }
        dirty_[slot] = 0;
    }
    used_ = 0;
}

// Heightmap.update: a block that counts raises the column to above itself; one that does not,
// set where the column's top was, lets the column fall to the next that does.
void Region::update_height(world::GenChunk& chunk, u32 slot, u32 type, i32 x, i32 y, i32 z, u16 state) {
    i16& first = chunk.height[type][(static_cast<u32>(x) & 15) | (static_cast<u32>(z) & 15) << 4];
    const i32 up = y - min_y_;
    if (up <= first - 2) return;
    if (wg::kHeightmaps[state] >> type & 1) {
        if (up >= first) first = static_cast<i16>(up + 1);
    } else if (first - 1 == up) {
        (void)slot;
        for (i32 below = y - 1; below >= min_y_; --below) {
            if (wg::kHeightmaps[block(x, below, z)] >> type & 1) {
                first = static_cast<i16>(below + 1 - min_y_);
                return charge(y - below);
            }
        }
        first = 0;
        charge(up);
    }
}

bool Region::set_block(i32 x, i32 y, i32 z, u16 state, u32 flags) {
    charge(set_costs_);
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (UNLIKELY(slot == kNoSlot)) {
        ++counts_.refused_writes;
        return false;
    }
    const u32 up = static_cast<u32>(y - min_y_);
    if (UNLIKELY(up >= height_)) {
        // (ProtoChunk.setBlockState answers void air and sets nothing, and the region goes on: what lies over a block of magma
        // that would be under the floor of the world is marked - a ruined portal over a void. It leaves a block entity's
        // placeholder beyond the world, too, of which nothing comes.)
        ++counts_.outside_height;
        if ((wg::kStateFacts[state] & wg::kMarksAbove) && !(flags & 16)) mark_post_process(x, y + 1, z);
        return true;
    }
    const u32 section = slot * sections_ + (up >> 4);
    // ProtoChunk.setBlockState: air into a section of nothing but air is not set at all.
    if (non_air_[section] == 0 && state == world::kAir) return true;
    u16* states = flat_[section];
    if (!states) states = spread(section);
    const u32 i = (up & 15) << 8 | (static_cast<u32>(z) & 15) << 4 | (static_cast<u32>(x) & 15);
    const u16 old = states[i];
    states[i] = state;
    dirty_[slot] |= dirty_bit(up);
    non_air_[section] = static_cast<u16>(non_air_[section] + !world::is_air(state) - !world::is_air(old));
    if (UNLIKELY(log_ != nullptr)) {
        writing_ = (writing_ & kDestroyed) | flags;
        log_write(x, y, z, state);
    }
    world::GenChunk& chunk = *chunks_[slot];
    for (const u32 type : kKept) update_height(chunk, slot, type, x, y, z, state);
    // WorldGenRegion.setBlock: a block that has a block entity gets a placeholder for it, whatever
    // was there; one that has none takes the block entity of the block it replaces away.
    if (UNLIKELY(world::flags_of(state) & world::state::kBlockEntity))
        put_placeholder(chunk, place_of(min_y_, x, y, z), world::flags_of(old) & world::state::kBlockEntity);
    else if (UNLIKELY(world::flags_of(old) & world::state::kBlockEntity))
        drop_block_entity(chunk, place_of(min_y_, x, y, z));
    // BlockState.getPostProcessPos: the block itself, or the one above it.
    if (const u32 marks = wg::kStateFacts[state] & (wg::kMarksItself | wg::kMarksAbove); UNLIKELY(marks) && !(flags & 16))
        mark_post_process(x, marks & wg::kMarksItself ? y : y + 1, z);
    return true;
}

bool Region::put_raw(i32 x, i32 y, i32 z, u16 state) {
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (UNLIKELY(slot == kNoSlot)) {
        ++counts_.refused_writes;
        return false;
    }
    const u32 up = static_cast<u32>(y - min_y_);
    DCHECK(up < height_);
    const u32 section = slot * sections_ + (up >> 4);
    u16* states = flat_[section];
    if (!states) states = spread(section);
    const u32 i = (up & 15) << 8 | (static_cast<u32>(z) & 15) << 4 | (static_cast<u32>(x) & 15);
    const u16 old = states[i];
    states[i] = state;
    dirty_[slot] |= dirty_bit(up);
    non_air_[section] = static_cast<u16>(non_air_[section] + !world::is_air(state) - !world::is_air(old));
    if (UNLIKELY(log_ != nullptr)) {
        writing_ = kBare;
        log_write(x, y, z, state);
    }
    return true;
}

void Region::log_write(i32 x, i32 y, i32 z, u16 state) {
    u64 h = *log_;
    for (const u32 v : {static_cast<u32>(x), static_cast<u32>(y), static_cast<u32>(z), static_cast<u32>(state)})
        for (u32 i = 0; i < 4; ++i) h = (h ^ ((v >> (8 * i)) & 0xFF)) * 0x100000001b3ull;
    *log_ = h;
    if (trace_) trace_->insert(trace_->end(), {x, y, z, static_cast<i32>(state)});
    if (trace_flags_) trace_flags_->push_back(writing_);
}

void Region::destroy_block(i32 x, i32 y, i32 z) {
    const u16 old = block(x, y, z);
    if (world::is_air(old)) return;  // (Level.destroyBlock: "if (state.isAir()) return false")
    writing_ = kDestroyed;
    set_block(x, y, z, static_cast<u16>(world::state::fluid_legacy_of(old)), 3);
    writing_ = 3;
}

void Region::find_highest_floor() {
    i16 highest = 0;
    for (u32 dz = 0; dz < 3; ++dz)
        for (u32 dx = 0; dx < 3; ++dx)
            for (const i16 up : chunks_[nine_ + dx + dz * width_]->height[hm::kOceanFloorWg]) highest = std::max(highest, up);
    highest_floor_ = highest + min_y_;
}

void Region::gather_biomes() const {
    BiomeGrid& grid = work_.biomes;
    grid.qx0 = center_x_ * 4 - 1;
    grid.qz0 = center_z_ * 4 - 1;
    grid.qy0 = min_y_ >> 2;
    grid.height = static_cast<i32>(sections_) * 4;
    for (i32 x = 0; x < BiomeGrid::kWidth; ++x)
        for (i32 z = 0; z < BiomeGrid::kWidth; ++z) {
            const i32 qx = grid.qx0 + x, qz = grid.qz0 + z;
            // (A chunk's cells: a layer of sixteen after the other.)
            const u16* from = &chunks_[slot_of(qx >> 2, qz >> 2)]->cells[(qz & 3) << 2 | (qx & 3)];
            u16* to = &grid.cells[(x * BiomeGrid::kWidth + z) * grid.height];
            for (i32 y = 0; y < grid.height; ++y) to[y] = from[y * 16];
        }
    work_.zoomed.emplace(grid, world_.zoom_seed());
}

u16 Region::biome_around(i32 x, i32 y, i32 z) const {
    const QuartCell cell = zoom_cell(world_.zoom_seed(), x, y, z);
    const u32 slot = slot_of(cell.x >> 2, cell.z >> 2);
    // (LevelReader.getNoiseBiome asks the region for the chunk, and a region throws for one beyond the nine.)
    DCHECK(slot != kNoSlot);
    if (UNLIKELY(slot == kNoSlot)) return 0;
    // ChunkAccess.getNoiseBiome: y clamped into the world.
    const i32 qy = std::clamp(cell.y - (min_y_ >> 2), 0, (world_height() >> 2) - 1);
    return chunks_[slot]
        ->cells[static_cast<u32>(qy >> 2) * 64 +
                (static_cast<u32>(qy & 3) << 4 | static_cast<u32>(cell.z & 3) << 2 | static_cast<u32>(cell.x & 3))];
}

void Region::possible_biomes(base::Bits& out) const {
    out.clear();
    for (u32 dz = 0; dz < 3; ++dz)
        for (u32 dx = 0; dx < 3; ++dx) out.add(chunks_[nine_ + dx + dz * width_]->biomes_present);
}

void Region::mark_post_process(i32 x, i32 y, i32 z) {
    charge(kMark);
    if (outside_height(y)) return;  // (ProtoChunk.markPosForPostProcessing)
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (UNLIKELY(slot == kNoSlot)) {
        ++counts_.far_marks;
        return;
    }
    const u32 up = static_cast<u32>(y - min_y_);
    chunks_[slot]->marks.push_back((up >> 4) << 12 | (static_cast<u32>(x) & 15) | (up & 15) << 4 |
                                   (static_cast<u32>(z) & 15) << 8);
}

void Region::add_entity(i32 x, i32 z, std::span<const u8> tag) {
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (UNLIKELY(slot == kNoSlot)) {
        ++counts_.far_entities;
        return;
    }
    world::GenChunk& c = *chunks_[slot];
    const u32 len = static_cast<u32>(tag.size());
    charge(kEntity + len);
    const u8* bytes = reinterpret_cast<const u8*>(&len);
    c.entities.insert(c.entities.end(), bytes, bytes + 4);
    c.entities.insert(c.entities.end(), tag.begin(), tag.end());
    ++c.entity_count;
}

const world::GenNote* Region::latest_note(const world::GenNote& key, i32 cx0, i32 cz0, i32 cx1, i32 cz1) {
    return world::latest_note([&](i32 x, i32 z) { return chunks_[slot_of(x, z)]; }, center_x_, center_z_, key, cx0, cz0, cx1,
                              cz1);
}

void Region::put_note(const world::GenNote& note, i32 cx0, i32 cz0, i32 cx1, i32 cz1) {
    world::put_note([&](i32 x, i32 z) { return chunks_[slot_of(x, z)]; }, center_x_, center_z_, note, cx0, cz0, cx1, cz1);
}

void trace_unported(const char* what, u32 of) {
    const char* const path = std::getenv("WORLDGEN_UNPORTED");
    if (LIKELY(!path)) return;
    if (std::FILE* f = std::fopen(path, "a")) {
        std::fprintf(f, "%s %u\n", what, of);
        std::fclose(f);
    }
}

bool Region::tick_is_new(u64 key) {
    std::vector<u64>& table = work_.ticks;
    if (UNLIKELY((work_.tick_count + 1) * 2 > table.size())) {
        std::vector<u64> old(table.size() * 2, 0);
        old.swap(table);
        work_.tick_count = 0;
        for (const u64 k : old)
            if (k) tick_is_new(k - 1);
    }
    const usize mask = table.size() - 1;
    const u64 stored = key + 1;  // (0 is an empty place)
    for (usize at = (key * 0x9E3779B97F4A7C15ull) >> 20 & mask;; at = (at + 1) & mask) {
        if (table[at] == stored) return false;
        if (table[at] == 0) {
            table[at] = stored;
            ++work_.tick_count;
            return true;
        }
    }
}

void Region::schedule_tick(i32 x, i32 y, i32 z, u32 type, bool fluid, i32 priority) {
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (UNLIKELY(slot == kNoSlot || outside_height(y))) {
        ++counts_.far_ticks;
        return;
    }
    const u32 up = static_cast<u32>(y - min_y_);
    const u8 lx = static_cast<u8>(x & 15), lz = static_cast<u8>(z & 15);
    if (!tick_is_new(u64{fluid} << 63 | u64{slot} << 48 | u64{type} << 20 | u64{up} << 8 | u64{lz} << 4 | lx)) return;
    world::GenChunk& chunk = *chunks_[slot];
    (fluid ? chunk.fluid_ticks : chunk.block_ticks).push_back({type, lx, lz, up, 0, static_cast<i8>(priority)});
}

bool Region::has_block_tick(i32 x, i32 y, i32 z, u32 block) const {
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (UNLIKELY(slot == kNoSlot || outside_height(y))) return false;
    const std::vector<u64>& table = work_.ticks;
    const u64 key = u64{slot} << 48 | u64{block} << 20 | u64{static_cast<u32>(y - min_y_)} << 8 |
                    u64{static_cast<u32>(z & 15)} << 4 | static_cast<u32>(x & 15);
    const usize mask = table.size() - 1;
    for (usize at = (key * 0x9E3779B97F4A7C15ull) >> 20 & mask;; at = (at + 1) & mask) {
        if (table[at] == key + 1) return true;
        if (table[at] == 0) return false;
    }
}

void Region::reset_countdown(i32 x, i32 y, i32 z) {
    // (What stands there is potent sulfur, and its block entity one of its own: nothing else of a
    // world in the making sets one over another without a block between them that has none.)
    if (!block_entity(x, y, z)) return;
    base::ByteBuf& tag = work_.tag;
    tag.len = 0;
    nbt::Writer w(tag);
    w.root(nbt::kCompound);
    w.begin_compound("components");
    w.end_compound();
    w.put_int("countdown", -1);  // PotentSulfurBlockEntity.resetCountdown
    w.put_string("id", "minecraft:potent_sulfur");
    w.put_int("x", x);
    w.put_int("y", y);
    w.put_int("z", z);
    w.end_compound();
    set_block_entity_tag(x, y, z, {tag.data, tag.len});
}

const world::GenBlockEntity* Region::block_entity(i32 x, i32 y, i32 z) const {
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (slot == kNoSlot || outside_height(y)) return nullptr;
    const u32 at = place_of(min_y_, x, y, z);
    for (const world::GenBlockEntity& e : chunks_[slot]->block_entities)
        if (e.at == at) return &e;
    return nullptr;
}

std::span<const u8> Region::block_entity_tag(i32 x, i32 y, i32 z) const {
    const world::GenBlockEntity* e = block_entity(x, y, z);
    if (!e || e->len == 0) return {};
    return {chunks_[slot_of(x >> 4, z >> 4)]->tags.data() + e->tag, e->len};
}

bool Region::set_block_entity_tag(i32 x, i32 y, i32 z, std::span<const u8> tag) {
    const u32 slot = slot_of(x >> 4, z >> 4);
    if (slot == kNoSlot || outside_height(y)) return false;
    world::GenChunk& chunk = *chunks_[slot];
    const u32 at = place_of(min_y_, x, y, z);
    for (world::GenBlockEntity& e : chunk.block_entities) {
        if (e.at != at) continue;
        // (A tag that is replaced stays where it lies until the chunk is finished: few are, ever.)
        e.tag = static_cast<u32>(chunk.tags.size());
        e.len = static_cast<u32>(tag.size());
        chunk.tags.insert(chunk.tags.end(), tag.begin(), tag.end());
        return true;
    }
    return false;
}

void Region::put_placeholder(world::GenChunk& chunk, u32 at, bool another) {
    // (Only where the block before had one is it looked for: a pack may lay a chunk full of signs. Where an ore went under a
    // block entity, and one comes there again, there are two of that place then, and the first counts for whoever reads them.)
    if (UNLIKELY(another)) {
        charge(static_cast<i64>(chunk.block_entities.size() / 4));
        for (world::GenBlockEntity& e : chunk.block_entities)
            // A block entity that was made of its placeholder (WorldGenRegion.getBlockEntity: one with a tag)
            // stays what it is under a new placeholder - ProtoChunk asks for the entity before the tag.
            if (e.at == at) return;
    }
    charge(kEntity);
    chunk.block_entities.push_back({at, 0, 0});
}

void Region::drop_block_entity(world::GenChunk& chunk, u32 at) {
    charge(static_cast<i64>(chunk.block_entities.size() / 4));
    for (world::GenBlockEntity& e : chunk.block_entities)
        if (e.at == at) {
            e = chunk.block_entities.back();
            chunk.block_entities.pop_back();
            return;
        }
}

void prime_heightmaps(world::GenChunk& chunk, u32 types) {
    i32 top = 0;  // the first section from the top that is not all air, and one more
    for (i32 si = chunk.sections_count - 1; si >= 0 && top == 0; --si)
        if (!chunk.sections[si].only_air()) top = (si + 1) * 16;
    for (u32 i = 0; i < 256; ++i) {
        for (u32 type = 0; type < hm::kCount; ++type)
            if (types >> type & 1) chunk.height[type][i] = 0;
        u32 open = types;
        for (i32 up = top - 1; up >= 0 && open; --up) {
            const world::Section& section = chunk.sections[up >> 4];
            if (section.only_air()) {  // (ProtoChunk.getBlockState: such a section is air to whoever asks)
                up &= ~15;
                continue;
            }
            const u32 found = wg::kHeightmaps[section.get(i & 15, static_cast<u32>(up) & 15, i >> 4)] & open;
            if (!found) continue;
            for (u32 type = 0; type < hm::kCount; ++type)
                if (found >> type & 1) chunk.height[type][i] = static_cast<i16>(up + 1);
            open &= ~found;
        }
    }
}

}  // namespace worldgen
