// SPDX-License-Identifier: GPL-3.0-or-later
// Density functions as files say them (net.minecraft.world.level.levelgen.densityfunction.DensityFunction and its records, 26.4):
// what compile.cpp makes the rows of the density program of. Who reads the files enters them here
// (server/packs/read/density.cpp).
//
// **What is equal is one**: a function is the number of its row, and two that are made of the same are the same number - as two
// of vanilla's records are equal. So a function that is written out in forty places is one, a question is asked of it once, and
// which of two caches is the other is a comparison of numbers (DensityFunctionCompiler.reuseOrPrepareCache: a map by
// `cache.input()`). One that is named - an entry of the registry - is not what it names: a reference is a row of its own.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "base/types.hpp"
#include "worldgen/mth.hpp"

namespace worldgen {

// A row. What a field means is the kind's to say; what a kind does not have is nought.
struct Function {
    enum Kind : u8 {
        kConstant,         // f0
        kReference,        // i0: an entry of the registry worldgen/density_function
        kBlendAlpha,       // SimpleDensityFunction
        kBlendOffset,      //
        kBeardifier,       //
        kNoise,            // i0: the noise (kUnnamed: one that is written out), d0, d1: xz_scale, y_scale; a, b, c: the shifts
        kEndOuterIslands,  //
        kDistanceToPoint,  // i0, i1, i2; which: DistanceMetric
        kGradient,         // which: the axis; i0, i1: from, to; i2: TilingMode; f0, f1: the values there; anchors
        kShiftA,           // i0: the noise
        kShiftB,           //
        kShift,            //
        kUnary,            // which: Unary; a
        kRound,            // which: RoundFunction.Type; a, b: the multiple
        kBinary,           // which: Binary; a, b: left, right
        kPow,              // a, b: base, exponent
        kSpline,           // list: a Curve (Functions::curve); kNone: f0, everywhere
        kLerp,             // a, b, c: alpha, first, second
        kClamp,            // a; f0, f1
        kRangeChoice,      // a, b, c: input, in range, out of range; f0, f1: from, to
        kIntervalSelect,   // a; list: a Choice
        kCache,            // a
        kBlendDensity,     // a
        kUpscale,          // a; i0, i1, i2: a cell's size along x, y and z; list: how each is filled (worldgen/upscale.hpp)
        kDomainWarp,       // a; b, c, list: the offsets along x, y and z
        kSlice,            // a; which: the axis; i0: where
        kFindTopSurface,   // a, b: density, upper bound; i0, i1: lower bound, cell height
        kOldBlendedNoise,  // list: a BlendedNoise
        kPrepared,         // i0: a cache that is compiled already (DensityFunctionCompiler.PreparedCache): the compiler's own
    };
    enum Unary : u8 { kAbs, kSquare, kCube, kSqrt, kHalfNegative, kQuarterNegative, kReciprocal, kNegate, kSqueeze, kLog, kSign };
    enum Round : u8 { kFloor, kNearest, kCeil, kTruncate };
    enum Binary : u8 { kAdd, kSub, kMul, kDiv, kMin, kMax };
    enum Tiling : u8 { kClampToEdge, kRepeat, kMirroredRepeat };
    enum Counted : u8 {
        kNumber,
        kAbsolute,
        kAboveBottom,
        kBelowTop,
        kSeaLevel
    };  // (a number is not what is absolute, in a file)
    enum Metric : u8 { kEuclidean, kEuclideanSquared, kManhattan, kChebyshev };
    static constexpr u32 kNone = ~0u;
    static constexpr i32 kUnnamed = -1;

