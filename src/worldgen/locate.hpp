// SPDX-License-Identifier: GPL-3.0-or-later
// Where the nearest of some structures is: ChunkGenerator.findNearestMapStructure of the 26.3 jar,
// which is what `/locate structure` asks.
//
// The answer is a function of the seed and the place asked from. Vanilla finds it on the server's
// own thread, and the server stands still meanwhile - for seconds, where the structure is rare.
// Here a search is a record that is taken a step at a time (NoiseGenerator::locate), each step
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

    // ---- what a map's search asks besides (ExplorationMapFunction; `/locate` asks none of it)
    // "maxSearchRadius", in squares of a set.
    i32 max_radius = kMaxRadius;
    // A start that is a map's is nobody else's (StructureStart.canBeReferenced: one reference). With
    // `skip_known` - "createReference" - the starts in `known` are passed over (StructureCheck: a
    // start that is referenced is not there), and the start the search begins inside of, if it is
    // one of the wanted, is found first and is `here` (ExplorationMapFunction.claimStructureAt): it
    // is not the answer either. `known` is the world's list as it was when the search began.
    struct Claim {
        u16 structure;
        i32 cx, cz;
        bool operator==(const Claim&) const = default;
    };
    bool skip_known = false;
    std::vector<Claim> known;
    // With `zoom` set (0..4): what the map of the place shows before anybody was there - for each of
    // its 128 x 128 points whether the biome is one maps draw as water (MapItem.renderBiomePreviewMap) -
    // made once the place is found: `watery`, a byte a point, row by row.
    i32 zoom = -1;

    // The answer, once `done`: the block vanilla names for the start's chunk
    // (StructurePlacement.getLocatePos) and which structure it is.
    bool done = false, found = false;
    i32 at[3] = {0, 0, 0};
    u16 structure = 0;
    Claim start{};        // the start that was found
    bool inside = false;  // ...and with `skip_known`, whether the search began inside one, and which
    Claim here{};
    std::vector<u8> watery;

    // ---- the search's own
    static constexpr i32 kMaxRadius = 100;  // LocateCommand.MAX_STRUCTURE_SEARCH_RADIUS, in squares of a set
    struct Scan {
        u16 set;
        u64 structures;  // the wanted ones the set has
    };
    std::vector<Scan> spread;  // the sets that are spread, in the order the wanted structures named them
    i32 radius = -1;           // the ring that is next; -1: not begun (-2: only the map's points are left)
    double distance = std::numeric_limits<double>::max();  // of the nearest so far, squared
};

// The starts of the set that stands in rings about the middle of the world (ConcentricRingsStructurePlacement: the
// strongholds), of `wanted`: for who asks for the nearest of them again and again and is to be answered at once - an eye of
// ender, whose thrower vanilla answers in the tick of the throw. All of its places are found once, a place a step
// (NoiseGenerator::find_ring), each step by any worker, and never change afterwards; `nearest` then says of any block what a
// Search for the same structures would.
struct RingStarts {
    std::vector<u16> wanted;
    struct Place {
        i32 cx, cz;
        bool starts;  // one of the wanted starts in that chunk
    };
    std::vector<Place> places;  // in the order of the rings, as many as are found
    i32 offset[3] = {0, 0, 0};  // the placement's locate_offset
    bool done = false;

    // ChunkGenerator.getNearestGeneratedStructure over the rings: in their order, each place that is nearer - by the middle of
    // its chunk, at y 32 - than the last that had a start; the last that had one, as the block vanilla names for it
    // (StructurePlacement.getLocatePos). False: there is none.
    bool nearest(i32 x, i32 y, i32 z, i32 at[3]) const {
        const Place* found = nullptr;
        double closest = std::numeric_limits<double>::max();
        for (const Place& p : places) {
            const double dx = static_cast<double>(p.cx * 16 + 8) - x, dy = 32.0 - y, dz = static_cast<double>(p.cz * 16 + 8) - z;
            const double distance = dx * dx + dy * dy + dz * dz;
            if ((found && distance >= closest) || !p.starts) continue;
            found = &p;
            closest = distance;
        }
        if (!found) return false;
        at[0] = found->cx * 16 + offset[0], at[1] = offset[1], at[2] = found->cz * 16 + offset[2];
        return true;
    }
};

// MapItemSavedData.createFresh: where the middle of a map of `scale` (0..4) lies that shows the
// block (x, z) - maps of a scale cover the world side by side, never overlapping.
inline i32 map_center(i32 at, i32 scale) {
    const i32 size = 128 * (1 << scale);
    // "Mth.floor((origin + 64.0) / (double)size)", of a whole number
    const i32 shifted = at + 64, area = shifted >= 0 ? shifted / size : -((-shifted + size - 1) / size);
    return area * size + size / 2 - 64;
}

}  // namespace worldgen
