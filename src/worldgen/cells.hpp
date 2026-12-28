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
//   CellPlans    what is over the interpolated functions, as steps: a few operations a block. What each cell can come to is
//   worked
//                out from what the interpolated functions are at its corners, in bounds; a cell that can only be above nothing
//                or only below is done, and the others are gone through block by block.
//   CornerGrid   the interpolated functions at the corners of cells, for a square of chunks: each corner once, whichever
//                chunks and functions ask for it, and only if one does. What a function is made of is computed for a column of
//                corners at a time, of each branch the corners that take it.
//   ChunkCells   the steps, looked at over the cells of one chunk.
//
// Before any noise is asked, what a function can come to at a corner is known from what a noise can (`limits`): high over the
// ground the rest of it is far below nothing, and deep under the ground it goes the way of the caves, whatever the forty
// octaves of the terrain's own noise say there. Both are left out: they were half of all the noise there is in a chunk.
//
// Every number that is computed is computed by vanilla's operations in vanilla's order (those of sampleVolume), so what is
// decided from it is what vanilla decides, to the bit; what is left out is what vanilla computes and does not look at. That is
// sound because a function's values depend on the place and on nothing else (Bounds::steady): over a volume by the volume's way
// of computing, and what differs between volumes - an interpolated function steps up a column from where the volume begins in its
// cell - is the same for every volume that begins at a cell's floor, as a chunk's does.
//
// The cells are as small as the smallest that a function of the world is interpolated in; one that has larger ones, two of these
// wide or high, has corners of its own, and what fills a cell here is that part of what fills one of those. What structures add
// may lie within the cells of a function (terralith's ground): then its corners are not the square's but the chunk's, where there
// are any structures.
//
// **A data pack's functions may be of any make**, and whatever there is no way of its own for is sampled as vanilla does it: over
// the blocks of a cell that is looked at closely, or over the corners. What such a part can come to is known from its make alone
// (Bounds) - or not at all, where it may be no number or have no end: then nothing that hangs on it is left out.
#pragma once

#include <string_view>
#include <vector>

#include "worldgen/bounds.hpp"
#include "worldgen/density.hpp"

namespace worldgen {

// A step of what lies over the interpolated functions: an operation on others, each of which stands before it - or a leaf.
struct CellStep {
    enum class Leaf : u8 {
        kNone,
        kConstant,  // f0
        kHeight,    // a function of the height alone: CellPlans::heights, from `which` on
        kFlat,      // ...of x and z: CellPlans::layers[which]
        kInput,     // interpolated between corners, in the plan's cells or in larger ones: CellPlans::input[which]
        kBeard,     // what structures add (Beard): nothing where none reaches
        kSampled,   // whatever there is no way for by cells: CellPlans::sampled[which]
    };
    proto::gen::worldgen::Op op{};
    Leaf leaf = Leaf::kNone;
    // A part of it may be no number, or have no end: then what it can be in a cell is not worked out from that part, but is what
    // it can be anywhere.
    bool by_make = false;
    u8 count = 0;             // kIntervalSelect: CellPlans::choices[c .. c + count), each a step
    u16 a = 0, b = 0, c = 0;  // the steps it reads
    u16 node = 0;             // of the density program, whose operation it is
    u32 which = 0;
    float f0 = 0, f1 = 0, f2 = 0, f3 = 0;  // the node's
    float least = 0, most = 0;             // what it can be anywhere in the world
};

// What the terrain of a preset samples by cells: its final density, and that of its ore veins. Made with the world.
class CellPlans {
  public:
    // A column of cells is worked through in pieces of so many at the most, each with a grid of corners of its own.
    static constexpr i32 kSlab = 48;
    static constexpr u32 kMostSteps = 400;

    CellPlans(const proto::gen::worldgen::Preset& preset, const Noises& noises);

    bool whole = false;           // all of the below can be used
    std::string_view why;         // ...or what stands against it
    i32 cell_xz = 0, cell_y = 0;  // a cell's size: the smallest of the interpolated functions'
    float cell_xz_inv = 0, cell_y_inv = 0;
    i32 cells = 0;  // in a column of the preset's noise
    i32 slabs() const { return (cells + kSlab - 1) / kSlab; }

