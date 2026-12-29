// SPDX-License-Identifier: GPL-3.0-or-later
// A chunk as bytes: what a region file holds for it (deflated there, world/region.hpp), and the
// chunk outside the world that a worker makes of those bytes.
//
//   u8  version (7; a chunk of version 6 has the biomes of its cells of four blocks; one of version 5 does not say its data
//       version besides, for it is of older::kUnsaid; one of version 4 is one without the last part besides, of version 3 without
//       the last two, of version 2 without the last three, of version 1 without the last four)
//   u8  flags     1 lit: its light is final, lighting it again is not needed
//                 2 modified: something changed it since the generator made it
//                 4 terrain: sections and light follow. Without: nothing was stored of its blocks
//                   (an import that had only entities for it) - the generator makes them
//                 8 spawn: the herds it is generated with are still to be made (Chunk::spawn_pending)
//                 16 boxes: which structures' boxes it has is known (Chunk::boxes_known), and that part follows
//                 32 inhabited: players have been near it, and for how long follows behind all the parts (Chunk::inhabited)
//                 64 pieces: the boxes are all that its generator had to say when it was asked last, the pieces of the structures
//                   an advancement asks for among them (nothing, of one that knows no structures). With 16 and without this:
//                   written before those were kept, or by a build from before; the generator is asked once more
//                 128 placed: the byte behind the count of sections says where the lowest of them is
//   u16 the data version that wrote it: whose its numbers are, those of its parts by the game apart, which say it themselves
//       (server/save/persist.cpp)
//   i32 x, z
//   u8  sections
//   u8  light sections, two more than that - or, where the flag says so, i8: the section's y of the lowest. Without the flag a
//       chunk of 24 sections begins at -4 and one of 16 at 0, as the three dimensions of the game do: theirs are written so
//   per section       u8 bits: 0 (u16 state) | 1..8 (u16 n, n x u16 palette, 512 x bits bytes of
//                     indices) | 16 (4096 x u16); the same dense layout as in memory
//                     u16 biome, u8 bits: 0, all its blocks have that one | 1..8 (u16 n, n x u16 palette, 512 x bits
//                     bytes of indices) | 16 (u16 0, 4096 x u16). A chunk of a version before 7 has those of its cells of
//                     four blocks: u16 biome, u8 n: 0, or n x u16 palette + 64 index bytes (ChunkGenerator::upscale_cells)
//   per light section sky, then block: u8 0 absent | 1 no array (u8 value) | 2 folded (u8 value)
//                     | 3 (2048 bytes). What is saved is the layer as it is, empty ones included:
//                     a chunk comes back with the light it left with
//   u32 n + bytes     block entities: the game's records (server/save/persist.cpp)
//   u32 n + bytes     entities: the same
//   u32 n + bytes     what an import kept and nobody reads (server/save/import.hpp)
//   u32 n + bytes     its scheduled ticks (world/ticks.hpp), as delays from the moment it is saved
//   u32 n + bytes     the scheduled ticks of its fluids: the same, with a fluid's id for a block's
//   u32 n + bytes     what generation left to do when the chunk first ticks (Chunk::post_process):
//                     u32 section << 12 | x | y << 4 | z << 8 a block. Not a part the caller hands in:
//                     it is the chunk's, as what an import kept is
//   u32 n + bytes     the entities generation put there that are still to be made (Chunk::made_entities):
//                     u32 length + one nameless NBT compound each. The chunk's too. A chunk of a version
//                     without this part had them among what an import kept: load_chunk parts them
//   u32 n + bytes     where the flag says so: its structures' boxes (StructureBox, 8 bytes each). Of a chunk without that
//                     flag, or without the one that says they are all there, the generator that made it is asked
//                     (ChunkGenerator::find_structure_boxes)
//   i64               where the flag says so: Chunk::inhabited
// Little-endian. The numbers of states, biomes, structures and of what is scheduled are those of the data version it says, and
// become this one's as they are read (world/older.hpp); the chunk is not written for that. Biomes and structures that data packs
// brought have the numbers the world has given them (proto/registries.hpp), which are for good.
//
// Heightmaps, sky light sources, the non-air counts and palette reference counts are not stored:
// they follow from the blocks, and the worker that reads a chunk works them out.
#pragma once

#include <cstdlib>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "base/buf.hpp"
#include "world/chunk.hpp"
#include "world/generator.hpp"

