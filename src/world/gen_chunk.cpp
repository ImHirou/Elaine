// SPDX-License-Identifier: GPL-3.0-or-later
#include "world/gen_chunk.hpp"

#include <cstring>

#include "base/buf.hpp"

namespace world {

namespace {

// A chunk's scheduled ticks as the chunk's bytes hold them, in the arena that goes with the chunk.
std::span<const u8> packed_ticks(const std::vector<SavedTick>& ticks, ChunkArena& arena, base::ByteBuf& scratch, bool high) {
    if (ticks.empty()) return {};
    scratch.clear();
    write_saved_ticks(ticks, scratch, high);
    u8* bytes = static_cast<u8*>(arena.alloc(scratch.len));
    std::memcpy(bytes, scratch.data, scratch.len);
    return {bytes, scratch.len};
}

}  // namespace

void* GenChunk::room(usize bytes) {
    void* p = std::malloc(bytes);
    if (UNLIKELY(!p)) std::abort();
    return p;
}

GenChunk* GenChunk::make(u32 sections) {
    if (LIKELY(sections <= kMaxSections)) return new GenChunk();
    const usize more = more_bytes(sections);
    u8* const p = static_cast<u8*>(room(sizeof(GenChunk) + more));
    std::memset(p + sizeof(GenChunk), 0, more);  // (a Section that is nothing but air is nought throughout)
    GenChunk* const g = ::new (p) GenChunk();
    g->biome = reinterpret_cast<u16*>(p + sizeof(GenChunk) + (sections - kMaxSections) * sizeof(Section));
    return g;
}

void finish_chunk(GenChunk& g, LoadedChunk& out) {
    Chunk& c = out.chunk;
    DCHECK(c.sections_count == g.sections_count);
    // The sections stay where they are: the arena they are in becomes the chunk's, beside
    // whatever the chunk had in its own.
    out.arena.absorb(g.arena);
    for (u32 si = 0; si < g.sections_count; ++si) {
        c.sections[si] = g.sections[si];
        g.sections[si] = Section{};
    }

    // (Where a section has several, they are in the arena that is the chunk's by now.)
    std::copy_n(g.biome, g.sections_count, &c.biome_of(0));  // (one of every section, one after the other)
    c.biomes = g.several;
    g.several = nullptr;

    // What is to be looked at when the chunk first ticks (Chunk::post_process): section by section,
    // each in the order its blocks were marked.
    c.post_process = {};
    c.spawn_pending = true;  // (ChunkStatus.SPAWN is the game's, once the chunk is lit: Chunk::spawn_pending)
    if (!g.marks.empty()) {
        u32 first[kMostSections + 1];
        std::fill_n(first, g.sections_count + 1u, 0u);
        for (const u32 mark : g.marks) ++first[(mark >> 12) + 1];
        for (u32 si = 0; si < g.sections_count; ++si) first[si + 1] += first[si];
        u8* p = static_cast<u8*>(out.arena.alloc(g.marks.size() * 4));
        c.post_process = {static_cast<u32>(g.marks.size() * 4), p};
        for (const u32 mark : g.marks) store_le<u32>(p + 4 * first[mark >> 12]++, mark);
    }

    base::ByteBuf scratch;
    const bool high = ticks_need_height(g.sections_count);
    out.parts.ticks = packed_ticks(g.block_ticks, out.arena, scratch, high);
    out.parts.fluid_ticks = packed_ticks(g.fluid_ticks, out.arena, scratch, high);
    // The entities stay tags until the chunk ticks (Chunk::made_entities).
    c.made_entities = {};
    if (!g.entities.empty()) {
        u8* p = static_cast<u8*>(out.arena.alloc(g.entities.size()));
        std::memcpy(p, g.entities.data(), g.entities.size());
        c.made_entities = {static_cast<u32>(g.entities.size()), p};
    }
    c.structure_boxes = {};
    c.boxes_known = true;
    if (!g.structure_boxes.empty()) {
        const u32 bytes = static_cast<u32>(g.structure_boxes.size() * sizeof(StructureBox));
        u8* p = static_cast<u8*>(out.arena.alloc(bytes));
        std::memcpy(p, g.structure_boxes.data(), bytes);
        c.structure_boxes = {bytes, p};
    }
    // Block entities are the game's records, written by the game: it is handed what generation
    // made of them as it lies (ChunkParts::made_block_entities).
    if (!g.block_entities.empty()) out.parts.made_block_entities = made_block_entities(g, out.arena);
}

std::span<const u8> made_block_entities(const GenChunk& g, ChunkArena& arena) {
    usize bytes = 0;
    for (const GenBlockEntity& e : g.block_entities) bytes += 8 + e.len;
    u8* p = static_cast<u8*>(arena.alloc(bytes));
    const std::span<const u8> made{p, bytes};
    for (const GenBlockEntity& e : g.block_entities) {
        store_le<u32>(p, e.at);
        store_le<u32>(p + 4, e.len);
        if (e.len) std::memcpy(p + 8, g.tags.data() + e.tag, e.len);
        p += 8 + e.len;
    }
    return made;
}

}  // namespace world