    std::vector<CellStep> steps;
    std::vector<u16> choices;
    std::vector<float> heights;    // of a function of the height: a value a height, then the least of each cell, then the most
    std::vector<u16> layers;       // functions of x and z, by blocks: nodes of the density program
    std::vector<u16> input, flat;  // the interpolated functions, and what they read that does not depend on the height: nodes
    std::vector<u16> bent_inputs;  // of `input`, those with what structures add in them: a chunk's own at every corner
    // Of `input`, how many of the plan's cells one of its own is wide and high: one, as a rule, or two.
    struct Size {
        u8 wide = 1, high = 1;
    };
    std::vector<Size> sizes;
    struct Sampled {
        u16 node;
        // How far apart the floors are that it may be sampled from: there is a function within it that is interpolated in cells
        // of another size, and steps up from where it begins. 1: from anywhere.
        i32 floors;
        // When so many cells of a piece of a chunk have asked for it by themselves it is sampled over all of the piece at once,
        // as vanilla samples it: about what those took.
        u32 enough;
    };
    std::vector<Sampled> sampled;

    u32 density = 0;  // the last step of each function that is asked for
    struct Vein {
        u32 density, richness;
    };
    std::vector<Vein> veins;  // of the preset's ore veins, in their order

    // What a node of the density program can be anywhere in the world.
    float least(u32 node) const { return least_[node]; }
    float most(u32 node) const { return most_[node]; }
    // Whether that can be worked out further, corner by corner: none of its parts may be no number or without an end.
    bool tame(u32 node) const { return tame_[node]; }
    bool noisy(u32 node) const { return noisy_[node]; }  // whether there is a noise in it, or it is sampled
    bool bent(u32 node) const { return bent_[node]; }    // whether structures have a say in it (Beard)
    // The place of a function of x and z in `flat`; where in `heights` a function of the height has its value for every corner
    // of a column; and the floors of one that is sampled at corners (as Sampled's).
    u32 flat_of(u32 node) const { return flat_of_[node]; }
    // (`high`: of cells so many of the plan's high.)
    const float* corner_heights(u32 node, u32 high) const { return &heights[height_of_[high - 1][node] - 1]; }
    i32 floors(u32 node) const { return floors_[node]; }
    // How many functions it takes to work one out, those it reads more than once counted as often; and how many are looked into
    // for an input, to find what it can be without asking a noise: some times as many as it is made of.
    u32 walk(u32 node) const { return walk_[node]; }
    u32 looks(u32 of_input) const { return looks_[of_input]; }
    // Whether CornerGrid has a way of its own for the operation of a node, or samples it.
    static bool at_corners(proto::gen::worldgen::Op op);

  private:
    static constexpr u16 kNone = 0xFFFF;

    void find_cells(u32 node, std::vector<bool>& seen);
    u32 enough_of(u32 node) const;
    u16 step_of(u32 node);
    u16 leaf(CellStep::Leaf leaf, u32 node, u32 which);
    void find_flats(u32 node, std::vector<bool>& seen, u32 high);
    u32 height_table(u32 node, i32 count, i32 apart);
    bool rests_on_floors(i32 floors) const;
    const Noises& noises_;
    i32 min_y_, height_;
    // Of every node of the density program.
    std::vector<float> least_, most_;
    std::vector<bool> tame_, noisy_, bent_;  // (bent: by what structures add)
    std::vector<u16> step_of_, flat_of_;
    std::vector<u32> height_of_[2];  // one more than where its table is, for cells of the plan's height and of twice that
    std::vector<i32> floors_;
    std::vector<u32> walk_, layers_;  // (layers: of noise, that it takes to know one at a corner; counted as `walk`)
    std::vector<u32> looks_;          // (by input)
};

// The corners of the cells of a square of chunks: of one piece of their columns.
class CornerGrid {
  public:
    static constexpr i32 kMostChunks = 4;                  // a side
    static constexpr i32 kMostSide = kMostChunks * 4 + 1;  // ...in columns of corners, of cells four blocks wide
    static constexpr i32 kMostAround = 5;                  // ...of one chunk

    // The chunks (chunk_x, chunk_z) .. `chunks` a side, nothing known of them: `cells` of a column from `min_y` up, where the
    // noise begins at `floor`. `sampler`: a context to sample in what there is no other way for; it stays with the grid.
    void begin(const CellPlans& plans, Sampler& sampler, i32 floor, i32 min_y, i32 cells, i32 chunk_x, i32 chunk_z, i32 chunks);