namespace world {

// What is kept with a chunk as bytes of somebody else's making: the game's two parts
// (server/save/persist.cpp), and the chunk's scheduled ticks, of its blocks and of its fluids - which
// Dimension::save writes itself.
struct ChunkParts {
    std::span<const u8> block_entities = {}, entities = {}, ticks = {}, fluid_ticks = {};
    // What generation made of block entities (a chunk that was just made has these and none of the
    // game's; nothing is stored of them - the game makes its own of them when the chunk arrives, and
    // those are what is saved). One after the other: u32 place ((y - min_y) << 8 | z << 4 | x),
    // u32 length, then so many bytes - one nameless NBT compound as vanilla saves the block entity,
    // or nothing where generation only knows that one is there.
    std::span<const u8> made_block_entities = {};
};

// Where the lowest section of a chunk is whose bytes do not say it (the flag 128). Of so many sections there never was one but
// where `now` is, if it is neither of the two.
constexpr i32 lowest_unsaid(u32 sections, i32 now) { return sections == 24 ? -4 : sections == 16 ? 0 : now; }

// Chunk::keep, what an import kept of a chunk, begins with one of these (server/save/import.hpp) - and with more, where the chunk
// has nothing below y 0 yet: 32 bytes are behind it then, the columns that stay empty.
inline constexpr u8 kKeptAsImported = 1, kKeptAndParted = 2, kNothingBeneath = 0x80;

// Appends the chunk to `out`. The chunk is only read. `lowest`: its dimension's min_section. `cells`: the biomes of its cells of
// four blocks (blocks_of_cells), where nothing is known of its blocks': they are written as 26.3 wrote them, and what they make
// of the blocks is found when the chunk is read, with those around it.
void encode_chunk(const Chunk& c, const ChunkParts& parts, base::ByteBuf& out, i32 lowest, const u16* cells = nullptr);
inline void encode_chunk(const Chunk& c, const ChunkParts& parts, base::ByteBuf& out) {
    encode_chunk(c, parts, out, lowest_unsaid(c.sections_count, 0));
}

// A chunk of which nothing is stored but Chunk::keep (an import that had only entities for
// it): its blocks will be the generator's, and its height is whatever it is by then.
void encode_kept(const Chunk& c, base::ByteBuf& out);

// The bytes of a chunk of which something lies outside of the world, where its dimension is not as high as when they were
// written: they are what is written again for as long as nothing in the chunk has changed - with other entities, which come and
// go and are no part of it (vanilla has them in files of their own, EntityStorage). `entities_at`: where theirs begin, the length
// first.
struct OtherHeight {
    std::vector<u8> bytes;
    usize entities_at;
};
void encode_other_height(const OtherHeight& was, std::span<const u8> entities, base::ByteBuf& out);

// A chunk outside the world. Its sections, its biomes, the light layers it was saved with (in
// chunk.sky / chunk.block: what was loaded, not what is stored - Dimension::adopt queues them) and
// the parts all live in the arena; adopting it copies them into the world's pools.
struct LoadedChunk {
    ChunkArena arena;
    SectionAllocator alloc{arena};
    ChunkParts parts;
    bool fresh = false;                         // made by the generator just now: it has never been saved
    bool unmade = false;                        // its blocks are still to come from a generator that makes chunks in stages
    u32 traits = 0;                             // derive(): bit 0 large collision shapes, bit 1 blocks that act on entities
    std::unique_ptr<OtherHeight> other_height;  // what it was read from, if not all of it is in the world
    Chunk chunk;                                // (the last: what a tall one has beside it lies behind)

    // One for a chunk of so many sections: more memory than the type says, where that is more than an ordinary chunk's. To
    // `delete`, as one that was made by `new` for an ordinary chunk.
    static LoadedChunk* make(u32 sections);
    static void* operator new(usize bytes) { return room(bytes); }
    static void operator delete(void* p) { std::free(p); }

  private:
    static void* room(usize bytes);
};

// Make `out` the chunk at (cx, cz) that `blob` holds - or, with an empty blob, the one the
// generator makes - and derive what follows from its blocks. False (with `err`) if the blob is
// not a chunk; `out` is then not to be used.
//
// A chunk that was written when its dimension began elsewhere, or ended (a data pack's dimension type), is read as vanilla
// reads one (SerializableChunkData.parse, read): each section to its height, those that are in the world no more left out - and
// what is scheduled, marked or lit in them -, those it had not air and plains. It is not to be written for that: until
// something in it changes, its file has it all (LoadedChunk::other_height).
//
// A generator that makes chunks in stages (ChunkGenerator::staged) is not run from here. Where
// the blocks are its to make - all of them, or those beneath a chunk of a world that had none there -, `out` has everything but
// them and says so (`unmade`): the caller has the chunk made (world/gen_pipeline.hpp) and hands it to made_chunk.
//
// One whose file has the biomes of its cells (has_cells) is made with what is known of those around it, `around`. Who asked for
// that has the chunk written then (world::ChunkStore): from then on its blocks have their biomes, whatever comes to lie beside
// them.
bool load_chunk(std::span<const u8> blob, i32 cx, i32 cz, const Layout& l, ChunkGenerator& gen, LoadedChunk& out,
                std::string& err, const CellsAround* around = nullptr);
bool has_cells(std::span<const u8> blob);
// Whether these are the bytes of a chunk of a version of the game, or of this server, that this one does not know: whole, it may
// be, and to be read by a server of that version.
bool of_unknown_version(std::span<const u8> blob);
// The cells that the chunk at (cx + dx, cz + dz) has beside the one at (cx, cz), out of its bytes, whichever version they are of:
// of one that has its blocks' biomes a cell's is that of a block that went by it. A chunk that cannot be read, or has no blocks,
// is none that is known.
void cells_from(std::span<const u8> blob, i32 dx, i32 dz, i32 cx, i32 cz, const Layout& l, i64 zoom_seed, CellsAround& out);
// The blocks of a chunk load_chunk left unmade - what the generator's stages made of it, which is
// empty afterwards - and what follows from them. Of one that had blocks, and nothing below y 0: those that lie there.
void made_chunk(GenChunk& made, const Layout& l, LoadedChunk& out);

}  // namespace world
