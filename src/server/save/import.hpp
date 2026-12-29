// SPDX-License-Identifier: GPL-3.0-or-later
// Import of a vanilla world: every chunk of its Anvil region files becomes a chunk of this
// server's own (world/chunk_io.hpp), once, before the server starts.
//
// Only a world of this version's data version is read; an older one is upgraded by vanilla
// first. Layouts are the 26.3 jar's (SerializableChunkData, PalettedContainer, BlockState.CODEC,
// RegionFile, EntityStorage, BlockEntity.saveWithFullMetadata, ContainerHelper):
//
//   region/r.X.Z.mca     8 KiB of locations and timestamps, then chunks in 4 KiB sectors: i32
//                        length, u8 compression (1 gzip, 2 zlib, 3 none; +128: the bytes are in
//                        c.X.Z.mcc beside it), a named compound
//   a chunk              DataVersion, Status, xPos, zPos, isLightOn, sections [Y, block_states
//                        {palette, data}, biomes {palette, data}, SkyLight, BlockLight],
//                        block_entities [...] and what nobody here reads
//   a block state        26.x: its block's name alone for the default state, else
//                        {id, properties: {name: value...}} (it was {Name, Properties})
//   entities/r.X.Z.mca   the same file format; a chunk is {Position [I; x, z], Entities [...]}
//   poi/r.X.Z.mca        the same; a chunk is {Sections {"<y>": {Valid, Records [{pos [I; x, y, z], type, free_tickets}]}}}
//
// What becomes of it:
//   blocks, biomes   as they are. A chunk vanilla had not finished generating (`status` other than
//                    minecraft:full) holds nothing anyone made: it is left to the generator here. One that 26.3 saved, or that
//                    26.4 was making its own when it stopped, has the biomes of its cells of four blocks: they are kept so, and
//                    are its blocks' when it is read (world/store.hpp).
//                    One that was finished before the world went below y 0, and that a newer vanilla has upgraded and nobody has
//                    been in since, says that it is not, for there is nothing beneath it yet (ChunkHeightAndBiomeFix, RetroGen):
//                    what it has is taken as it lies, and where the world has a generator, what that has below y 0 is put
//                    beneath as it is read (world::put_beneath). An overworld that noise made has none here: nothing is.
//   light            the layers that were saved, queued as vanilla queues them when it loads the
//                    chunk; a chunk saved lit is not lit again.
//   block entities   a chest (of wood or copper), a barrel, a furnace, a smoker or a blast furnace
//                    whose tag says nothing this server would not act on -
//                    stacks without components, no name, lock or loot table - becomes one of ours.
//                    Every other block entity is kept as its tag (canonical: nbt::Doc::write): a
//                    client is told that it is there, and it does nothing.
//   entities         kept as their tags, with the chunk they were saved in. Of these, what stands where it was put - frames
//                    and paintings, cushions, armor stands - is made when its chunk is read (world/chunk_io.cpp,
//                    part_kept_entities) - but who is ridden, and a frame with a map in it: the maps of a world are not brought,
//                    and their numbers are given out anew here. Nothing else is in the world. (Those our own generator's
//                    structures come with are: Chunk::made_entities.)
//   scheduled ticks  `block_ticks` and `fluid_ticks`: read, and due when the chunk next ticks - what vanilla saved in the
//                    middle of something goes on with it: a clock of redstone, a button, water that flows.
//   PostProcessing   what generation left to be done when a chunk first ticks, of those that never did: as our own
//                    generator's (Chunk::post_process).
//   structures       the boxes of those that say themselves what spawns in them are the chunk's
//                    (server/save/import_structures.hpp): no monster comes by itself in a trial chamber here either.
//   points of interest   where each is, into the dimension's `poi.bin` (world/poi.hpp), and that nobody holds any: who did are
//                    villagers, which stay kept as tags - a bed that is held for one who never comes could be taken by nobody
//                    else, and an empty village would be one. (Whoever makes villagers of an import gives each back what its
//                    Brain remembers: HOME, JOB_SITE, MEETING_POINT - Index::take_at -, and only that.) A chunk of them that
//                    cannot be read costs little: what there is, its blocks say when it comes.
//   the rest         every other entry of the chunk's tag (structures too, LastUpdate...) is kept
//                    with the chunk. Heightmaps are not: they
//                    follow from the blocks. (InhabitedTime is the chunk's own: Chunk::inhabited.)
// Nothing is dropped that a later export could not write back: what is not read is kept, and what
// is neither is derived (world::KeptData):
//
//   kept := u8 1 (2: looked through for what is made here), u32 n + the chunk's other entries as one
//           compound, u32 count, count x (u32 n + an entity's compound) - compounds in network form
//           (type byte, no name), numbers little-endian. Of a chunk that has nothing below y 0 yet: 128 more than that, and
//           behind it 32 bytes, a bit a column (z * 16 + x), set where the old world's bedrock had a hole.
//
// The vanilla files are opened for reading and never written. Each of them, and each chunk, says its own data version: it may be
// of any that a world of ours may be of (world/older.hpp) - the numbers are of no matter, there are names -, and the tags of its
// entities and block entities are brought up as a template's are (nbt/upgrade).
#pragma once

#include <string>
#include <vector>

#include "base/buf.hpp"
#include "base/workers.hpp"
#include "nbt/nbt.hpp"
#include "server/save/world_info.hpp"
#include "world/chunk.hpp"
#include "world/poi.hpp"

namespace server {

struct ImportStats {
    u64 chunks = 0;          // imported with their blocks
    u64 unfinished = 0;      // left to the generator: vanilla had not finished them
    u64 of_1_17 = 0;         // of the first, those that a world of 1.17 or before had finished, and nobody has been in since
    u64 block_entities = 0;  // made ours (chests, furnaces)
    u64 kept_block_entities = 0;
    u64 entities = 0;  // kept as tags
    void add(const ImportStats& o) {
        chunks += o.chunks, unfinished += o.unfinished, of_1_17 += o.of_1_17, block_entities += o.block_entities;
        kept_block_entities += o.kept_block_entities, entities += o.entities;
    }
};

// One chunk. `terrain`: the root tag of its entry in region/, or no tag; `entities`: the same of
// entities/. Appends the chunk's bytes to `out` - nothing, when there is nothing to keep of it.
// False with `err` for a chunk that is not of this version or names what does not exist. `boxes`:
// its structures' (ImportedStarts); null: nobody looked.
bool import_chunk(nbt::Doc& terrain_doc, nbt::Doc& entities_doc, i32 cx, i32 cz, const world::Layout& layout, base::ByteBuf& out,
                  ImportStats& stats, std::string& err, const std::vector<world::StructureBox>* boxes = nullptr);

// One region: `mca` and `entities_mca` are the two vanilla files of it (either may be missing),
// `out` the file of ours to make.
bool import_region(const std::string& mca, const std::string& entities_mca, i32 rx, i32 rz, const std::string& out,
                   const world::Layout& layout, ImportStats& stats, std::string& err);

// SectionStorage.PackedChunk and PoiRecord.Packed: what a chunk of poi/ has, behind what `out` holds already, each free for
// whoever comes. What is no point of interest, or lies in another chunk, is passed over.
void import_poi_chunk(nbt::Tag root, i32 cx, i32 cz, std::vector<world::poi::Record>& out);

// The vanilla world in `dir` (which has a level.dat): the chunks of each of its dimensions into
// `info.chunk_dir(dimension)`, its seed and spawn into `info`. (What its dimensions are was asked before: packs/made_with.hpp.)
bool import_world(const std::string& dir, base::Workers& workers, WorldInfo& info, std::string& err);

}  // namespace server