    // Another context to sample in from here on.
    void use(Sampler& sampler) { sampler_ = &sampler; }
    // A chunk of the square is made next, in a context of its own - which has the structures about it bound, if there are any
    // (`bent`). What they add at the corners is for this chunk alone, though its neighbours have the same corners.
    void begin_chunk(Sampler& sampler, i32 chunk_x, i32 chunk_z, bool bent);

    i32 min_y() const { return min_y_; }
    // Columns of corners around the plan's cells of a chunk, a side; and corners of such a column.
    i32 around() const { return around_; }
    i32 corners() const { return corners_; }
    // ...around an input's own cells.
    i32 around(u32 input) const { return (around_ - 1) / plans_->sizes[input].wide + 1; }
    i32 corners(u32 input) const { return (corners_ - 1) / plans_->sizes[input].high + 1; }
    // Have an input's corners there: `need`, by column of the chunk's corners (x + z * around(input)), a bit a corner from the
    // bottom.
    void want(u32 input, i32 chunk_x, i32 chunk_z, const u64* need);
    // What an input can come to at those corners, found without asking a noise: the least and the most, by column of the
    // chunk's corners as they are asked for, stride() from one column to the next.
    void limits(u32 input, i32 chunk_x, i32 chunk_z, const u64* need, float* least, float* most);
    u32 stride() const { return stride_; }
    // An input's column of corners, by its place among the chunk's.
    const float* column(u32 input, i32 chunk_x, i32 chunk_z, i32 x, i32 z) const {
        const i32 wide = plans_->sizes[input].wide;
        return &values_[input][usize{place(chunk_x, chunk_z, x * wide, z * wide)} * stride_];
    }

  private:
    struct Batch;
    void forget(u32 input);
    void forget_bent(i32 chunk_x, i32 chunk_z);
    Batch batch(u32 input, i32 chunk_x, i32 chunk_z, u32* places) const;
    void eval(u32 node, const u64* need, float* out, Batch& b);
    void limit(u32 node, const u64* need, float* least, float* most, Batch& b);
    void sample(u32 node, const u64* need, float* out, const Batch& b);
    // (Of a corner of the plan's cells: those of larger ones are some of them.)
    u32 place(i32 chunk_x, i32 chunk_z, i32 x, i32 z) const {
        const i32 cells = around_ - 1;
        return static_cast<u32>((chunk_x - chunk_x_) * cells + x + ((chunk_z - chunk_z_) * cells + z) * side_);
    }

    const CellPlans* plans_ = nullptr;
    Sampler* sampler_ = nullptr;
    i32 min_y_ = 0, from_ = 0, chunk_x_ = 0, chunk_z_ = 0;  // (from_: the corners of a column under it)
    i32 side_ = 0, around_ = 0, corners_ = 0;
    u32 stride_ = 0;
    // By input: the values (of the overworld's four a megabyte: 17 x 17 columns of 56), and which of each column are there.
    std::vector<std::vector<float>> values_;
    std::vector<std::vector<u64>> have_;
    std::vector<std::vector<float>> flat_;
    // What a function's own caches hold while an input is worked out (eval).
    std::vector<std::vector<float>> memory_;  // (by its number: as many as the preset has)
    std::vector<std::vector<u64>> remembered_;
    u32 looks_ = 0;  // how many more functions `limit` looks into for this input
    // Whether there are structures about the chunk that is being made: then its bent inputs' corners are of this chunk.
    bool bent_ = false;
    i32 bent_x_ = 0, bent_z_ = 0;
    Scratch scratch_;
};

// What structures add to the density of a chunk's blocks (Beard), for one piece of its columns: in which of its cells that can be
// anything, by column of cells a bit a cell; and there, by y << 8 | z << 4 | x of a block.
struct CellBeard {
    u64 reached[16] = {};
    i32 first = 0;                 // the lowest layer of cells that anything is added in...
    const float* added = nullptr;  // ...whose floor this begins at
};

// The plans looked at over one chunk, in one piece of its columns. It keeps its memory from one chunk to the next.
class ChunkCells {
  public:
    static constexpr i32 kMostColumns = 16;               // of cells, in a chunk
    static constexpr i32 kMostCells = Columns::kHeights;  // ...in a column
    static constexpr i32 kMostBlocks = 512;               // ...of blocks, in a cell

    struct Bounds {
        alignas(32) float least[kMostCells], most[kMostCells];
    };

