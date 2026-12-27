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
    g->cells = reinterpret_cast<u16*>(p + sizeof(GenChunk) + (sections - kMaxSections) * sizeof(Section));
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

    // The biomes, a cell at a time; a section's palette in the order vanilla comes to its cells
    // (x, then y, then z).
    c.biomes = nullptr;
    u16* const biome = &c.biome_of(0);  // (one of every section, one after the other)
    for (u32 si = 0; si < g.sections_count; ++si) {
        BiomeSection made;
        for (u32 x = 0; x < 4; ++x) {
            for (u32 y = 0; y < 4; ++y) {
                for (u32 z = 0; z < 4; ++z) {
                    const u32 cell = y << 4 | z << 2 | x;
                    const u16 id = g.cells[si * 64 + cell];
                    u32 slot = 0;
                    while (slot < made.count && made.palette[slot] != id) ++slot;
                    if (slot == made.count) made.palette[made.count++] = id;
                    made.index[cell] = static_cast<u8>(slot);
                }
            }
        }
        biome[si] = made.palette[0];
        if (made.count == 1) continue;  // (a section of one biome is told by Chunk::biome alone)
        if (!c.biomes) c.biomes = new (out.arena.alloc(sizeof(BiomeSection) * g.sections_count)) BiomeSection[g.sections_count];
        c.biomes[si] = made;
    }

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
    if (!g.block_entities.empty()) {
        usize bytes = 0;
        for (const GenBlockEntity& e : g.block_entities) bytes += 8 + e.len;
        u8* p = static_cast<u8*>(out.arena.alloc(bytes));
        out.parts.made_block_entities = {p, bytes};
        for (const GenBlockEntity& e : g.block_entities) {
            store_le<u32>(p, e.at);
            store_le<u32>(p + 4, e.len);
            if (e.len) std::memcpy(p + 8, g.tags.data() + e.tag, e.len);
            p += 8 + e.len;
        }
    }
}

}  // namespace world
