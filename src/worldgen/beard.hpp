// SPDX-License-Identifier: GPL-3.0-or-later
// The ground giving way to a structure: vanilla's Beardifier.
//
// A chunk's terrain is its density, and where a structure stands that asks for it - a village, an
// outpost, a city of the deep dark, a stronghold - a density of the structure's own is added to
// the final one: ground under a house and air over its floor (a "beard"), stone around what is
// buried, a shell around what is enclosed. It is the last thing added (the node of the density
// program that is bound to "minecraft:beardifier"), a sum of floats over the pieces and then over
// the joints between a jigsaw's pieces, in the order they come - which is the order the result's
// bits depend on.
//
// As every sampler it is asked in two ways, a value at a block and a volume, and they are two
// methods here too: a value is nothing outside the box the structures reach, a volume is computed
// for every one of its points within the range of indices that box covers - which, where the
// volume's points lie several blocks apart, begins before the box does.
#pragma once

#include <vector>

#include "worldgen/box.hpp"
#include "worldgen/noise.hpp"

namespace worldgen {

class Beard {
  public:
    enum Adjustment : u8 { kNone, kBury, kBeardThin, kBeardBox, kEncapsulate };  // TerrainAdjustment, in its order
    // Beardifier.Rigid: a piece's box, how the terrain takes to it, and how far over the box's
    // floor its ground is (a jigsaw piece's groundLevelDelta; of any other piece, nothing).
    struct Rigid {
        Box box;
        Adjustment adjustment;
        i32 ground_delta;
    };
    // A JigsawJunction: where two pieces of a jigsaw meet, at the height of the ground there.
    struct Junction {
        i32 x, ground_y, z;
    };

    void clear() {
        rigids_.clear();
        junctions_.clear();
        any_ = false;
    }
    void add(const Box& box, Adjustment adjustment, i32 ground_delta);
    void add_junction(i32 x, i32 ground_y, i32 z);
    // Beardifier.EMPTY: nothing a chunk's terrain would give way to.
    bool empty() const { return !any_; }

    // Beardifier.sampleValue
    float value(i32 x, i32 y, i32 z) const;
    // Beardifier.sampleVolume: all of `out`, v.size() floats.
    void volume(float* out, const Volume& v) const;

    // The same of a chunk: every piece and joint adds something within a few blocks of itself, and a nought, which changes no
    // sum, everywhere else. (A chunk of a village is in reach of dozens of them.)
    struct Part {
        Box reach;  // where it can add anything
        u32 index;
        bool junction;
    };
    // Those that reach into a box, in the order their numbers are added up in.
    void parts(const Box& box, std::vector<Part>& out) const;
    // What they add to each block of the chunk's columns from y0 up, `size_y` of them: to sums[y << 8 | z << 4 | x], which
    // is aligned as a vector is, and nothing before. (x0, z0): the chunk's corner.
    void add_parts(const std::vector<Part>& parts, i32 x0, i32 y0, i32 z0, i32 size_y, float* sums) const;

  private:
    static float rigid_part(const Rigid& rigid, i32 dx, i32 y, i32 dz);
    static float junction_part(const Junction& junction, i32 x, i32 y, i32 z);
    float unchecked(i32 x, i32 y, i32 z) const;
    void reach(const Box& box);

    std::vector<Rigid> rigids_;
    std::vector<Junction> junctions_;
    bool any_ = false;
    Box affected_{};  // around everything that was added, and 24 blocks more each way
};

// Beardifier.BEARD_KERNEL: 24 x 24 x 24 floats, as the JVM made them.
const unsigned char* beard_kernel();

}  // namespace worldgen
