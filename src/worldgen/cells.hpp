// SPDX-License-Identifier: GPL-3.0-or-later
// A density function over a chunk, worked out only where something hangs on it.
//
// Vanilla fills a chunk by sampling its final density for all of its 98 304 blocks at once, function by function
// (worldgen::Sampler::volume, which does the same): every noise at every corner of every cell, both branches of every choice,
// then every interpolated function for every block, then the short expression over those. Nearly all of it is thrown away. Of a
// block only one thing is asked, whether the density is above nothing - and of a block that is open deep enough for the
// aquifers, how far below. Most cells are stone or air throughout, which their corners say; and at a corner most noises stand
// behind a choice that went the other way.
//
// So a function is taken apart where it is interpolated (InterpolatedFunction):
//
//   CellPlan     what is over the interpolated functions: a few operations a block. What each cell can come to is worked
//                out from what the interpolated functions are at its corners, in bounds; a cell that can only be above nothing
//                or only below is done, and the others are gone through block by block.
//   CornerGrid   the interpolated functions at the corners of cells, for a square of chunks: each corner once, whichever
//                chunks and functions ask for it, and only if one does. What a function is made of is computed for a column of
//                corners at a time, of each branch the corners that take it.
//
// Before any noise is asked, what a function can come to at a corner is known from what a noise can (`limits`): high over the
// ground the rest of it is far below nothing, and deep under the ground it goes the way of the caves, whatever the forty
// octaves of the terrain's own noise say there. Both are left out: they were half of all the noise there is in a chunk.
//
// Every number that is computed is computed by vanilla's operations in vanilla's order (those of sampleVolume), so what is
// decided from it is what vanilla decides, to the bit; what is left out is what vanilla computes and does not look at. That is
// sound because a function's values depend on the place and on nothing else: over a volume by the volume's way of computing, and
// what differs between volumes - an interpolated function steps up a column from where the volume begins in its cell - is
// the same for every volume that begins at a cell's floor, as a chunk's does.
#pragma once

#include <memory>
#include <vector>

#include "worldgen/density.hpp"

namespace worldgen {

// The part of a function that lies over its interpolated ones, as steps, each after the ones it reads. Made with the world.
struct CellPlan {
    static constexpr u32 kMostSteps = 24;
    struct Step {
        proto::gen::worldgen::Op op;
        u8 a = 0, b = 0, c = 0;  // the steps it reads
        u8 input = 0;            // kInterpolated: which of the grid's
        u16 table = 0;           // kGradient: here, any function of the height alone - its values, from tables[table] on
        float f0 = 0, f1 = 0, f2 = 0, f3 = 0;
    };
    std::vector<Step> steps;    // the last is the function
    std::vector<float> tables;  // a value a height of the world's noise
    bool whole = false;         // every step is one there is a way for; else the function is Sampler's
};

// What the terrain of a preset samples by cells: its final density, and the ore veins'.
struct CellPlans {
    static constexpr u32 kMostInputs = 8, kMostFlats = 8, kVeins = 2;

    CellPlans(const proto::gen::worldgen::Preset& preset, const Noises& noises);

    bool whole = false;           // all of the below can be used
    i32 cell_xz = 0, cell_y = 0;  // a cell's size: the same for every interpolated function of a preset
    float cell_xz_inv = 0, cell_y_inv = 0;
    u32 inputs = 0, flats = 0;
    u16 input[kMostInputs] = {};  // the interpolated functions: nodes of the density program
    u16 flat[kMostFlats] = {};    // ...and what they read that does not depend on the height
    bool veins = false;           // it has the two of these at the end
    CellPlan density;             // the final density less the beard, which is added to it
    CellPlan vein[kVeins], richness[kVeins];

    // The most a noise comes to, to either side of nothing. And of a node of the inputs: whether there is a noise in it, and
    // what it can be anywhere in the world.
    float noise_most(u32 noise) const {
        return noise_most_[noise < proto::gen::worldgen::kBlendedNoise ? noise + 3 : noise - proto::gen::worldgen::kBlendedNoise];
    }
    bool noisy(u32 node) const { return noisy_[node]; }
    float least(u32 node) const { return least_[node]; }
    float most(u32 node) const { return most_[node]; }

  private:
    bool plan(CellPlan& out, u32 node);
    bool add(CellPlan& out, u32 node, u8& step);
    bool find_flats(u32 node);
    bool find_noises(u32 node);
    const Noises& noises_;
    i32 min_y_, height_;
    std::vector<float> noise_most_;  // the three of old_blended_noise, and behind them the registry's
    std::vector<float> least_, most_;
    std::vector<bool> noisy_;
};

// The corners of the cells of a square of chunks.
class CornerGrid {
  public:
    static constexpr i32 kMostChunks = 4;                  // a side
    static constexpr i32 kMostSide = kMostChunks * 4 + 1;  // ...in columns of corners, of cells four blocks wide
    static constexpr i32 kMostAround = 5;                  // ...of one chunk

