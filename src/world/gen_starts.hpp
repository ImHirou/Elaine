// SPDX-License-Identifier: GPL-3.0-or-later
// What starts where: the structures of a square of chunks, as the generator that makes them holds
// them.
//
// A structure starts in one chunk and stands in many: a village in the hundred around its meeting
// point. Every chunk it reaches into needs to know of it before its terrain is made - the ground
// gives way to a structure (vanilla's Beardifier) - and again when it is decorated, to place the
// pieces that stand in it. What starts in a chunk is a function of the seed and the chunk alone
// (vanilla's `structure_starts` status reads nothing of the world), so it is made once for a whole
// square of chunks, by one worker, and then only read: by the tasks of every chunk within reach,
// several at a time. Nothing changes it afterwards - what a piece learns while it is placed (the
// height a temple finds for itself) travels with the chunks instead (GenChunk::notes).
//
// The square is the generator's own: bytes the pipeline keeps, counts and throws away like the
// chunks it keeps (world/gen_pipeline.hpp), and hands back to the generator.
#pragma once

#include <vector>

#include "base/types.hpp"

namespace world {

inline constexpr i32 kStartsShift = 4;  // a square is 16 x 16 chunks (chosen without a measurement)
// How far from the chunk it starts in a structure may reach, in chunks: ChunkPyramid asks for the
// starts of the chunks within eight before a chunk's references, its terrain or its features.
inline constexpr i32 kStartsReach = 8;

struct GenStarts {
    i32 sx = 0, sz = 0;     // the square: chunks sx << 4 .. (sx << 4) + 15, and so for z
    std::vector<u8> bytes;  // what the generator made of it
};

// The squares around a chunk, or around an area of 4 x 4: every one a structure can reach it
// from. The chunks x0 - 8 .. x0 + 11 lie in three squares a side at most; a place that is not
// needed, or that the generator has nothing for, is null.
struct GenAround {
    const GenStarts* squares[9] = {};
    i32 sx0 = 0, sz0 = 0;  // the square of squares[0]; squares[(sx - sx0) + (sz - sz0) * 3]

    const GenStarts* square_of(i32 cx, i32 cz) const {
        const i32 dx = (cx >> kStartsShift) - sx0, dz = (cz >> kStartsShift) - sz0;
        return dx >= 0 && dx < 3 && dz >= 0 && dz < 3 ? squares[dx + dz * 3] : nullptr;
    }
};

}  // namespace world
