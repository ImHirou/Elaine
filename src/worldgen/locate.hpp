// SPDX-License-Identifier: GPL-3.0-or-later
// Where the nearest of some structures is: ChunkGenerator.findNearestMapStructure of the 26.3 jar,
// which is what `/locate structure` asks.
//
// The answer is a function of the seed and the place asked from. Vanilla finds it on the server's
// own thread, and the server stands still meanwhile - for seconds, where the structure is rare.
// Here a search is a record that is taken a step at a time (OverworldGenerator::locate), each step
// a task of its own on a worker: the rings of the strongholds, then one square ring of the spread
// sets a step, as vanilla goes through them.
//
// What vanilla asks first of a chunk that may hold a start - StructureCheck: whether it has the
// chunk's starts at hand, then whether the structure could start there at all - are shortcuts to
// the start the chunk gets when it is made. A world of this generator has in a chunk what the seed
// puts there, so here the chunk's starts are made and looked at, and nothing else is asked.
#pragma once

#include <limits>
#include <vector>

#include "base/types.hpp"

namespace worldgen {

struct Search {
    // What is asked: the structures, in the order of the set they were named by (a tag's order: of
    // two that are equally near the first stays), and the block asked from.
    std::vector<u16> wanted;
    i32 x = 0, y = 0, z = 0;

    // The answer, once `done`: the block vanilla names for the start's chunk
    // (StructurePlacement.getLocatePos) and which structure it is.
    bool done = false, found = false;
    i32 at[3] = {0, 0, 0};
    u16 structure = 0;

    // ---- the search's own
    static constexpr i32 kMaxRadius = 100;  // LocateCommand.MAX_STRUCTURE_SEARCH_RADIUS, in squares of a set
    struct Scan {
        u16 set;
        u64 structures;  // the wanted ones the set has
    };
    std::vector<Scan> spread;  // the sets that are spread, in the order the wanted structures named them
    i32 radius = -1;           // the ring that is next; -1: not begun
    double distance = std::numeric_limits<double>::max();  // of the nearest so far, squared
};

}  // namespace worldgen