    // The chunks (chunk_x, chunk_z) .. `chunks` a side, nothing known of them. `flat`: a context to sample the functions of x
    // and z in, begun anew.
    void begin(const CellPlans& plans, const Noises& noises, Sampler& flat, i32 min_y, i32 height, i32 chunk_x, i32 chunk_z,
               i32 chunks);

    // Columns of corners around the cells of a chunk, a side.
    i32 around() const { return around_; }
    i32 corners() const { return corners_; }  // of a column
    // Have an input's corners there: `need`, by column of the chunk's corners (x + z * around()), a bit a corner from the bottom.
    void want(u32 input, i32 chunk_x, i32 chunk_z, const u64* need);
    // What an input can come to at those corners, found without asking a noise: the least and the most, by column of the
    // chunk's corners as they are asked for, limits_stride() from one column to the next.
    void limits(u32 input, i32 chunk_x, i32 chunk_z, const u64* need, float* least, float* most);
    u32 limits_stride() const { return stride_; }
    // An input's column of corners, by its place among the chunk's.
    const float* column(u32 input, i32 chunk_x, i32 chunk_z, i32 x, i32 z) const {
        return &values_[input][usize{place(chunk_x, chunk_z, x, z)} * stride_];
    }

  private:
    struct Batch;
    Batch batch(i32 chunk_x, i32 chunk_z, u32* places) const;
    void eval(u32 node, const u64* need, float* out, Batch& b);
    void limit(u32 node, const u64* need, float* least, float* most, Batch& b);
    u32 place(i32 chunk_x, i32 chunk_z, i32 x, i32 z) const {
        const i32 cells = around_ - 1;
        return static_cast<u32>((chunk_x - chunk_x_) * cells + x + ((chunk_z - chunk_z_) * cells + z) * side_);
    }

    const CellPlans* plans_ = nullptr;
    const Noises* noises_ = nullptr;
    i32 min_y_ = 0, chunk_x_ = 0, chunk_z_ = 0;
    i32 side_ = 0, around_ = 0, corners_ = 0;
    u32 stride_ = 0;
    // By input: the values (a megabyte at the most: 8 inputs of 17 x 17 columns of 56), and which of each column are there.
    std::vector<float> values_[CellPlans::kMostInputs];
    std::vector<u64> have_[CellPlans::kMostInputs];
    std::vector<float> flat_[CellPlans::kMostFlats];
    // What a function's own caches hold while an input is worked out (eval).
    std::vector<float> memory_[proto::gen::worldgen::kCacheCells];
    std::vector<u64> remembered_[proto::gen::worldgen::kCacheCells];
    Scratch scratch_;
};

// A plan looked at over one chunk.
class ChunkCells {
  public:
    static constexpr i32 kMostColumns = 16;               // of cells, in a chunk
    static constexpr i32 kMostCells = Columns::kHeights;  // ...in a column
    static constexpr i32 kMostBlocks = 256;               // ...of blocks, in a cell

    struct Bounds {
        alignas(32) float least[kMostCells], most[kMostCells];
    };

    ChunkCells(const CellPlans& plans, CornerGrid& grid, i32 chunk_x, i32 chunk_z);

    i32 columns() const { return columns_; }  // of cells: x + z * across()
    i32 across() const { return across_; }    // ...along a side
    i32 cells() const { return cells_; }      // in a column
    i32 blocks() const { return blocks_; }    // in a cell: by (y * size_xz + z) * size_xz + x
    // What the function can come to in each cell that is wanted (a bit a cell, from the bottom, by column).
    void bounds(const CellPlan& plan, const u64* need, Bounds* out);
    // The same for whoever wants no more of a cell than to hear that it is above nothing throughout - or below, from the cell
    // `below_from` up -: such a cell may be known by what its corners can be at all. What `exact` has a bit for is not.
    void sides(const CellPlan& plan, const u64* need, const u64* exact, i32 below_from, Bounds* out);
    // By how much a cell has to lie above nothing, or below, for rounding to have no say in it.
    static constexpr float kPlain = 1e-5f;
    // The function at every block of a cell that bounds() was asked about, or that sides() could not tell the side of.
    void values(const CellPlan& plan, i32 column, i32 cell, float* out) const;

  private:
    // Of a step with more than one branch: the cells in which the second and the third have a say.
    struct Branches {
        u64 second[kMostColumns], third[kMostColumns];
    };
    void bound(const CellPlan& plan, u32 step, const u64* need, Bounds* out);
    void value(const CellPlan& plan, u32 step, i32 column, i32 cell, float* out) const;
    void interpolate(u32 input, i32 column, i32 cell, float* out) const;

    const CellPlans& plans_;
    CornerGrid& grid_;
    i32 chunk_x_, chunk_z_;
    i32 across_, columns_, cells_, blocks_;
    bool by_limits_ = false;  // bound() goes by what the corners can be, not by what they are
    Branches branches_[CellPlan::kMostSteps];
};

}  // namespace worldgen
