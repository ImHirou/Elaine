// SPDX-License-Identifier: GPL-3.0-or-later
// Density functions compiled: what a file says (functions.hpp) into the rows that Sampler and CellPlans walk
// (proto::gen::worldgen::kNodes), as vanilla compiles it into samplers (net.minecraft.world.level.levelgen.densityfunction
// .DensityFunctionCompiler and DfRewriteRule of the 26.3 jar, and `compileSampler`, `range`, `domainAxes` and `rewriteChildren`
// of every class of function).
//
// It is what decides the bits: `x / c` is `x * (1 / c)`, a `min` whose sides do not meet by vanilla's reckoning (interval.hpp) is
// one of them, a function that is the same for every y is asked for one, two caches of one function are one. The generated rows
// are what the jar's own compiler made of the jar's files; this makes the same of them (tests/unit/packs/functions_test.cpp), and
// of a data pack's whatever vanilla would.
//
// Vanilla compiles a function anew wherever it is named; here one that is equal to another is one row. That changes no answer - a
// sampler remembers nothing but by its caches, and which of those are one is vanilla's to say -, and it is what keeps a function
// that is made twice of one that is made twice of another from being 2^n of them.
#pragma once

#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "proto/gen/current.hpp"
#include "worldgen/functions.hpp"
#include "worldgen/interval.hpp"
#include "worldgen/upscale.hpp"

#include PROTO_GEN_WORLDGEN_HPP

namespace worldgen {

// The rows of the density program and of the lists they point into, while some are added behind those there are.
struct ProgramRows {
    std::vector<proto::gen::worldgen::Node> nodes;
    std::vector<u16> select;
    std::vector<float> thresholds;
    std::vector<u16> coordinates;
    std::vector<proto::gen::worldgen::Spline> splines;
    std::vector<proto::gen::worldgen::SplinePoint> points;
    std::vector<proto::gen::worldgen::BlendedLayer> blended;

    static ProgramRows of_the_jar();
};

// The functions of one world, each compiled once: a RandomState's compiler. What a preset asks for - its router, its aquifers,
// the ore veins of its rule - goes through one, for they share their caches.
class Compiler {
  public:
    static constexpr u32 kNone = ~0u;

    // VerticalAnchor.Context: what of a level the generator fills, and its sea.
    struct Heights {
        i32 min_y = -64, height = 384, sea_level = 63;
    };
    // `noises`: of each noise of the registry what it can come to (NormalNoise.range). `functions` and `out` grow.
    Compiler(Functions& functions, std::span<const Interval> noises, const Heights& heights, ProgramRows& out)
        : functions_(functions),
          noises_(noises),
          heights_(heights),
          out_(out),
          first_set_(static_cast<u32>(out.blended.size())) {}

    // RandomState.getSampler: the row of a function. kNone, with `why`: vanilla has none for it - it ends in an exception when it
    // first needs it -, or it is more than there is room for.
    u32 sampler(u32 function, std::string& why);

    // What the functions so far need of their world: caches (Node::i0 of a kCache is below that), the nether's two noises
    // (Noises), and stacks of old_blended_noise, from kBlendedLayers[first_set()] on.
    u32 caches() const { return static_cast<u32>(prepared_.size()); }
    bool nether_noises() const { return nether_noises_; }
    u32 first_set() const { return first_set_; }
    u32 sets() const { return static_cast<u32>(sets_.size()); }

  private:
    static constexpr u8 kX = 1, kY = 2, kZ = 4, kAllAxes = 7;  // DensityFunction.AXIS_X ...

    struct Prepared {  // DensityFunctionCompiler.PreparedCache
        Interval range;
        u8 axes;
        u32 node;
    };

    u32 rewrite(u32 f);           // the compiler's own rule: what is named is what it names, and a cache is prepared
    u32 prepare(u32 input);       // reuseOrPrepareCache
    u32 slice(u32 f, u8 parent);  // DfRewriteRule.SliceUniformAxes
    template <class Rule>
    u32 rebuilt(u32 f, Rule&& rule);  // rewriteChildren
    template <class Rule>
    u32 rebuilt_curve(u32 curve, Rule&& rule);
    u8 axes(u32 f);         // domainAxes
    Interval range(u32 f);  // range
    Interval worked_out(const Function& f);
    Interval range_of(const Curve& curve);
    Interval range_of(const BlendedNoise& noise);
    static Interval upscaled(Intervals& i, Interval input, Upscale mode, i32 cell);
    u32 node(u32 f);  // compileSampler
    u32 made_of(const Function& f);
    u32 spline(const Function& f);
    u32 spline_row(u32 curve, std::vector<u32>& functions);
    u32 blended(u32 which);
    u32 noise(i32 which);  // CompileContext.createNoiseSampler
    u32 put(const proto::gen::worldgen::Node& n);
    u32 no(std::string what);  // kNone

    Functions& functions_;
    std::span<const Interval> noises_;
    Heights heights_;
    ProgramRows& out_;
    u32 first_set_;
    std::string why_;
    bool failed_ = false;
    bool nether_noises_ = false;
    std::vector<u32> sets_;           // the BlendedNoise of each
    std::vector<Prepared> prepared_;  // by its cache's number
    // By a function's number (and, of `sliced_`, eight times that and the axes of who asks for it).
    std::unordered_map<u32, u32> rewritten_, prepared_of_, nodes_;
    std::unordered_map<u64, u32> sliced_;
    std::unordered_map<u32, Interval> ranges_;
    std::unordered_map<u32, u8> axes_;
    std::unordered_map<std::string, u32> by_node_, by_spline_;  // (by what stands in a row)
};

}  // namespace worldgen