    // The cells of a chunk of the grid's square, nothing known of them. `sampler`: as the grid's. `floor`: where the noise
    // begins, of all the pieces.
    void begin(const CellPlans& plans, CornerGrid& grid, Sampler& sampler, i32 floor, i32 chunk_x, i32 chunk_z,
               const CellBeard* beard = nullptr);

    i32 min_y() const { return grid_->min_y(); }
    i32 columns() const { return columns_; }  // of cells: x + z * across()
    i32 across() const { return across_; }    // ...along a side
    i32 cells() const { return cells_; }      // in a column
    i32 blocks() const { return blocks_; }    // in a cell: by (y * size_xz + z) * size_xz + x
    // What a step can come to in each cell that is wanted (a bit a cell, from the bottom, by column).
    void bounds(u32 step, const u64* need, Bounds* out);
    // The same for whoever wants no more of a cell than to hear that it is above nothing throughout - or below, from the cell
    // `below_from` up -: such a cell may be known by what its corners can be at all.
    void sides(u32 step, const u64* need, i32 below_from, Bounds* out);
    // By how much a cell has to lie above nothing, or below, for rounding to have no say in it.
    static constexpr float kPlain = 1e-5f;
    // The function at every block of a cell: there until another cell is asked for. (What a cell was found to be by bounds() or
    // sides() says which of its branches are gone; of one nobody asked about all are worked out.)
    const float* values(u32 step, i32 column, i32 cell) {
        const u32 mark = static_cast<u32>(column * kMostCells + cell) + 1;
        const Told& told = told_[step];
        return LIKELY(told.cell == mark && cell_of_[told.by] == mark) ? blocks_of_[told.by].v : work_out(step, column, cell);
    }

  private:
    using Step = CellStep;
    struct alignas(32) Block {
        float v[kMostBlocks];
    };
    struct Cells {
        u64 of[kMostColumns];  // by column of cells: a bit a cell
    };
    struct Layer {
        bool known = false;
        float v[256];                                   // by z << 4 | x
        float least[kMostColumns], most[kMostColumns];  // of the blocks over a column of cells
    };
    struct Whole {
        u32 asked = 0;  // in how many cells it was sampled by itself
        std::vector<float> values;
        bool known = false;
    };
    void forget();
    void bound(u32 step, const u64* need);
    void bound_input(u32 input, const u64* missing, const u64* kept, Bounds* out);
    void corners_of(u32 input, const u64* cells, u64* corners) const;
    const Layer& layer(u32 which);
    // What structures add to a cell, from its first block on, by y << 8 | z << 4 | x. Null: nothing.
    const float* added_to(i32 column, i32 cell) const {
        if (!beard_ || !(beard_->reached[column] >> cell & 1)) return nullptr;
        const i32 xz = plans_->cell_xz, y = (cell - beard_->first) * plans_->cell_y;
        return beard_->added + (static_cast<usize>(y) << 8 | static_cast<usize>(column / across_ * xz) << 4 |
                                static_cast<usize>(column % across_ * xz));
    }
    const float* work_out(u32 step, i32 column, i32 cell);
    void select(const Step& s, i32 column, i32 cell, float* out);
    void sample(const Step& s, i32 column, i32 cell, float* out);
    void interpolate(u32 input, i32 column, i32 cell, float* out) const;

    const CellPlans* plans_ = nullptr;
    CornerGrid* grid_ = nullptr;
    Sampler* sampler_ = nullptr;
    const CellBeard* beard_ = nullptr;
    i32 floor_ = 0, chunk_x_ = 0, chunk_z_ = 0;
    i32 across_ = 0, columns_ = 0, cells_ = 0, blocks_ = 0;
    bool by_limits_ = false;  // bound() goes by what the corners can be, not by what they are
    // By step: what is known of it, in which cells - and, of a step with more than one branch, in which the second and the third
    // have a say.
    std::vector<Bounds> bounds_;  // kMostColumns of each
    std::vector<Cells> known_, second_, third_;
    std::vector<Block> blocks_of_;
    std::vector<u32> cell_of_;  // the cell whose blocks those are; 0: none's
    // Of which cell a step was asked last, and in which step's blocks its answer lies: a choice has none of its own where one of
    // its branches is the answer throughout.
    struct Told {
        u32 cell = 0, by = 0;
    };
    std::vector<Told> told_;
    std::vector<Layer> layers_;
    std::vector<Whole> wholes_;
};

}  // namespace worldgen
