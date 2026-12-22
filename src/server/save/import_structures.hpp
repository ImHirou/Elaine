// SPDX-License-Identifier: GPL-3.0-or-later
// What a vanilla chunk says of the structures in it, as far as a chunk of ours keeps it: the boxes of those that say
// themselves what spawns in them (world::StructureBox). Its `structures` (SerializableChunkData.packStructureData) is
//
//   References  {structure: [L; the chunks it starts in, of the starts whose box reaches into this chunk]}
//   starts      {structure: {id, ChunkX, ChunkZ, references, Children [{id, BB [I; x0, y0, z0, x1, y1, z1], ...}]}}, of what
//               starts in this very chunk: whoever refers to a start has to read the chunk it is in
#pragma once

#include <functional>
#include <map>
#include <tuple>
#include <vector>

#include "nbt/nbt.hpp"
#include "world/chunk.hpp"
#include "worldgen/box.hpp"

namespace server {

// The starts of a region's chunks, each read once.
class ImportedStarts {
  public:
    // The root tag of the vanilla chunk at a place, which holds until the next is asked for; no tag where there is none.
    using ReadChunk = std::function<nbt::Tag(i32 cx, i32 cz)>;

    // The boxes the chunk at (cx, cz) keeps, whose `structures` this is, into `out`.
    void boxes(nbt::Tag structures, i32 cx, i32 cz, const ReadChunk& read, std::vector<world::StructureBox>& out);

  private:
    const std::vector<worldgen::Box>& pieces(u32 structure, i32 cx, i32 cz, const ReadChunk& read);
    std::map<std::tuple<i32, i32>, std::map<u32, std::vector<worldgen::Box>>> chunks_;  // by the chunk, then by the structure
};

}  // namespace server