    Kind kind = kConstant;
    u8 which = 0;
    u16 zero = 0;  // (no byte of a row is nobody's: rows are compared as they lie there)
    u32 a = kNone, b = kNone, c = kNone, list = kNone;
    i32 i0 = 0, i1 = 0, i2 = 0;
    float f0 = 0.0f, f1 = 0.0f;
    // Of a gradient: what its two ends are counted from (VerticalAnchor), `from` | `to` << 4: a number of Counted.
    u32 anchors = 0;
    u32 also_zero = 0;
    double d0 = 0.0, d1 = 0.0;
};
static_assert(sizeof(Function) == 64 && offsetof(Function, d0) == 48);

// RoundFunction.roundToInteger
ALWAYS_INLINE float round_to_integer(float v, u8 how) {
    switch (how) {
        case Function::kFloor: return std::floor(v);
        case Function::kNearest: return static_cast<float>(java_round(v));
        case Function::kCeil: return std::ceil(v);
        default: return v > 0.0f ? std::floor(v) : std::ceil(v);
    }
}

// The names in files, by the numbers above. (A type that is none of `kinds`, `unary`, `round` and `binary` is no density
// function.)
inline constexpr std::string_view kUnaryNames[] = {"abs",        "square", "cube",    "sqrt", "half_negative", "quarter_negative",
                                                   "reciprocal", "negate", "squeeze", "log",  "sign"};
inline constexpr std::string_view kRoundNames[] = {"floor", "round", "ceil", "truncate"};
inline constexpr std::string_view kBinaryNames[] = {"add", "sub", "mul", "div", "min", "max"};
inline constexpr std::string_view kTilingNames[] = {"clamp_to_edge", "repeat", "mirrored_repeat"};
inline constexpr std::string_view kMetricNames[] = {"euclidean", "euclidean_squared", "manhattan", "chebyshev"};

// CubicSpline.Multipoint: `coordinate` is a function.
struct Curve {
    struct Point {
        float location, derivative, value;
        u32 curve;  // kNone: `value` it is
    };
    u32 coordinate;
    std::vector<Point> points;
};
// IntervalSelectFunction's two lists: a function more than there are thresholds.
struct Choice {
    std::vector<float> thresholds;
    std::vector<u32> functions;
};
// BlendedNoise
struct BlendedNoise {
    double xz_scale, y_scale, xz_factor, y_factor, smear_scale_multiplier;
};

class Functions {
  public:
    static constexpr u32 kNone = Function::kNone;

    // The number of a function: the one there is, if there is one that is equal to it.
    u32 add(const Function& f);
    u32 constant(float v);
    u32 reference(u32 entry);
    u32 unary(Function::Unary which, u32 a);
    u32 binary(Function::Binary which, u32 a, u32 b);
    // ...of one that has a list: its number.
    u32 add(Curve curve);
    u32 add(Choice choice);
    u32 add(const BlendedNoise& noise);

    const Function& operator[](u32 f) const { return rows_[f]; }
    const Curve& curve(u32 of) const { return curves_[of]; }
    const Choice& choice(u32 of) const { return choices_[of]; }
    const BlendedNoise& blended(u32 of) const { return blended_[of]; }
    u32 count() const { return static_cast<u32>(rows_.size()); }

    // What an entry of the registry worldgen/density_function is: kNone where there is none, or none that could be read.
    void define(u32 entry, u32 function);
    u32 defined(u32 entry) const { return entry < entries_.size() ? entries_[entry] : kNone; }

    // Each function that one is made of, itself: fn(number). (Of a reference none: what it names is `defined`.)
    template <class F>
    void each_part(const Function& f, F&& fn) const {
        for (const u32 part : {f.a, f.b, f.c})
            if (part != kNone) fn(part);
        if (f.list == kNone) return;
        if (f.kind == Function::kDomainWarp) fn(f.list);
        if (f.kind == Function::kIntervalSelect)
            for (const u32 part : choices_[f.list].functions) fn(part);
        if (f.kind == Function::kSpline) each_coordinate(f.list, [&](u32 part, u32) { fn(part); });
    }
    // ...and the coordinates of a curve and of those in it, in the order vanilla goes through them
    // (CubicSpline.forEachCoordinate). As often as they stand there; fn(coordinate, how many curves lie around its own).
    template <class F>
    void each_coordinate(u32 curve, F&& fn, u32 within = 0) const {
        const Curve& its = curves_[curve];
        fn(its.coordinate, within);
        for (const Curve::Point& p : its.points)
            if (p.curve != kNone) each_coordinate(p.curve, fn, within + 1);
    }

    // Whether every function that can be reached from one comes to an end: what it is made of, through whatever is named, is not
    // itself again, and lies no deeper than whoever goes through it by calls inside of calls can go. False, with `why`.
    static constexpr u32 kMostDeep = 1000;
    bool ends(u32 function, std::string& why);

  private:
    template <class T, class Rows>
    u32 intern(std::string key, T&& value, Rows& rows, std::unordered_map<std::string, u32>& numbers);

    std::vector<Function> rows_;
    std::vector<Curve> curves_;
    std::vector<Choice> choices_;
    std::vector<BlendedNoise> blended_;
    std::unordered_map<std::string, u32> by_row_, by_curve_, by_choice_, by_blended_;  // (by the bytes of each)
    std::vector<u32> entries_;
    std::vector<u32> deep_;  // of a function, how deep it lies: 0: not known yet, kOpen: it is being asked
};

}  // namespace worldgen
