// SPDX-License-Identifier: GPL-3.0-or-later
// What fills the places the terrain leaves open: net.minecraft.world.level.levelgen.Aquifer
// (Aquifer.NoiseBasedAquifer) of the 26.3 jar.
//
// The world is cut into cells of 16 x 12 x 16 blocks, each with one point somewhere in it (drawn
// from the cell's position) and a fluid level of its own: the sea's near the surface, a local
// one - or none - further down, lava in places. A block that the density leaves open takes the
// fluid of the nearest point; between two points whose levels differ the aquifer may make a
// wall instead, of the terrain's own block. Where water borders something it would flow into,
// the block is marked, and the game lets it flow once (Aquifer.shouldScheduleFluidUpdate).
//
// Everything an aquifer asks the density functions goes through the chunk's own context in vanilla, whose caches answer by what
// they were asked before. Of what the jar's functions say nothing depends on that, and what depends on nothing is found out once
// for many chunks (AquiferCells), or not at all where its outcome is known (Aquifer::looked_at). A data pack's functions may be
// of another kind: a world of those is made the plain way (NoiseWorld::quick), a chunk by itself and every question where vanilla
// has it.
#pragma once

#include <vector>

#include "worldgen/density.hpp"

namespace worldgen {

class NoiseWorld;

// Aquifer.FluidStatus: a fluid up to (not including) a level. `fluid` is a block state.
struct FluidStatus {
    i32 level;
    u16 fluid;
    bool operator==(const FluidStatus&) const = default;
    constexpr u16 at(i32 y) const { return y < level ? fluid : 0; }  // (0: air)
};

// What the aquifers of a square of chunks go by: each cell's point and the fluid it holds, and how high the surface is
// around them. All of it is a function of the seed and the place - whichever chunk asks, and when -, so what one chunk has
// found out its neighbour is told: a chunk that stands alone looks at nine columns of cells and at the surface of some
// thousand places, and shares most of both with the chunks beside it.
//
// (Vanilla has it all once a chunk. The functions of the surface are the same numbers sampled at a point or over a volume -
// their noises lie on scales that are powers of two, and a dot product of three parts of which one is nothing is the same in
// either order -, so what a chunk's caches hold when it asks says nothing about the answer.)
class AquiferCells {
  public:
    // Those of the blocks of `volume`, nothing known of them. (Of a world that is made the plain way: a chunk's, for that chunk
    // alone - or a column's.)
    void begin(const NoiseWorld& world, const Volume& volume);

  private:
    friend class Aquifer;
    struct Cell {
        i32 x, y, z;         // its point, once `placed`
        FluidStatus status;  // what it holds, once `filled`
        bool placed, filled;
    };
    // The twelve points around a block - two cells along x and z, three along y -, which are the same for all the blocks of a
    // cell's size; from the corner of the first of them, in the order vanilla looks at them.
    struct Around {
        static constexpr u32 kPoints = 12;
        static constexpr u32 kAsks = 8;
        i32 gx, gy, gz;  // the cell the block's own corner lies in
        bool known;
        // Of what they hold, once so many blocks have asked for them that it pays to look at all twelve (Aquifer::looked_at):
        bool one;       // it is the same
        i32 dry_above;  // from here up it is nothing, and no wall stands between them
        u32 asked;
        u32 cell[kPoints];
        alignas(32) i16 x[16], y[16], z[16];
    };

    u32 index(i32 gx, i32 gy, i32 gz) const {
        return static_cast<u32>(((gy - min_gy_) * size_gz_ + (gz - min_gz_)) * size_gx_ + (gx - min_gx_));
    }

    i32 min_gx_ = 0, min_gy_ = 0, min_gz_ = 0, size_gx_ = 0, size_gy_ = 0, size_gz_ = 0;
    // Surface levels by quart column: all an aquifer can ask for lie within three chunks of its cells. Found sixteen columns
    // at a time, a chunk's - or one by one, the plain way.
    i32 surface_cx_ = 0, surface_cz_ = 0, surface_w_ = 0, surface_h_ = 0;  // in chunks
    std::vector<Cell> cells_;
    std::vector<i32> surface_;        // sixteen a chunk, by x + z * 4
    std::vector<u16> surface_known_;  // of a chunk, a bit a column
    Around around_[16];               // the last looked at, by where they are
};

class Aquifer {
  public:
    static constexpr u32 kSolid = 0xFFFFFFFFu;  // computeSubstance's null: not a fluid's place - the terrain's block

