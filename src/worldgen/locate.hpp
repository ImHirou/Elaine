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

#include <algorithm>
#include <limits>
#include <vector>

#include "base/bits.hpp"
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
        base::Bits structures;  // the wanted ones the set has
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
        bool starts;                // one of the wanted starts in that chunk
        u32 set = 0;                // of those in rings
        i32 offset[3] = {0, 0, 0};  // the placement's locate_offset
    };
    std::vector<Place> places;  // in the order of the rings, as many as are found
    bool done = false;

    // ChunkGenerator.getNearestGeneratedStructure over the rings: in their order, each place that is nearer - by the middle of
    // its chunk, at y 32 - than the last that had a start; the last that had one, as the block vanilla names for it
    // (StructurePlacement.getLocatePos). Of several sets, each asked so by itself, the one whose block is nearest. False: there
    // is none.
    bool nearest(i32 x, i32 y, i32 z, i32 at[3]) const {
        const auto squared = [&](double px, double py, double pz) {
            const double dx = px - x, dy = py - y, dz = pz - z;
            return dx * dx + dy * dy + dz * dz;
        };
        double nearest_block = std::numeric_limits<double>::max();
        bool any = false;
        for (usize i = 0; i < places.size();) {
            const Place* found = nullptr;
            double closest = std::numeric_limits<double>::max();
            for (const u32 set = places[i].set; i < places.size() && places[i].set == set; ++i) {
                const Place& p = places[i];
                const double distance = squared(p.cx * 16 + 8, 32.0, p.cz * 16 + 8);
                if ((found && distance >= closest) || !p.starts) continue;
                found = &p;
                closest = distance;
            }
            if (!found) continue;
            const i32 block[3] = {found->cx * 16 + found->offset[0], found->offset[1], found->cz * 16 + found->offset[2]};
            const double distance = squared(block[0], block[1], block[2]);
            if (any && distance >= nearest_block) continue;
            std::copy_n(block, 3, at);
            nearest_block = distance;
            any = true;
        }
        return any;
    }
};

// ---------------------------------------------------------------------------- biomes

// BlockPos.spiralAround(ZERO, radius, EAST, SOUTH): the middle, a step to the east, one to the south, two to the west, two to the
// north, three to the east... - out to `radius` each way. (Its iterator, step for step: "legs = 4 * radius".)
struct Spiral {
    i32 legs = 0, leg = -1, leg_size = 0, leg_index = 0;
    i32 x = 0, z = 1;  // "center.mutable().move(secondDirection)"

    explicit Spiral(i32 radius) : legs(4 * radius) {}
    bool next() {
        static constexpr i32 kStep[4][2] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}};
        const i32* step = kStep[(leg + 4) % 4];
        x += step[0], z += step[1];
        if (leg_index >= leg_size) {
            if (leg >= legs) return false;
            ++leg;
            leg_index = 0;
            leg_size = leg / 2 + 1;
        }
        ++leg_index;
        return true;
    }
};

// Mth.outFromOrigin: `origin` - brought between the two -, then a step up and a step down from it, two up and two down..., for as
// long as one of the two is still between `low` and `high`. `each(y)`: false: no more.
template <class F>
void out_from_origin(i32 origin, i32 low, i32 high, i32 step, F&& each) {
    const i32 middle = std::min(std::max(origin, low), high);
    if (!each(middle)) return;
    for (i32 far = step; middle - far >= low || middle + far <= high; far += step) {
        if (middle + far <= high && !each(middle + far)) return;
        if (middle - far >= low && !each(middle - far)) return;
    }
}

// BiomeSource.findClosestBiome3d, which is what `/locate biome` asks: a column after the other in a spiral about the place it is
// asked from, 32 blocks apart, and of each a cell every 64 blocks of its height - the first that has one of the wanted biomes.
// Taken a step at a time, as a Search is (NoiseGenerator::locate_biome): so many columns, each step by any worker.
struct BiomeSearch {
    static constexpr i32 kRadius = 6400, kAcross = 32,
                         kUp = 64;  // LocateCommand.MAX_BIOME_SEARCH_RADIUS, BIOME_SAMPLE_RESOLUTION_*
    static constexpr u32 kColumnsAStep = 256;

    base::Bits wanted;
    i32 x = 0, y = 0, z = 0;
    // The answer, once `done`: the block, and which of them.
    bool done = false, found = false;
    i32 at[3] = {0, 0, 0};
    u16 biome = 0;
    // The search's own: where it is, and the leaf of the climate's tree the search before ended at (climate.hpp).
    Spiral spiral{kRadius / kAcross};
    i32 last = -1;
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
