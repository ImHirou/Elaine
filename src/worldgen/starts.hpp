// SPDX-License-Identifier: GPL-3.0-or-later
// What starts in a square of chunks, as src/worldgen holds it: the bytes of a world::GenStarts.
//
// Made once, by the one task that makes the square (ChunkGenerator::make_starts), and read by the
// tasks of every chunk a structure can reach from there, several at a time: nothing in it is
// changed afterwards, and nothing in it points anywhere - what a start refers to, it names by its
// distance from the beginning of the square.
//
//   Header
//   Start[starts]     the starts of the square's chunks: x by x, z by z, and of one chunk in the
//                     order its structure sets made them
//   ...               what the starts hold, each its own
#pragma once

#include <algorithm>
#include <vector>

#include "world/gen_starts.hpp"
#include "worldgen/java_hash.hpp"

namespace worldgen {

// BoundingBox: blocks, both corners in it.
struct Box {
    i32 x0, y0, z0, x1, y1, z1;

    // BoundingBox.intersects(minX, minZ, maxX, maxZ): whatever the heights.
    bool intersects(i32 min_x, i32 min_z, i32 max_x, i32 max_z) const {
        return x1 >= min_x && x0 <= max_x && z1 >= min_z && z0 <= max_z;
    }
    bool intersects(const Box& o) const {
        return x1 >= o.x0 && x0 <= o.x1 && z1 >= o.z0 && z0 <= o.z1 && y1 >= o.y0 && y0 <= o.y1;
    }
    Box inflated(i32 by) const { return {x0 - by, y0 - by, z0 - by, x1 + by, y1 + by, z1 + by}; }
    // BoundingBox.encapsulate
    void take_in(const Box& o) {
        x0 = std::min(x0, o.x0), y0 = std::min(y0, o.y0), z0 = std::min(z0, o.z0);
        x1 = std::max(x1, o.x1), y1 = std::max(y1, o.y1), z1 = std::max(z1, o.z1);
    }
    bool operator==(const Box&) const = default;
};

// A StructureStart.
struct Start {
    i32 cx, cz;     // the chunk it starts in
    u16 structure;  // proto::gen::worldgen::structure::kStructures
    u16 pieces;     // how many
    u32 data;       // where they are: bytes from the beginning of the square
    // StructureStart.getBoundingBox: the box around all its pieces - and twelve blocks more each
    // way where the terrain gives way to the structure (Structure.adjustBoundingBox).
    Box box;
};

// A square as it is read.
struct Starts {
    const u8* base = nullptr;  // the beginning of the square: what `Start::data` counts from
    const Start* first = nullptr;
    u32 count = 0;

    Starts() = default;
    explicit Starts(const world::GenStarts& square);
    const Start* begin() const { return first; }
    const Start* end() const { return first + count; }
};

// A square as it is made: its starts in the order they are added - the caller's, chunk by chunk.
class StartsBuilder {
  public:
    // A start: its record, and `bytes` of what it holds, which `Start::data` will name.
    void add(i32 cx, i32 cz, u32 structure, u32 pieces, const Box& box, const void* held, usize bytes);
    bool empty() const { return starts_.empty(); }
    // The square's bytes. The builder is empty again.
    std::vector<u8> finish();

  private:
    std::vector<Start> starts_;
    std::vector<u8> held_;
};

// The starts a chunk refers to: every start within eight chunks whose box reaches into the chunk
// (ChunkGenerator.createReferences), in the order vanilla comes by them when it asks a chunk for
// its starts (StructureManager.startsForStructure) - which is the order the pieces of two starts
// are placed in, and the order the terrain's bend for them is summed in.
//
// Vanilla keeps a chunk's references by structure, in a map that goes by where the JVM put each
// structure - by nothing, that is, and differently every time a server is started. Here it is the
// order of the registry. Of one structure, it is the order fastutil's set of longs gives the
// chunks they start in, added x by x and z by z: that one is a fact, and kept.
struct References {
    struct Of {
        const Start* start;
        const u8* base;  // of its square
    };
    std::vector<Of> list;

    void collect(const world::GenAround& around, i32 cx, i32 cz);

  private:
    LongOpenHashSet set_;
    std::vector<Of> group_;
};

// ChunkPos.pack
inline i64 pack_chunk(i32 x, i32 z) {
    return static_cast<i64>(static_cast<u64>(static_cast<u32>(x)) | static_cast<u64>(static_cast<u32>(z)) << 32);
}

}  // namespace worldgen
