// SPDX-License-Identifier: GPL-3.0-or-later
// What each function of the density program can come to, whatever the place: for certain, which vanilla's own reckoning is not
// (interval.hpp: a noise's is six of its deviations, and a noise goes beyond). A quick way of computing a function leaves out
// what a bound says cannot matter, and is right to the bit only where the bound is one.
//
// A bound holds for what is computed, rounding and all: an operation that keeps the order of numbers keeps it when it rounds, so
// the operation on the ends bounds the operation; what is several operations in one gets a little room. And it says whether a
// function may come to be no number at all (NaN), or have no end: a data pack divides by what may be nought, or takes the root
// of what may be less, and where that is so nothing is left out.
#pragma once

#include <limits>
#include <span>
#include <vector>

#include "base/types.hpp"
#include "proto/gen/current.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace worldgen {

class Noises;

// The rows of a density program, wherever they lie: where the world reads them, or in the hands of whoever makes some more.
struct Program {
    std::span<const proto::gen::worldgen::Node> nodes;
    std::span<const u16> select, coordinates;
    std::span<const proto::gen::worldgen::Spline> splines;
    std::span<const proto::gen::worldgen::SplinePoint> points;

    static Program in_place();  // proto::gen::worldgen::kNodes ...
};

// `f` of every node that a node reads.
template <class F>
void each_part(const Program& program, u32 node, F&& f) {
    using proto::gen::worldgen::Op;
    const proto::gen::worldgen::Node& n = program.nodes[node];
    switch (n.op) {
        case Op::kConstant:
        case Op::kGradient:
        case Op::kGradientRepeat:
        case Op::kGradientMirror:
        case Op::kDistanceToPoint:
        case Op::kEndIslands:
        case Op::kNoise:
        case Op::kShiftB: return;
        case Op::kSpline:
            for (u32 k = 0; k < n.count; ++k) f(u32{program.coordinates[static_cast<u32>(n.i0) + k]});
            return;
        case Op::kIntervalSelect:
            f(u32{n.a});
            for (u32 k = 0; k < n.count; ++k) f(u32{program.select[n.list + k]});
            return;
        case Op::kDomainWarp: f(u32{n.a}), f(u32{n.b}), f(u32{n.c}), f(u32{n.list}); return;
        case Op::kRangeChoice:
        case Op::kLerp:
        case Op::kDomainWarpFlat:
        case Op::kShiftedXyzNoise: f(u32{n.a}), f(u32{n.b}), f(u32{n.c}); return;
        case Op::kAdd:
        case Op::kSub:
        case Op::kMul:
        case Op::kDiv:
        case Op::kMin:
        case Op::kMax:
        case Op::kPow:
        case Op::kRoundTo:
        case Op::kLerpConstFirst:
        case Op::kLerpConstSecond:
        case Op::kShiftedXzNoise:
        case Op::kFindTopSurface: f(u32{n.a}), f(u32{n.b}); return;
        default: f(u32{n.a});
    }
}

struct Bound {
    float least, most;  // of the numbers it can be: either may be endless
    bool nan;           // it may be none

    bool may_be(float v) const { return v >= least && v <= most; }
    bool endless() const;  // it may be infinite
    // Whatever it is, it is a number with an end.
    bool plain() const { return !nan && !endless(); }
};

// What the operation of a node makes of those it reads (`a`, `b`, `c`: what it does not have is not asked). Of a node that is a
// noise, a curve or a height by itself: nothing (Bounds has those).
Bound bound_of(const proto::gen::worldgen::Node& n, const Bound& a, const Bound& b, const Bound& c);

// Of every node there is, for the noises of one world.
class Bounds {
  public:
    explicit Bounds(const Noises& noises);  // of the program in its place
    // `noise_most`, `blended_most`: what each noise comes to at the most (most_of), of the registry's and of old_blended_noise's.
    Bounds(const Program& program, std::vector<float> noise_most, std::vector<float> blended_most);

    // ...of the amplitude of each of its layers.
    static float most_of(std::span<const float> amplitudes, bool smeared);

    const Bound& operator[](u32 node) const { return all_[node]; }
    // The most that a noise comes to, to either side of nothing: by what a node names. (Endless, of what this world does not
    // have.)
    float noise_most(u32 noise) const {
        const bool blended = noise >= proto::gen::worldgen::kBlendedNoise;
        const u32 at = blended ? noise - proto::gen::worldgen::kBlendedNoise : noise;
        const std::vector<float>& of = blended ? blended_most_ : noise_most_;
        return at < of.size() ? of[at] : std::numeric_limits<float>::infinity();
    }
    // Whether a value of the function at a block is the number a volume has there, bit for bit (but for the sign of a nought),
    // whoever asks and whatever its caches hold. The two ways of vanilla's differ where a scale and a noise's frequency are
    // multiplied first or last - which is the same if the scale is a power of two -, where a function is upscaled, in a min
    // or a max, whose right side a value is not always asked for, and in the order a gradient's dot product is added up in, of
    // which one part in three is nothing; and in a product, which is nought for one place where its left side is, and for a
    // volume may be none.
    bool same_either_way(u32 node) const { return same_[node]; }
    // Whether it says the same at every height, by what it is made of: a noise that is not stretched up and down is one.
    bool level(u32 node) const { return level_[node]; }
    // Whether what a context was asked for before has no say in what a function comes to there - nor how far the volume goes that
    // it is asked over, nor which sign a nought has that is divided by. A cache gives a volume again if it is the very one it
    // holds, which is what would be found anew: only where a function goes on to ask by value does it matter. A value it takes
    // out of whatever volume it holds: that is right where the two ways are the same.
    bool steady(u32 node) const { return steady_[node] & kVolume; }          // over a volume
    bool steady_by_value(u32 node) const { return steady_[node] & kValue; }  // at a block
    // Whether one layer of it, asked for by itself, may come to other numbers than that layer of a volume of several.
    bool layered(u32 node) const { return layered_[node]; }
    // ...at a block that is in none of the volumes its caches were asked for before, whether those are the same either way or
    // not.
    bool steady_alone(u32 node) const { return steady_[node] & kAlone; }

  private:
    static constexpr u8 kVolume = 1, kValue = 2, kAlone = 4;
    void work_out();
    void find_beyond();
    Bound of_curve(u32 curve, const proto::gen::worldgen::Node& n) const;
    bool find_same(u32 node) const;
    bool find_level(u32 node) const;
    bool find_layered(u32 node) const;
    u8 find_steady(u32 node) const;

    Program program_;
    std::vector<float> noise_most_, blended_most_;
    std::vector<Bound> all_;
    std::vector<bool> same_, level_, layered_,
        beyond_;  // (beyond: something asks for it at places further out than a cache can tell apart)
    std::vector<u8> steady_;
};

}  // namespace worldgen
