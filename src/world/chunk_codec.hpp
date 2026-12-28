// SPDX-License-Identifier: GPL-3.0-or-later
// Chunk -> wire. Layouts read from the 26.4 jar (LevelChunkSection.write, PalettedContainer$Data.write,
// Strategy, SimpleBitStorage, ClientboundLevelChunkPacketData, ClientboundLightUpdatePacketData):
//
//   section        i16 non-air count, i16 fluid count (26.x), block states, biomes
//   biomes         the same container over the blocks of a section (26.4; the cells of four blocks before that): bits 0 one
//                  biome, 1..8 a palette, otherwise ceillog2 of the biome count and raw ids
//   container      u8 bits | palette | longs WITHOUT a count
//                    bits 0        single value: VarInt id, no longs
//                    bits 4..8     VarInt n + n VarInt ids, then ceil(4096 / (64/bits)) longs
//                                  (blocks never use 1..3: the client reads those as 4)
//                    bits 16       no palette, 1024 longs of raw ids (ceillog2 of the state count)
//                  entries fill each long from its low bits and never span two longs
//   chunk          i32 x, i32 z | VarInt 3 x (VarInt type, VarInt 37, 37 longs) | VarInt size + sections
//                  (37 longs of heights of nine bits, from 256 to 511 blocks: ceillog2(height + 1) bits each)
//                  | VarInt 0 block entities | light
//   light          4 bit sets (sky, block, empty sky, empty block; ByteBufCodecs.BIT_SET = VarInt
//                  byte count + little-endian bytes, not longs), then VarInt count + per set bit
//                  VarInt 2048 + 2048 bytes, sky arrays first. Bit i = light section i, which
//                  starts one section below the world.
//
// The in-memory section uses exact widths in a dense layout; put_section converts with pdep/pext or,
// where the two layouts coincide (1, 2, 4, 8 and 16 bits), a byte-swapping copy.
#pragma once

#include "base/buf.hpp"
#include "world/chunk_ways.hpp"

namespace world {

// `biomes`: those of the section's blocks when they are not all `biome`.
usize section_wire_size(const Section& s, u32 biome, const BiomeSection* biomes = nullptr);  // exactly what put_section writes
u8* put_section(u8* p, const Section& s, u32 biome, const BiomeSection* biomes = nullptr);
// ClientboundChunksBiomesPacket.ChunkBiomeData.extractChunkData: the biomes of every section, from the bottom up, and nothing
// else.
usize biomes_wire_size(const Chunk& c);  // exactly what put_chunk_biomes writes
u8* put_chunk_biomes(u8* p, const Chunk& c);

// level_chunk_with_light, the packet's id and what follows it, in `most` bytes at the most (kMaxFrame - 1 or more). The tags
// of its block entities are the one part of a chunk that a player decides the size of, and that has no end: the lines of its
// signs, the stacks on its shelves. Where they come to more, some are left out, the longest first - of those of one length the
// ones further down the chunk's list -, as if their block entities had nothing to show: a client draws a blank sign, an empty
// shelf, and all the rest as it is. (Vanilla closes the connection of whoever comes near: CompressionEncoder and
// Varint21LengthFieldPrepender throw.)
// What comes back says which: a tag that finds no room here fits a packet of its own, and is told in one (Game::send_chunks).
usize chunk_body_bound(const Chunk& c);  // with every tag it has
TagCut write_chunk_body(base::ByteBuf& out, const Chunk& c, usize most);
// **Of a tall chunk no frame may hold even what is left then**: 254 sections written out are two megabytes, and as much as a
// client takes of them (ClientboundLevelChunkPacketData.TWO_MEGABYTES), its light is one more, and there is room in it for a
// million block entities. A chunk like that is told from its highest section down, as far as it goes: what lies under that is
// air to the client, without light. (Vanilla closes the connection. No terrain comes near it: such a chunk is one of three
// hundred kinds of blocks in every section, all through.)

// Light data for the light sections named in the two masks (all of them for a chunk packet), of an ordinary chunk.
usize light_wire_bound(const Chunk& c, u32 sky_mask, u32 block_mask);
u8* put_light(u8* p, const Chunk& c, u32 sky_mask, u32 block_mask);

// Whole packets, framed (and compressed past the threshold) onto `out`. A chunk's with every tag, or - where no frame
// holds that - with as many as are sure to fit one. `sure`: with no more than those from the start, for whoever has not
// the time to deflate four times as much first and find that it does not fit.
TagCut write_chunk_packet(base::ByteBuf& out, i32 threshold, const Chunk& c, bool sure = false);
void write_light_update(base::ByteBuf& out, i32 threshold, const Chunk& c, u32 sky_mask, u32 block_mask);
// ...of a chunk that is no ordinary one and is among Dimension::light_changes: what has changed in it; nothing, if nothing has.
void write_light_update_tall(base::ByteBuf& out, i32 threshold, const Chunk& c);

}  // namespace world
