// SPDX-License-Identifier: GPL-3.0-or-later
// Where a structure says itself what spawns in it (Structure.spawnOverrides: nothing at all in a trial chamber, its own
// monsters in a fortress), and where an advancement is for being in one (a stronghold, an end city): the boxes of those
// structures, cut to a chunk, for the chunk to keep (world::StructureBox).
// Vanilla asks the starts a chunk refers to, which its chunks keep for good; here they are gone once the chunks about them are
// made, and whoever spawns mobs in a chunk (server/mobs/spawning.cpp), or asks whether a player is in a piece
// (server/records/criteria.cpp), asks that chunk alone.
#pragma once

#include <span>
#include <vector>

#include "world/gen_chunk.hpp"
#include "worldgen/starts.hpp"

namespace worldgen {

// Whether boxes of the structure are kept: it has lists of its own, or an advancement asks for it (kSpawnBoxes:
// gen_structures.py) - or a variant of an animal, of a data pack's (StructureCheck).
bool keeps_spawn_boxes(u32 structure);
// The last of them, a bit a structure: null, as long as there is no such pack. Read once, before the world is opened
// (server/packs/read/variants.cpp). A chunk that was made before has the boxes it has.
extern constinit const std::vector<u64>* structures_asked;
bool says_what_spawns(u32 structure);  // ...the first: those that were kept before there were others

// StructureStart.getBoundingBox, of a start that has these pieces - one at the least.
Box box_around(u32 structure, std::span<const Box> pieces);

// What a chunk keeps of one start, added to what it has: the boxes of its pieces, or the one around them all, or both, as
// is asked for. What one box holds and another of its kind holds too is kept once. (The starts come in the order of their
// structures: References has them so, and whoever asks a chunk goes by the first that has an answer.)
void add_spawn_boxes(u32 structure, std::span<const Box> pieces, const Box& whole, i32 cx, i32 cz,
                     std::vector<world::StructureBox>& out);

// ...of all the starts a chunk refers to, into `out`. `notes`: the chunk's once it is decorated - a hut, a pyramid, an igloo
// stand where they found their ground, and their boxes with them (standing). `made`: it has just been decorated; else it was
// there, and they say what could be found out of it.
void spawn_boxes(const References& starts, std::span<const world::GenNote> notes, i32 cx, i32 cz,
                 std::vector<world::StructureBox>& out, bool made = true);

// The height of the box of a hut that stands in the chunk, by what is left of its floor: what its note said when the chunk
// was made. kNoFloor: there is none any more. `box`: as the hut started.
inline constexpr i32 kNoFloor = INT32_MIN;
i32 hut_height(const world::Chunk& c, i32 min_y, const Box& box);

}  // namespace worldgen
