// SPDX-License-Identifier: GPL-3.0-or-later
// The light a chunk has by itself: what comes of its own sky and of its own lamps, as if there was nothing around it.
//
// Light is lit on the tick thread, chunk by chunk, once the chunks around one are there - and nearly all of what that takes
// is light that never leaves the chunk it is in. That part is a function of the chunk's blocks, so whoever makes the blocks
// makes it with them, on a worker; what is left for the tick thread is to let the light of two chunks flow into one another where
// they meet (LightEngine::light_chunk). Light only ever grows while a world is lit for the first time, towards one state in which
// no block can be brighter for its neighbours' sake: it does not matter where it begins, and in which order it goes.
//
// It is also made in another way than the engine does it, which follows the light from block to block: here a layer of a chunk
// is 256 bits, and all the blocks that have a level give the next one to all their neighbours at once.
#pragma once

#include "world/chunk.hpp"

namespace world {

// Sets Chunk::lit_alone, and the layers of chunk.sky and chunk.block it says (their arrays in `arena`): all those the chunk's
// own blocks need - or none, where the engine is to light the chunk itself. The chunk is derived (its sky sources are
// known), and has no light yet.
void light_alone(Chunk& c, const Layout& l, ChunkArena& arena);

}  // namespace world