    // The quart columns over which an aquifer of these blocks asks for the level of the surface as it is made, all at once.
    static Volume around(const Volume& volume);

    // `volume`: the blocks this aquifer will be asked about (a chunk's), of those `cells` was begun for. In a world whose
    // settings have aquifers (the overworld) the constructor asks for the surface level around the volume. In one that has
    // none (Aquifer.createDisabled: the nether, the end) an open place holds what the sea is at its height, and nothing is
    // asked. `sampler`: any context of the world.
    Aquifer(Sampler& sampler, const NoiseWorld& world, const Volume& volume, AquiferCells& cells);

    // Aquifer.computeSubstance: the block state of an open place - or kSolid.
    u32 compute_substance(i32 x, i32 y, i32 z, double density);
    // ...and whether what it just answered should be let flow.
    bool should_schedule_fluid_update() const { return should_schedule_; }
    // What every open place of a row of a chunk's blocks holds, `count` of them from (x, y, z) on along x, if that is one
    // thing whatever their densities are, and none of it flows. kMixed: it is to be asked block by block.
    static constexpr u32 kMixed = 0xFFFFFFFEu;
    u32 open_row(i32 x, i32 y, i32 z, i32 count);
    // From which height up an open place holds nothing and lets nothing flow - of the places over and under (x, y, z) down to
    // cell_floor(y), which have the same points around. INT32_MAX: they are to be asked block by block.
    i32 air_from(i32 x, i32 y, i32 z);
    static i32 cell_floor(i32 y);
    // Over this height an open place holds open_above() and nothing flows, whatever its density is.
    i32 skips_above() const { return skip_above_y_; }
    // ...the height that vanilla has for that, which may be some blocks higher.
    i32 vanilla_skips_above() const { return vanilla_skips_above_; }
    u16 open_above(i32 y) const { return global_fluid(y).at(y); }

  private:
    using Cell = AquiferCells::Cell;
    using Around = AquiferCells::Around;

    static constexpr i32 kLavaLevel = -54;  // (which may be over the sea)
    FluidStatus global_fluid(i32 y) const {
        return y < lava_below_ ? FluidStatus{kLavaLevel, lava_} : FluidStatus{sea_level_, sea_};
    }
    i32 surface_level(i32 x, i32 z);
    void find_surface(i32 cx, i32 cz);
    i32 max_surface_level(const Volume& v);
    Around& around(i32 gx, i32 gy, i32 gz);
    bool looked_at(Around& a, u32 asks);
    Cell& placed(u32 index, i32 gx, i32 gy, i32 gz);
    const FluidStatus& status(u32 index);
    FluidStatus compute_fluid(i32 x, i32 y, i32 z);
    i32 compute_surface_level(i32 x, i32 y, i32 z, const FluidStatus& global, i32 lowest_surface, bool center_under_global);
    i32 randomized_surface_level(i32 x, i32 y, i32 z, i32 lowest_surface);
    u16 compute_fluid_type(i32 x, i32 y, i32 z, const FluidStatus& global, i32 level);
    double calculate_pressure(i32 x, i32 y, i32 z, double& barrier_noise, const FluidStatus& a, const FluidStatus& b);
    // Which block a fluid is of: a data pack's sea may be of lava, of ice, or of nothing. (An aquifer knows of two states: the
    // sea's, and lava's own.)
    bool is_water(u16 fluid) const { return sea_is_water_ && fluid == sea_; }
    bool is_lava(u16 fluid) const { return fluid == lava_ || (sea_is_lava_ && fluid == sea_); }

    Sampler& sampler_;
    AquiferCells& cells_;
    const proto::gen::worldgen::Aquifers& of_;  // the functions it asks: the preset's
    const WorldPositional& random_;
    i32 sea_level_, lava_below_, lava_top_;
    u16 sea_, lava_;
    bool sea_is_water_, sea_is_lava_;
    bool plain_;  // the world's functions are to be asked as vanilla asks them
    bool should_schedule_ = false;
    i32 skip_above_y_ = 0, vanilla_skips_above_ = 0;
};

}  // namespace worldgen
