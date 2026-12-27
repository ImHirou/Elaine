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

#include <span>
#include <vector>

#include "world/gen_chunk.hpp"
#include "world/gen_starts.hpp"
#include "worldgen/box.hpp"
#include "worldgen/java_hash.hpp"

namespace worldgen {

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

// A StructurePiece, as a start holds it: `Start::data` is where its pieces are, one after the
// other. What every piece has, and eight numbers that are its class's own (the file that makes
// the piece says which). It is the piece as its structure made it - what placing it in a chunk teaches it, it
// leaves in the chunks (world::GenNote).
struct Piece {
    Box box;         // boundingBox
    u8 type;         // proto::gen::worldgen::structure::PieceType
    i8 orientation;  // a Direction - 2 north, 3 south, 4 west, 5 east - or -1: it has none
    u16 spare;
    i32 gen_depth;  // genDepth
    i32 own[8];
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
// The pieces of a start of the square whose bytes begin at `base`.
inline const Piece* pieces_of(const Start& start, const u8* base) { return reinterpret_cast<const Piece*>(base + start.data); }

// What a note of a piece is kept under (world::GenNote): the start, and which of its pieces.
inline world::GenNote note_key(const Start& start, u32 piece) {
    world::GenNote key{};
    key.start_x = start.cx;
    key.start_z = start.cz;
    key.structure = start.structure;
    key.piece = static_cast<u16>(piece);
    return key;
}

// Of a piece that finds its ground as it is placed, and whose box goes there with it (finds_ground), what its note says of that:
// the lowest y of the box, in GenNote::words.
inline constexpr u32 kNoteFloor = 1;
bool finds_ground(const Piece& piece);
// Where a piece stands: its box as it started, or - of one that found its ground - as `notes` say, those of a chunk that it was
// placed in. `there`: whether they say it, or need not.
Box standing(const Start& start, const Piece& piece, u32 index, std::span<const world::GenNote> notes, bool& there);

// A square as it is made: its starts in the order they are added - the caller's, chunk by chunk.
class StartsBuilder {
  public:
    // A start: its record, and `bytes` of what it holds, which `Start::data` will name.
    void add(i32 cx, i32 cz, u32 structure, u32 pieces, const Box& box, const void* held, usize bytes);
    bool empty() const { return starts_.empty(); }
    // What was added since the builder was last empty, and nothing of it kept (a search looks at one chunk's starts).
    const std::vector<Start>& starts() const { return starts_; }
    void clear() {
        starts_.clear();
        held_.clear();
    }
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

    // `read_back`: as a server has them that read the chunk back from its file before it decorated
    // it - the set of one structure's chunks is then one made of the saved list, and walks them in
    // another order (SerializableChunkData.unpackStructureReferences). No chunk of ours is such a
    // chunk: for whoever replays a server's run (tools/vanilla/feature_dump.cpp).
    void collect(const world::GenAround& around, i32 cx, i32 cz, bool read_back = false);

  private:
    LongOpenHashSet set_;
    std::vector<Of> group_;
};

// ChunkPos.pack
inline i64 pack_chunk(i32 x, i32 z) {
    return static_cast<i64>(static_cast<u64>(static_cast<u32>(x)) | static_cast<u64>(static_cast<u32>(z)) << 32);
}

}  // namespace worldgen
